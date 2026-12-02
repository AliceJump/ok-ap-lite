#pragma once

#include "runner.h"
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
                 const ClaimOptions& claim, AccountStore& accounts, std::uint64_t now);
    void acknowledge(bool sent);
    std::uint64_t activeTime(std::uint64_t now) {
        if (previous_ && !pendingSince_ && now >= *previous_) elapsed_ += now - *previous_;
        previous_=now;
        return elapsed_;
    }
    void suspend(std::uint64_t now) {
        activeTime(now);
        previous_.reset();
        pendingSince_.reset();
        bands_.hide();
        childCapture_.reset();
        interactionTarget_={};
    }
    void cancel();
private:
    int job_{};
    unsigned notifiedRounds_{};
    std::optional<std::uint64_t> previous_, pendingSince_;
    std::uint64_t elapsed_{};
    VisionModule vision_;
    Navigation navigation_;
    Home home_;
    Commission commission_;
    Claim claim_;
    DailyRunner runner_;
    std::unique_ptr<diagnostics::Run> diagnostic_;
    std::unique_ptr<ScreenReader> childCapture_;
    device::InteractionTarget interactionTarget_;
    std::optional<std::uint64_t> interactionStarted_;
    diagnostics::BandOverlay bands_;
};
} // namespace lite::daily
