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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>

namespace lite::patrol {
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
        value = 0.0;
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
    if (v.scalar.find(L'.') != std::wstring::npos || v.scalar.find(L'e') != std::wstring::npos ||
        v.scalar.find(L'E') != std::wstring::npos)
        return false;
    out = static_cast<int>(n);
    return true;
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
    if (!f || size < 0 || size > 32 * 1024 * 1024) {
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

bool validateOptions(const Value& opts, std::wstring& error) {
    if (opts.type != Type::object) {
        error = L"巡游选项必须是 JSON 对象。";
        return false;
    }
    if (const auto* iv = opts.at(L"switch_interval")) {
        double v = 0;
        if (!parseDoubleValue(*iv, v) || v < 0.0 || v > 3600.0) {
            error = L"无效的巡游切人间隔。";
            return false;
        }
    }
    return true;
}

bool validateStartHeight(const Value& v, std::optional<double>& out, std::wstring& error) {
    if (v.type == Type::null) {
        out.reset();
        return true;
    }
    double h = 0;
    if (!parseDoubleValue(v, h) || h < -1000.0 || h > 1000.0) {
        error = L"无效的起始高度。";
        return false;
    }
    out = h;
    return true;
}

bool isDeparture(const map::Area& area, int waypointId) {
    for (const auto* wp : departures(area))
        if (wp->id == waypointId)
            return true;
    return false;
}

bool parseSubrouteJson(const Value& doc, bool allowName, const map::Catalog& catalog, PatrolSubroute& out,
                       std::wstring& error) {
    if (doc.type != Type::object) {
        error = L"巡游子路线格式无效。";
        return false;
    }
    const auto* areaVal = doc.at(L"area");
    const auto* wpVal = doc.at(L"waypoint");
    const auto* ptsVal = doc.at(L"points");
    int areaId = 0, waypointId = 0;
    if (!areaVal || !parseIntValue(*areaVal, areaId) || !wpVal || !parseIntValue(*wpVal, waypointId) || !ptsVal ||
        ptsVal->type != Type::array) {
        error = L"巡游子路线字段无效。";
        return false;
    }
    const auto* area = catalog.area(areaId);
    if (!area || !isDeparture(*area, waypointId)) {
        error = L"巡游需要选择带有已知落点坐标的同区域传送点。";
        return false;
    }
    std::wstring name;
    if (allowName) {
        if (const auto* nv = doc.at(L"name")) {
            if (nv->type != Type::string) {
                error = L"巡游子路线名称无效。";
                return false;
            }
            name = std::wstring(trimView(nv->scalar));
        }
    }
    Value opts = Value::object();
    if (const auto* ov = doc.at(L"options")) {
        if (!validateOptions(*ov, error))
            return false;
        opts = *ov;
    }
    std::optional<double> startHeight;
    if (const auto* sh = doc.at(L"start_height")) {
        if (!validateStartHeight(*sh, startHeight, error))
            return false;
    }
    std::vector<PatrolPoint> points;
    points.reserve(ptsVal->values.size());
    for (std::size_t i = 0; i < ptsVal->values.size(); ++i) {
        const auto& row = ptsVal->values[i];
        if (row.type != Type::object) {
            error = L"巡游途径点 " + std::to_wstring(i + 1) + L" 格式无效。";
            return false;
        }
        const auto* xv = row.at(L"x");
        const auto* zv = row.at(L"z");
        const auto* hv = row.at(L"height");
        const auto* pov = row.at(L"options");
        double x = 0, z = 0, h = 0;
        if (!xv || !parseDoubleValue(*xv, x) || !zv || !parseDoubleValue(*zv, z) ||
            (hv && !parseDoubleValue(*hv, h)) || (pov && pov->type != Type::object)) {
            error = L"巡游途径点 " + std::to_wstring(i + 1) + L" 坐标无效。";
            return false;
        }
        if (std::abs(x) >= 1e9 || std::abs(z) >= 1e9 || std::abs(h) > 1000.0) {
            error = L"巡游途径点 " + std::to_wstring(i + 1) + L" 超出范围。";
            return false;
        }
        const auto px = area->pixel({x, z});
        if (px.x < 0.0 || px.x >= area->width || px.y < 0.0 || px.y >= area->height) {
            error = L"巡游途径点 " + std::to_wstring(i + 1) + L" 超出地图范围。";
            return false;
        }
        points.push_back({x, z, h, pov ? *pov : Value::object()});
    }
    out = {areaId, waypointId, std::move(points), std::move(name), std::move(opts), startHeight};
    return true;
}

Value pointToJson(const PatrolPoint& p) {
    Value obj = Value::object();
    obj.members[L"x"] = Value::number(formatNumber(p.x));
    obj.members[L"z"] = Value::number(formatNumber(p.z));
    obj.members[L"height"] = Value::number(formatNumber(p.height));
    obj.members[L"options"] = p.options.type == Type::object ? p.options : Value::object();
    return obj;
}

Value subrouteToJson(const PatrolSubroute& sub) {
    Value obj = Value::object();
    obj.members[L"name"] = Value::text(sub.name);
    obj.members[L"area"] = Value::number(std::to_wstring(sub.areaId));
    obj.members[L"waypoint"] = Value::number(std::to_wstring(sub.waypointId));
    Value pts = Value::array();
    pts.values.reserve(sub.points.size());
    for (const auto& p : sub.points)
        pts.values.push_back(pointToJson(p));
    obj.members[L"points"] = std::move(pts);
    obj.members[L"options"] = sub.options.type == Type::object ? sub.options : Value::object();
    if (sub.startHeight.has_value())
        obj.members[L"start_height"] = Value::number(formatNumber(*sub.startHeight));
    return obj;
}

Value mergeOptionObjects(const Value& base, const Value& overlay) {
    Value merged = base.type == Type::object ? base : Value::object();
    if (overlay.type == Type::object)
        for (const auto& [k, v] : overlay.members)
            merged.members[k] = v;
    return merged;
}

void normalizePatrol(Patrol& p) {
    if (p.subroutes.empty()) {
        p.subroutes.push_back({p.areaId, p.waypointId, p.points, L"", Value::object(), p.startHeight});
        p.multi = false;
    } else if (p.subroutes.size() == 1 && p.subroutes[0].name.empty() &&
               (p.subroutes[0].options.type != Type::object || p.subroutes[0].options.members.empty())) {
        p.multi = false;
    } else {
        p.multi = true;
    }
    p.areaId = p.subroutes[0].areaId;
    p.waypointId = p.subroutes[0].waypointId;
    p.startHeight = p.subroutes[0].startHeight;
    p.points.clear();
    for (const auto& sub : p.subroutes)
        p.points.insert(p.points.end(), sub.points.begin(), sub.points.end());
}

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
        error = L"将巡游目录移到回收站失败。";
        return false;
    }
    return true;
}

} // namespace

