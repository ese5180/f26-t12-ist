// MCUboot images: what an OTA update uploads. A signed image is a header
// (magic, sizes, version), the application, then TLVs; the SHA-256 TLV is
// the image hash that MCUmgr reports for each slot and that marks an image
// for test or confirm.
#pragma once

#include <compare>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>

namespace ist {

struct ImageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct ImageVersion {
    int major = 0, minor = 0, revision = 0;
    uint32_t build = 0;
    std::string str() const;  // 1.4.0, or 1.4.0+3 with a build number
    auto operator<=>(const ImageVersion&) const = default;
};

// "1.4.0", "1.4.0+3", "1.4.0.3" (MCUmgr's form); nothing if not a version.
std::optional<ImageVersion> parse_version(const std::string& text);

struct FirmwareImage {
    std::string data;    // the bytes to upload (the signed image)
    std::string source;  // file or URL it came from
    ImageVersion version;
    std::string hash;    // 32 bytes: MCUboot's SHA-256 TLV
    std::string sha;     // SHA-256 of the whole file (the SMP upload checksum)
    bool signed_ = false;  // has a signature TLV
    size_t size() const { return data.size(); }
};

// Check and describe an image; throws ImageError if it is not an MCUboot
// image or its hash does not match its contents.
FirmwareImage parse_image(std::string data, std::string source = "");

// A .bin (signed image) or a dfu_application.zip as the nRF Connect SDK
// builds it (stored, not compressed); throws ImageError.
FirmwareImage load_image(const std::filesystem::path& file);

// A valid, unsigned image of the given version with `payload` bytes of
// application (tests and the simulator).
std::string build_image(const ImageVersion& v, size_t payload, uint32_t seed = 1);

}  // namespace ist
