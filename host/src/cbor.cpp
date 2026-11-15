#include "cbor.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <format>

namespace ist {

Cbor Cbor::map(std::initializer_list<std::pair<const char*, Cbor>> items) {
    Map m;
    for (auto& [k, v] : items) m.emplace_back(Cbor(k), v);
    return Cbor(std::move(m));
}

int64_t Cbor::as_int() const {
    if (auto p = std::get_if<int64_t>(&v_)) return *p;
    throw CborError("CBOR: expected an integer");
}
bool Cbor::as_bool() const {
    if (auto p = std::get_if<bool>(&v_)) return *p;
    throw CborError("CBOR: expected a boolean");
}
const std::string& Cbor::as_text() const {
    if (auto p = std::get_if<std::string>(&v_)) return *p;
    throw CborError("CBOR: expected a text string");
}
const std::string& Cbor::as_bytes() const {
    if (auto p = std::get_if<Bytes>(&v_)) return p->data;
    throw CborError("CBOR: expected a byte string");
}
const Cbor::Array& Cbor::as_array() const {
    if (auto p = std::get_if<Array>(&v_)) return *p;
    throw CborError("CBOR: expected an array");
}
const Cbor::Map& Cbor::as_map() const {
    if (auto p = std::get_if<Map>(&v_)) return *p;
    throw CborError("CBOR: expected a map");
}

const Cbor* Cbor::get(const std::string& key) const {
    auto m = std::get_if<Map>(&v_);
    if (!m) return nullptr;
    for (auto& [k, v] : *m)
        if (k.is_text() && k.as_text() == key) return &v;
    return nullptr;
}

void Cbor::set(const std::string& key, Cbor value) {
    if (is_null()) v_ = Map{};
    auto& m = std::get<Map>(v_);
    for (auto& [k, v] : m)
        if (k.is_text() && k.as_text() == key) {
            v = std::move(value);
            return;
        }
    m.emplace_back(Cbor(key), std::move(value));
}

int64_t Cbor::int_or(const std::string& key, int64_t dflt) const {
    auto p = get(key);
    return p && p->is_int() ? p->as_int() : dflt;
}
bool Cbor::bool_or(const std::string& key, bool dflt) const {
    auto p = get(key);
    return p && p->is_bool() ? p->as_bool() : dflt;
}
std::string Cbor::text_or(const std::string& key, const std::string& dflt) const {
    auto p = get(key);
    return p && p->is_text() ? p->as_text() : dflt;
}

// ---- encoding ----

static void put_head(std::string& out, int major, uint64_t n) {
    uint8_t m = static_cast<uint8_t>(major << 5);
    if (n < 24) {
        out.push_back(static_cast<char>(m | n));
    } else if (n <= 0xFF) {
        out.push_back(static_cast<char>(m | 24));
        out.push_back(static_cast<char>(n));
    } else if (n <= 0xFFFF) {
        out.push_back(static_cast<char>(m | 25));
        for (int s = 8; s >= 0; s -= 8) out.push_back(static_cast<char>(n >> s));
    } else if (n <= 0xFFFFFFFFull) {
        out.push_back(static_cast<char>(m | 26));
        for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<char>(n >> s));
    } else {
        out.push_back(static_cast<char>(m | 27));
        for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<char>(n >> s));
    }
}

void Cbor::encode_to(std::string& out) const {
    std::visit(
        [&](auto const& x) {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, std::nullptr_t>) {
                out.push_back(static_cast<char>(0xF6));
            } else if constexpr (std::is_same_v<T, bool>) {
                out.push_back(static_cast<char>(x ? 0xF5 : 0xF4));
            } else if constexpr (std::is_same_v<T, int64_t>) {
                if (x >= 0)
                    put_head(out, 0, static_cast<uint64_t>(x));
                else
                    put_head(out, 1, static_cast<uint64_t>(-(x + 1)));
            } else if constexpr (std::is_same_v<T, double>) {
                out.push_back(static_cast<char>(0xFB));
                uint64_t b = std::bit_cast<uint64_t>(x);
                for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<char>(b >> s));
            } else if constexpr (std::is_same_v<T, std::string>) {
                put_head(out, 3, x.size());
                out += x;
            } else if constexpr (std::is_same_v<T, Bytes>) {
                put_head(out, 2, x.data.size());
                out += x.data;
            } else if constexpr (std::is_same_v<T, Array>) {
                put_head(out, 4, x.size());
                for (auto& e : x) e.encode_to(out);
            } else {
                put_head(out, 5, x.size());
                for (auto& [k, v] : x) {
                    k.encode_to(out);
                    v.encode_to(out);
                }
            }
        },
        v_);
}

