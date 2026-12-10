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
#include <set>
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

bool validSubrouteId(std::wstring_view id) {
    if (id.empty() || id.size() > 64)
        return false;
    auto isAlnum = [](wchar_t c) {
        return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9');
    };
    if (!isAlnum(id.front()))
        return false;
    for (wchar_t c : id) {
        if (!isAlnum(c) && c != L'_' && c != L'-')
            return false;
    }
    return true;
}

std::wstring lowerAsciiWide(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s)
        out.push_back((c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c);
    return out;
}

std::wstring nextSubrouteId(const fs::path& routeFolder, const std::set<std::wstring>& usedLower) {
    std::set<std::wstring> existing = usedLower;
    std::error_code ec;
    const fs::path root = routeFolder / L"subroutes";
    if (fs::is_directory(root, ec)) {
        for (const auto& entry : fs::directory_iterator(root, ec)) {
            if (!ec)
                existing.insert(lowerAsciiWide(entry.path().filename().wstring()));
        }
    }
    int candidate = 1;
    for (const auto& item : existing) {
        if (!item.empty() && std::all_of(item.begin(), item.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
            try {
                candidate = std::max(candidate, std::stoi(item) + 1);
            } catch (...) {}
        }
    }
    for (;;) {
        wchar_t buf[32]{};
        std::swprintf(buf, std::size(buf), L"%04d", candidate);
        if (existing.find(lowerAsciiWide(buf)) == existing.end())
            return buf;
        ++candidate;
    }
}

bool readDirectorySegmentHeaders(const fs::path& folder, const map::Area& area, const map::Waypoint& waypoint,
                                 map::XY& origin, std::vector<Point>& points, std::wstring& error) {
    points.clear();
    std::error_code ec;
    if (!fs::exists(folder, ec))
        return true;
    if (!safeDirectory(folder)) {
        error = L"无效的路段目录：" + folder.wstring();
        return false;
    }
    struct SegFile {
        std::size_t num{};
        fs::path path;
    };
    std::vector<SegFile> segments;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (ec) {
            error = L"无法枚举路段目录：" + folder.wstring();
            return false;
        }
        std::error_code fileEc;
        if (!fs::is_regular_file(entry.path(), fileEc) || entry.path().extension() != L".jsonl")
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
            if (!validOriginFor(area, waypoint, segStart)) {
                error = L"第一段起点不在初始传送点范围内。";
                return false;
            }
            origin = segStart;
        }
        points.push_back(std::move(segEnd));
    }
    return true;
}

Value subrouteManifestEntry(const SubRoute& sub) {
    Value entry = Value::object();
    entry.members[L"id"] = Value::text(sub.id);
    entry.members[L"name"] = Value::text(sub.name);
    entry.members[L"area"] = Value::number(std::to_wstring(sub.areaId));
    entry.members[L"waypoint"] = Value::number(std::to_wstring(sub.waypointId));
    entry.members[L"origin"] = jsonXz(sub.origin);
    entry.members[L"options"] = sub.options.type == Type::object ? sub.options : Value::object();
    return entry;
}

Value multiManifest(const Route& route, const std::vector<Value>& entries, std::optional<std::wstring> nameOverride = {}) {
    Value m = Value::object();
    m.members[L"version"] = Value::number(std::to_wstring(kRouteVersion));
    m.members[L"type"] = Value::text(route.typeId);
    m.members[L"name"] = Value::text(nameOverride ? *nameOverride : route.name);
    m.members[L"options"] = route.options.type == Type::object ? route.options : Value::object();
    Value arr = Value::array();
    arr.values = entries;
    m.members[L"subroutes"] = std::move(arr);
    return m;
}

bool copySegments(const fs::path& srcDir, const fs::path& dstDir, std::size_t count, std::wstring& error) {
    std::error_code ec;
    fs::create_directories(dstDir, ec);
    if (ec) {
        error = L"无法创建子路线目录：" + dstDir.wstring();
        return false;
    }
    for (std::size_t i = 1; i <= count; ++i) {
        const std::wstring name = segmentFileName(i);
        std::ifstream in(srcDir / name, std::ios::binary | std::ios::ate);
        const auto sz = in.tellg();
        if (!in || sz < 0) {
            error = L"无法读取路段文件：" + (srcDir / name).wstring();
            return false;
        }
        in.seekg(0);
        std::string data(static_cast<std::size_t>(sz), '\0');
        if (sz > 0 && !in.read(data.data(), sz)) {
            error = L"无法读取路段文件：" + (srcDir / name).wstring();
            return false;
        }
        if (!files::write(dstDir / name, data)) {
            error = L"无法写入路段文件：" + (dstDir / name).wstring();
            return false;
        }
    }
    return true;
}

