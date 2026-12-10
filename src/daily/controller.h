#pragma once

#include "session.h"
#include "fight.h"
#include "gesture.h"
#include "gameplay.h"

namespace lite::daily {
struct ControllerTick { unsigned nextMs; bool finished{}, failed{}; };
class Controller {
public:
    int job() const { return session_ ? session_->job() : 0; }
    int runningSubtask() const { return session_ ? session_->runningSubtask() : 0; }
    void start(int task);
    void startRoute(route::RouteRequest request);
    void startPatrol(route::RouteRequest request);
    void notifyRouteControl() { if (session_) session_->notifyRouteControl(); }
    bool isRecordingRoute() const { return session_ && session_->isRecordingRoute(); }
    bool pollBackgroundRouteFinish();
    void waitingForCapture(std::uint64_t now) { if(session_)session_->waitingForCapture(now); }
    void stop(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, GameOcr& ocr);
    void suspend(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, GameOcr& ocr);
    unsigned releaseDue(GameKeys& keys, ScreenReader& screen, std::uint64_t now);
    ControllerTick advance(HWND owner, HWND game, ScreenReader& screen, GameKeys& keys, Gameplay& gameplay, GameOcr& ocr,
                           CollectionLanguage language, const TaskOptions& options, AccountStore& accounts,
                           combat::CharacterLibrary& library, std::uint64_t now);
    const std::wstring& status() const { return status_; }
    void clearStatus() { status_.clear(); }
    const std::optional<notices::Round>& roundNotice() const { return round_; }
    const std::wstring& reportIssue() const { return reportIssue_; }
private:
    std::unique_ptr<Session> session_;
    std::wstring status_;
    std::optional<notices::Round> round_;
    std::wstring reportIssue_;
    WORD held_{};
    std::uint64_t releaseAt_{}, restoreAt_{}, next_{};
    bool clicked_{}, confirmOnRelease_{};
    DelegatedFight fight_;
    Gesture gesture_;
};
} // namespace lite::daily
