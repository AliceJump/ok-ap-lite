#pragma once
#include "../daily/runtime.h"
#include "vision/abi.h"
#include <filesystem>
#include <optional>
#include <string_view>

namespace lite::map {
struct XY {
    double x{}, y{};
};
double distance(XY a, XY b);
bool readReferenceBank(const std::filesystem::path& file, std::vector<unsigned char>& bytes);
struct Waypoint {
    int id{}, targetScene{};
    bool sign{};
    std::wstring name;
    std::vector<std::wstring> names;
    XY pixel{};
    std::optional<XY> spawn;
};
struct Area {
    int id{}, scene{}, width{}, height{};
    bool home{};
    double sceneWidth{}, rotation{};
    XY offset{};
    std::wstring name;
    std::vector<std::wstring> names;
    std::vector<Waypoint> points;
    XY world(XY pixel) const;
    XY pixel(XY world) const;
    const Waypoint* waypoint(std::wstring_view nameOrId) const;
    const Waypoint* waypoint(int id) const;
};
struct Position {
    int area{};
    XY world{}, pixel{};
    double heading{};
    double mapHeading{}, residual{};
    int inliers{};
    std::wstring mapName;
};
enum class Label {
    region,
    world,
    travel,
    track,
    locked,
    enterHome,
    leaveHome,
    ranch,
    house,
    garden,
    square,
    mount,
    flying,
    markerDistance,
    count
};
class Catalog {
  public:
    bool load(const std::filesystem::path& root, const std::vector<std::wstring>& registered = {});
    const std::vector<Area>& areas() const {
        return areas_;
    }
    const Area* area(int id) const;
    const Waypoint* destination(std::wstring_view key, const Area*& area) const;
    bool matches(Label key, const std::wstring& text) const;

  private:
    std::vector<Area> areas_;
    std::wstring patterns_[static_cast<int>(Label::count)];
};
std::optional<daily::TextHit> named(const std::vector<daily::TextHit>& hits,
                                    const std::vector<std::wstring>& names,
                                    const std::vector<std::wstring>& alternatives = {});
std::optional<Position> position(const Catalog&, const View&, const Marker&, int screenW, int screenH,
                                 bool recentered);
} // namespace lite::map
