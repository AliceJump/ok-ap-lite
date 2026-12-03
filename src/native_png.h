#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>
namespace lite {
class NativePng {
  public:
    NativePng();
    ~NativePng();
    NativePng(const NativePng&) = delete;
    NativePng& operator=(const NativePng&) = delete;
    bool read(const std::filesystem::path& path, std::uint32_t* output, int width, int height) const;
    bool loadPremul(const std::filesystem::path& path, int maxWidth, int maxHeight,
                    std::vector<std::uint32_t>& output, int& width, int& height) const;
    bool write(const std::filesystem::path& path, std::uint32_t* pixels, int width, int height, int stride) const;

  private:
    struct Api;
    std::unique_ptr<Api> api_;
};
} // namespace lite
