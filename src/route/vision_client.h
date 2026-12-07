#pragma once
#include "../jenga/vision_module.h"
#include "../map/catalog.h"
#include "vision/abi.h"
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace lite::route {

class RouteVision;

class SceneMatchHandle {
  public:
    SceneMatchHandle() = default;
    ~SceneMatchHandle();
    SceneMatchHandle(const SceneMatchHandle&) = delete;
    SceneMatchHandle& operator=(const SceneMatchHandle&) = delete;
    SceneMatchHandle(SceneMatchHandle&& other) noexcept;
    SceneMatchHandle& operator=(SceneMatchHandle&& other) noexcept;

    explicit operator bool() const { return handle_ != nullptr; }
    double rotX() const { return rotX_; }
    double rotY() const { return rotY_; }
    double parallax() const { return parallax_; }
    std::optional<double> verticalSteps(const SceneMatchHandle& after) const;

  private:
    friend class RouteVision;
    friend class SceneryHandle;
    void* handle_{};
    decltype(&okap_route_match_destroy) destroy_{};
    decltype(&okap_route_match_vertical_steps) verticalStepsFn_{};
    double rotX_{}, rotY_{}, parallax_{};
    void reset();
};

class SceneryHandle {
  public:
    SceneryHandle() = default;
    ~SceneryHandle();
    SceneryHandle(const SceneryHandle&) = delete;
    SceneryHandle& operator=(const SceneryHandle&) = delete;
    SceneryHandle(SceneryHandle&& other) noexcept;
    SceneryHandle& operator=(SceneryHandle&& other) noexcept;

    explicit operator bool() const { return handle_ != nullptr; }
    SceneMatchHandle match(const SceneryHandle& current) const;

  private:
    friend class RouteVision;
    void* handle_{};
    decltype(&okap_route_scenery_destroy) destroy_{};
    decltype(&okap_route_scenery_match) matchFn_{};
    decltype(&okap_route_match_destroy) matchDestroy_{};
    decltype(&okap_route_match_vertical_steps) verticalStepsFn_{};
    void reset();
};

class MinimapLocatorHandle {
  public:
    MinimapLocatorHandle() = default;
    ~MinimapLocatorHandle();
    MinimapLocatorHandle(const MinimapLocatorHandle&) = delete;
    MinimapLocatorHandle& operator=(const MinimapLocatorHandle&) = delete;
    MinimapLocatorHandle(MinimapLocatorHandle&& other) noexcept;
    MinimapLocatorHandle& operator=(MinimapLocatorHandle&& other) noexcept;

    explicit operator bool() const { return handle_ != nullptr; }
    int areaId() const { return areaId_; }
    double rotationDeg() const { return rotationDeg_; }
    map::XY position() const { return position_; }

    void reset(map::XY world, bool clearScale = false);
    std::optional<map::XY> locate(const Image& frame, int radius = 24);

  private:
    friend class RouteVision;
    void* handle_{};
    decltype(&okap_route_locator_destroy) destroy_{};
    decltype(&okap_route_locator_reset) resetFn_{};
    decltype(&okap_route_locator_locate) locateFn_{};
    int areaId_{};
    double rotationDeg_{};
    map::XY position_{};
    void close();
};

class RouteVision {
  public:
    RouteVision() = default;
    ~RouteVision();
    RouteVision(const RouteVision&) = delete;
    RouteVision& operator=(const RouteVision&) = delete;

    bool open();
    bool open(const std::filesystem::path& dllPath, const std::filesystem::path& mapsRoot);
    void close();

    explicit operator bool() const { return loaded_; }
    std::optional<double> minimapHeading(const Image& frame, bool camera = false) const;
    MinimapLocatorHandle createLocator(const map::Area& area, map::XY origin);

    bool extractSceneGray(const Image& frame, std::vector<unsigned char>& gray480x270) const;
    bool extractSceneJpeg(const Image& frame, std::vector<unsigned char>& jpeg) const;
    SceneryHandle createSceneryFromGray(const unsigned char* gray480x270) const;
    SceneryHandle createSceneryFromFrame(const Image& frame) const;
    SceneryHandle decodeSceneryJpeg(const std::vector<unsigned char>& jpeg) const;

  private:
    struct AtlasGray {
        int width{}, height{};
        std::vector<unsigned char> pixels;
    };
    bool resolve(HMODULE module);
    const AtlasGray* atlas(int areaId);

    VisionModule visionModule_;
    components::Lease mapsLease_;
    HMODULE explicitModule_{};
    std::filesystem::path mapsRoot_;
    std::map<int, AtlasGray> atlasCache_;
    bool loaded_{};

    decltype(&okap_route_abi) abi_{};
    decltype(&okap_route_minimap_heading) minimapHeading_{};
    decltype(&okap_route_locator_create) locatorCreate_{};
    decltype(&okap_route_locator_destroy) locatorDestroy_{};
    decltype(&okap_route_locator_reset) locatorReset_{};
    decltype(&okap_route_locator_locate) locatorLocate_{};
    decltype(&okap_route_scene_image) sceneImage_{};
    decltype(&okap_route_scenery_create) sceneryCreate_{};
    decltype(&okap_route_scenery_destroy) sceneryDestroy_{};
    decltype(&okap_route_scenery_match) sceneryMatch_{};
    decltype(&okap_route_match_vertical_steps) verticalSteps_{};
    decltype(&okap_route_match_destroy) matchDestroy_{};
};

} // namespace lite::route
