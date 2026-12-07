#include "vision_client.h"
#include "../components/catalog_internal.h"
#include "scene_codec.h"
#include <cstring>
#include <utility>

namespace lite::route {
namespace {
template <class Fn> Fn getSym(HMODULE module, const char* name) {
    const FARPROC proc = module ? GetProcAddress(module, name) : nullptr;
    static_assert(sizeof(proc) == sizeof(Fn));
    Fn fn{};
    std::memcpy(&fn, &proc, sizeof(fn));
    return fn;
}
} // namespace

SceneMatchHandle::~SceneMatchHandle() { reset(); }

SceneMatchHandle::SceneMatchHandle(SceneMatchHandle&& other) noexcept
    : handle_(std::exchange(other.handle_, nullptr)), destroy_(other.destroy_), verticalStepsFn_(other.verticalStepsFn_),
      rotX_(other.rotX_), rotY_(other.rotY_), parallax_(other.parallax_) {}

SceneMatchHandle& SceneMatchHandle::operator=(SceneMatchHandle&& other) noexcept {
    if (this != &other) {
        reset();
        handle_ = std::exchange(other.handle_, nullptr);
        destroy_ = other.destroy_;
        verticalStepsFn_ = other.verticalStepsFn_;
        rotX_ = other.rotX_;
        rotY_ = other.rotY_;
        parallax_ = other.parallax_;
    }
    return *this;
}

void SceneMatchHandle::reset() {
    if (handle_ && destroy_)
        destroy_(handle_);
    handle_ = nullptr;
}

std::optional<double> SceneMatchHandle::verticalSteps(const SceneMatchHandle& after) const {
    if (!handle_ || !after.handle_ || !verticalStepsFn_)
        return std::nullopt;
    double fraction = 0.0;
    if (verticalStepsFn_(handle_, after.handle_, &fraction) == 1)
        return fraction;
    return std::nullopt;
}

SceneryHandle::~SceneryHandle() { reset(); }

SceneryHandle::SceneryHandle(SceneryHandle&& other) noexcept
    : handle_(std::exchange(other.handle_, nullptr)), destroy_(other.destroy_), matchFn_(other.matchFn_),
      matchDestroy_(other.matchDestroy_), verticalStepsFn_(other.verticalStepsFn_) {}

SceneryHandle& SceneryHandle::operator=(SceneryHandle&& other) noexcept {
    if (this != &other) {
        reset();
        handle_ = std::exchange(other.handle_, nullptr);
        destroy_ = other.destroy_;
        matchFn_ = other.matchFn_;
        matchDestroy_ = other.matchDestroy_;
        verticalStepsFn_ = other.verticalStepsFn_;
    }
    return *this;
}

void SceneryHandle::reset() {
    if (handle_ && destroy_)
        destroy_(handle_);
    handle_ = nullptr;
}

SceneMatchHandle SceneryHandle::match(const SceneryHandle& current) const {
    SceneMatchHandle out;
    if (!handle_ || !current.handle_ || !matchFn_)
        return out;
    double rx = 0.0, ry = 0.0, parallax = 0.0;
    void* ptr = matchFn_(handle_, current.handle_, &rx, &ry, &parallax);
    if (!ptr)
        return out;
    out.handle_ = ptr;
    out.destroy_ = matchDestroy_;
    out.verticalStepsFn_ = verticalStepsFn_;
    out.rotX_ = rx;
    out.rotY_ = ry;
    out.parallax_ = parallax;
    return out;
}

MinimapLocatorHandle::~MinimapLocatorHandle() { close(); }

MinimapLocatorHandle::MinimapLocatorHandle(MinimapLocatorHandle&& other) noexcept
    : handle_(std::exchange(other.handle_, nullptr)), destroy_(other.destroy_), resetFn_(other.resetFn_),
      locateFn_(other.locateFn_), areaId_(other.areaId_), rotationDeg_(other.rotationDeg_),
      position_(other.position_) {}

MinimapLocatorHandle& MinimapLocatorHandle::operator=(MinimapLocatorHandle&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, nullptr);
        destroy_ = other.destroy_;
        resetFn_ = other.resetFn_;
        locateFn_ = other.locateFn_;
        areaId_ = other.areaId_;
        rotationDeg_ = other.rotationDeg_;
        position_ = other.position_;
    }
    return *this;
}

void MinimapLocatorHandle::close() {
    if (handle_ && destroy_)
        destroy_(handle_);
    handle_ = nullptr;
}