Value mergeOptionObjects(const Value& base, const Value& overlay) {
    Value merged = base.type == Type::object ? base : Value::object();
    if (overlay.type == Type::object) {
        for (const auto& [k, v] : overlay.members)
            merged.members[k] = v;
    }
    return merged;
}

void syncRouteFlatFields(Route& route) {
    if (!route.subroutes.empty()) {
        route.areaId = route.subroutes[0].areaId;
        route.waypointId = route.subroutes[0].waypointId;
        route.origin = route.subroutes[0].origin;
        route.points.clear();
        for (const auto& sub : route.subroutes)
            route.points.insert(route.points.end(), sub.points.begin(), sub.points.end());
    }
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

map::XY SubRoute::start(std::size_t index) const { return index > 0 ? points[index - 1].xz : origin; }

bool SubRoute::canStart(std::size_t index, map::XY position, const map::Catalog& catalog) const {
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

bool SubRoute::loadSegment(std::size_t index, const map::Catalog& catalog, std::vector<Pose>& out,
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

bool SubRoute::operator==(const SubRoute& other) const {
    return directory == other.directory && id == other.id && name == other.name && areaId == other.areaId &&
           waypointId == other.waypointId && origin.x == other.origin.x && origin.y == other.origin.y &&
           points == other.points && options == other.options;
}

const std::vector<SubRoute>& Route::effectiveSubroutes(std::vector<SubRoute>& fallback) const {
    if (!subroutes.empty())
        return subroutes;
    fallback.clear();
    fallback.push_back({directory, L"", L"", areaId, waypointId, origin, points, Value::object()});
    return fallback;
}

bool Route::runnable() const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    if (subs.empty())
        return false;
    for (const auto& s : subs)
        if (s.points.empty())
            return false;
    return true;
}

std::vector<int> Route::areas() const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    std::vector<int> out;
    for (const auto& s : subs)
        if (std::find(out.begin(), out.end(), s.areaId) == out.end())
            out.push_back(s.areaId);
    return out;
}

std::pair<std::size_t, std::size_t> Route::subrouteOf(std::size_t globalIndex) const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    std::size_t offset = 0;
    for (std::size_t i = 0; i < subs.size(); ++i) {
        if (globalIndex < offset + subs[i].points.size())
            return {i, globalIndex - offset};
        offset += subs[i].points.size();
    }
    return {subs.empty() ? 0 : subs.size() - 1, 0};
}

std::size_t Route::subrouteOffset(std::size_t subroute) const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    std::size_t offset = 0;
    for (std::size_t i = 0; i < subroute && i < subs.size(); ++i)
        offset += subs[i].points.size();
    return offset;
}

map::XY Route::start(std::size_t index, std::optional<std::size_t> subroute) const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    if (subroute && *subroute < subs.size())
        return subs[*subroute].start(index);
    if (subs.size() == 1)
        return subs[0].start(index);
    const auto [si, li] = subrouteOf(index);
    return subs[si].start(li);
}

bool Route::canStart(std::size_t index, map::XY position, const map::Catalog& catalog,
                     std::optional<std::size_t> subroute) const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    if (subroute && *subroute < subs.size())
        return subs[*subroute].canStart(index, position, catalog);
    if (subs.size() == 1)
        return subs[0].canStart(index, position, catalog);
    const auto [si, li] = subrouteOf(index);
    return subs[si].canStart(li, position, catalog);
}

bool Route::loadSegment(std::size_t index, const map::Catalog& catalog, std::vector<Pose>& out,
                        std::wstring& error, std::optional<std::size_t> subroute) const {
    std::vector<SubRoute> fb;
    const auto& subs = effectiveSubroutes(fb);
    if (subroute) {
        if (*subroute >= subs.size()) {
            error = L"子路线索引超出范围。";
            return false;
        }
        return subs[*subroute].loadSegment(index, catalog, out, error);
    }
    if (subs.size() == 1)
        return subs[0].loadSegment(index, catalog, out, error);
    if (index >= points.size()) {
        error = L"路段索引超出范围。";
        return false;
    }
    const auto [si, li] = subrouteOf(index);
    return subs[si].loadSegment(li, catalog, out, error);
}

