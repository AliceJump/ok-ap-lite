#pragma once

#include "engine.h"
#include "../patrol/progress.h"
#include "../patrol/store.h"
#include "../components/manager.h"
#include "../daily/navigation.h"
#include "../gameplay.h"
#include "../game_keys.h"
#include "../capture.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lite::route {

struct VerifiedMapAssets {
    components::Lease lease;
    std::vector<HANDLE> pins;
    std::filesystem::path root;
    map::Catalog catalog;

    VerifiedMapAssets() = default;
    ~VerifiedMapAssets();
    VerifiedMapAssets(const VerifiedMapAssets&) = delete;
    VerifiedMapAssets& operator=(const VerifiedMapAssets&) = delete;
    bool open(bool requireVisionAssets = true);
};

struct RouteRequest {
    enum class Mode {
        queue,
        singleRoute,
        createRoute,
        editSegment,
        previewSegment,
        patrolQueue,
        patrolSingle,
        patrolCapturePoint,
    };

    Mode mode = Mode::queue;
    std::filesystem::path routesRoot;
    std::vector<std::wstring> queue;
    bool repeat{};
    std::wstring routeKey;
    std::wstring newName;
    std::wstring newType = std::wstring(kRouteTypeWalk);
    std::size_t subrouteIndex{};
    std::size_t segmentIndex{};
    int patrolAreaId{};
    std::shared_ptr<RecordingControl> control;
    std::function<void(std::wstring_view phase, std::wstring_view text)> onState;
    std::function<void(const RouteResult&, const std::optional<Route>&)> onFinished;
    std::function<void(const patrol::PatrolProgress&)> onPatrolProgress;
    std::function<void(std::optional<patrol::PatrolPoint>, std::wstring)> onPatrolCaptured;
};

std::filesystem::path defaultRoutesRoot();

class RouteRunner {
  public:
    RouteRunner();
    ~RouteRunner();
    RouteRunner(const RouteRunner&) = delete;
    RouteRunner& operator=(const RouteRunner&) = delete;

    void start(RouteRequest request);
    void notifyControl();
    bool isRecording() const;
    bool isFinished() const;
    std::wstring statusSnapshot() const;
    const RouteResult& result() const;

    daily::Tick step(HWND game, daily::Frame& frame, daily::Navigation& nav, GameKeys& keys, ScreenReader& screen,
                     Gameplay& gameplay, HWND owner, const TaskOptions& options, combat::CharacterLibrary& library,
                     std::uint64_t nowMs, std::uint64_t activeMs);
    void acknowledge(bool sent);
    void suspend(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay);
    void cancel(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lite::route
