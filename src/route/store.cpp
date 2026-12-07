#include "store.h"
#include "../local_files.h"
#include "../unit_interval.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>

namespace lite::route {
namespace {
namespace fs = std::filesystem;
using daily::json::Value;
using Type = Value::Type;

std::recursive_mutex& storeMutex() {
    static std::recursive_mutex m;
    return m;
}

std::wstring_view trimView(std::wstring_view s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\r' || s.front() == L'\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r' || s.back() == L'\n'))
        s.remove_suffix(1);
    return s;
}

std::wstring formatNumber(double value) {
    if (!std::isfinite(value))
        return L"0";
    if (value == 0.0)
        value = 0.0; // avoid -0
    const auto locale = unit_interval::numericLocale();
    if (!locale)
        return L"0";
    const unit_interval::NearestRounding rounding;
    wchar_t buf[64]{};
    for (int digits = 1; digits <= std::numeric_limits<double>::max_digits10; ++digits) {
        if (_swprintf_s_l(buf, std::size(buf), L"%.*g", locale, digits, value) > 0 &&
            _wcstod_l(buf, nullptr, locale) == value)
            return buf;
    }
    if (_swprintf_s_l(buf, std::size(buf), L"%.17g", locale, value) > 0)
        return buf;
    return L"0";
}

Value jsonXz(map::XY xz) {
    Value arr = Value::array();
    arr.values.push_back(Value::number(formatNumber(xz.x)));
    arr.values.push_back(Value::number(formatNumber(xz.y)));
    return arr;
}

bool parseDoubleValue(const Value& v, double& out) {
    if (v.type != Type::number)
        return false;
    const auto locale = unit_interval::numericLocale();
    if (!locale)
        return false;
    wchar_t* end{};
    const double n = _wcstod_l(v.scalar.c_str(), &end, locale);
    if (end == v.scalar.c_str() || end != v.scalar.data() + v.scalar.size() || !std::isfinite(n))
        return false;
    out = n;
    return true;
}

bool parseIntValue(const Value& v, int& out) {
    double n = 0;
    if (!parseDoubleValue(v, n) || std::floor(n) != n || n < (std::numeric_limits<int>::min)() ||
        n > (std::numeric_limits<int>::max)())
        return false;
    // Match JSON integer representation without fractional/exponent ambiguity only when integer-valued.
    if (v.scalar.find(L'.') != std::wstring::npos || v.scalar.find(L'e') != std::wstring::npos ||
        v.scalar.find(L'E') != std::wstring::npos)
        return false;
    out = static_cast<int>(n);
    return true;
}

bool parseBoolValue(const Value& v, bool& out) {
    if (v.type != Type::boolean)
        return false;
    out = v.scalar == L"true";
    return true;
}

bool parseXz(const Value& v, map::XY& out) {
    if (v.type != Type::array || v.values.size() != 2)
        return false;
    return parseDoubleValue(v.values[0], out.x) && parseDoubleValue(v.values[1], out.y);
}

bool validOriginFor(const map::Area& area, const map::Waypoint& waypoint, map::XY origin) {
    return waypoint.spawn.has_value() && waypoint.targetScene == area.scene &&
           map::distance(origin, *waypoint.spawn) <= kPointRadius;
}

std::wstring segmentFileName(std::size_t oneBasedIndex) {
    wchar_t buf[32]{};
    std::swprintf(buf, std::size(buf), L"%04zu.jsonl", oneBasedIndex);
    return buf;
}

bool safeDirectory(const fs::path& folder) {
    std::error_code ec;
    const auto st = fs::symlink_status(folder, ec);
    if (ec || st.type() != fs::file_type::directory)
        return false;
    const DWORD attrs = GetFileAttributesW(folder.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

bool readTextFile(const fs::path& path, std::wstring& out, std::wstring& error) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    const auto size = f.tellg();
    if (!f || size < 0 || size > 64 * 1024 * 1024) {
        error = L"无法读取文件：" + path.wstring();
        return false;
    }
    if (size == 0) {
        out.clear();
        return true;
    }
    f.seekg(0);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!f.read(bytes.data(), size)) {
        error = L"无法读取文件：" + path.wstring();
        return false;
    }
    std::string_view view(bytes);
    if (view.size() >= 3 && static_cast<unsigned char>(view[0]) == 0xEF &&
        static_cast<unsigned char>(view[1]) == 0xBB && static_cast<unsigned char>(view[2]) == 0xBF)
        view.remove_prefix(3);
    out = files::fromUtf8(view);
    if (out.empty() && !view.empty()) {
        error = L"文件编码不是有效的 UTF-8：" + path.wstring();
        return false;
    }
    return true;
}

bool readSegmentHeaderLine(std::wstring_view line, const fs::path& file, map::XY& start, Point& end,
                           std::wstring& error) {
    Value header;
    if (!daily::json::parse(line, header) || header.type != Type::object || header.members.size() != 3) {
        error = L"无效的路段文件头：" + file.wstring();
        return false;
    }
    const auto* startVal = header.at(L"start");
    const auto* endVal = header.at(L"end");
    const auto* optionsVal = header.at(L"options");
    if (!startVal || !endVal || !optionsVal || optionsVal->type != Type::object || !parseXz(*startVal, start) ||
        !parseXz(*endVal, end.xz)) {
        error = L"无效的路段文件头：" + file.wstring();
        return false;
    }
    end.options = *optionsVal;
    return true;
}

bool readSegmentHeaderFile(const fs::path& file, map::XY& start, Point& end, std::wstring& error) {
    std::ifstream f(file, std::ios::binary);
    std::string firstLineUtf8;
    if (!f || !std::getline(f, firstLineUtf8)) {
        error = L"无效的路段文件头：" + file.wstring();
        return false;
    }
    if (!firstLineUtf8.empty() && firstLineUtf8.back() == '\r')
        firstLineUtf8.pop_back();
    const std::wstring firstLine = files::fromUtf8(firstLineUtf8);
    if (firstLine.empty() && !firstLineUtf8.empty()) {
        error = L"路段文件头编码无效：" + file.wstring();
        return false;
    }
    return readSegmentHeaderLine(firstLine, file, start, end, error);
}

bool parsePlansObject(const std::wstring& text, Value& out, std::wstring& error) {
    if (!daily::json::parse(text, out) || out.type != Type::object) {
        error = L"路线方案文件格式有误。";
        return false;
    }
    for (const auto& [name, _] : out.members) {
        if (name.empty() || trimView(name) != name) {
            error = L"路线方案名称无效。";
            return false;
        }
    }
    return true;
}

bool readPlansFile(const fs::path& file, Value& out, std::wstring& error) {
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        out = Value::object();
        return true;
    }
    std::wstring text;
    if (!readTextFile(file, text, error))
        return false;
    return parsePlansObject(text, out, error);
}

bool validPlanData(const RoutePlan& plan, std::wstring& error) {
    if (plan.queue.empty()) {
        error = L"路线队列不能为空。";
        return false;
    }
    for (const auto& key : plan.queue) {
        if (!RouteStore::validRouteKey(key)) {
            error = L"路线队列包含无效的路线标识。";
            return false;
        }
    }
    return true;
}

bool writeCompactJsonFile(const fs::path& file, const Value& value, std::wstring& error) {
    const std::string encoded = files::utf8(daily::json::stringifyCompact(value) + L"\n");
    if (encoded.empty() || !files::write(file, encoded)) {
        error = L"无法写入文件：" + file.wstring();
        return false;
    }
    return true;
}

bool parsePoseJson(const Value& row, Pose& pose) {
    if (row.type != Type::array || (row.values.size() != 5 && row.values.size() != 6))
        return false;
    if (!parseXz(row.values[0], pose.xz) || !parseBoolValue(row.values[1], pose.flying) ||
        !parseBoolValue(row.values[2], pose.jump) || row.values[3].type != Type::string ||
        !parseIntValue(row.values[4], pose.lift))
        return false;
    const std::string encoded = files::utf8(row.values[3].scalar);
    if (encoded.empty() && !row.values[3].scalar.empty())
        return false;
    if (!decodeBase64(encoded, pose.scene))
        return false;
    pose.liftSeconds.reset();
    if (row.values.size() == 6) {
        double secs = 0;
        if (!parseDoubleValue(row.values[5], secs))
            return false;
        pose.liftSeconds = secs;
    }
    return pose.valid();
}

Value poseToJson(const Pose& pose) {
    Value arr = Value::array();
    arr.values.push_back(jsonXz(pose.xz));
    arr.values.push_back(Value::boolean(pose.flying));
    arr.values.push_back(Value::boolean(pose.jump));
    arr.values.push_back(Value::text(files::fromUtf8(encodeBase64(pose.scene))));
    arr.values.push_back(Value::number(std::to_wstring(pose.lift)));
    if (pose.liftSeconds.has_value())
        arr.values.push_back(Value::number(formatNumber(*pose.liftSeconds)));
    return arr;
}

bool parsePlanEntry(const Value& v, RoutePlan& out, std::wstring& error) {
    if (v.type != Type::object) {
        error = L"路线方案格式有误。";
        return false;
    }
    const auto* repeatVal = v.at(L"repeat");
    const auto* queueVal = v.at(L"queue");
    bool repeat = false;
    if (!repeatVal || !parseBoolValue(*repeatVal, repeat) || !queueVal || queueVal->type != Type::array ||
        queueVal->values.empty()) {
        error = L"路线队列不能为空或格式无效。";
        return false;
    }
    std::vector<std::wstring> queue;
    queue.reserve(queueVal->values.size());
    for (const auto& item : queueVal->values) {
        if (item.type != Type::string || !RouteStore::validRouteKey(item.scalar)) {
            error = L"路线队列包含无效的路线标识。";
            return false;
        }
        queue.push_back(item.scalar);
    }
    out.queue = std::move(queue);
    out.repeat = repeat;
    return true;
}

class PlanLock {
  public:
    ~PlanLock() {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    bool acquire(const fs::path& lockPath, std::wstring& error) {
        std::error_code ec;
        if (!lockPath.parent_path().empty())
            fs::create_directories(lockPath.parent_path(), ec);
        if (ec) {
            error = L"无法创建配置目录。";
            return false;
        }
        handle_ = CreateFileW(lockPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            error = L"路线方案文件正被其他操作占用。";
            return false;
        }
        return true;
    }

  private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

bool recycleDirectory(const fs::path& folder, std::wstring& error) {
    HMODULE shell32 = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!shell32) {
        error = L"无法加载 shell32.dll。";
        return false;
    }
    using ShFileOpFn = int(WINAPI*)(LPSHFILEOPSTRUCTW);
    ShFileOpFn fileOp{};
    const FARPROC addr = GetProcAddress(shell32, "SHFileOperationW");
    static_assert(sizeof(addr) == sizeof(fileOp));
    std::memcpy(&fileOp, &addr, sizeof(fileOp));
    if (!fileOp) {
        FreeLibrary(shell32);
        error = L"无法访问回收站删除接口。";
        return false;
    }
    std::wstring from = folder.wstring();
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    const int rc = fileOp(&op);
    FreeLibrary(shell32);
    if (rc != 0 || op.fAnyOperationsAborted) {
        error = L"将路线目录移到回收站失败。";
        return false;
    }
    return true;
}

bool ciLess(const std::wstring& a, const std::wstring& b) {
    const int cmp = CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE);
    if (cmp == CSTR_LESS_THAN)
        return true;
    if (cmp == CSTR_GREATER_THAN)
        return false;
    return a < b;
}
} // namespace