bool Route::operator==(const Route& other) const {
    return directory == other.directory && key == other.key && name == other.name && areaId == other.areaId &&
           waypointId == other.waypointId && origin.x == other.origin.x && origin.y == other.origin.y &&
           typeId == other.typeId && points == other.points && options == other.options &&
           multi == other.multi && subroutes == other.subroutes;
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
    out.multi = false;
    out.subroutes = {{folder, L"", L"", area.id, waypoint.id, origin, {}, Value::object()}};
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
    const auto* typeVal = data.at(L"type");
    const auto* nameVal = data.at(L"name");
    const auto* optionsVal = data.at(L"options");
    if (!typeVal || typeVal->type != Type::string || trimView(typeVal->scalar).empty() || !nameVal ||
        nameVal->type != Type::string || trimView(nameVal->scalar).empty() || !optionsVal ||
        optionsVal->type != Type::object) {
        error = L"路线清单字段无效：" + std::wstring(key);
        return false;
    }

    if (const auto* subsVal = data.at(L"subroutes")) {
        if (data.members.size() != 5 || subsVal->type != Type::array || subsVal->values.empty()) {
            error = L"多子路线清单格式无效：" + std::wstring(key);
            return false;
        }
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(folder, ec)) {
            if (!ec && fs::is_regular_file(entry.path(), ec) && entry.path().extension() == L".jsonl") {
                error = L"多子路线目录不应包含根目录路段文件：" + std::wstring(key);
                return false;
            }
        }
        const fs::path subsRoot = folder / L"subroutes";
        if (fs::exists(subsRoot, ec) && !safeDirectory(subsRoot)) {
            error = L"子路线目录类型无效：" + std::wstring(key);
            return false;
        }
        std::set<std::wstring> seenIds;
        std::vector<SubRoute> subroutes;
        subroutes.reserve(subsVal->values.size());
        for (const auto& raw : subsVal->values) {
            if (raw.type != Type::object) {
                error = L"子路线条目格式无效：" + std::wstring(key);
                return false;
            }
            const auto* idVal = raw.at(L"id");
            const auto* areaVal = raw.at(L"area");
            const auto* wpVal = raw.at(L"waypoint");
            const auto* originVal = raw.at(L"origin");
            const auto* subNameVal = raw.at(L"name");
            const auto* subOptVal = raw.at(L"options");
            int areaId = 0, waypointId = 0;
            map::XY origin{};
            if (!idVal || idVal->type != Type::string || !validSubrouteId(idVal->scalar) || !areaVal ||
                !parseIntValue(*areaVal, areaId) || !wpVal || !parseIntValue(*wpVal, waypointId) || !originVal ||
                !parseXz(*originVal, origin)) {
                error = L"子路线清单字段无效：" + std::wstring(key);
                return false;
            }
            if (subNameVal && subNameVal->type != Type::string) {
                error = L"子路线名称格式无效：" + std::wstring(key);
                return false;
            }
            if (subOptVal && subOptVal->type != Type::object) {
                error = L"子路线选项格式无效：" + std::wstring(key);
                return false;
            }
            const std::wstring idLower = lowerAsciiWide(idVal->scalar);
            if (!seenIds.insert(idLower).second) {
                error = L"子路线标识重复：" + idVal->scalar;
                return false;
            }
            const auto* area = catalog.area(areaId);
            const auto* waypoint = area ? area->waypoint(waypointId) : nullptr;
            if (!area || !waypoint || !validOriginFor(*area, *waypoint, origin)) {
                error = L"子路线地图、传送点或起点无效：" + std::wstring(key);
                return false;
            }
            const fs::path subDir = subsRoot / idVal->scalar;
            std::vector<Point> subPts;
            if (!readDirectorySegmentHeaders(subDir, *area, *waypoint, origin, subPts, error))
                return false;
            subroutes.push_back({subDir, idVal->scalar, subNameVal ? std::wstring(trimView(subNameVal->scalar)) : L"",
                                 areaId, waypointId, origin, std::move(subPts),
                                 subOptVal ? *subOptVal : Value::object()});
        }
        out = {};
        out.directory = folder;
        out.key = std::wstring(key);
        out.name = nameVal->scalar;
        out.typeId = typeVal->scalar;
        out.options = *optionsVal;
        out.multi = true;
        out.subroutes = std::move(subroutes);
        syncRouteFlatFields(out);
        return true;
    }

    if (data.members.size() != 7) {
        error = L"路线清单字段数量无效：" + std::wstring(key);
        return false;
    }
    const auto* areaVal = data.at(L"area");
    const auto* wpVal = data.at(L"waypoint");
    const auto* originVal = data.at(L"origin");
    int areaId = 0, waypointId = 0;
    map::XY origin{};
    if (!areaVal || !parseIntValue(*areaVal, areaId) || !wpVal || !parseIntValue(*wpVal, waypointId) || !originVal ||
        !parseXz(*originVal, origin)) {
        error = L"路线清单字段无效：" + std::wstring(key);
        return false;
    }

    const auto* area = catalog.area(areaId);
    const auto* waypoint = area ? area->waypoint(waypointId) : nullptr;
    if (!area || !waypoint || !validOriginFor(*area, *waypoint, origin)) {
        error = L"路线地图、传送点或起点无效：" + std::wstring(key);
        return false;
    }

    std::vector<Point> points;
    if (!readDirectorySegmentHeaders(folder, *area, *waypoint, origin, points, error))
        return false;

    out = {};
    out.directory = folder;
    out.key = std::wstring(key);
    out.name = nameVal->scalar;
    out.areaId = areaId;
    out.waypointId = waypointId;
    out.origin = origin;
    out.typeId = typeVal->scalar;
    out.points = points;
    out.options = *optionsVal;
    out.multi = false;
    out.subroutes = {{folder, L"", L"", areaId, waypointId, origin, std::move(points), Value::object()}};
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