std::vector<const map::Waypoint*> departures(const map::Area& area) {
    std::vector<const map::Waypoint*> out;
    for (const auto& wp : area.points)
        if (wp.spawn.has_value() && wp.targetScene == area.scene)
            out.push_back(&wp);
    return out;
}

bool PatrolPoint::operator==(const PatrolPoint& o) const {
    return x == o.x && z == o.z && height == o.height && options == o.options;
}

double PatrolSubroute::distance(const map::Catalog& catalog) const {
    const auto* area = catalog.area(areaId);
    const auto* wp = area ? area->waypoint(waypointId) : nullptr;
    if (!wp || !wp->spawn)
        return 0.0;
    double total = 0.0;
    map::XY cur = *wp->spawn;
    for (const auto& p : points) {
        total += map::distance(cur, p.xz());
        cur = p.xz();
    }
    return total;
}

bool PatrolSubroute::operator==(const PatrolSubroute& o) const {
    return areaId == o.areaId && waypointId == o.waypointId && points == o.points && name == o.name &&
           options == o.options && startHeight == o.startHeight;
}

bool Patrol::runnable() const {
    if (subroutes.empty())
        return false;
    for (const auto& s : subroutes)
        if (s.points.empty())
            return false;
    return true;
}

std::vector<int> Patrol::areas() const {
    std::vector<int> out;
    for (const auto& s : subroutes)
        if (std::find(out.begin(), out.end(), s.areaId) == out.end())
            out.push_back(s.areaId);
    return out;
}