void MinimapLocatorHandle::reset(map::XY world, bool clearScale) {
    position_ = world;
    if (handle_ && resetFn_)
        resetFn_(handle_, world.x, world.y, clearScale ? 1 : 0);
}

std::optional<map::XY> MinimapLocatorHandle::locate(const Image& frame, int radius) {
    if (!handle_ || !locateFn_ || !frame)
        return std::nullopt;
    double wx = 0.0, wz = 0.0;
    if (locateFn_(handle_, &frame, radius, &wx, &wz) == 1) {
        position_ = {wx, wz};
        return position_;
    }
    return std::nullopt;
}

RouteVision::~RouteVision() { close(); }

bool RouteVision::resolve(HMODULE module) {
    abi_ = getSym<decltype(abi_)>(module, "okap_route_abi");
    if (!abi_ || abi_() != 1)
        return false;
    minimapHeading_ = getSym<decltype(minimapHeading_)>(module, "okap_route_minimap_heading");
    locatorCreate_ = getSym<decltype(locatorCreate_)>(module, "okap_route_locator_create");
    locatorDestroy_ = getSym<decltype(locatorDestroy_)>(module, "okap_route_locator_destroy");
    locatorReset_ = getSym<decltype(locatorReset_)>(module, "okap_route_locator_reset");
    locatorLocate_ = getSym<decltype(locatorLocate_)>(module, "okap_route_locator_locate");
    sceneImage_ = getSym<decltype(sceneImage_)>(module, "okap_route_scene_image");
    sceneryCreate_ = getSym<decltype(sceneryCreate_)>(module, "okap_route_scenery_create");
    sceneryDestroy_ = getSym<decltype(sceneryDestroy_)>(module, "okap_route_scenery_destroy");
    sceneryMatch_ = getSym<decltype(sceneryMatch_)>(module, "okap_route_scenery_match");
    verticalSteps_ = getSym<decltype(verticalSteps_)>(module, "okap_route_match_vertical_steps");
    matchDestroy_ = getSym<decltype(matchDestroy_)>(module, "okap_route_match_destroy");
    return minimapHeading_ && locatorCreate_ && locatorDestroy_ && locatorReset_ && locatorLocate_ && sceneImage_ &&
           sceneryCreate_ && sceneryDestroy_ && sceneryMatch_ && verticalSteps_ && matchDestroy_;
}

bool RouteVision::open() {
    if (loaded_)
        return true;
    if (!mapsLease_.acquire(components::PackId::maps))
        return false;
    mapsRoot_ = components::installedRoot(components::PackId::maps);
    if (mapsRoot_.empty() || !visionModule_.load()) {
        close();
        return false;
    }
    auto resolveMem = [&] {
        abi_ = visionModule_.symbol<decltype(abi_)>("okap_route_abi");
        if (!abi_ || abi_() != 1)
            return false;
        minimapHeading_ = visionModule_.symbol<decltype(minimapHeading_)>("okap_route_minimap_heading");
        locatorCreate_ = visionModule_.symbol<decltype(locatorCreate_)>("okap_route_locator_create");
        locatorDestroy_ = visionModule_.symbol<decltype(locatorDestroy_)>("okap_route_locator_destroy");
        locatorReset_ = visionModule_.symbol<decltype(locatorReset_)>("okap_route_locator_reset");
        locatorLocate_ = visionModule_.symbol<decltype(locatorLocate_)>("okap_route_locator_locate");
        sceneImage_ = visionModule_.symbol<decltype(sceneImage_)>("okap_route_scene_image");
        sceneryCreate_ = visionModule_.symbol<decltype(sceneryCreate_)>("okap_route_scenery_create");
        sceneryDestroy_ = visionModule_.symbol<decltype(sceneryDestroy_)>("okap_route_scenery_destroy");
        sceneryMatch_ = visionModule_.symbol<decltype(sceneryMatch_)>("okap_route_scenery_match");
        verticalSteps_ = visionModule_.symbol<decltype(verticalSteps_)>("okap_route_match_vertical_steps");
        matchDestroy_ = visionModule_.symbol<decltype(matchDestroy_)>("okap_route_match_destroy");
        return minimapHeading_ && locatorCreate_ && locatorDestroy_ && locatorReset_ && locatorLocate_ && sceneImage_ &&
               sceneryCreate_ && sceneryDestroy_ && sceneryMatch_ && verticalSteps_ && matchDestroy_;
    };
    if (!resolveMem()) {
        close();
        return false;
    }
    loaded_ = true;
    return true;
}

