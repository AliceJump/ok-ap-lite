#pragma once
#include <cstddef>
#include <filesystem>
#include <vector>

namespace lite::route {
bool encodeGrayscaleJpeg(const unsigned char* gray, int width, int height, int quality, std::vector<unsigned char>& out);
bool decodeGrayscaleJpeg(const unsigned char* jpeg, std::size_t size, std::vector<unsigned char>& gray, int& width,
                         int& height);
bool loadGrayscaleImageFile(const std::filesystem::path& path, std::vector<unsigned char>& gray, int& width, int& height);
} // namespace lite::route
