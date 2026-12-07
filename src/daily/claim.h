#pragma once
#include "navigation.h"
#include "options.h"

namespace lite::daily {
class Claim {
  public:
    Tick step(Frame& frame, Navigation& nav, const ClaimOptions& options, std::uint64_t now);
    // Required after each proposed action. Only a delivered card click authorizes examining the detail panel.
    void acknowledge(bool sent);
    void reset() { *this = {}; }
    bool mailUnconfirmed() const { return mailUnconfirmed_; }

  private:
    enum class Phase {
        mailPage,
        mail,
        deleteMail,
        shopPage,
        shopTab,
        shopCard,
        shopConfirm,
        shopStable,
        activityPage,
        dailyTab,
        dailyRewards,
        weeklyTab,
        weeklyRewards,
        passPage,
        passTaskTab,
        passTasks,
        passRewardTab,
        passRewards,
        exit,
        done,
        failed
    };
    enum class Pending { none, tab, card, confirm };
    Phase phase_ = Phase::mailPage;
    Pending pending_ = Pending::none;
    std::uint64_t deadline_{}, stable_{}, next_{}, pendingTime_{}, recoverAt_{}, lastStepAt_{};
    std::optional<std::uint64_t> stableSince_;
    bool confirmed_{}, mailUnconfirmed_{}, sentBack_{};
    int direction_ = -5, clickedX_ = -1, pendingX_{};
    std::optional<std::uint64_t> lastHash_;
    const wchar_t* error_ = nullptr;
    void enter(Phase next, std::uint64_t now, unsigned timeout = 10000);
    void enterShopReturn(std::uint64_t now, unsigned recoverAfterMs);
    Tick wait(std::uint64_t now, unsigned ms, Action action = {}, const wchar_t* detail = L"");
    Tick fail(const wchar_t* detail);
};
} // namespace lite::daily
