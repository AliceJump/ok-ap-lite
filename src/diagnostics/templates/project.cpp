#include "detail.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <limits>
#include <locale.h>
#include <set>

namespace lite::diagnostics::templates {
namespace {
Value number(int n) {
    Value v;
    v.type = Type::number;
    v.scalar = std::to_wstring(n);
    return v;
}
std::wstring folded(std::wstring name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return name;
}
std::optional<double> decimal(const Value& v) {
    if (v.type != Type::number || v.scalar.empty())
        return {};
    static const auto numericLocale = _create_locale(LC_NUMERIC, "C");
    wchar_t* end{};
    if (!numericLocale)
        return {};
    double n = _wcstod_l(v.scalar.c_str(), &end, numericLocale);
    if (end != v.scalar.data() + v.scalar.size() || !std::isfinite(n))
        return {};
    return n;
}
int nextId(const Value& list) {
    int n = 1;
    for (const auto& v : list.values)
        n = std::max(n, 1 + numericId(v, L"id"));
    return n == INT_MAX ? -1 : n;
}
Value* writable(Value& array, int id) {
    for (auto& v : array.values)
        if (numericId(v, L"id") == id)
            return &v;
    return nullptr;
}
bool checked(const Value& data) {
    for (auto tag : {L"images", L"categories", L"annotations"}) {
        const auto* list = data.at(tag);
        if (!list || list->type != Type::array)
            return false;
        std::set<int> ids;
        for (const auto& v : list->values) {
            const int id = numericId(v, L"id");
            if (id < 0 || !ids.insert(id).second)
                return false;
        }
    }
    std::set<std::wstring> names;
    const auto& images = *data.at(L"images");
    const auto& cats = *data.at(L"categories");
    for (const auto& v : images.values) {
        const auto name = sourceName(v);
        if (name.empty() || !names.insert(folded(name)).second)
            return false;
    }
    for (const auto& v : cats.values)
        if (auto n = v.at(L"name"); !n || n->type != Type::string || n->scalar.empty())
            return false;
    for (const auto& a : data.at(L"annotations")->values)
        if (!record(images, numericId(a, L"image_id")) || !record(cats, numericId(a, L"category_id")) ||
            !geometry(a))
            return false;
    return true;
}
void clearOrphan(Value& data, int category) {
    const auto& annotations = data.members[L"annotations"].values;
    if (std::any_of(annotations.begin(), annotations.end(),
                    [&](const Value& a) { return numericId(a, L"category_id") == category; }))
        return;
    auto& categories = data.members[L"categories"].values;
    categories.erase(std::remove_if(categories.begin(), categories.end(),
                                    [&](const Value& c) { return numericId(c, L"id") == category; }),
                     categories.end());
}
} // namespace
bool fail(std::wstring& error, const wchar_t* msg) {
    error = msg;
    return false;
}
bool ordinary(const fs::path& p, bool directory) {
    auto attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
           bool(attr & FILE_ATTRIBUTE_DIRECTORY) == directory;
}
bool readBytes(const fs::path& path, std::optional<std::string>& result) {
    result.reset();
    const auto attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        auto e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    }
    if (!ordinary(path, false))
        return false;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (!input || size < 0 || size > 256 * 1024 * 1024)
        return false;
    input.seekg(0);
    std::string value(static_cast<std::size_t>(size), '\0');
    if (!input.read(value.data(), static_cast<std::streamsize>(value.size())))
        return false;
    result = std::move(value);
    return true;
}
ProjectLock::ProjectLock(const fs::path& root) {
    std::uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : folded(root.wstring())) {
        hash ^= static_cast<unsigned>(c);
        hash *= 1099511628211ull;
    }
    auto name = L"Local\\OkApTemplateEdit-" + std::to_wstring(hash);
    mutex_ = CreateMutexW(nullptr, FALSE, name.c_str());
    if (mutex_) {
        DWORD r = WaitForSingleObject(mutex_, 0);
        locked_ = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
    }
}
ProjectLock::~ProjectLock() {
    if (locked_)
        ReleaseMutex(mutex_);
    if (mutex_)
        CloseHandle(mutex_);
}
int numericId(const Value& obj, const wchar_t* key) {
    const auto* v = obj.at(key);
    if (!v || v->type != Type::number || v->scalar.empty())
        return -1;
    int n = 0;
    for (wchar_t c : v->scalar) {
        if (c < L'0' || c > L'9' || n > (INT_MAX - 1 - (c - L'0')) / 10)
            return -1;
        n = n * 10 + c - L'0';
    }
    return n;
}
const Value* record(const Value& list, int id) {
    if (id < 0)
        return nullptr;
    for (const auto& v : list.values)
        if (numericId(v, L"id") == id)
            return &v;
    return nullptr;
}
std::wstring sourceName(const Value& image) {
    const auto* v = image.at(L"file_name");
    if (!v || v->type != Type::string ||
        std::any_of(v->scalar.begin(), v->scalar.end(), [](wchar_t c) { return c < 32; }))
        return {};
    const auto path = fs::path(v->scalar);
    return path == path.filename() && imageExtension(path) && !v->scalar.empty() &&
                   v->scalar.find_first_of(L"<>:\"|?*") == std::wstring::npos
               ? v->scalar
               : L"";
}
std::wstring categoryName(const Value& cats, int id) {
    auto item = record(cats, id);
    auto key = item ? item->at(L"name") : nullptr;
    return key && key->type == Type::string ? key->scalar : L"";
}
std::optional<Rect> geometry(const Value& a) {
    const auto* raw = a.at(L"bbox");
    if (!raw || raw->type != Type::array || raw->values.size() != 4)
        return {};
    std::array<double, 4> n;
    for (std::size_t i = 0; i < n.size(); ++i) {
        const auto v = decimal(raw->values[i]);
        if (!v)
            return {};
        n[i] = *v;
    }
    // Python round uses nearest-even for the two corners independently.
    auto even = [](double n) -> int {
        if (n < -0.5 || n > INT_MAX - 1.0)
            return -1;
        const auto whole = std::floor(n);
        const auto fraction = n - whole;
        return static_cast<int>(whole) + (fraction > 0.5 || (fraction == 0.5 && (static_cast<int>(whole) & 1)));
    };
    const int x = even(n[0]), y = even(n[1]), r = even(n[0] + n[2]), b = even(n[1] + n[3]);
    if (x < 0 || y < 0 || r <= x || b <= y)
        return {};
    return Rect{x, y, r - x, b - y};
}
bool inside(Rect r, int w, int h) {
    return r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x <= w - r.w && r.y <= h - r.h;
}
bool validName(std::wstring_view name) {
    if (name.empty() || name.size() > 180 || name.front() < L'a' || name.front() > L'z')
        return false;
    for (wchar_t c : name)
        if ((c < L'a' || c > L'z') && (c < L'0' || c > L'9') && c != L'_')
            return false;
    // The optional output class must also be importable by Python.
    static constexpr std::wstring_view keywords =
        L" and as assert async await break class continue def del elif else except finally for from global if "
        L"import in is lambda nonlocal not or pass raise return try while with yield ";
    return keywords.find(L" " + std::wstring(name) + L" ") == keywords.npos;
}
bool Project::open(const fs::path& root, std::wstring& error) {
    error.clear();
    std::error_code ec;
    if (root.empty())
        return fail(error, L"无法打开模板目录。");
    auto absolute = fs::absolute(root, ec).lexically_normal();
    if (ec)
        return fail(error, L"无法打开模板目录。");
    const auto& native = absolute.native();
    if (native.rfind(LR"(\\?\)", 0) != 0) {
        absolute = native.rfind(LR"(\\)", 0) == 0 ? fs::path(LR"(\\?\UNC\)" + native.substr(2))
                                                  : fs::path(LR"(\\?\)" + native);
    }
    auto source = absolute / L"ok_templates";
    fs::create_directories(absolute, ec);
    if (ec || !ordinary(absolute, true))
        return fail(error, L"无法打开模板目录。");
    fs::create_directory(source, ec);
    if (ec || !ordinary(source, true))
        return fail(error, L"无法打开模板目录。");
    Project next;
    next.root_ = absolute;
    if (!readBytes(source / L"coco_annotations.json", next.onDisk_))
        return fail(error, L"无法读取 COCO 标注。");
    if (next.onDisk_) {
        auto json = files::fromUtf8(*next.onDisk_);
        if (!json.empty() && json.front() == 0xfeff)
            json.erase(0, 1);
        if (!daily::json::parse(json, next.data_) || !checked(next.data_))
            return fail(error, L"COCO 标注格式有误，请检查文件。");
    } else {
        next.data_ = Value::object();
        for (auto s : {L"images", L"categories", L"annotations"})
            next.data_.members[s] = Value::array();
    }
    std::map<std::wstring, const Value*> records;
    for (const auto& item : next.data_.at(L"images")->values)
        records.emplace(folded(sourceName(item)), &item);
    struct Dated {
        fs::file_time_type modified;
        SourceImage image;
    };
    std::vector<Dated> files;
    for (fs::directory_iterator i(source, ec), end; i != end && !ec; i.increment(ec)) {
        const auto path = i->path();
        if (!imageExtension(path) || !ordinary(path, false))
            continue;
        SourceImage im;
        im.filename = path.filename().wstring();
        if (auto it = records.find(folded(im.filename)); it != records.end()) {
            im.id = numericId(*it->second, L"id");
            im.width = std::max(0, numericId(*it->second, L"width"));
            im.height = std::max(0, numericId(*it->second, L"height"));
        }
        files.push_back({i->last_write_time(ec), std::move(im)});
    }
    if (ec)
        return fail(error, L"无法打开模板目录。");
    std::sort(files.begin(), files.end(), [](const Dated& a, const Dated& b) {
        return a.modified != b.modified ? a.modified > b.modified : a.image.filename < b.image.filename;
    });
    for (auto& item : files)
        next.images_.push_back(std::move(item.image));
    *this = std::move(next);
    return true;
}
bool Project::view(std::size_t index, Pixels& output, std::wstring& error) {
    error.clear();
    if (index >= images_.size() || !readImage(root_ / L"ok_templates" / images_[index].filename, output))
        return fail(error, L"无法读取原始图片。");
    images_[index].width = output.width;
    images_[index].height = output.height;
    return true;
}
std::vector<Box> Project::boxes(std::size_t i) const {
    std::vector<Box> result;
    if (i >= images_.size() || images_[i].id < 0)
        return result;
    for (const auto& a : data_.at(L"annotations")->values)
        if (numericId(a, L"image_id") == images_[i].id)
            if (auto g = geometry(a))
                result.push_back({numericId(a, L"id"),
                                  categoryName(*data_.at(L"categories"), numericId(a, L"category_id")), *g});
    return result;
}
bool Project::put(std::size_t i, int& id, std::wstring_view name, Rect box, std::wstring& error) {
    error.clear();
    if (i >= images_.size() || !validName(name))
        return fail(error, L"请输入可作为 Python 标识符的 snake_case 模板名。");
    auto& image = images_[i];
    if (!inside(box, image.width, image.height))
        return fail(error, L"标注框必须位于原图内，宽高须大于零。");
    auto& annotations = data_.members[L"annotations"];
    auto& categories = data_.members[L"categories"];
    auto& sources = data_.members[L"images"];
    Value* ann = id < 0 ? nullptr : writable(annotations, id);
    if (id >= 0 && (!ann || numericId(*ann, L"image_id") != image.id))
        return fail(error, L"未找到所选标注。");
    for (const auto& a : annotations.values)
        if (numericId(a, L"id") != id && categoryName(categories, numericId(a, L"category_id")) == name)
            return fail(error, L"模板名已被其他标注使用。");
    int cid = -1;
    for (const auto& c : categories.values)
        if (c.at(L"name")->scalar == name)
            cid = numericId(c, L"id");
    int aid = id < 0 ? nextId(annotations) : id;
    int sourceId = image.id >= 0 ? image.id : nextId(sources);
    int newCat = cid >= 0 ? cid : nextId(categories);
    if (aid < 0 || sourceId < 0 || newCat < 0)
        return fail(error, L"标注编号已用尽。");
    if (image.id < 0) {
        Value v = Value::object();
        v.members[L"id"] = number(sourceId);
        v.members[L"file_name"] = Value::text(image.filename);
        sources.values.push_back(std::move(v));
        image.id = sourceId;
    }
    auto* source = writable(sources, sourceId);
    source->members[L"width"] = number(image.width);
    source->members[L"height"] = number(image.height);
    if (cid < 0) {
        Value v = Value::object();
        v.members[L"id"] = number(newCat);
        v.members[L"name"] = Value::text(std::wstring(name));
        v.members[L"supercategory"] = Value::text(L"");
        categories.values.push_back(std::move(v));
        cid = newCat;
    }
    const int previous = ann ? numericId(*ann, L"category_id") : -1;
    if (!ann) {
        annotations.values.push_back(Value::object());
        ann = &annotations.values.back();
        ann->members[L"iscrowd"] = number(0);
    }
    ann->members[L"id"] = number(aid);
    ann->members[L"image_id"] = number(image.id);
    ann->members[L"category_id"] = number(cid);
    Value rect = Value::array();
    for (int n : {box.x, box.y, box.w, box.h})
        rect.values.push_back(number(n));
    ann->members[L"bbox"] = std::move(rect);
    auto area = number(0);
    area.scalar = std::to_wstring(static_cast<long long>(box.w) * box.h);
    ann->members[L"area"] = std::move(area);
    if (previous >= 0 && previous != cid)
        clearOrphan(data_, previous);
    id = aid;
    dirty_ = true;
    return true;
}
bool Project::erase(std::size_t i, int id, std::wstring& error) {
    error.clear();
    if (i >= images_.size() || id < 0)
        return fail(error, L"未找到所选标注。");
    auto& annotations = data_.members[L"annotations"].values;
    auto found = std::find_if(annotations.begin(), annotations.end(), [&](const Value& a) {
        return numericId(a, L"id") == id && numericId(a, L"image_id") == images_[i].id;
    });
    if (found == annotations.end())
        return fail(error, L"未找到所选标注。");
    auto category = numericId(*found, L"category_id");
    annotations.erase(found);
    clearOrphan(data_, category);
    dirty_ = true;
    return true;
}
bool Project::save(std::wstring& error) {
    error.clear();
    ProjectLock lock(root_);
    if (!lock)
        return fail(error, L"模板正在其他窗口中保存，请重试。");
    auto path = root_ / L"ok_templates" / L"coco_annotations.json";
    std::optional<std::string> current;
    if (!ordinary(path.parent_path(), true) || !readBytes(path, current) || current != onDisk_)
        return fail(error, L"COCO 文件已变更，请重新载入后再保存。");
    if (!dirty_ && onDisk_)
        return true;
    auto bytes = files::utf8(daily::json::stringify(data_)) + "\n";
    if (bytes.empty() || !files::write(path, bytes))
        return fail(error, L"无法保存 COCO 标注。");
    onDisk_ = std::move(bytes);
    dirty_ = false;
    return true;
}
} // namespace lite::diagnostics::templates