bool isSupportedRouteType(std::wstring_view typeId) {
    for (const auto& entry : kBuiltinRouteTypes)
        if (typeId == entry.id)
            return true;
    return false;
}

const wchar_t* routeTypeLabel(std::wstring_view typeId) {
    for (const auto& entry : kBuiltinRouteTypes)
        if (typeId == entry.id)
            return entry.label;
    return L"";
}

std::string encodeBase64(const std::vector<unsigned char>& data) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const unsigned b0 = data[i];
        const bool has1 = i + 1 < data.size();
        const bool has2 = i + 2 < data.size();
        const unsigned b1 = has1 ? data[i + 1] : 0u;
        const unsigned b2 = has2 ? data[i + 2] : 0u;
        const unsigned triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kAlphabet[(triple >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3Fu]);
        out.push_back(has1 ? kAlphabet[(triple >> 6) & 0x3Fu] : '=');
        out.push_back(has2 ? kAlphabet[triple & 0x3Fu] : '=');
    }
    return out;
}

bool decodeBase64(std::string_view encoded, std::vector<unsigned char>& out) {
    out.clear();
    if (encoded.empty())
        return true;
    if (encoded.size() % 4 != 0)
        return false;
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z')
            return c - 'A';
        if (c >= 'a' && c <= 'z')
            return c - 'a' + 26;
        if (c >= '0' && c <= '9')
            return c - '0' + 52;
        if (c == '+')
            return 62;
        if (c == '/')
            return 63;
        return -1;
    };
    const std::size_t quads = encoded.size() / 4;
    out.reserve(quads * 3);
    for (std::size_t q = 0; q < quads; ++q) {
        const std::size_t i = q * 4;
        const unsigned char c0 = static_cast<unsigned char>(encoded[i]);
        const unsigned char c1 = static_cast<unsigned char>(encoded[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(encoded[i + 2]);
        const unsigned char c3 = static_cast<unsigned char>(encoded[i + 3]);
        const int v0 = val(c0), v1 = val(c1);
        if (v0 < 0 || v1 < 0)
            return false;
        const bool lastQuad = (q + 1 == quads);
        if (c2 == '=') {
            if (!lastQuad || c3 != '=' || (v1 & 0x0F) != 0)
                return false;
            out.push_back(static_cast<unsigned char>((v0 << 2) | (v1 >> 4)));
            break;
        }
        const int v2 = val(c2);
        if (v2 < 0)
            return false;
        if (c3 == '=') {
            if (!lastQuad || (v2 & 0x03) != 0)
                return false;
            out.push_back(static_cast<unsigned char>((v0 << 2) | (v1 >> 4)));
            out.push_back(static_cast<unsigned char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
            break;
        }
        const int v3 = val(c3);
        if (v3 < 0)
            return false;
        out.push_back(static_cast<unsigned char>((v0 << 2) | (v1 >> 4)));
        out.push_back(static_cast<unsigned char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        out.push_back(static_cast<unsigned char>(((v2 & 0x03) << 6) | v3));
    }
    return true;
}

bool Pose::valid() const {
    if (!std::isfinite(xz.x) || !std::isfinite(xz.y))
        return false;
    if (lift != -1 && lift != 0 && lift != 1)
        return false;
    if (flying && scene.empty())
        return false;
    if (liftSeconds.has_value()) {
        if (!flying || lift == 0 || !std::isfinite(*liftSeconds) || *liftSeconds < 0.0 || *liftSeconds > 4.0)
            return false;
    }
    return true;
}

bool Pose::operator==(const Pose& other) const {
    return xz.x == other.xz.x && xz.y == other.xz.y && flying == other.flying && jump == other.jump &&
           scene == other.scene && lift == other.lift && liftSeconds == other.liftSeconds;
}

bool Point::operator==(const Point& other) const {
    return xz.x == other.xz.x && xz.y == other.xz.y && options == other.options;
}

map::XY Route::start(std::size_t index) const {
    return index > 0 ? points[index - 1].xz : origin;
}

bool Route::canStart(std::size_t index, map::XY position, const map::Catalog& catalog) const {
    if (index > points.size() || !std::isfinite(position.x) || !std::isfinite(position.y))
        return false;
    if (map::distance(position, start(index)) > kPointRadius)
        return false;
    if (index == 0) {
        const auto* area = catalog.area(areaId);
        const auto* wp = area ? area->waypoint(waypointId) : nullptr;
        if (!wp || !wp->spawn || map::distance(position, *wp->spawn) > kPointRadius)
            return false;
    }
    return true;
}

bool Route::loadSegment(std::size_t index, const map::Catalog& catalog, std::vector<Pose>& out,
                        std::wstring& error) const {
    out.clear();
    if (index >= points.size()) {
        error = L"路段索引超出范围。";
        return false;
    }
    const fs::path file = directory / segmentFileName(index + 1);
    std::wstring content;
    if (!readTextFile(file, content, error))
        return false;
    std::wistringstream lines(content);
    std::wstring firstLine;
    if (!std::getline(lines, firstLine)) {
        error = L"路段文件为空：" + file.wstring();
        return false;
    }
    if (!firstLine.empty() && firstLine.back() == L'\r')
        firstLine.pop_back();
    map::XY segStart{};
    Point segEnd;
    if (!readSegmentHeaderLine(firstLine, file, segStart, segEnd, error))
        return false;

    std::vector<Pose> poses;
    std::wstring line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == L'\r')
            line.pop_back();
        Value row;
        Pose pose;
        if (!daily::json::parse(line, row) || !parsePoseJson(row, pose)) {
            error = L"路段轨迹点格式无效：" + file.wstring();
            return false;
        }
        poses.push_back(std::move(pose));
    }
    if (poses.size() < 2 || poses.front().xz.x != segStart.x || poses.front().xz.y != segStart.y ||
        poses.back().xz.x != segEnd.xz.x || poses.back().xz.y != segEnd.xz.y || segEnd != points[index] ||
        !canStart(index, segStart, catalog)) {
        error = L"无效的路段轨迹：" + std::to_wstring(index + 1);
        return false;
    }
    out = std::move(poses);
    return true;
}

bool Route::operator==(const Route& other) const {
    return directory == other.directory && key == other.key && name == other.name && areaId == other.areaId &&
           waypointId == other.waypointId && origin.x == other.origin.x && origin.y == other.origin.y &&
           typeId == other.typeId && points == other.points && options == other.options;
}

bool RoutePlan::operator==(const RoutePlan& other) const {
    return repeat == other.repeat && queue == other.queue;
}

RouteStore::RouteStore() {
    const auto root = files::dataRoot();
    routeDir_ = root / L"route";
    plansFile_ = root / L"configs" / L"route_plans.json";
}

RouteStore::RouteStore(std::filesystem::path routeDir, std::filesystem::path plansFile)
    : routeDir_(std::move(routeDir)), plansFile_(std::move(plansFile)) {}

bool RouteStore::validRouteKey(std::wstring_view key) {
    if (trimView(key).empty() || key == L"." || key == L"..")
        return false;
    return key.find_first_of(L"/\\:") == std::wstring_view::npos;
}

std::vector<std::wstring> RouteStore::folders() const {
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    std::vector<std::wstring> out;
    std::error_code ec;
    if (routeDir_.empty() || !fs::exists(routeDir_, ec))
        return out;
    for (const auto& entry : fs::directory_iterator(routeDir_, ec)) {
        if (ec)
            break;
        const std::wstring name = entry.path().filename().wstring();
        if (!validRouteKey(name) || !safeDirectory(entry.path()))
            continue;
        std::error_code fileEc;
        if (fs::is_regular_file(entry.path() / L"route.json", fileEc))
            out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool RouteStore::create(std::wstring_view name, const map::Area& area, const map::Waypoint& waypoint, map::XY origin,
                        std::wstring_view typeId, Route& out, std::wstring& error,
                        const daily::json::Value* options) const {
    const auto trimmedName = trimView(name);
    const auto trimmedType = trimView(typeId);
    if (trimmedName.empty()) {
        error = L"路线名称不能为空。";
        return false;
    }
    if (trimmedType.empty()) {
        error = L"缺少路线类型。";
        return false;
    }
    if (options && options->type != Type::object) {
        error = L"路线选项必须是 JSON 对象。";
        return false;
    }
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !validOriginFor(area, waypoint, origin)) {
        error = L"无效的路线起点坐标。";
        return false;
    }
    const std::wstring key = files::fromUtf8(files::uniqueId());
    if (!validRouteKey(key)) {
        error = L"无法生成路线目录标识。";
        return false;
    }

    Value manifest = Value::object();
    manifest.members[L"version"] = Value::number(std::to_wstring(kRouteVersion));
    manifest.members[L"type"] = Value::text(std::wstring(trimmedType));
    manifest.members[L"name"] = Value::text(std::wstring(trimmedName));
    manifest.members[L"area"] = Value::number(std::to_wstring(area.id));
    manifest.members[L"waypoint"] = Value::number(std::to_wstring(waypoint.id));
    manifest.members[L"origin"] = jsonXz(origin);
    manifest.members[L"options"] = options ? *options : Value::object();

    const std::string encoded = files::utf8(daily::json::stringifyCompact(manifest) + L"\n");
    if (encoded.empty()) {
        error = L"无法序列化路线清单。";
        return false;
    }

    const fs::path folder = routeDir_ / key;
    {
        std::lock_guard<std::recursive_mutex> lock(storeMutex());
        std::error_code ec;
        fs::create_directories(routeDir_, ec);
        if (ec || !fs::create_directory(folder, ec)) {
            error = L"无法创建路线目录。";
            return false;
        }
        if (!files::write(folder / L"route.json", encoded)) {
            fs::remove(folder, ec);
            error = L"无法写入 route.json。";
            return false;
        }
    }

    out = {};
    out.directory = folder;
    out.key = key;
    out.name = std::wstring(trimmedName);
    out.areaId = area.id;
    out.waypointId = waypoint.id;
    out.origin = origin;
    out.typeId = std::wstring(trimmedType);
    out.points.clear();
    out.options = options ? *options : Value::object();
    return true;
}

bool RouteStore::load(std::wstring_view key, const map::Catalog& catalog, Route& out, std::wstring& error) const {
    if (!validRouteKey(key)) {
        error = L"无效的路线目录名称。";
        return false;
    }
    const fs::path folder = routeDir_ / key;
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    if (!safeDirectory(folder)) {
        error = L"路线目录不存在或类型无效：" + std::wstring(key);
        return false;
    }

    std::wstring manifestText;
    if (!readTextFile(folder / L"route.json", manifestText, error))
        return false;
    Value data;
    if (!daily::json::parse(manifestText, data) || data.type != Type::object) {
        error = L"路线清单 JSON 无效：" + std::wstring(key);
        return false;
    }
    const auto* verVal = data.at(L"version");
    int version = 0;
    if (!verVal || !parseIntValue(*verVal, version) || version != kRouteVersion) {
        error = L"不支持的路线版本，仅支持 V3 路线：" + std::wstring(key);
        return false;
    }
    if (data.members.size() != 7) {
        error = L"路线清单字段数量无效：" + std::wstring(key);
        return false;
    }
    const auto* typeVal = data.at(L"type");
    const auto* nameVal = data.at(L"name");
    const auto* areaVal = data.at(L"area");
    const auto* wpVal = data.at(L"waypoint");
    const auto* originVal = data.at(L"origin");
    const auto* optionsVal = data.at(L"options");
    int areaId = 0, waypointId = 0;
    map::XY origin{};
    if (!typeVal || typeVal->type != Type::string || trimView(typeVal->scalar).empty() || !nameVal ||
        nameVal->type != Type::string || trimView(nameVal->scalar).empty() || !areaVal ||
        !parseIntValue(*areaVal, areaId) || !wpVal || !parseIntValue(*wpVal, waypointId) || !originVal ||
        !parseXz(*originVal, origin) || !optionsVal || optionsVal->type != Type::object) {
        error = L"路线清单字段无效：" + std::wstring(key);
        return false;
    }

    const auto* area = catalog.area(areaId);
    const auto* waypoint = area ? area->waypoint(waypointId) : nullptr;
    if (!area || !waypoint || !validOriginFor(*area, *waypoint, origin)) {
        error = L"路线地图、传送点或起点无效：" + std::wstring(key);
        return false;
    }

    struct SegFile {
        std::size_t num{};
        fs::path path;
    };
    std::vector<SegFile> segments;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (ec) {
            error = L"无法枚举路线目录：" + std::wstring(key);
            return false;
        }
        std::error_code fileEc;
        if (!fs::is_regular_file(entry.path(), fileEc))
            continue;
        if (entry.path().extension() != L".jsonl")
            continue;
        const std::wstring stem = entry.path().stem().wstring();
        if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
            error = L"无效的路段文件名：" + entry.path().filename().wstring();
            return false;
        }
        std::size_t idx = 0;
        for (wchar_t c : stem) {
            if (idx > (std::numeric_limits<std::size_t>::max)() / 10 - 1) {
                error = L"无效的路段序号：" + entry.path().filename().wstring();
                return false;
            }
            idx = idx * 10 + static_cast<std::size_t>(c - L'0');
        }
        if (idx == 0) {
            error = L"无效的路段序号：" + entry.path().filename().wstring();
            return false;
        }
        segments.push_back({idx, entry.path()});
    }
    std::sort(segments.begin(), segments.end(), [](const SegFile& a, const SegFile& b) { return a.num < b.num; });

    std::vector<Point> points;
    points.reserve(segments.size());
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const std::size_t expected = i + 1;
        const std::wstring expectedName = segmentFileName(expected);
        if (segments[i].num != expected || segments[i].path.filename().wstring() != expectedName) {
            error = L"缺少路段 " + std::to_wstring(expected);
            return false;
        }
        map::XY segStart{};
        Point segEnd;
        if (!readSegmentHeaderFile(segments[i].path, segStart, segEnd, error))
            return false;
        if (expected == 1) {
            if (!validOriginFor(*area, *waypoint, segStart)) {
                error = L"第一段起点不在初始传送点范围内。";
                return false;
            }
            origin = segStart;
        }
        points.push_back(std::move(segEnd));
    }

    out.directory = folder;
    out.key = std::wstring(key);
    out.name = nameVal->scalar;
    out.areaId = areaId;
    out.waypointId = waypointId;
    out.origin = origin;
    out.typeId = typeVal->scalar;
    out.points = std::move(points);
    out.options = *optionsVal;
    return true;
}

