#pragma once
#include "daily/runtime.h"
#include "treasure.h"
namespace lite::diagnostics {
enum class Tool { screenshot = 5, interaction = 6, bands = 7, navigation = 8 };
enum class Method { post, foregroundPost, pynput, pydirect, altClick };
struct Options {
    unsigned screenshotDelayMs = 500;
    Method method = Method::post;
    unsigned bandDurationMs = 20000, bandIntervalMs = 200;
    TreasureBandThresholds bandThresholds{};
    bool showRejected = true, autoOverlay = true, saveBands = false;
    daily::Page target = daily::Page::home;
    unsigned timeoutMs = 30000, settleMs = 1000;
};
} // namespace lite::diagnostics