bool RouteStore::rename(const Route& route, std::wstring_view newName, const map::Catalog& catalog, Route& out,
                        std::wstring& error) const {
    const auto trimmed = trimView(newName);
    if (trimmed.empty()) {
        error = L"路线名称不能为空。";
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
    if (current.name == trimmed) {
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
    data.members[L"name"] = Value::text(std::wstring(trimmed));
    if (!writeCompactJsonFile(manifestPath, data, error))
        return false;
    current.name = std::wstring(trimmed);
    out = std::move(current);
    return true;
}

bool RouteStore::addSubroute(const Route& route, const map::Area& area, const map::Waypoint& waypoint, map::XY origin,
                             std::wstring_view subName, const map::Catalog& catalog, Route& out, std::wstring& error,
                             const daily::json::Value* options) const {
    if (options && options->type != Type::object) {
        error = L"子路线选项必须是 JSON 对象。";
        return false;
    }
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !validOriginFor(area, waypoint, origin)) {
        error = L"无效的子路线起点坐标。";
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
    std::vector<Value> entries;
    std::vector<fs::path> createdDirs;
    std::vector<fs::path> oldFiles;
    std::set<std::wstring> usedLower;
    if (current.isMulti()) {
        for (const auto& s : current.subroutes) {
            entries.push_back(subrouteManifestEntry(s));
            usedLower.insert(lowerAsciiWide(s.id));
        }
    } else {
        const auto& first = current.subroutes[0];
        const std::wstring firstId = nextSubrouteId(current.directory, usedLower);
        usedLower.insert(lowerAsciiWide(firstId));
        const fs::path firstDir = current.directory / L"subroutes" / firstId;
        if (!copySegments(current.directory, firstDir, first.points.size(), error))
            return false;
        createdDirs.push_back(firstDir);
        SubRoute migrated = first;
        migrated.id = firstId;
        migrated.directory = firstDir;
        entries.push_back(subrouteManifestEntry(migrated));
        for (std::size_t i = 1; i <= first.points.size(); ++i)
            oldFiles.push_back(current.directory / segmentFileName(i));
    }
    const std::wstring newId = nextSubrouteId(current.directory, usedLower);
    const fs::path newDir = current.directory / L"subroutes" / newId;
    std::error_code ec;
    fs::create_directories(newDir, ec);
    if (ec) {
        for (const auto& d : createdDirs)
            fs::remove_all(d, ec);
        error = L"无法创建子路线目录。";
        return false;
    }
    createdDirs.push_back(newDir);
    SubRoute added{newDir, newId, std::wstring(trimView(subName)), area.id, waypoint.id, origin, {},
                   options ? *options : Value::object()};
    entries.push_back(subrouteManifestEntry(added));
    if (!writeCompactJsonFile(current.directory / L"route.json", multiManifest(current, entries), error)) {
        for (const auto& d : createdDirs)
            fs::remove_all(d, ec);
        return false;
    }
    for (const auto& old : oldFiles)
        fs::remove(old, ec);
    return load(current.key, catalog, out, error);
}

bool RouteStore::importSubroutes(const Route& route, const std::vector<std::wstring>& sourceKeys,
                                 const map::Catalog& catalog, Route& out, std::wstring& error) const {
    if (sourceKeys.empty()) {
        error = L"请至少选择一条路线。";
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
    struct Collected {
        SubRoute sub;
        std::wstring name;
        Value options;
    };
    std::vector<Collected> collected;
    for (const auto& sk : sourceKeys) {
        Route src;
        if (!load(sk, catalog, src, error))
            return false;
        if (!src.runnable()) {
            error = L"路线「" + src.name + L"」存在空子路线，无法导入。";
            return false;
        }
        for (const auto& sub : src.subroutes) {
            for (std::size_t i = 0; i < sub.points.size(); ++i) {
                std::vector<Pose> dummy;
                if (!sub.loadSegment(i, catalog, dummy, error))
                    return false;
            }
            collected.push_back({sub, sub.name.empty() ? src.name : sub.name, mergeOptionObjects(src.options, sub.options)});
        }
    }

    std::vector<Value> entries;
    std::vector<fs::path> createdDirs;
    std::vector<fs::path> oldFiles;
    std::set<std::wstring> usedLower;
    if (current.isMulti()) {
        for (const auto& s : current.subroutes) {
            entries.push_back(subrouteManifestEntry(s));
            usedLower.insert(lowerAsciiWide(s.id));
        }
    } else {
        const auto& first = current.subroutes[0];
        const std::wstring firstId = nextSubrouteId(current.directory, usedLower);
        usedLower.insert(lowerAsciiWide(firstId));
        const fs::path firstDir = current.directory / L"subroutes" / firstId;
        if (!copySegments(current.directory, firstDir, first.points.size(), error))
            return false;
        createdDirs.push_back(firstDir);
        SubRoute migrated = first;
        migrated.id = firstId;
        migrated.directory = firstDir;
        entries.push_back(subrouteManifestEntry(migrated));
        for (std::size_t i = 1; i <= first.points.size(); ++i)
            oldFiles.push_back(current.directory / segmentFileName(i));
    }
    std::error_code ec;
    for (const auto& item : collected) {
        const std::wstring newId = nextSubrouteId(current.directory, usedLower);
        usedLower.insert(lowerAsciiWide(newId));
        const fs::path newDir = current.directory / L"subroutes" / newId;
        if (!copySegments(item.sub.directory, newDir, item.sub.points.size(), error)) {
            for (const auto& d : createdDirs)
                fs::remove_all(d, ec);
            return false;
        }
        createdDirs.push_back(newDir);
        SubRoute copy = item.sub;
        copy.id = newId;
        copy.name = item.name;
        copy.options = item.options;
        copy.directory = newDir;
        entries.push_back(subrouteManifestEntry(copy));
    }
    if (!writeCompactJsonFile(current.directory / L"route.json", multiManifest(current, entries), error)) {
        for (const auto& d : createdDirs)
            fs::remove_all(d, ec);
        return false;
    }
    for (const auto& old : oldFiles)
        fs::remove(old, ec);
    return load(current.key, catalog, out, error);
}

bool RouteStore::merge(std::wstring_view name, const std::vector<std::wstring>& sourceKeys, std::wstring_view typeId,
                       const map::Catalog& catalog, Route& out, std::wstring& error,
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
    if (sourceKeys.empty()) {
        error = L"请至少选择一条路线。";
        return false;
    }
    if (options && options->type != Type::object) {
        error = L"路线选项必须是 JSON 对象。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    struct Collected {
        SubRoute sub;
        std::wstring name;
        Value options;
    };
    std::vector<Collected> collected;
    for (const auto& sk : sourceKeys) {
        Route src;
        if (!load(sk, catalog, src, error))
            return false;
        if (!src.runnable()) {
            error = L"路线「" + src.name + L"」存在空子路线，无法合并。";
            return false;
        }
        for (const auto& sub : src.subroutes) {
            for (std::size_t i = 0; i < sub.points.size(); ++i) {
                std::vector<Pose> dummy;
                if (!sub.loadSegment(i, catalog, dummy, error))
                    return false;
            }
            collected.push_back({sub, sub.name.empty() ? src.name : sub.name, mergeOptionObjects(src.options, sub.options)});
        }
    }
    const std::wstring key = files::fromUtf8(files::uniqueId());
    if (!validRouteKey(key)) {
        error = L"无法生成路线目录标识。";
        return false;
    }
    const fs::path folder = routeDir_ / key;
    std::error_code ec;
    fs::create_directories(routeDir_, ec);
    if (ec || !fs::create_directory(folder, ec)) {
        error = L"无法创建路线目录。";
        return false;
    }
    std::vector<Value> entries;
    entries.reserve(collected.size());
    for (std::size_t i = 0; i < collected.size(); ++i) {
        wchar_t idBuf[32]{};
        std::swprintf(idBuf, std::size(idBuf), L"%04zu", i + 1);
        const fs::path subDir = folder / L"subroutes" / idBuf;
        if (!copySegments(collected[i].sub.directory, subDir, collected[i].sub.points.size(), error)) {
            fs::remove_all(folder, ec);
            return false;
        }
        SubRoute copy = collected[i].sub;
        copy.id = idBuf;
        copy.name = collected[i].name;
        copy.options = collected[i].options;
        copy.directory = subDir;
        entries.push_back(subrouteManifestEntry(copy));
    }
    Route stub{};
    stub.typeId = std::wstring(trimmedType);
    stub.name = std::wstring(trimmedName);
    stub.options = options ? *options : Value::object();
    if (!writeCompactJsonFile(folder / L"route.json", multiManifest(stub, entries), error)) {
        fs::remove_all(folder, ec);
        return false;
    }
    return load(key, catalog, out, error);
}

bool RouteStore::renameSubroute(const Route& route, std::size_t subroute, std::wstring_view newName,
                                const map::Catalog& catalog, Route& out, std::wstring& error) const {
    const std::wstring trimmed(trimView(newName));
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    Route current;
    if (!load(route.key, catalog, current, error))
        return false;
    if (current != route || subroute >= current.subroutes.size()) {
        error = L"路线在编辑期间已发生变化。";
        return false;
    }
    if (current.subroutes[subroute].name == trimmed) {
        out = std::move(current);
        return true;
    }
    std::vector<Value> entries;
    std::vector<fs::path> createdDirs;
    std::vector<fs::path> oldFiles;
    if (current.isMulti()) {
        for (const auto& s : current.subroutes)
            entries.push_back(subrouteManifestEntry(s));
    } else {
        const auto& first = current.subroutes[0];
        const std::wstring firstId = nextSubrouteId(current.directory, {});
        const fs::path firstDir = current.directory / L"subroutes" / firstId;
        if (!copySegments(current.directory, firstDir, first.points.size(), error))
            return false;
        createdDirs.push_back(firstDir);
        SubRoute migrated = first;
        migrated.id = firstId;
        migrated.directory = firstDir;
        entries.push_back(subrouteManifestEntry(migrated));
        for (std::size_t i = 1; i <= first.points.size(); ++i)
            oldFiles.push_back(current.directory / segmentFileName(i));
    }
    entries[subroute].members[L"name"] = Value::text(trimmed);
    std::error_code ec;
    if (!writeCompactJsonFile(current.directory / L"route.json", multiManifest(current, entries), error)) {
        for (const auto& d : createdDirs)
            fs::remove_all(d, ec);
        return false;
    }
    for (const auto& old : oldFiles)
        fs::remove(old, ec);
    return load(current.key, catalog, out, error);
}

bool RouteStore::reorderSubroutes(const Route& route, const std::vector<std::size_t>& order,
                                  const map::Catalog& catalog, Route& out, std::wstring& error) const {
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    Route current;
    if (!load(route.key, catalog, current, error))
        return false;
    if (current != route) {
        error = L"路线在编辑期间已发生变化。";
        return false;
    }
    if (order.size() != current.subroutes.size()) {
        error = L"子路线排序参数无效。";
        return false;
    }
    std::vector<std::size_t> sorted = order;
    std::sort(sorted.begin(), sorted.end());
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (sorted[i] != i) {
            error = L"子路线排序参数无效。";
            return false;
        }
    }
    if (order == sorted) {
        out = std::move(current);
        return true;
    }
    std::vector<Value> entries;
    entries.reserve(order.size());
    for (std::size_t idx : order)
        entries.push_back(subrouteManifestEntry(current.subroutes[idx]));
    if (!writeCompactJsonFile(current.directory / L"route.json", multiManifest(current, entries), error))
        return false;
    return load(current.key, catalog, out, error);
}

bool RouteStore::removeSubroute(const Route& route, std::size_t subroute, const map::Catalog& catalog, Route& out,
                                std::wstring& error) const {
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    Route current;
    if (!load(route.key, catalog, current, error))
        return false;
    if (current != route || subroute >= current.subroutes.size()) {
        error = L"路线在编辑期间已发生变化。";
        return false;
    }
    if (current.subroutes.size() <= 1) {
        error = L"无法删除唯一的子路线。";
        return false;
    }
    const SubRoute removed = current.subroutes[subroute];
    std::vector<Value> entries;
    for (std::size_t i = 0; i < current.subroutes.size(); ++i)
        if (i != subroute)
            entries.push_back(subrouteManifestEntry(current.subroutes[i]));
    if (!writeCompactJsonFile(current.directory / L"route.json", multiManifest(current, entries), error))
        return false;
    std::error_code ec;
    if (!removed.id.empty())
        fs::remove_all(removed.directory, ec);
    return load(current.key, catalog, out, error);
}

RouteStore::SaveSegmentResult RouteStore::saveSegment(const Route& route, std::size_t index,
                                                      const std::vector<Pose>& path, const map::Catalog& catalog,
                                                      Route& out, std::wstring& error,
                                                      const daily::json::Value* options, std::size_t subroute) const {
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
    if (current != route || subroute >= current.subroutes.size() || index > current.subroutes[subroute].points.size()) {
        error = L"路线在录制期间已发生变化。";
        return SaveSegmentResult::error;
    }
    auto& sub = current.subroutes[subroute];

    const map::XY segStart = path.front().xz;
    const map::XY segEnd = path.back().xz;
    if (!sub.canStart(index, segStart, catalog)) {
        error = L"录制起点未连接到上一路点或初始传送点。";
        return SaveSegmentResult::error;
    }
    if (index + 1 < sub.points.size()) {
        map::XY following{};
        Point unused;
        if (!readSegmentHeaderFile(sub.directory / segmentFileName(index + 2), following, unused, error))
            return SaveSegmentResult::error;
        if (map::distance(segEnd, following) > kPointRadius) {
            error = L"新终点离下一段起点太远，已保留原路段。";
            return SaveSegmentResult::disconnected;
        }
    }

    Value effectiveOptions = Value::object();
    if (options)
        effectiveOptions = *options;
    else if (index < sub.points.size())
        effectiveOptions = sub.points[index].options;

    Value header = Value::object();
    header.members[L"start"] = jsonXz(segStart);
    header.members[L"end"] = jsonXz(segEnd);
    header.members[L"options"] = effectiveOptions;

    std::wstring content = daily::json::stringifyCompact(header) + L"\n";
    for (const auto& pose : path) {
        content += daily::json::stringifyCompact(poseToJson(pose));
        content += L"\n";
    }
    std::error_code ec;
    fs::create_directories(sub.directory, ec);
    const std::string utf8 = files::utf8(content);
    if (utf8.empty() || !files::write(sub.directory / segmentFileName(index + 1), utf8)) {
        error = L"保存路段文件失败。";
        return SaveSegmentResult::error;
    }

    if (index == 0)
        sub.origin = segStart;
    Point point{segEnd, std::move(effectiveOptions)};
    if (index < sub.points.size())
        sub.points[index] = std::move(point);
    else
        sub.points.push_back(std::move(point));
    syncRouteFlatFields(current);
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