std::string Cbor::encode() const {
    std::string out;
    encode_to(out);
    return out;
}

// ---- decoding ----

static uint8_t byte_at(const std::string& d, size_t pos) {
    if (pos >= d.size()) throw CborError("CBOR: truncated");
    return static_cast<uint8_t>(d[pos]);
}

static uint64_t read_be(const std::string& d, size_t& pos, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 8) | byte_at(d, pos++);
    return v;
}

// The argument of a head; -1 for an indefinite length.
static int64_t read_arg(const std::string& d, size_t& pos, uint8_t info) {
    if (info < 24) return info;
    if (info == 24) return static_cast<int64_t>(read_be(d, pos, 1));
    if (info == 25) return static_cast<int64_t>(read_be(d, pos, 2));
    if (info == 26) return static_cast<int64_t>(read_be(d, pos, 4));
    if (info == 27) {
        uint64_t v = read_be(d, pos, 8);
        if (v > static_cast<uint64_t>(INT64_MAX)) throw CborError("CBOR: integer too large");
        return static_cast<int64_t>(v);
    }
    if (info == 31) return -1;
    throw CborError(std::format("CBOR: reserved additional info {}", info));
}

static bool is_break(const std::string& d, size_t pos) { return byte_at(d, pos) == 0xFF; }

Cbor Cbor::decode_at(const std::string& d, size_t& pos, int depth) {
    if (depth > 16) throw CborError("CBOR: nested too deeply");
    uint8_t ib = byte_at(d, pos++);
    int major = ib >> 5;
    uint8_t info = ib & 0x1F;
    if (major == 7) {
        switch (info) {
            case 20: return Cbor(false);
            case 21: return Cbor(true);
            case 22:
            case 23: return Cbor();
            case 25: {  // half float
                uint16_t h = static_cast<uint16_t>(read_be(d, pos, 2));
                int e = (h >> 10) & 0x1F, m = h & 0x3FF;
                double v = e == 0 ? std::ldexp(m, -24) : e == 31 ? INFINITY : std::ldexp(m + 1024, e - 25);
                return Cbor(h & 0x8000 ? -v : v);
            }
            case 26: return Cbor(static_cast<double>(std::bit_cast<float>(static_cast<uint32_t>(read_be(d, pos, 4)))));
            case 27: return Cbor(std::bit_cast<double>(read_be(d, pos, 8)));
            default: throw CborError(std::format("CBOR: unsupported simple value {}", info));
        }
    }
    int64_t n = read_arg(d, pos, info);
    switch (major) {
        case 0: return Cbor(static_cast<long long>(n));
        case 1: return Cbor(static_cast<long long>(-1 - n));
        case 2:
        case 3: {
            std::string s;
            if (n < 0) {  // indefinite: definite chunks of the same type until break
                while (!is_break(d, pos)) {
                    Cbor c = decode_at(d, pos, depth + 1);
                    s += major == 2 ? c.as_bytes() : c.as_text();
                }
                ++pos;
            } else {
                if (pos + static_cast<size_t>(n) > d.size()) throw CborError("CBOR: truncated string");
                s = d.substr(pos, static_cast<size_t>(n));
                pos += static_cast<size_t>(n);
            }
            return major == 2 ? Cbor::bytes(std::move(s)) : Cbor(std::move(s));
        }
        case 4: {
            Array a;
            for (int64_t i = 0; n < 0 ? !is_break(d, pos) : i < n; ++i) a.push_back(decode_at(d, pos, depth + 1));
            if (n < 0) ++pos;
            return Cbor(std::move(a));
        }
        case 5: {
            Map m;
            for (int64_t i = 0; n < 0 ? !is_break(d, pos) : i < n; ++i) {
                Cbor k = decode_at(d, pos, depth + 1);
                Cbor v = decode_at(d, pos, depth + 1);
                m.emplace_back(std::move(k), std::move(v));
            }
            if (n < 0) ++pos;
            return Cbor(std::move(m));
        }
        case 6: return decode_at(d, pos, depth + 1);  // a tag: keep the tagged value
    }
    throw CborError("CBOR: bad item");
}

Cbor Cbor::decode(const std::string& data) {
    size_t pos = 0;
    Cbor c = decode_at(data, pos, 0);
    if (pos != data.size()) throw CborError("CBOR: extra bytes after the item");
    return c;
}

}  // namespace ist
