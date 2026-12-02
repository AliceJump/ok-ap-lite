#include "diagnostics/templates/project.h"
#include "local_files.h"
#include "native_png.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::diagnostics::templates;
void check(bool value, const char* why) {
    if (!value)
        throw std::runtime_error(why);
}
std::string bytes(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
std::string lf(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}
std::size_t index(const Project& project, const wchar_t* file) {
    const auto& images = project.images();
    auto i = std::find_if(images.begin(), images.end(),
                          [&](const SourceImage& image) { return image.filename == file; });
    check(i != images.end(), "source screenshot not listed");
    return static_cast<std::size_t>(i - images.begin());
}
void editSampleProject(const fs::path& root) {
    Project app;
    std::wstring error;
    check(app.open(root, error) && app.images().empty(), "empty source folder");
    const auto folder = root / "ok_templates", coco = folder / "coco_annotations.json",
               split = root / "assets" / "templates", feature = root / "FeatureList.py";
    check(app.save(error) && fs::is_regular_file(coco), "create empty COCO");
    NativePng io;
    std::vector<std::uint32_t> original;
    for (unsigned y = 0; y < 12; ++y)
        for (unsigned x = 0; x < 20; ++x)
            original.push_back(0xff001227u + x * 0x74000u + y * 0x609u);
    check(io.write(folder / "0.png", original.data(), 20, 12, 20) &&
              io.write(folder / L"游戏.png", original.data(), 20, 12, 20),
          "make source screenshots");
    const auto before = bytes(folder / "0.png");
    check(
        files::write(
            coco,
            R"({"info":{"extra":42},"images":[{"id":8,"file_name":"0.png","width":20,"height":12,"date_captured":"keep"}],"annotations":[{"id":9,"image_id":8,"category_id":11,"bbox":[2.5,1.5,3,4],"area":12,"iscrowd":0,"plugin":{"preserve":true}}],"categories":[{"id":11,"name":"old_name"}]})"),
        "fixture COCO");
    check(app.open(root, error) && app.images().size() == 2, "list COCO and new manual image");
    auto first = index(app, L"0.png"), second = index(app, L"游戏.png");
    auto boxes = app.boxes(first);
    check(boxes.size() == 1 && boxes[0].id == 9 && boxes[0].pixels.x == 2 && boxes[0].pixels.y == 2 &&
              boxes[0].pixels.w == 4 && boxes[0].pixels.h == 4,
          "nearest-even per original edges");
    Pixels pixels;
    check(app.view(first, pixels, error) && pixels.bgra == original, "pixel-exact full image");
    check(app.exportAssets(true, error), "fractional COCO export");
    auto old = split / "old_name_20x12_2_2.png";
    Pixels cropped;
    check(readImage(old, cropped) && cropped.width == 4 && cropped.height == 4 &&
              cropped.bgra[0] == original[42],
          "exact original-source crop");
    auto png = bytes(old);
    check(png.size() > 50 && static_cast<unsigned char>(png[25]) == 2 &&
              png.find(std::string("ok_compressed\0"
                                   "1",
                                   15)) != png.npos &&
              png.find(std::string("Author\0ok_compress", 18)) != png.npos &&
              png.find("This is a sample image") != png.npos,
          "upstream RGB PNG and metadata");
    int id = 9, fresh = -1;
    check(app.put(first, id, L"button_ready", {3, 4, 7, 5}, error) && id == 9, "rename/move original ID");
    check(app.view(second, pixels, error) && !app.put(second, fresh, L"button_ready", {0, 0, 2, 2}, error),
          "unique names");
    check(!app.put(second, fresh, L"class", {1, 1, 1, 1}, error) &&
              !app.put(second, fresh, L"b',{x}", {1, 1, 1, 1}, error) &&
              !app.put(second, fresh, L"box_range", {18, 0, 3, 4}, error),
          "enum name or out-of-bounds accepted");
    check(app.put(second, fresh, L"box_range", {1, 3, 6, 5}, error) && app.save(error),
          "add box on new manual image");
    auto saved = bytes(coco);
    check(saved.find("date_captured") != saved.npos && saved.find("plugin") != saved.npos &&
              saved.find("extra") != saved.npos && saved.find("old_name") == saved.npos,
          "preserve external fields and remove orphan name");
    check(app.exportAssets(true, error) && !fs::exists(old), "remove obsolete split crops");
    const auto button = split / "button_ready_20x12_3_4.png", blank = split / "box_range_20x12_1_3.png";
    check(readImage(blank, cropped) && cropped.width == 6 && cropped.height == 5 &&
              std::all_of(cropped.bgra.begin(), cropped.bgra.end(), [](auto p) { return p == 0xffffffff; }),
          "white box_ crop");
    const auto enumData = bytes(feature), buttonData = bytes(button), boxData = bytes(blank);
    check(enumData == "from enum import Enum\n\n\nclass FeatureList(str, Enum):\n    box_range = 'box_range'\n "
                      "   button_ready = 'button_ready'\n",
          "FeatureList class and sort order");
    Project concurrent;
    check(concurrent.open(root, error), "second author");
    check(app.erase(second, fresh, error) && app.save(error), "delete source box");
    check(!concurrent.save(error) && bytes(coco) != saved, "stale author cannot overwrite another editor");
    HANDLE lock = CreateFileW(feature.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    check(lock != INVALID_HANDLE_VALUE, "lock enumeration for rollback test");
    bool result = app.exportAssets(true, error);
    CloseHandle(lock);
    check(!result && bytes(button) == buttonData && bytes(blank) == boxData && bytes(feature) == enumData,
          "partial publication was not rolled back");
    check(files::write(split / "other.txt", "preserve") && !app.exportAssets(true, error) &&
              bytes(split / "other.txt") == "preserve" && fs::exists(blank),
          "unrelated output preserved");
    fs::remove(split / "other.txt");
    check(app.exportAssets(false, error) && bytes(feature) == enumData && !fs::exists(blank) &&
              bytes(folder / "0.png") == before,
          "disable optional enum without changing sources");
    check(app.exportAssets(true, error) && bytes(feature).find("box_range") == std::string::npos,
          "remove stale enum value");
    check(files::write(coco, "{broken") && !app.open(root, error) && bytes(coco) == "{broken",
          "malformed source not replaced");
}
void reference(const fs::path& source, const fs::path& dest) {
    fs::create_directories(dest / "ok_templates");
    for (const auto& entry : fs::directory_iterator(source / "ok_templates")) {
        const auto target = dest / "ok_templates" / entry.path().filename();
        if (entry.path().extension() == ".json")
            fs::copy_file(entry.path(), target);
        else {
            std::error_code ec;
            fs::create_hard_link(entry.path(), target, ec);
            if (ec)
                fs::copy_file(entry.path(), target);
        }
    }
    Project project;
    std::wstring error;
    if (!project.open(dest, error))
        throw std::runtime_error("public source: " + files::utf8(error));
    check(project.images().size() == 58 && std::count_if(project.images().begin(), project.images().end(),
                                                         [](const auto& im) { return im.id >= 0; }) == 52,
          "list public annotated and unannotated screenshots");
    if (!project.exportAssets(true, error))
        throw std::runtime_error("public export: " + files::utf8(error));
    const auto original = source / "assets" / "templates", output = dest / "assets" / "templates";
    std::set<fs::path> names, generated;
    for (const auto& f : fs::directory_iterator(original))
        names.insert(f.path().filename());
    for (const auto& f : fs::directory_iterator(output))
        generated.insert(f.path().filename());
    check(names.size() == 60 && names == generated, "60 reference feature names, dimensions and positions");
    for (const auto& name : names) {
        Pixels a, b;
        check(readImage(original / name, a) && readImage(output / name, b) && a.width == b.width &&
                  a.height == b.height && a.bgra == b.bgra,
              "public feature differs in pixels");
    }
    check(lf(bytes(dest / "FeatureList.py")) == lf(bytes(source / "src/data/feature_list.py")),
          "full upstream enum differs");
    std::printf("58 public source screenshots (52 annotated), 60 pixel-exact split features and the complete "
                "FeatureList passed.\n");
}
} // namespace
int main(int argc, char** argv) {
    const auto id = files::uniqueId();
    if (id.empty())
        return 1;
    const auto root = (argc > 2 ? fs::path(argv[2]) : fs::temp_directory_path()) / ("okap-template-test-" + id);
    try {
        editSampleProject(root / "editing");
        if (argc > 1)
            reference(argv[1], root / "upstream");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Template project: %s\n", e.what());
        std::error_code ec;
        fs::remove_all(root, ec);
        return 1;
    }
    std::error_code ec;
    fs::remove_all(root, ec);
    std::puts("COCO edits, lossless external fields, RGB metadata, staleness and rollback passed.");
    return 0;
}
