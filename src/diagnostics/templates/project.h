#pragma once
#include "../../daily/json.h"
#include "../../vision.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lite::diagnostics::templates {
namespace fs = std::filesystem;
struct Pixels {
    int width{}, height{};
    std::vector<std::uint32_t> bgra;
};
bool readImage(const fs::path&, Pixels&);
bool writeFeature(const fs::path&, const Pixels&, Rect crop, bool blank);
bool imageExtension(const fs::path&);
bool validName(std::wstring_view name);

struct SourceImage {
    std::wstring filename;
    int id{-1}, width{}, height{};
};
struct Box {
    int id;
    std::wstring name;
    Rect pixels;
};

class Project {
public:
    bool open(const fs::path& root, std::wstring& error);
    bool view(std::size_t image, Pixels&, std::wstring& error);
    std::vector<Box> boxes(std::size_t image) const;
    // Pass -1 to create a new annotation. The returned ID is stable across saves.
    bool put(std::size_t image, int& annotationId, std::wstring_view name, Rect geometry, std::wstring& error);
    bool erase(std::size_t image, int annotationId, std::wstring& error);
    bool save(std::wstring& error);
    bool exportAssets(bool featureList, std::wstring& error);
    const std::vector<SourceImage>& images() const { return images_; }
    bool changed() const { return dirty_; }
    const fs::path& root() const { return root_; }

private:
    fs::path root_;
    daily::json::Value data_;
    std::optional<std::string> onDisk_;
    std::vector<SourceImage> images_;
    bool dirty_{};
};
} // namespace lite::diagnostics::templates
