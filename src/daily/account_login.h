#pragma once
#include "navigation.h"

namespace lite::daily {
class AccountLogin {
  public:
    void start(std::wstring username, std::uint64_t now);
    Tick step(Frame& frame, std::uint64_t now);
    void acknowledge(bool sent);

  private:
    enum class Phase { locate, settings, exitPrompt, records, choose, verify, world, done, failed };
    Phase phase_ = Phase::locate, pending_ = Phase::locate;
    std::wstring username_;
    std::uint64_t deadline_{}, next_{};
    bool needAck_{}, openedMore_{}, openedSettings_{}, openedAccount_{}, returnedTitle_{};
    enum class Acknowledged { none, more, settings, account, title };
    Acknowledged hint_ = Acknowledged::none;
    const wchar_t* reason_ = nullptr;
    Tick send(Action action, Phase next, std::uint64_t now, unsigned delay = 400);
    Tick fail(const wchar_t* why);
};
} // namespace lite::daily
