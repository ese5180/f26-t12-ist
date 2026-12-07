#include "mcuboot.hpp"

#include <format>
#include <fstream>
#include <sstream>

#include "json.hpp"
#include "sha256.hpp"
#include "util.hpp"

namespace ist {

namespace {

constexpr uint32_t IMAGE_MAGIC = 0x96f3b83d;
constexpr uint16_t TLV_INFO_MAGIC = 0x6907;
constexpr uint16_t TLV_PROT_INFO_MAGIC = 0x6908;
constexpr uint16_t TLV_SHA256 = 0x10;
// Signature TLVs: RSA-2048, ECDSA-224/256, RSA-3072, ED25519 and newer forms.
bool is_signature(uint16_t t) { return t == 0x20 || t == 0x21 || t == 0x22 || t == 0x23 || t == 0x24 || t == 0x25; }

uint32_t le(const std::string& d, size_t at, int n) {
    if (at + static_cast<size_t>(n) > d.size()) throw ImageError("the image is truncated");
    uint32_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(d[at + static_cast<size_t>(i)]);
    return v;
}

void put_le(std::string& d, uint32_t v, int n) {
    for (int i = 0; i < n; ++i) d.push_back(static_cast<char>(v >> (8 * i)));
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw ImageError(std::format("cannot open {}", p.string()));
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// The members of a zip archive, by name; only stored (uncompressed) data.
struct ZipEntry {
    std::string name;
    int method = 0;
    size_t offset = 0, size = 0;
};

std::vector<ZipEntry> zip_entries(const std::string& z) {
    // End of central directory: the last 0x06054b50 record.
    size_t eocd = std::string::npos;
    for (size_t i = z.size() >= 22 ? z.size() - 22 : 0;; --i) {
        if (le(z, i, 4) == 0x06054b50) {
            eocd = i;
            break;
        }
        if (i == 0 || z.size() - i > 22 + 65535) break;
    }
    if (eocd == std::string::npos) throw ImageError("not a zip archive (no central directory)");
    size_t count = le(z, eocd + 10, 2);
    size_t at = le(z, eocd + 16, 4);
    std::vector<ZipEntry> out;
    for (size_t k = 0; k < count; ++k) {
        if (le(z, at, 4) != 0x02014b50) throw ImageError("a damaged zip archive");
        ZipEntry e;
        e.method = static_cast<int>(le(z, at + 10, 2));
        e.size = le(z, at + 20, 4);
        size_t nlen = le(z, at + 28, 2), xlen = le(z, at + 30, 2), clen = le(z, at + 32, 2);
        size_t local = le(z, at + 42, 4);
        if (at + 46 + nlen > z.size()) throw ImageError("a damaged zip archive");
        e.name = z.substr(at + 46, nlen);
        if (le(z, local, 4) != 0x04034b50) throw ImageError("a damaged zip archive");
        e.offset = local + 30 + le(z, local + 26, 2) + le(z, local + 28, 2);
        if (e.offset + e.size > z.size()) throw ImageError("a damaged zip archive");
        out.push_back(e);
        at += 46 + nlen + xlen + clen;
    }
    return out;
}

std::string zip_read(const std::string& z, const ZipEntry& e) {
    if (e.method != 0)
        throw ImageError(std::format("{} is compressed in the zip; extract it and pick the .bin instead", e.name));
    return z.substr(e.offset, e.size);
}

}  // namespace

std::string ImageVersion::str() const {
    std::string s = std::format("{}.{}.{}", major, minor, revision);
    if (build) s += std::format("+{}", build);
    return s;
}

std::optional<ImageVersion> parse_version(const std::string& text) {
    std::string t = trim(text);
    std::string build;
    if (auto p = t.find('+'); p != std::string::npos) {
        build = t.substr(p + 1);
        t = t.substr(0, p);
    }
    auto parts = split(t, '.');
    if (parts.size() < 3 || parts.size() > 4) return std::nullopt;
    if (parts.size() == 4) {
        if (!build.empty()) return std::nullopt;
        build = parts[3];
    }
    long long n[4] = {0, 0, 0, 0};
    for (int i = 0; i < 3; ++i)
        if (!parse_int(parts[static_cast<size_t>(i)], n[i]) || n[i] < 0) return std::nullopt;
    if (!build.empty() && (!parse_int(build, n[3]) || n[3] < 0)) return std::nullopt;
    return ImageVersion{static_cast<int>(n[0]), static_cast<int>(n[1]), static_cast<int>(n[2]),
                        static_cast<uint32_t>(n[3])};
}

FirmwareImage parse_image(std::string data, std::string source) {
    if (data.size() < 32 || le(data, 0, 4) != IMAGE_MAGIC)
        throw ImageError("not an MCUboot image (pick the .signed.bin or dfu_application.zip of a build)");
    FirmwareImage img;
    size_t hdr = le(data, 8, 2), prot = le(data, 10, 2), body = le(data, 12, 4);
    img.version = {static_cast<int>(le(data, 20, 1)), static_cast<int>(le(data, 21, 1)),
                   static_cast<int>(le(data, 22, 2)), le(data, 24, 4)};
    size_t at = hdr + body;
    size_t hashed_end = at + prot;
    std::string tlv_hash;
    bool unprotected_seen = false;
    while (at + 4 <= data.size()) {
        uint32_t magic = le(data, at, 2);
        size_t total = le(data, at + 2, 2);
        if (magic != TLV_INFO_MAGIC && magic != TLV_PROT_INFO_MAGIC) break;
        if (magic == TLV_INFO_MAGIC) unprotected_seen = true;
        size_t end = at + total;
        if (end > data.size()) throw ImageError("the image's TLV area is truncated");
        for (size_t p = at + 4; p + 4 <= end;) {
            uint32_t type = le(data, p, 2);
            size_t len = le(data, p + 2, 2);
            if (p + 4 + len > end) throw ImageError("a damaged TLV in the image");
            if (type == TLV_SHA256 && len == 32) tlv_hash = data.substr(p + 4, 32);
            if (is_signature(static_cast<uint16_t>(type))) img.signed_ = true;
            p += 4 + len;
        }
        at = end;
    }
    if (!unprotected_seen || tlv_hash.empty()) throw ImageError("the image has no SHA-256 TLV (was it signed by imgtool?)");
    if (hashed_end > data.size()) throw ImageError("the image is truncated");
    if (Sha256::of(std::string_view(data).substr(0, hashed_end)) != tlv_hash)
        throw ImageError("the image's contents do not match its hash: the file is damaged");
    img.hash = tlv_hash;
    img.sha = Sha256::of(data);
    img.data = std::move(data);
    img.source = std::move(source);
    return img;
}

FirmwareImage load_image(const std::filesystem::path& file) {
    std::string d = read_file(file);
    if (d.size() >= 4 && le(d, 0, 4) == 0x04034b50) {
        auto entries = zip_entries(d);
        std::string want;
        for (auto& e : entries)
            if (e.name == "manifest.json") {
                try {
                    Json m = Json::parse(zip_read(d, e));
                    for (auto& f : m.at("files").elements())
                        if (!f.contains("type") || f.at("type").as_string() == "application") {
                            want = f.at("file").as_string();
                            break;
                        }
                } catch (const std::exception&) {
                }
            }
        for (auto& e : entries)
            if ((!want.empty() && e.name == want) ||
                (want.empty() && e.name.size() > 4 && e.name.substr(e.name.size() - 4) == ".bin"))
                return parse_image(zip_read(d, e), file.string() + ":" + e.name);
        throw ImageError(std::format("{} holds no application image", file.string()));
    }
    return parse_image(std::move(d), file.string());
}

std::string build_image(const ImageVersion& v, size_t payload, uint32_t seed) {
    std::string d;
    put_le(d, IMAGE_MAGIC, 4);
    put_le(d, 0, 4);                                  // load address
    put_le(d, 32, 2);                                 // header size
    put_le(d, 0, 2);                                  // protected TLV size
    put_le(d, static_cast<uint32_t>(payload), 4);     // image size
    put_le(d, 0, 4);                                  // flags
    put_le(d, static_cast<uint32_t>(v.major), 1);
    put_le(d, static_cast<uint32_t>(v.minor), 1);
    put_le(d, static_cast<uint32_t>(v.revision), 2);
    put_le(d, v.build, 4);
    put_le(d, 0, 4);                                  // padding to 32
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < payload; ++i) {
        x = x * 1664525u + 1013904223u;
        d.push_back(static_cast<char>(x >> 24));
    }
    std::string h = Sha256::of(d);
    put_le(d, TLV_INFO_MAGIC, 2);
    put_le(d, 4 + 4 + 32, 2);
    put_le(d, TLV_SHA256, 2);
    put_le(d, 32, 2);
    d += h;
    return d;
}

}  // namespace ist
