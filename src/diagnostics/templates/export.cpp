#include "detail.h"
#include <algorithm>
#include <cwctype>
#include <map>
#include <set>

namespace lite::diagnostics::templates {
namespace {
bool safeFeature(std::wstring_view name) {
    return !name.empty() && name.front() != L' ' && name.back() != L'.' && name.back() != L' ' &&
           name.find_first_of(L"<>:\"/\\|?*") == name.npos &&
           std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; });
}
std::wstring lower(std::wstring value) {
    for (auto& c : value)
        c = static_cast<wchar_t>(std::towlower(c));
    return value;
}
int digits(std::wstring_view text) {
    if (text.empty())
        return -1;
    int n = 0;
    for (auto c : text) {
        if (c < L'0' || c > L'9' || n > (INT_MAX - (c - L'0')) / 10)
            return -1;
        n = n * 10 + c - L'0';
    }
    return n;
}
bool splitName(std::wstring_view f) {
    if (f.size() < 10 || f.substr(f.size() - 4) != L".png")
        return false;
    f.remove_suffix(4);
    auto pop = [&](wchar_t delim) {
        auto pos = f.rfind(delim);
        if (pos == f.npos)
            return std::wstring_view{};
        auto part = f.substr(pos + 1);
        f = f.substr(0, pos);
        return part;
    };
    const auto y = digits(pop(L'_')), x = digits(pop(L'_')), h = digits(pop(L'x')), w = digits(pop(L'_'));
    return safeFeature(f) && w > 0 && h > 0 && x >= 0 && x < w && y >= 0 && y < h;
}
struct Stage {
    fs::path path;
    bool retain{};
    ~Stage() {
        if (!path.empty() && !retain) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
    bool create(const fs::path& assets) {
        auto id = files::uniqueId();
        if (id.empty())
            return false;
        auto p = assets / (".okap-template-" + id);
        std::error_code ec;
        if (!fs::create_directory(p, ec))
            return false;
        path = p;
        return fs::create_directory(p / L"new", ec) && fs::create_directory(p / L"old", ec);
    }
};
struct Moves {
    explicit Moves(Stage& staging) : stage(staging) {}
    ~Moves() {
        if (!done.empty() && !undo())
            stage.retain = true;
    }
    Stage& stage;
    std::vector<std::pair<fs::path, fs::path>> done;
    bool move(const fs::path& from, const fs::path& to) {
        // Reserve and copy path strings before making the filesystem change,
        // so an allocation failure cannot strand an unrecorded move.
        done.emplace_back(from, to);
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH))
            return true;
        done.pop_back();
        return false;
    }
    bool undo() {
        bool ok = true;
        for (auto it = done.rbegin(); it != done.rend(); ++it)
            if (!MoveFileExW(it->second.c_str(), it->first.c_str(), MOVEFILE_WRITE_THROUGH))
                ok = false;
        done.clear();
        return ok;
    }
};
bool identical(const fs::path& staged, const Pixels& image, Rect crop, bool blank) {
    Pixels old;
    if (!readImage(staged, old) || old.width != crop.w || old.height != crop.h)
        return false;
    for (int y = 0; y < crop.h; ++y)
        for (int x = 0; x < crop.w; ++x) {
            auto pixel = blank ? 0xffffffu : image.bgra[std::size_t(y + crop.y) * image.width + crop.x + x];
            if ((pixel & 0xffffff) != (old.bgra[std::size_t(y) * crop.w + x] & 0xffffff))
                return false;
        }
    return true;
}
} // namespace
bool Project::exportAssets(bool enumFile, std::wstring& error) {
    error.clear();
    ProjectLock lock(root_);
    if (!lock)
        return fail(error, L"模板正在其他窗口中保存，请重试。");
    if (!save(error))
        return false; // The named Windows mutex is recursive on this thread.
    const auto assets = root_ / L"assets", output = assets / L"templates";
    std::error_code ec;
    fs::create_directory(assets, ec);
    if (ec || !ordinary(assets, true))
        return fail(error, L"无法打开模板导出目录。");
    fs::create_directory(output, ec);
    if (ec || !ordinary(assets, true) || !ordinary(output, true))
        return fail(error, L"无法打开模板导出目录。");
    std::vector<fs::path> existing;
    for (fs::directory_iterator it(output, ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        if (ordinary(path, true))
            continue;
        if (!ordinary(path, false) || !splitName(path.filename().wstring()))
            return fail(error, L"导出目录中有无法识别的文件，已保留原内容。");
        existing.push_back(path);
    }
    Stage stage;
    if (ec || !stage.create(assets))
        return fail(error, L"无法创建模板导出临时目录。");
    auto fresh = stage.path / L"new", backup = stage.path / L"old";
    std::map<std::wstring, std::wstring> names;
    std::set<std::wstring> filenames, labels;
    const auto& categories = *data_.at(L"categories");
    for (const auto& c : categories.values) {
        const auto& name = c.at(L"name")->scalar;
        if (!safeFeature(name) || (enumFile && !validName(name)))
            return fail(error, L"项目含有无法导出的模板名。");
        labels.insert(name);
    }
    Pixels image;
    int prior = -1;
    for (const auto& a : data_.at(L"annotations")->values) {
        int imageId = numericId(a, L"image_id");
        const auto* source = record(*data_.at(L"images"), imageId);
        if (!source || (imageId != prior && !readImage(root_ / L"ok_templates" / sourceName(*source), image)))
            return fail(error, L"无法读取原始图片。");
        prior = imageId;
        auto g = geometry(a);
        if (!g || !inside(*g, image.width, image.height))
            return fail(error, L"标注框必须位于原图内，宽高须大于零。");
        const auto key = categoryName(categories, numericId(a, L"category_id"));
        auto filename = key + L"_" + std::to_wstring(image.width) + L"x" + std::to_wstring(image.height) +
                        L"_" + std::to_wstring(g->x) + L"_" + std::to_wstring(g->y) + L".png";
        const bool blank = key.rfind(L"box_", 0) == 0;
        if (auto it = names.find(key); it != names.end()) {
            if (it->second == filename && identical(fresh / filename, image, *g, blank))
                continue;
            return fail(error, L"一个模板名对应了不同的标注框。");
        }
        if (!filenames.insert(lower(filename)).second)
            return fail(error, L"模板文件名冲突。");
        if (!writeFeature(fresh / filename, image, *g, blank))
            return fail(error, L"无法写入模板裁图。");
        names.emplace(key, std::move(filename));
    }
    const auto enumPath = root_ / L"FeatureList.py";
    const bool writeEnum =
        enumFile && !labels.empty(); // The upstream generator leaves an existing empty-list enum untouched.
    if (writeEnum) {
        std::string contents = "from enum import Enum\n\n\nclass FeatureList(str, Enum):\n";
        for (const auto& label : labels) {
            const auto name = files::utf8(label);
            contents += "    " + name + " = '" + name + "'\n";
        }
        if (!files::write(stage.path / L"enum.py", contents))
            return fail(error, L"无法写入 FeatureList.py。");
    }
    std::optional<std::string> current;
    if (!readBytes(root_ / L"ok_templates" / L"coco_annotations.json", current) || current != onDisk_)
        return fail(error, L"COCO 文件已变更，请重新载入后再保存。");
    // Changes are staged before any previously published crop is moved. Keep
    // all old files until the enum and every new crop have been published.
    Moves moves(stage);
    moves.done.reserve(existing.size() + names.size() + 2);
    auto rollback = [&] {
        stage.retain = !moves.undo();
        return fail(error, stage.retain ? L"无法完整恢复导出文件，请检查 assets 中的临时目录。"
                                        : L"无法更新模板导出文件，请关闭正在使用这些文件的程序。");
    };
    for (const auto& path : existing)
        if (!moves.move(path, backup / path.filename()))
            return rollback();
    if (writeEnum && fs::exists(enumPath, ec) &&
        (!ordinary(enumPath, false) || !moves.move(enumPath, stage.path / L"old-enum.py")))
        return rollback();
    if (ec)
        return rollback();
    for (const auto& feature : names)
        if (!moves.move(fresh / feature.second, output / feature.second))
            return rollback();
    if (writeEnum && !moves.move(stage.path / L"enum.py", enumPath))
        return rollback();
    moves.done.clear();
    return true;
}
} // namespace lite::diagnostics::templates
