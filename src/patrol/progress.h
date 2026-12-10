#pragma once
#include "store.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lite::patrol {

struct Discovery {
    map::XY xz{};
    std::wstring source; // L"minimap" or L"sighting"
    int segment{};       // 1-based segment index (0 before first segment)
    double seconds{};
    int areaId{};
    int subroute{1}; // 1-based subroute index
};

struct PatrolProgress {
    std::wstring patrolKey;
    std::wstring patrolName;
    std::wstring state; // L"starting", L"running", L"completed", L"stopped", L"failed"
    std::optional<int> segment;
    std::optional<int> subroute;
    std::vector<int> completed;
    std::optional<map::XY> position;
    std::vector<Discovery> discoveries;
    std::optional<double> remainingSec;
    std::filesystem::path reportDir;
    std::wstring error;
};

// Map a 960x540 shiny marker coordinate to world XZ using minimap geometry (matching upstream marker_position).
std::pair<map::XY, std::wstring> markerPosition(map::XY playerWorld, const map::Area& area, double locatorScale,
                                                double locatorRatio, int x960, int y960);

class Discoveries {
  public:
    // Merge repeated HUD frames and upgrade a recent field sighting when its minimap icon appears.
    std::optional<Discovery> add(map::XY xz, std::wstring_view source, int segment, double seconds, int areaId,
                                 int subroute = 1);
    const std::vector<Discovery>& items() const { return items_; }
    void clear() {
        items_.clear();
        lastSeen_.clear();
    }

  private:
    std::vector<Discovery> items_;
    std::vector<double> lastSeen_;
};

std::filesystem::path defaultPatrolReportsRoot();

struct AreaTrack {
    int areaId{};
    std::vector<map::XY> points;
};

// Save upstream-compatible report.json + rendered map.png into reports/patrol/<timestamp>-<hex>/.
bool savePatrolReport(const Patrol& plan, const PatrolProgress& progress, double activeSeconds,
                      const std::vector<AreaTrack>& tracks, const map::Catalog& catalog,
                      const std::filesystem::path& reportsRoot, std::filesystem::path& outDir, std::wstring& error);

} // namespace lite::patrol
