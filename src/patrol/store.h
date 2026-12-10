#pragma once
#include "../daily/json.h"
#include "../map/catalog.h"
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lite::patrol {

std::vector<const map::Waypoint*> departures(const map::Area& area);

struct PatrolPoint {
    double x{};
    double z{};
    double height{};
    daily::json::Value options = daily::json::Value::object();

    map::XY xz() const { return {x, z}; }
    bool operator==(const PatrolPoint& o) const;
    bool operator!=(const PatrolPoint& o) const { return !(*this == o); }
};

struct PatrolSubroute {
    int areaId{};
    int waypointId{};
    std::vector<PatrolPoint> points;
    std::wstring name;
    daily::json::Value options = daily::json::Value::object();
    std::optional<double> startHeight;

    double distance(const map::Catalog& catalog) const;
    bool operator==(const PatrolSubroute& o) const;
    bool operator!=(const PatrolSubroute& o) const { return !(*this == o); }
};

struct Patrol {
    std::filesystem::path directory;
    std::wstring key;
    std::wstring name;
    int areaId{};
    int waypointId{};
    std::vector<PatrolPoint> points;
    daily::json::Value options = daily::json::Value::object();
    std::optional<double> startHeight;
    std::vector<PatrolSubroute> subroutes;
    bool multi{};

    bool isMulti() const { return multi; }
    bool runnable() const;
    std::vector<int> areas() const;
    std::pair<std::size_t, std::size_t> subrouteOf(std::size_t globalIndex) const;
    std::size_t subrouteOffset(std::size_t subroute) const;
    double distance(const map::Catalog& catalog) const;
    double switchInterval(std::size_t subrouteIndex, double fallback = 1.5) const;

    daily::json::Value document() const;
    static bool parse(const std::filesystem::path& directory, std::wstring_view key, std::wstring_view text,
                      const map::Catalog& catalog, Patrol& out, std::wstring& error);

    bool operator==(const Patrol& o) const;
    bool operator!=(const Patrol& o) const { return !(*this == o); }
};

std::filesystem::path defaultPatrolsRoot();

class PatrolStore {
  public:
    PatrolStore();
    explicit PatrolStore(std::filesystem::path patrolDir);

    const std::filesystem::path& directory() const { return patrolDir_; }
    static bool validKey(std::wstring_view key);

    std::vector<std::wstring> folders() const;
    bool load(std::wstring_view key, const map::Catalog& catalog, Patrol& out, std::wstring& error) const;
    bool create(std::wstring_view name, int areaId, int waypointId, const map::Catalog& catalog, Patrol& out,
                std::wstring& error) const;
    bool save(const Patrol& plan, const map::Catalog& catalog, Patrol& out, std::wstring& error) const;
    bool merge(std::wstring_view name, const std::vector<std::wstring>& sourceKeys, const map::Catalog& catalog,
               Patrol& out, std::wstring& error, const daily::json::Value* options = nullptr) const;
    bool importSubroutes(const Patrol& plan, const std::vector<std::wstring>& sourceKeys, const map::Catalog& catalog,
                         Patrol& out, std::wstring& error) const;
    bool remove(std::wstring_view key, std::wstring& error, bool toRecycleBin = true) const;

  private:
    std::filesystem::path patrolDir_;
};

} // namespace lite::patrol
