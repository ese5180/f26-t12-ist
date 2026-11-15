// SHA-256 (FIPS 180-4): MCUboot's image hash and the SMP upload checksum.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace ist {

class Sha256 {
public:
    Sha256();
    void update(std::string_view data);
    std::string digest();  // 32 raw bytes; the object is spent afterwards

    static std::string of(std::string_view data);

private:
    void block(const uint8_t* p);
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t fill_ = 0;
    uint64_t total_ = 0;
};

std::string to_hex(std::string_view bytes);  // lowercase

}  // namespace ist
