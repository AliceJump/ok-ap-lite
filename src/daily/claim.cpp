#include "claim.h"
#include "perceptual_hash.h"
#include "../text_button.h"

namespace lite::daily {
namespace {
const Rect shopBar = relative(.332, .113, .995, .162);
const Rect cardBox = relative(.515, .343, .608, .375), confirmBox = relative(.524, .606, .718, .647);
const Rect taskClaim = relative(.89, .14, .92, .83), activityMark = relative(.4224, .8843, .8802, .9148);
const Rect passTaskTab = relative(.5437, .9519, .5792, .9898),
           passRewardTab = relative(.3776, .9528, .4078, .9907);
const Point safe = center(relative(.4786, .8722, .5245, .9120));
constexpr auto freeButton = goldTextButton(.12, .88, 3.0);
bool rewardPopup(Frame& frame) { return frame.find("claim_popup", {}, Filter::color, .97).has_value(); }
bool isEmptyMailbox(Frame& frame) {
    // An empty inbox shows the grey envelope hint and a uniform pale footer; missing buttons alone can mean loading.
    if (!frame.find("mail_all_icon", {}, Filter::white))
        return false;
    const Image hint = frame.pixels().read(relative(.25, .45, .38, .52));
    const Image footer = frame.pixels().read(relative(.21, .74, .42, .78));
    if (!hint || !footer || hint.rect.w <= 0 || hint.rect.h <= 0 || footer.rect.w <= 0 || footer.rect.h <= 0)
        return false;
    auto gray = [](unsigned p) -> int {
        const int b = static_cast<int>(p & 255u), g = static_cast<int>((p >> 8) & 255u), r = static_cast<int>((p >> 16) & 255u);
        return (4899 * r + 9617 * g + 1868 * b + 8192) >> 14;
    };
    std::size_t darkHint = 0, hintTotal = static_cast<std::size_t>(hint.rect.w) * hint.rect.h;
    for (int y = 0; y < hint.rect.h; ++y)
        for (int x = 0; x < hint.rect.w; ++x)
            darkHint += gray(hint.pixels[static_cast<std::size_t>(y) * hint.stride + x]) < 170;
    const double hintInkRatio = static_cast<double>(darkHint) / static_cast<double>(hintTotal);
    if (!(hintInkRatio > 0.01 && hintInkRatio < 0.30))
        return false;
    std::size_t lightFooter = 0, footerTotal = static_cast<std::size_t>(footer.rect.w) * footer.rect.h;
    for (int y = 0; y < footer.rect.h; ++y)
        for (int x = 0; x < footer.rect.w; ++x)
            lightFooter += gray(footer.pixels[static_cast<std::size_t>(y) * footer.stride + x]) > 190;
    return static_cast<double>(lightFooter) / static_cast<double>(footerTotal) > 0.98;
}
std::pair<std::optional<Rect>, bool> limited(Frame& frame) {
    auto tab = frame.find("shop_limited_tab_icon", shopBar, Filter::gray, .73);
    if (!tab || tab->w <= 0 || tab->h <= 0)
        return {};
    const int x = std::max(0, tab->x), y = tab->y + tab->h;
    if (x >= 1920 || y < 0 || y >= 1080)
        return {tab, false};
    const Rect marker{x, y, std::min(1920 - x, 3 * tab->w), std::min(1080 - y, tab->h)};
    return {tab, frame.find("shop_click_2_check", marker, Filter::color, .80).has_value()};
}
} // namespace
void Claim::enter(Phase p, std::uint64_t now, unsigned timeout) {
    phase_ = p;
    deadline_ = now + timeout;
    stable_ = now;
    confirmed_ = false;
    pending_ = Pending::none;
}
void Claim::enterShopReturn(std::uint64_t now, unsigned recoverAfterMs) {
    phase_ = Phase::shopStable;
    recoverAt_ = now + recoverAfterMs;
    deadline_ = now + recoverAfterMs + 10000;
    lastStepAt_ = now;
    stableSince_.reset();
    sentBack_ = false;
    pending_ = Pending::none;
}
Tick Claim::wait(std::uint64_t now, unsigned ms, Action action, const wchar_t* detail) {
    next_ = now + ms;
    return {Status::running, action, ms, detail};
}
Tick Claim::fail(const wchar_t* why) {
    phase_ = Phase::failed;
    error_ = why;
    return {Status::failed, {}, 0, why};
}
void Claim::acknowledge(bool sent) {
    const auto p = pending_;
    pending_ = Pending::none;
    if (!sent)
        return;
    if (p == Pending::tab)
        clickedX_ = pendingX_;
    if (p == Pending::card)
        enter(Phase::shopConfirm, pendingTime_, 5000);
    if (p == Pending::confirm)
        enterShopReturn(pendingTime_, 10000);
}
Tick Claim::step(Frame& f, Navigation& nav, const ClaimOptions& options, std::uint64_t now) {
    if (phase_ == Phase::failed)
        return {Status::failed, {}, 0, error_};
    if (phase_ == Phase::done)
        return {Status::done, {}, 0, L"每日收菜已完成"};
    if (now < next_)
        return {Status::running, {}, static_cast<unsigned>(next_ - now), L""};
    acknowledge(false); // a missing dispatch receipt never authorizes a purchase/detail transition
    auto navigate = [&](Page page, Phase next, unsigned timeout = 10000) -> std::optional<Tick> {
        const auto t = nav.go(f, page, now);
        if (t.status == Status::failed)
            return fail(t.detail);
        if (t.status != Status::done)
            return t;
        nav.reset();
        enter(next, now, timeout);
        return {};
    };
    auto click = [&](Point point, unsigned settle = 100, const wchar_t* label = L"") {
        return wait(now, settle, Action::click(point), label);
    };
    auto nextShopDirection = [&] {
        if (direction_ > 0)
            enter(Phase::activityPage, now);
        else {
            direction_ = 5;
            clickedX_ = -1;
            lastHash_.reset();
            deadline_ = now + 10000;
        }
    };
    for (;;) {
        switch (phase_) {
        case Phase::mailPage:
            if (auto t = navigate(Page::mail, Phase::mail, 5000))
                return *t;
            break;
        case Phase::mail: {
            if (now >= deadline_) {
                mailUnconfirmed_ = !confirmed_;
                enter(options.deleteReadMail ? Phase::deleteMail : Phase::shopPage, now);
                if (mailUnconfirmed_)
                    return wait(now, 0, {}, L"邮件领取未确认，继续后续任务");
                break;
            }
            if (f.find("mail_claimed_popup")) {
                confirmed_ = true;
                return wait(now, 100);
            }
            if (auto all = f.find("mail_button_claim_all", {}, Filter::white)) {
                if (confirmed_) {
                    enter(options.deleteReadMail ? Phase::deleteMail : Phase::shopPage, now);
                    break;
                }
                return click(center(*all), 1000, L"领取邮件");
            }
            if (isEmptyMailbox(f)) {
                enter(Phase::shopPage, now);
                break;
            }
            if (auto confirm = f.find("confirm_button_3")) {
                confirmed_ = true;
                return click(center(*confirm));
            }
            if (rewardPopup(f)) {
                confirmed_ = true;
                return click(safe);
            }
            return wait(now, 100);
        }
        case Phase::deleteMail: {
            if (now >= deadline_)
                return fail(L"等待删除已读邮件超时");
            if (f.find("mail_button_claim_all", {}, Filter::white)) {
                if (confirmed_) {
                    enter(Phase::shopPage, now);
                    break;
                }
                return click(center(relative(.2401, .7546, .2484, .7750)), 100, L"删除已读邮件");
            }
            if (isEmptyMailbox(f)) {
                enter(Phase::shopPage, now);
                break;
            }
            if (auto confirm = f.find("confirm_button_3", relative(.55, .58, .65, .66))) {
                confirmed_ = true;
                return click(center(*confirm));
            }
            return wait(now, 100);
        }
        case Phase::shopPage:
            if (auto t = navigate(Page::shop, Phase::shopTab))
                return *t;
            direction_ = -5;
            lastHash_.reset();
            clickedX_ = -1;
            break;
        case Phase::shopTab: {
            if (now >= deadline_) {
                nextShopDirection();
                break;
            }
            if (!f.find("shop_check"))
                return wait(now, 100);
            if (!f.find("shop_click_1_check", relative(.05, .93, .5, .99)))
                return click(center(relative(.3625, .9435, .3802, .9685)), 300);
            const auto [tab, selected] = limited(f);
            if (selected) {
                enter(Phase::shopCard, now + 500, 2000);
                return wait(now, 500);
            }
            if (tab && (clickedX_ < 0 || std::abs(tab->x - clickedX_) > tab->w / 2)) {
                pending_ = Pending::tab;
                pendingX_ = tab->x;
                return click(center(*tab), 400, L"切换到限时珍藏");
            }
            const auto hash = perceptualHash(f.pixels(), shopBar);
            if (lastHash_ && hash) {
                const auto delta = *hash ^ *lastHash_;
                if (!(delta & (delta - 1))) {
                    nextShopDirection();
                    break;
                }
            }
            lastHash_ = hash;
            return wait(now, 300, Action::scroll(center(shopBar), direction_), L"查找限时珍藏");
        }
        case Phase::shopCard: {
            if (now >= deadline_) {
                enter(Phase::activityPage, now);
                break;
            }
            if (limited(f).second)
                if (auto p = findTextButton(f.pixels(), cardBox, freeButton)) {
                    pending_ = Pending::card;
                    pendingTime_ = now;
                    return click(*p, 100, L"打开免费惊喜盒子");
                }
            return wait(now, 100);
        }
        case Phase::shopConfirm: {
            if (now >= deadline_) {
                enterShopReturn(now, 0);
                break;
            }
            if (rewardPopup(f)) {
                enterShopReturn(now, 10000);
                return click(safe);
            }
            if (!f.find("shop_check"))
                if (auto p = findTextButton(f.pixels(), confirmBox, freeButton)) {
                    pending_ = Pending::confirm;
                    pendingTime_ = now;
                    return click(*p, 100, L"领取免费惊喜盒子");
                }
            return wait(now, 100);
        }
        case Phase::shopStable: {
            if (f.loading()) {
                const auto dt = now > lastStepAt_ ? (now - lastStepAt_) : 0;
                deadline_ += dt;
                recoverAt_ += dt;
                lastStepAt_ = now;
                stableSince_.reset();
                return wait(now, 100);
            }
            lastStepAt_ = now;
            if (now >= deadline_)
                return fail(L"等待商店恢复超时");
            if (rewardPopup(f)) {
                stableSince_.reset();
                recoverAt_ = std::max(recoverAt_, now + 1000);
                return click(safe);
            }
            if (Navigation::visible(f, Page::shop)) {
                if (!stableSince_)
                    stableSince_ = now;
                else if (now - *stableSince_ >= 1000) {
                    enter(Phase::activityPage, now);
                    break;
                }
                return wait(now, 100);
            }
            stableSince_.reset();
            if (Navigation::visible(f, Page::main)) {
                enter(Phase::activityPage, now);
                break;
            }
            if (!sentBack_ && now >= recoverAt_) {
                sentBack_ = true;
                return wait(now, 100, Action::key(27), L"商店领取未确认完成，尝试按 Esc 返回");
            }
            return wait(now, 100);
        }
        case Phase::activityPage:
            if (auto t = navigate(Page::activity, Phase::dailyTab))
                return *t;
            break;
        case Phase::dailyTab:
        case Phase::weeklyTab: {
            const bool day = phase_ == Phase::dailyTab;
            if (now >= deadline_)
                return fail(day ? L"等待日常活跃页签超时" : L"等待周常活跃页签超时");
            if (f.find(day ? "active_daily_check" : "active_weekly_check", {}, Filter::inverseWhite)) {
                enter(day ? Phase::dailyRewards : Phase::weeklyRewards, now);
                break;
            }
            if (!Navigation::visible(f, Page::activity))
                return wait(now, 100);
            return click(center(day ? relative(.4104, .0296, .45, .0537) : relative(.5500, .0315, .5891, .0537)));
        }
        case Phase::dailyRewards:
        case Phase::weeklyRewards: {
            const bool day = phase_ == Phase::dailyRewards;
            if (now >= deadline_)
                return fail(day ? L"领取日常活跃超时" : L"领取周常活跃超时");
            const char* tab = day ? "active_daily_check" : "active_weekly_check";
            const char* mark = day ? "active_daily_exclamation_mark" : "active_weekly_exclamation_mark";
            auto box = f.find(day ? "active_daily_claim_task" : "active_weekly_claim_task", taskClaim);
            if (!box)
                box = f.find(mark, activityMark, Filter::red);
            if (box) {
                stable_ = now;
                return click(center(*box));
            }
            if (rewardPopup(f)) {
                stable_ = now;
                return click(safe);
            }
            if (f.find(tab) && !f.find(mark, {}, Filter::red)) {
                if (now - stable_ >= 1000) {
                    enter(day ? Phase::weeklyTab : Phase::passPage, now);
                    break;
                }
            } else
                stable_ = now;
            return wait(now, 100);
        }
        case Phase::passPage:
            if (auto t = navigate(Page::pass, Phase::passTaskTab))
                return *t;
            break;
        case Phase::passTaskTab:
        case Phase::passRewardTab: {
            const bool tasks = phase_ == Phase::passTaskTab;
            if (now >= deadline_)
                return fail(L"等待大月卡页签超时");
            if (f.find(tasks ? "big_month_card_task_check" : "big_month_card_reward_check",
                       tasks ? passTaskTab : passRewardTab)) {
                enter(tasks ? Phase::passTasks : Phase::passRewards, now);
                break;
            }
            if (!Navigation::visible(f, Page::pass))
                return wait(now, 100);
            return click(
                center(tasks ? relative(.6089, .9611, .6219, .9815) : relative(.4375, .9611, .45, .9815)));
        }
        case Phase::passTasks:
        case Phase::passRewards: {
            const bool tasks = phase_ == Phase::passTasks;
            if (now >= deadline_)
                return fail(L"领取大月卡超时");
            auto all = f.find("big_month_card_button_claim_all", relative(.85, .75, .99, .83));
            if (all && f.find("active_daily_exclamation_mark", relative(.94, .75, .99, .80), Filter::red)) {
                stable_ = now;
                return click(center(*all));
            }
            if (tasks ? f.find("big_month_card_levelup_popup").has_value() : rewardPopup(f)) {
                stable_ = now;
                return click(safe);
            }
            if (now - stable_ >= 1000 &&
                f.find(tasks ? "big_month_card_task_check" : "big_month_card_reward_check",
                       tasks ? passTaskTab : passRewardTab)) {
                enter(tasks ? Phase::passRewardTab : Phase::exit, now);
                break;
            }
            return wait(now, 100);
        }
        case Phase::exit:
            if (auto t = navigate(Page::main, Phase::done))
                return *t;
            return {Status::done, {}, 0, L"每日收菜已完成"};
        case Phase::done:
            return {Status::done, {}, 0, L"每日收菜已完成"};
        case Phase::failed:
            return {Status::failed, {}, 0, error_};
        }
    }
}
} // namespace lite::daily