std::pair<std::size_t, std::size_t> Patrol::subrouteOf(std::size_t globalIndex) const {
    std::size_t offset = 0;
    for (std::size_t i = 0; i < subroutes.size(); ++i) {
        if (globalIndex < offset + subroutes[i].points.size())
            return {i, globalIndex - offset};
        offset += subroutes[i].points.size();
    }
    return {subroutes.empty() ? 0 : subroutes.size() - 1, 0};
}

std::size_t Patrol::subrouteOffset(std::size_t subroute) const {
    std::size_t offset = 0;
    for (std::size_t i = 0; i < subroute && i < subroutes.size(); ++i)
        offset += subroutes[i].points.size();
    return offset;
}

double Patrol::distance(const map::Catalog& catalog) const {
    double sum = 0.0;
    for (const auto& s : subroutes)
        sum += s.distance(catalog);
    return sum;
}

double Patrol::switchInterval(std::size_t subrouteIndex, double fallback) const {
    auto readFrom = [](const Value& obj, double& out) -> bool {
        if (obj.type != Type::object)
            return false;
        const auto* v = obj.at(L"switch_interval");
        return v && parseDoubleValue(*v, out);
    };
    double val = fallback;
    if (subrouteIndex < subroutes.size() && readFrom(subroutes[subrouteIndex].options, val))
        return val;
    if (readFrom(options, val))
        return val;
    return fallback;
}

Value Patrol::document() const {
    Value doc = Value::object();
    doc.members[L"version"] = Value::number(L"1");
    doc.members[L"name"] = Value::text(name);
    doc.members[L"options"] = options.type == Type::object ? options : Value::object();
    if (!multi && subroutes.size() == 1) {
        const auto& s = subroutes[0];
        doc.members[L"area"] = Value::number(std::to_wstring(s.areaId));
        doc.members[L"waypoint"] = Value::number(std::to_wstring(s.waypointId));
        Value pts = Value::array();
        for (const auto& p : s.points)
            pts.values.push_back(pointToJson(p));
        doc.members[L"points"] = std::move(pts);
        if (s.startHeight.has_value())
            doc.members[L"start_height"] = Value::number(formatNumber(*s.startHeight));
        return doc;
    }
    Value subs = Value::array();
    for (const auto& s : subroutes)
        subs.values.push_back(subrouteToJson(s));
    doc.members[L"subroutes"] = std::move(subs);
    return doc;
}

