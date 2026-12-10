#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace lite::workshop {

std::string sha256Hex(const unsigned char* data, std::size_t len);
bool sha512Bytes(const unsigned char* data, std::size_t len, std::array<unsigned char, 64>& out);

// RFC 8032 Ed25519 signature verification (pure C++17 + Windows bcrypt SHA-512).
bool verifyEd25519(const unsigned char signature[64], const unsigned char* message, std::size_t messageLen,
                   const unsigned char publicKey[32]);

} // namespace lite::workshop