bool RouteVision::open(const std::filesystem::path& dllPath, const std::filesystem::path& mapsRoot) {
    close();
    mapsRoot_ = mapsRoot;
    explicitModule_ = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!explicitModule_ || !resolve(explicitModule_)) {
        close();
        return false;
    }
    loaded_ = true;
    return true;
}

void RouteVision::close() {
    loaded_ = false;
    atlasCache_.clear();
    mapsRoot_.clear();
    visionModule_.reset();
    mapsLease_ = {};
    if (explicitModule_) {
        FreeLibrary(explicitModule_);
        explicitModule_ = nullptr;
    }
}

const RouteVision::AtlasGray* RouteVision::atlas(int areaId) {
    auto it = atlasCache_.find(areaId);
    if (it != atlasCache_.end())
        return &it->second;
    AtlasGray entry;
    if (!loadGrayscaleImageFile(mapsRoot_ / std::to_wstring(areaId) / L"reference.jpg", entry.pixels, entry.width,
                                entry.height) ||
        entry.pixels.empty())
        return nullptr;
    auto [inserted, _] = atlasCache_.emplace(areaId, std::move(entry));
    return &inserted->second;
}

std::optional<double> RouteVision::minimapHeading(const Image& frame, bool camera) const {
    if (!loaded_ || !frame)
        return std::nullopt;
    double heading = 0.0;
    if (minimapHeading_(&frame, camera ? 1 : 0, &heading) == 1)
        return heading;
    return std::nullopt;
}

MinimapLocatorHandle RouteVision::createLocator(const map::Area& area, map::XY origin) {
    MinimapLocatorHandle out;
    if (!loaded_)
        return out;
    const auto* ref = atlas(area.id);
    if (!ref)
        return out;
    void* ptr = locatorCreate_(ref->pixels.data(), ref->width, ref->height, area.width, area.height, area.sceneWidth,
                               area.offset.x, area.offset.y, area.rotation);
    if (!ptr)
        return out;
    locatorReset_(ptr, origin.x, origin.y, 1);
    out.handle_ = ptr;
    out.destroy_ = locatorDestroy_;
    out.resetFn_ = locatorReset_;
    out.locateFn_ = locatorLocate_;
    out.areaId_ = area.id;
    out.rotationDeg_ = area.rotation;
    out.position_ = origin;
    return out;
}

bool RouteVision::extractSceneGray(const Image& frame, std::vector<unsigned char>& gray480x270) const {
    if (!loaded_ || !frame)
        return false;
    gray480x270.resize(480 * 270);
    if (sceneImage_(&frame, gray480x270.data()) != 1) {
        gray480x270.clear();
        return false;
    }
    return true;
}

bool RouteVision::extractSceneJpeg(const Image& frame, std::vector<unsigned char>& jpeg) const {
    jpeg.clear();
    std::vector<unsigned char> gray;
    if (!extractSceneGray(frame, gray))
        return false;
    return encodeGrayscaleJpeg(gray.data(), 480, 270, 85, jpeg);
}

SceneryHandle RouteVision::createSceneryFromGray(const unsigned char* gray480x270) const {
    SceneryHandle out;
    if (!loaded_ || !gray480x270)
        return out;
    void* ptr = sceneryCreate_(gray480x270);
    if (!ptr)
        return out;
    out.handle_ = ptr;
    out.destroy_ = sceneryDestroy_;
    out.matchFn_ = sceneryMatch_;
    out.matchDestroy_ = matchDestroy_;
    out.verticalStepsFn_ = verticalSteps_;
    return out;
}

SceneryHandle RouteVision::createSceneryFromFrame(const Image& frame) const {
    std::vector<unsigned char> gray;
    if (!extractSceneGray(frame, gray))
        return {};
    return createSceneryFromGray(gray.data());
}

SceneryHandle RouteVision::decodeSceneryJpeg(const std::vector<unsigned char>& jpeg) const {
    if (!loaded_ || jpeg.empty())
        return {};
    std::vector<unsigned char> gray;
    int w = 0, h = 0;
    if (!decodeGrayscaleJpeg(jpeg.data(), jpeg.size(), gray, w, h) || w != 480 || h != 270 ||
        gray.size() != 480 * 270)
        return {};
    return createSceneryFromGray(gray.data());
}

} // namespace lite::route