bool Patrol::parse(const fs::path& directory, std::wstring_view key, std::wstring_view text,
                   const map::Catalog& catalog, Patrol& out, std::wstring& error) {
    Value doc;
    if (!daily::json::parse(text, doc) || doc.type != Type::object) {
        error = L"巡游文件 JSON 无效。";
        return false;
    }
    const auto* verVal = doc.at(L"version");
    const auto* nameVal = doc.at(L"name");
    int version = 0;
    if (!verVal || !parseIntValue(*verVal, version) || version != 1 || !nameVal || nameVal->type != Type::string ||
        trimView(nameVal->scalar).empty()) {
        error = L"无效的 patrol.json。";
        return false;
    }
    Value opts = Value::object();
    if (const auto* ov = doc.at(L"options")) {
        if (!validateOptions(*ov, error))
            return false;
        opts = *ov;
    }

    Patrol parsed{};
    parsed.directory = directory;
    parsed.key = std::wstring(key);
    parsed.name = std::wstring(trimView(nameVal->scalar));
    parsed.options = std::move(opts);

    if (const auto* subsVal = doc.at(L"subroutes")) {
        if (doc.at(L"area") || doc.at(L"waypoint") || doc.at(L"points") || doc.at(L"start_height") ||
            subsVal->type != Type::array || subsVal->values.empty()) {
            error = L"无效的多子路线 patrol.json。";
            return false;
        }
        parsed.subroutes.reserve(subsVal->values.size());
        for (const auto& raw : subsVal->values) {
            PatrolSubroute sub;
            if (!parseSubrouteJson(raw, true, catalog, sub, error))
                return false;
            parsed.subroutes.push_back(std::move(sub));
        }
        normalizePatrol(parsed);
        out = std::move(parsed);
        return true;
    }

    PatrolSubroute sub;
    if (!parseSubrouteJson(doc, false, catalog, sub, error))
        return false;
    parsed.subroutes.push_back(std::move(sub));
    normalizePatrol(parsed);
    out = std::move(parsed);
    return true;
}

bool Patrol::operator==(const Patrol& o) const {
    return directory == o.directory && key == o.key && name == o.name && areaId == o.areaId &&
           waypointId == o.waypointId && points == o.points && options == o.options && startHeight == o.startHeight &&
           multi == o.multi && subroutes == o.subroutes;
}

std::filesystem::path defaultPatrolsRoot() {
    const auto root = files::dataRoot();
    return root.empty() ? fs::path{} : root / L"patrols";
}

PatrolStore::PatrolStore() : patrolDir_(defaultPatrolsRoot()) {}
PatrolStore::PatrolStore(std::filesystem::path patrolDir) : patrolDir_(std::move(patrolDir)) {}

bool PatrolStore::validKey(std::wstring_view key) {
    if (trimView(key).empty() || key == L"." || key == L"..")
        return false;
    return key.find_first_of(L"/\\:") == std::wstring_view::npos;
}