bool RouteStore::setType(const Route& route, std::wstring_view typeId, const map::Catalog& catalog, Route& out,
                         std::wstring& error) const {
    const auto trimmedType = trimView(typeId);
    if (trimmedType.empty()) {
        error = L"缺少路线类型。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    Route current;
    if (!load(route.key, catalog, current, error))
        return false;
    if (current != route) {
        error = L"路线在编辑期间已发生变化。";
        return false;
    }
    if (current.typeId == trimmedType) {
        out = std::move(current);
        return true;
    }
    const fs::path manifestPath = current.directory / L"route.json";
    std::wstring manifestText;
    if (!readTextFile(manifestPath, manifestText, error))
        return false;
    Value data;
    if (!daily::json::parse(manifestText, data) || data.type != Type::object) {
        error = L"路线清单无效。";
        return false;
    }
    data.members[L"type"] = Value::text(std::wstring(trimmedType));
    const std::string encoded = files::utf8(daily::json::stringifyCompact(data) + L"\n");
    if (encoded.empty() || !files::write(manifestPath, encoded)) {
        error = L"保存路线类型失败。";
        return false;
    }
    current.typeId = std::wstring(trimmedType);
    out = std::move(current);
    return true;
}

RouteStore::SaveSegmentResult RouteStore::saveSegment(const Route& route, std::size_t index,
                                                      const std::vector<Pose>& path, const map::Catalog& catalog,
                                                      Route& out, std::wstring& error,
                                                      const daily::json::Value* options) const {
    if (options && options->type != Type::object) {
        error = L"路段选项必须是 JSON 对象。";
        return SaveSegmentResult::error;
    }
    if (path.size() < 2) {
        error = L"录制的轨迹点不足。";
        return SaveSegmentResult::error;
    }
    for (const auto& pose : path) {
        if (!pose.valid()) {
            error = L"录制轨迹包含无效的姿态数据。";
            return SaveSegmentResult::error;
        }
    }

    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    Route current;
    if (!load(route.key, catalog, current, error))
        return SaveSegmentResult::error;
    if (current != route || index > current.points.size()) {
        error = L"路线在录制期间已发生变化。";
        return SaveSegmentResult::error;
    }

    const map::XY segStart = path.front().xz;
    const map::XY segEnd = path.back().xz;
    if (!current.canStart(index, segStart, catalog)) {
        error = L"录制起点未连接到上一路点或初始传送点。";
        return SaveSegmentResult::error;
    }
    if (index + 1 < current.points.size()) {
        map::XY following{};
        Point unused;
        if (!readSegmentHeaderFile(current.directory / segmentFileName(index + 2), following, unused, error))
            return SaveSegmentResult::error;
        if (map::distance(segEnd, following) > kPointRadius) {
            error = L"新终点离下一段起点太远，已保留原路段。";
            return SaveSegmentResult::disconnected;
        }
    }

    Value effectiveOptions = Value::object();
    if (options)
        effectiveOptions = *options;
    else if (index < current.points.size())
        effectiveOptions = current.points[index].options;

    Value header = Value::object();
    header.members[L"start"] = jsonXz(segStart);
    header.members[L"end"] = jsonXz(segEnd);
    header.members[L"options"] = effectiveOptions;

    std::wstring content = daily::json::stringifyCompact(header) + L"\n";
    for (const auto& pose : path) {
        content += daily::json::stringifyCompact(poseToJson(pose));
        content += L"\n";
    }
    const std::string utf8 = files::utf8(content);
    if (utf8.empty() || !files::write(current.directory / segmentFileName(index + 1), utf8)) {
        error = L"保存路段文件失败。";
        return SaveSegmentResult::error;
    }

    if (index == 0)
        current.origin = segStart;
    Point point{segEnd, std::move(effectiveOptions)};
    if (index < current.points.size())
        current.points[index] = std::move(point);
    else
        current.points.push_back(std::move(point));
    out = std::move(current);
    return SaveSegmentResult::ok;
}

bool RouteStore::remove(std::wstring_view key, std::wstring& error, bool toRecycleBin) const {
    if (!validRouteKey(key)) {
        error = L"无效的路线目录名称。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    std::error_code ec;
    const fs::path rawFolder = routeDir_ / key;
    if (!safeDirectory(rawFolder)) {
        error = L"无效的路线目录。";
        return false;
    }
    const fs::path root = fs::canonical(routeDir_, ec);
    if (ec) {
        error = L"路线根目录不可用。";
        return false;
    }
    const fs::path folder = fs::canonical(rawFolder, ec);
    if (ec || folder.parent_path() != root || folder != root / key ||
        !fs::is_regular_file(folder / L"route.json", ec)) {
        error = L"无效的路线目录。";
        return false;
    }
    if (toRecycleBin)
        return recycleDirectory(folder, error);
    fs::remove_all(folder, ec);
    if (ec) {
        error = L"删除路线目录失败。";
        return false;
    }
    return true;
}

bool RouteStore::planNames(std::vector<std::wstring>& out, std::wstring& error) const {
    out.clear();
    Value plans;
    if (!readPlansFile(plansFile_, plans, error))
        return false;
    out.reserve(plans.members.size());
    for (const auto& [name, _] : plans.members)
        out.push_back(name);
    std::sort(out.begin(), out.end(), ciLess);
    return true;
}

bool RouteStore::loadPlan(std::wstring_view name, RoutePlan& out, std::wstring& error) const {
    Value plans;
    if (!readPlansFile(plansFile_, plans, error))
        return false;
    const auto* entry = plans.at(name);
    if (!entry) {
        error = L"找不到路线方案。";
        return false;
    }
    return parsePlanEntry(*entry, out, error);
}

RouteStore::SavePlanResult RouteStore::savePlan(std::wstring_view name, const RoutePlan& plan, bool overwrite,
                                                std::wstring& error) const {
    const std::wstring trimmed(trimView(name));
    if (trimmed.empty()) {
        error = L"请输入方案名称。";
        return SavePlanResult::error;
    }
    if (!validPlanData(plan, error))
        return SavePlanResult::error;

    PlanLock lock;
    if (!lock.acquire(plansFile_.wstring() + L".lock", error))
        return SavePlanResult::error;

    Value plans;
    if (!readPlansFile(plansFile_, plans, error))
        return SavePlanResult::error;
    if (plans.at(trimmed) && !overwrite)
        return SavePlanResult::existsNeedsOverwrite;

    Value queueVal = Value::array();
    queueVal.values.reserve(plan.queue.size());
    for (const auto& key : plan.queue)
        queueVal.values.push_back(Value::text(key));

    Value entry = Value::object();
    entry.members[L"queue"] = std::move(queueVal);
    entry.members[L"repeat"] = Value::boolean(plan.repeat);
    plans.members[trimmed] = std::move(entry);

    if (!writeCompactJsonFile(plansFile_, plans, error))
        return SavePlanResult::error;
    return SavePlanResult::saved;
}

bool RouteStore::deletePlan(std::wstring_view name, std::wstring& error) const {
    PlanLock lock;
    if (!lock.acquire(plansFile_.wstring() + L".lock", error))
        return false;
    Value plans;
    if (!readPlansFile(plansFile_, plans, error))
        return false;
    auto it = plans.members.find(std::wstring(name));
    if (it == plans.members.end()) {
        error = L"找不到路线方案。";
        return false;
    }
    plans.members.erase(it);
    return writeCompactJsonFile(plansFile_, plans, error);
}
} // namespace lite::route
