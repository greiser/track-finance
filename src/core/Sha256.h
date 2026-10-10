// SHA-256 (FIPS 180-4), no dependencies. Used to identify attachment contents: identical files
// are stored once in the book, and a saved copy can be checked against what was attached.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace tf {

class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t len);
    void update(std::string_view s) { update(s.data(), s.size()); }
    std::array<uint8_t, 32> digest();  // finishes; call once
    std::string hex();                  // finishes; lowercase hex, 64 chars

private:
    void block(const uint8_t* p);
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

// Lowercase hex SHA-256 of a byte string.
std::string sha256Hex(std::string_view bytes);

}  // namespace tf
