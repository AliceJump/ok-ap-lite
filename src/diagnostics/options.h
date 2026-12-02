#pragma once
#include "daily/runtime.h"
#include "job_numbers.h"
#include "waypoint_catalog.h"
#include "treasure.h"
namespace lite::diagnostics {
enum class Tool { screenshot = jobs::screenshot, interaction = jobs::interaction, bands = jobs::bands, navigation = jobs::navigation };
enum class Method { post, foregroundPost, pynput, pydirect, altClick };
struct Options {
    unsigned screenshotDelayMs = 500;
    Method method = Method::post;
    unsigned bandDurationMs = 20000, bandIntervalMs = 200;
    TreasureBandThresholds bandThresholds{};
    bool showRejected = true, autoOverlay = true, saveBands = false;
    daily::Page target = daily::Page::home;
    std::wstring teleportPoint = waypoints::destinations[0].key;
    unsigned timeoutMs = 30000, settleMs = 1000;
};
} // namespace lite::diagnostics
