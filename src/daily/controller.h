#pragma once

#include "session.h"
#include "fight.h"
#include "gameplay.h"

namespace lite::daily {
struct ControllerTick { unsigned nextMs; bool finished{}, failed{}; };
class Controller {
public:
    int job() const { return session_ ? session_->job() : 0; }
    void start(int task);
    void stop(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, GameOcr& ocr);
    void suspend(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, GameOcr& ocr);
    unsigned releaseDue(GameKeys& keys, ScreenReader& screen, std::uint64_t now);
    ControllerTick advance(HWND owner, HWND game, ScreenReader& screen, GameKeys& keys, Gameplay& gameplay, GameOcr& ocr,
                           CollectionLanguage language, const TaskOptions& options, AccountStore& accounts,
                           combat::CharacterLibrary& library, std::uint64_t now);
    const std::wstring& status() const { return status_; }
private:
    std::unique_ptr<Session> session_;
    std::wstring status_;
    WORD held_{};
    std::uint64_t releaseAt_{}, restoreAt_{}, next_{};
    bool clicked_{};
    DelegatedFight fight_;
};
} // namespace lite::daily
