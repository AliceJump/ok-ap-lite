#pragma once
#include "../collection/ocr.h"
#include "../game_screenshot.h"

namespace lite::base {
// The four starter tasks have no delegated battle, minigame or one-time session.
// Their keyboard/mouse releases still go through the host's normal GameKeys/ScreenReader.
struct IdlePlayback {
    bool preciseTiming() const { return false; }
    template<class... T> unsigned pendingFrame(T&&...) const { return 25; }
    template<class T> void reset(T&) {}
    void clickPosted(std::uint64_t) {}
    std::vector<ScreenshotBox> screenshotBoxes() const { return {}; }
};
struct IdleJobs {
    int job() const { return 0; }
    const std::wstring& status() const { static const std::wstring empty; return empty; }
    template<class... T> void suspend(T&&...) {}
    template<class... T> void stop(T&&...) {}
    template<class... T> unsigned releaseDue(T&&...) const { return 0; }
};
struct IconOnlyCollection final : CollectionRecognizer {
    // Name-dependent collection is routed to the verified runtime before it starts.
    OcrResult read(Image, CollectionLanguage, double) override { return {}; }
    void cancel() {}
};
} // namespace lite::base
