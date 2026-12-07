#pragma once
#include "../daily/json.h"
#include "../map/catalog.h"
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lite::route {

inline constexpr double kPointRadius = 14.0;
inline constexpr int kRouteVersion = 3;
inline constexpr wchar_t kRouteTypeShiny[] = L"shiny";
inline constexpr wchar_t kRouteTypeWalk[] = L"walk";

struct RouteTypeInfo {
    const wchar_t* id;
    const wchar_t* label;
};

inline constexpr RouteTypeInfo kBuiltinRouteTypes[] = {
    {kRouteTypeShiny, L"刷闪"},
    {kRouteTypeWalk, L"单次导航"},
};

bool isSupportedRouteType(std::wstring_view typeId);
const wchar_t* routeTypeLabel(std::wstring_view typeId);

std::string encodeBase64(const std::vector<unsigned char>& data);
bool decodeBase64(std::string_view encoded, std::vector<unsigned char>& out);

struct Pose {
    map::XY xz{};
    bool flying{};
    bool jump{};
    std::vector<unsigned char> scene;
    int lift{};
    std::optional<double> liftSeconds;

    bool valid() const;
    bool operator==(const Pose& other) const;
    bool operator!=(const Pose& other) const { return !(*this == other); }
};

struct Point {
    map::XY xz{};
    daily::json::Value options = daily::json::Value::object();

    bool operator==(const Point& other) const;
    bool operator!=(const Point& other) const { return !(*this == other); }
};

struct Route {
    std::filesystem::path directory;
    std::wstring key;
    std::wstring name;
    int areaId{};
    int waypointId{};
    map::XY origin{};
    std::wstring typeId;
    std::vector<Point> points;
    daily::json::Value options = daily::json::Value::object();

    map::XY start(std::size_t index) const;
    bool canStart(std::size_t index, map::XY position, const map::Catalog& catalog) const;
    bool loadSegment(std::size_t index, const map::Catalog& catalog, std::vector<Pose>& out,
                     std::wstring& error) const;
    bool operator==(const Route& other) const;
    bool operator!=(const Route& other) const { return !(*this == other); }
};

struct RoutePlan {
    std::vector<std::wstring> queue;
    bool repeat{};

    bool operator==(const RoutePlan& other) const;
    bool operator!=(const RoutePlan& other) const { return !(*this == other); }
};

class RouteStore {
  public:
    RouteStore();
    RouteStore(std::filesystem::path routeDir, std::filesystem::path plansFile);

    const std::filesystem::path& directory() const { return routeDir_; }
    const std::filesystem::path& plansFile() const { return plansFile_; }

    static bool validRouteKey(std::wstring_view key);

    std::vector<std::wstring> folders() const;
    bool create(std::wstring_view name, const map::Area& area, const map::Waypoint& waypoint, map::XY origin,
                std::wstring_view typeId, Route& out, std::wstring& error,
                const daily::json::Value* options = nullptr) const;
    bool load(std::wstring_view key, const map::Catalog& catalog, Route& out, std::wstring& error) const;
    bool setType(const Route& route, std::wstring_view typeId, const map::Catalog& catalog, Route& out,
                 std::wstring& error) const;

    enum class SaveSegmentResult { ok, error, disconnected };
    SaveSegmentResult saveSegment(const Route& route, std::size_t index, const std::vector<Pose>& path,
                                  const map::Catalog& catalog, Route& out, std::wstring& error,
                                  const daily::json::Value* options = nullptr) const;

    bool remove(std::wstring_view key, std::wstring& error, bool toRecycleBin = true) const;

    bool planNames(std::vector<std::wstring>& out, std::wstring& error) const;
    bool loadPlan(std::wstring_view name, RoutePlan& out, std::wstring& error) const;

    enum class SavePlanResult { saved, existsNeedsOverwrite, error };
    SavePlanResult savePlan(std::wstring_view name, const RoutePlan& plan, bool overwrite,
                            std::wstring& error) const;
    bool deletePlan(std::wstring_view name, std::wstring& error) const;

  private:
    std::filesystem::path routeDir_;
    std::filesystem::path plansFile_;
};

} // namespace lite::route
