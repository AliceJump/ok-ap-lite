#pragma once

#include "runner.h"
#include "job_numbers.h"
#include "map/teleport.h"
#include "orders/task.h"
#include "../route/runtime_bridge.h"
#include "claim.h"
#include "commission.h"
#include "frame.h"
#include "diagnostics/tools.h"
#include "../device/tool_window.h"
#include "../capture.h"

namespace lite::daily {
// The controller owns physical key/button releases and passes their delivery
// result back before polling the task again. A job survives a foreground pause.
class Session {
public:
    explicit Session(int task) : job_(task) {}
    int job() const { return job_; }
    int runningSubtask() const { return job_==1 ? runner_.runningSubtask() : 0; }
    std::optional<notices::Round> nextFinishedRound() {
        if (job_ != 1) return {};
        auto round = runner_.completedRound(notifiedRounds_ + 1);
        if (round) ++notifiedRounds_;
        return round;
    }
    const std::wstring& reportIssue() const { return runner_.reportError(); }
    const device::InteractionTarget& interactionTarget() const { return interactionTarget_; }
    Tick advance(HWND target, Reader& screen, GameOcr& ocr, CollectionLanguage language, const diagnostics::Options& debug,
                 const DailyOptions& daily, const CommissionOptions& commission,
                 const ClaimOptions& claim, bool submitNormalOrders, AccountStore& accounts, std::uint64_t now);
    void configureRoute(route::RouteRequest request);
    void notifyRouteControl();
    bool isRecordingRoute() const;
    bool routeFinished() const;
    Tick advanceRoute(HWND owner, HWND target, ScreenReader& screen, GameKeys& keys, Gameplay& gameplay, GameOcr& ocr,
                      CollectionLanguage language, const TaskOptions& options, combat::CharacterLibrary& library,
                      std::uint64_t now);
    void suspendRoute(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, std::uint64_t now);
    void cancelRoute(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay);
    void acknowledge(bool sent);
    std::uint64_t activeTime(std::uint64_t now) {
        if (previous_ && !pendingSince_ && now >= *previous_) elapsed_ += now - *previous_;
        previous_=now;
        return elapsed_;
    }
    void suspend(std::uint64_t now) {
        activeTime(now);
        missingFrame();
        if(orders_) orders_->suspend();
        if(teleport_) teleport_->suspend();
        previous_.reset();
        pendingSince_.reset();
        waitingSince_.reset();
        bands_.hide();
        childCapture_.reset();
        interactionTarget_={};
    }
    void missingFrame() { home_.missingFrame(); runner_.missingFrame(); }
    void waitingForCapture(std::uint64_t now) {
        if (!waitingSince_) waitingSince_=now;
        if (now-*waitingSince_>=1000) missingFrame();
    }
    void cancel();
private:
    int job_{};
    unsigned notifiedRounds_{};
    std::optional<std::uint64_t> previous_, pendingSince_, waitingSince_;
    std::uint64_t elapsed_{};
    VisionModule vision_;
    Navigation navigation_;
    Home home_;
    Commission commission_;
    Claim claim_;
    DailyRunner runner_;
    std::unique_ptr<diagnostics::Run> diagnostic_;
    std::unique_ptr<orders::Task> orders_;
    std::unique_ptr<map::Teleport> teleport_;
    std::unique_ptr<route::RouteRunner> routeRunner_;
    std::optional<route::RouteRequest> pendingRoute_;
    std::unique_ptr<ScreenReader> childCapture_;
    device::InteractionTarget interactionTarget_;
    std::optional<std::uint64_t> interactionStarted_;
    diagnostics::BandOverlay bands_;
};
} // namespace lite::daily