std::vector<std::wstring> PatrolStore::folders() const {
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    std::vector<std::wstring> out;
    std::error_code ec;
    if (patrolDir_.empty() || !fs::exists(patrolDir_, ec))
        return out;
    for (const auto& entry : fs::directory_iterator(patrolDir_, ec)) {
        if (ec)
            break;
        const std::wstring name = entry.path().filename().wstring();
        if (!validKey(name) || !safeDirectory(entry.path()))
            continue;
        std::error_code fileEc;
        if (fs::is_regular_file(entry.path() / L"patrol.json", fileEc))
            out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool PatrolStore::load(std::wstring_view key, const map::Catalog& catalog, Patrol& out, std::wstring& error) const {
    if (!validKey(key)) {
        error = L"无效的巡游目录名称。";
        return false;
    }
    const fs::path folder = patrolDir_ / key;
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    if (!safeDirectory(folder)) {
        error = L"巡游目录不存在：" + std::wstring(key);
        return false;
    }
    std::wstring text;
    if (!readTextFile(folder / L"patrol.json", text, error))
        return false;
    return Patrol::parse(folder, key, text, catalog, out, error);
}

bool PatrolStore::save(const Patrol& plan, const map::Catalog& catalog, Patrol& out, std::wstring& error) const {
    if (!validKey(plan.key)) {
        error = L"无效的巡游目录标识。";
        return false;
    }
    Patrol normalized = plan;
    normalized.name = std::wstring(trimView(plan.name));
    if (normalized.name.empty()) {
        error = L"巡游名称不能为空。";
        return false;
    }
    normalizePatrol(normalized);
    const std::wstring json = daily::json::stringify(normalized.document());
    Patrol verified;
    const fs::path folder = patrolDir_ / normalized.key;
    if (!Patrol::parse(folder, normalized.key, json, catalog, verified, error))
        return false;
    const std::string utf8 = files::utf8(json);
    if (utf8.empty()) {
        error = L"无法序列化巡游文件。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec || !files::write(folder / L"patrol.json", utf8)) {
        error = L"无法写入 patrol.json。";
        return false;
    }
    out = std::move(verified);
    return true;
}

bool PatrolStore::create(std::wstring_view name, int areaId, int waypointId, const map::Catalog& catalog, Patrol& out,
                         std::wstring& error) const {
    const std::wstring key = files::fromUtf8(files::uniqueId());
    if (!validKey(key)) {
        error = L"无法生成巡游标识。";
        return false;
    }
    Patrol plan{};
    plan.directory = patrolDir_ / key;
    plan.key = key;
    plan.name = std::wstring(trimView(name));
    plan.areaId = areaId;
    plan.waypointId = waypointId;
    plan.subroutes = {{areaId, waypointId, {}, L"", Value::object(), std::nullopt}};
    return save(plan, catalog, out, error);
}

bool PatrolStore::merge(std::wstring_view name, const std::vector<std::wstring>& sourceKeys,
                        const map::Catalog& catalog, Patrol& out, std::wstring& error,
                        const daily::json::Value* options) const {
    const auto trimmed = trimView(name);
    if (trimmed.empty()) {
        error = L"巡游名称不能为空。";
        return false;
    }
    if (sourceKeys.empty()) {
        error = L"请至少选择一条巡游。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    std::vector<PatrolSubroute> collected;
    for (const auto& k : sourceKeys) {
        Patrol src;
        if (!load(k, catalog, src, error))
            return false;
        if (!src.runnable()) {
            error = L"巡游「" + src.name + L"」存在空子路线，无法合并。";
            return false;
        }
        for (const auto& sub : src.subroutes) {
            PatrolSubroute copy = sub;
            if (copy.name.empty())
                copy.name = src.name;
            copy.options = mergeOptionObjects(src.options, sub.options);
            collected.push_back(std::move(copy));
        }
    }
    const std::wstring key = files::fromUtf8(files::uniqueId());
    Patrol merged{};
    merged.directory = patrolDir_ / key;
    merged.key = key;
    merged.name = std::wstring(trimmed);
    merged.options = options ? *options : Value::object();
    merged.subroutes = std::move(collected);
    merged.multi = true;
    return save(merged, catalog, out, error);
}

bool PatrolStore::importSubroutes(const Patrol& plan, const std::vector<std::wstring>& sourceKeys,
                                  const map::Catalog& catalog, Patrol& out, std::wstring& error) const {
    if (sourceKeys.empty()) {
        error = L"请至少选择一条巡游。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    Patrol current;
    if (!load(plan.key, catalog, current, error))
        return false;
    if (current != plan) {
        error = L"巡游在编辑期间已发生变化，请刷新后重试。";
        return false;
    }
    for (const auto& k : sourceKeys) {
        Patrol src;
        if (!load(k, catalog, src, error))
            return false;
        if (!src.runnable()) {
            error = L"巡游「" + src.name + L"」存在空子路线，无法导入。";
            return false;
        }
        for (const auto& sub : src.subroutes) {
            PatrolSubroute copy = sub;
            if (copy.name.empty())
                copy.name = src.name;
            copy.options = mergeOptionObjects(src.options, sub.options);
            current.subroutes.push_back(std::move(copy));
        }
    }
    current.multi = true;
    return save(current, catalog, out, error);
}

bool PatrolStore::remove(std::wstring_view key, std::wstring& error, bool toRecycleBin) const {
    if (!validKey(key)) {
        error = L"无效的巡游目录名称。";
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(storeMutex());
    const fs::path folder = patrolDir_ / key;
    if (!safeDirectory(folder)) {
        error = L"无效的巡游目录。";
        return false;
    }
    if (toRecycleBin)
        return recycleDirectory(folder, error);
    std::error_code ec;
    fs::remove_all(folder, ec);
    if (ec) {
        error = L"删除巡游目录失败。";
        return false;
    }
    return true;
}

} // namespace lite::patrol
