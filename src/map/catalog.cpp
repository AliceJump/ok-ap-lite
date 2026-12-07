#include "catalog.h"
#include "../collection/ocr_fix.h"
#include "../daily/json.h"
#include "../local_files.h"
#include "../unit_interval.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace lite::map {
namespace {
using daily::json::Value;
using Type = Value::Type;
const Value& member(const Value& v, const wchar_t* key, Type type) {
    const auto* x = v.at(key);
    if (!x || x->type != type)
        throw std::runtime_error("invalid atlas member");
    return *x;
}
double numeric(const Value& value) {
    if (value.type != Type::number)
        throw std::runtime_error("invalid atlas number");
    wchar_t* end{};
    const auto locale = unit_interval::numericLocale();
    if (!locale)
        throw std::runtime_error("numeric locale unavailable");
    const double n = _wcstod_l(value.scalar.c_str(), &end, locale);
    if (end != value.scalar.data() + value.scalar.size() || !std::isfinite(n))
        throw std::runtime_error("invalid atlas number");
    return n;
}
int integer(const Value& v, const wchar_t* key) {
    const double n = numeric(member(v, key, Type::number));
    if (n <= 0 || n > 2147483647 || std::floor(n) != n)
        throw std::runtime_error("invalid atlas ID or dimension");
    return static_cast<int>(n);
}
XY pair(const Value& v, std::size_t last = 1) {
    if (v.type != Type::array || v.values.size() <= last)
        throw std::runtime_error("invalid atlas coordinates");
    return {numeric(v.values[0]), numeric(v.values[last])};
}
Value readJson(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    const auto size = f.tellg();
    if (!f || size <= 0 || size > 4 * 1024 * 1024)
        throw std::runtime_error("unavailable atlas JSON");
    f.seekg(0);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    Value v;
    if (!f.read(bytes.data(), size) || !daily::json::parse(files::fromUtf8(bytes), v) || v.type != Type::object)
        throw std::runtime_error("invalid atlas JSON");
    return v;
}
std::vector<std::wstring> names(const Value& translations, const std::wstring& key, const std::wstring& source) {
    std::vector<std::wstring> result{source};
    if (const auto* langs = translations.at(key))
        for (const auto& lang : langs->members) {
            const auto* s = lang.second.at(L"string");
            if (s && s->type == Type::string && !s->scalar.empty() &&
                std::find(result.begin(), result.end(), s->scalar) == result.end())
                result.push_back(s->scalar);
        }
    return result;
}
constexpr double pi = 3.14159265358979323846;
} // namespace
bool readReferenceBank(const std::filesystem::path& file, std::vector<unsigned char>& bytes) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    const auto size = stream.tellg();
    if (!stream || size < 24 || size > 24 + 65536 * 136)
        return false;
    stream.seekg(0);
    bytes.resize(static_cast<std::size_t>(size));
    return bool(stream.read(reinterpret_cast<char*>(bytes.data()), size));
}
double distance(XY a, XY b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
XY Area::world(XY pixel) const {
    const double units = sceneWidth / width;
    const double rx = (pixel.x - width / 2.) * units, rz = (height / 2. - pixel.y) * units;
    const double rad = rotation * pi / 180, c = std::cos(rad), s = std::sin(rad);
    return {offset.x + c * rx - s * rz, offset.y + s * rx + c * rz};
}
XY Area::pixel(XY world) const {
    const double scale = width / sceneWidth, dx = world.x - offset.x, dz = world.y - offset.y;
    const double rad = rotation * pi / 180, c = std::cos(rad), s = std::sin(rad);
    return {width / 2. + scale * (c * dx + s * dz), height / 2. - scale * (c * dz - s * dx)};
}
const Waypoint* Area::waypoint(std::wstring_view nameOrId) const {
    const Waypoint* found = nullptr;
    for (const auto& p : points)
        if (p.name == nameOrId || std::to_wstring(p.id) == nameOrId) {
            if (found)
                return nullptr;
            found = &p;
        }
    return found;
}
const Waypoint* Area::waypoint(int id) const {
    for (const auto& p : points)
        if (p.id == id)
            return &p;
    return nullptr;
}
bool Catalog::load(const std::filesystem::path& root, const std::vector<std::wstring>& registered) {
    try {
        const auto translations = readJson(root / L"lang" / L"map_names.json");
        const auto ui = readJson(root / L"lang" / L"map_ui.json");
        Catalog next;
        constexpr const wchar_t* keys[] = {L"region_title", L"world_title", L"travel",     L"track",
                                           L"locked",       L"enter_home",  L"leave_home", L"ranch",
                                           L"house",        L"garden",      L"square",     L"mount",
                                           L"flying",       L"marker_distance"};
        static_assert(std::size(keys) == static_cast<std::size_t>(Label::count));
        for (unsigned i = 0; i < std::size(keys); ++i) {
            auto& expression = next.patterns_[i];
            for (const auto& lang : member(ui, keys[i], Type::object).members) {
                const auto& pattern = member(lang.second, L"pattern", Type::string).scalar;
                if (pattern.empty())
                    continue;
                if (!expression.empty())
                    expression += L"|";
                expression += L"(?:" + pattern + L")";
            }
            if (expression.empty())
                return false;
        }
        auto folders = registered;
        if (folders.empty())
            for (const auto& file : std::filesystem::directory_iterator(root)) {
                if (file.is_directory() && std::filesystem::is_regular_file(file.path() / L"map.json"))
                    folders.push_back(file.path().filename().wstring());
            }
        if (folders.empty())
            return false;
        std::sort(folders.begin(), folders.end());
        for (const auto& folder : folders) {
            if (folder.empty() || folder.size() > 10 ||
                !std::all_of(folder.begin(), folder.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
                return false;
            const auto v = readJson(root / folder / L"map.json");
            Area a;
            a.id = integer(v, L"area_id");
            a.scene = integer(v, L"scene_id");
            a.width = integer(v, L"width");
            a.height = integer(v, L"height");
            a.home = member(v, L"is_home", Type::boolean).scalar == L"true";
            a.rotation = numeric(member(v, L"map_rotation", Type::number));
            a.offset = pair(member(v, L"map_offset", Type::array));
            a.sceneWidth = pair(member(v, L"scene_size", Type::array)).x;
            if (folder != std::to_wstring(a.id) || a.sceneWidth <= 0)
                return false;
            a.name = member(v, L"name", Type::string).scalar;
            a.names = names(translations, L"area_" + folder, a.name);
            for (const auto& item : member(v, L"teleports", Type::array).values) {
                Waypoint p;
                p.id = integer(item, L"id");
                p.name = member(item, L"name", Type::string).scalar;
                p.targetScene = item.at(L"target_scene_id") ? integer(item, L"target_scene_id") : a.scene;
                p.pixel = pair(member(item, L"pixel", Type::array));
                p.sign = member(item, L"category", Type::string).scalar == L"home_roadsign";
                if (const auto* sp = item.at(L"spawn_world_pos"); sp && sp->type != Type::null)
                    p.spawn = pair(*sp, 2);
                p.names = names(translations, L"waypoint_" + std::to_wstring(p.id), p.name);
                if (std::any_of(a.points.begin(), a.points.end(),
                                [&](const Waypoint& old) { return p.id == old.id; }))
                    return false;
                a.points.push_back(std::move(p));
            }
            if (a.points.empty())
                return false;
            next.areas_.push_back(std::move(a));
        }
        *this = std::move(next);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
const Area* Catalog::area(int id) const {
    for (const auto& a : areas_)
        if (a.id == id)
            return &a;
    return nullptr;
}
const Waypoint* Catalog::destination(std::wstring_view key, const Area*& selected) const {
    selected = nullptr;
    for (const auto& a : areas_)
        for (const auto& p : a.points) {
            if (key == std::to_wstring(a.id) + L"/" + std::to_wstring(p.id)) {
                selected = &a;
                return &p;
            }
        }
    return nullptr;
}
bool Catalog::matches(Label key, const std::wstring& text) const {
    const auto index = static_cast<unsigned>(key);
    return index < std::size(patterns_) && !text.empty() && ocrfix::search(patterns_[index], text);
}
std::optional<Position> position(const Catalog& catalog, const View& view, const Marker& arrow, int w, int h,
                                 bool recentered) {
    const auto* a = catalog.area(view.area);
    if (!a)
        return {};
    XY screen{arrow.x, arrow.y};
    if (recentered && distance(screen, {w / 2., h / 2.}) <= .6 * h / 1080.)
        screen = {w / 2., h / 2.};
    XY pixel{view.left + screen.x * view.scale, view.top + screen.y * view.scale};
    if (pixel.x < 0 || pixel.y < 0 || pixel.x >= a->width || pixel.y >= a->height)
        return {};
    double yaw = std::fmod(arrow.yaw - a->rotation, 360.);
    if (yaw < 0)
        yaw += 360;
    return Position{a->id, a->world(pixel), pixel, yaw, arrow.yaw, view.residual, view.inliers, a->name};
}
} // namespace lite::map
