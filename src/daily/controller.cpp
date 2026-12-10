#include "controller.h"
#include "realtime/wake.h"
#include <algorithm>

namespace lite::daily {
namespace {
struct WindowGesture final : GesturePort {
    GameKeys& keys;
    ScreenReader& screen;
    WindowGesture(GameKeys& k,ScreenReader& s) : keys(k),screen(s) {}
    bool current() const override { return screen.stillCurrent(); }
    bool move(Point p) override { return screen.moveCursor(p); }
    bool left(bool down) override { return keys.setTaskKey(VK_LBUTTON,down); }
    bool alt(bool down) override { return keys.setTaskKey(VK_LMENU,down); }
    bool altHeld() const override { return (GetAsyncKeyState(VK_MENU)&0x8000)!=0; }
    bool click(Point p) override { return screen.press(p)==ClickResult::posted; }
    bool releaseClick() override { return screen.releaseButton()==ClickResult::posted; }
    void restoreCursor() override { screen.finishCursorMove(); }
};
}
void Controller::start(int task) {
    session_=std::make_unique<Session>(task);
    status_=L"ok-ap · 等待日常任务";
    next_=0;
}

void Controller::startRoute(route::RouteRequest request) {
    session_ = std::make_unique<Session>(jobs::runRoute);
    session_->configureRoute(std::move(request));
    status_ = L"ok-ap · 等待路线任务";
    next_ = 0;
}

void Controller::startPatrol(route::RouteRequest request) {
    session_ = std::make_unique<Session>(jobs::runPatrol);
    session_->configureRoute(std::move(request));
    status_ = L"ok-ap · 等待巡游任务";
    next_ = 0;
}

bool Controller::pollBackgroundRouteFinish() {
    return session_ && (session_->job() == jobs::runRoute || session_->job() == jobs::runPatrol) &&
           session_->routeFinished();
}

void Controller::suspend(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, GameOcr& ocr) {
    if (!session_) return;
    if (gesture_.active()) {
        WindowGesture port(keys,screen);
        gesture_.cancel(port);
    }
    if (held_) keys.setTaskKey(held_,false);
    if (clicked_) {
        const auto release=screen.releaseButton();
        if (confirmOnRelease_ && (session_->job()==jobs::home || session_->job()==jobs::homeMill || session_->runningSubtask()==jobs::home))
            session_->acknowledge(release==ClickResult::posted);
    }
    screen.finishCursorMove();
    gameplay.reset(keys);
    keys.setExclusive(false);
    ocr.cancel();
    if (session_->job() == jobs::runRoute || session_->job() == jobs::runPatrol)
        session_->suspendRoute(keys, screen, gameplay, realtime::nowMs());
    else
        session_->suspend(realtime::nowMs());
    held_=0;
    clicked_=confirmOnRelease_=false;
    fight_.clear();
    releaseAt_=restoreAt_=next_=0;
}
void Controller::stop(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, GameOcr& ocr) {
    suspend(keys,screen,gameplay,ocr);
    if (session_) {
        if (session_->job() == jobs::runRoute || session_->job() == jobs::runPatrol)
            session_->cancelRoute(keys, screen, gameplay);
        else
            session_->cancel();
    }
    session_.reset();
    status_.clear();
}

unsigned Controller::releaseDue(GameKeys& keys,ScreenReader& screen,std::uint64_t now) {
    if (gesture_.active()) {
        WindowGesture port(keys,screen);
        const auto update=gesture_.advance(port,now);
        if(update.delivered && session_)session_->acknowledge(*update.delivered);
        if(update.waitMs)return update.waitMs;
    }
    if(releaseAt_) {
        if(now<releaseAt_) return static_cast<unsigned>(releaseAt_-now);
        if(held_) keys.setTaskKey(held_,false);
        if(clicked_) {
            const auto release=screen.releaseButton();
            if(confirmOnRelease_ && session_)session_->acknowledge(release==ClickResult::posted);
            confirmOnRelease_=false;
            restoreAt_=now+100;
        }
        held_=0; clicked_=false; releaseAt_=0;
    }
    if(restoreAt_) {
        if(now<restoreAt_) return static_cast<unsigned>(restoreAt_-now);
        screen.finishCursorMove(); restoreAt_=0;
    }
    return 0;
}

ControllerTick Controller::advance(HWND owner, HWND game, ScreenReader& screen, GameKeys& keys, Gameplay& gameplay, GameOcr& ocr,
                                  CollectionLanguage language, const TaskOptions& options, AccountStore& accounts,
                                  combat::CharacterLibrary& library, std::uint64_t now) {
    round_.reset();
    reportIssue_.clear();
    auto wait=[&](std::uint64_t at) -> ControllerTick {
        const auto end=realtime::nowMs();
        return {static_cast<unsigned>(std::clamp<std::uint64_t>(at>end ? at-end : 1,1,250))};
    };
    if (!session_) return {250,true};
    keys.setExclusive(true);
    if(const auto delay=releaseDue(keys,screen,now)) return {std::min(delay,250u)};
    const wchar_t* fightError{};
    const auto delegated=fight_.poll(session_->activeTime(now), [&] {
        TaskSwitches battle{};
        battle.combat=true;
        const auto step=gameplay.step(owner,screen,keys,battle,options,&library,now);
        if(step.error)fightError=step.error;
        return step;
    }, [&] {
        gameplay.reset(keys);
        keys.setExclusive(true);
    });
    if(fightError) {
        status_=std::wstring(L"ok-ap · ")+fightError;
        suspend(keys,screen,gameplay,ocr);
        session_->cancel();
        session_.reset();
        return {250,true,true};
    }
    if(delegated) return {*delegated};
    if (now<next_) return wait(next_);
    const auto tick = (session_->job() == jobs::runRoute || session_->job() == jobs::runPatrol)
        ? session_->advanceRoute(owner, game, screen, keys, gameplay, ocr, language, options, library, now)
        : session_->advance(game,screen,ocr,language,options.daily,options.commission,options.claim,options.submitNormalOrders,accounts,now,options.home,options.homeMill);
    round_ = session_->nextFinishedRound();
    if (session_->job() == 1 && tick.status != Status::running) reportIssue_ = session_->reportIssue();
    if (tick.detail && *tick.detail) status_=std::wstring(L"ok-ap · ")+tick.detail;
    if (tick.status!=Status::running) {
        suspend(keys,screen,gameplay,ocr);
        if (tick.status==Status::failed) session_->cancel();
        session_.reset();
        return {250,true,tick.status==Status::failed};
    }
    next_=realtime::nowMs()+tick.nextMs;
    const auto& a=tick.action;
    if (a.kind==Action::Kind::none) return wait(next_);
    bool sent=false;
    if (screen.stillCurrent()) switch (a.kind) {
        case Action::Kind::key:
            held_=static_cast<WORD>(a.value);
            sent=keys.setTaskKey(held_,true);
            if (!sent) held_=0;
            break;
        case Action::Kind::click:
            clicked_=sent=screen.press(a.position)==ClickResult::posted;
            break;
        case Action::Kind::drag: case Action::Kind::altClick: {
            WindowGesture port(keys,screen);
            if(gesture_.start(a,port,realtime::nowMs()))return {20};
            break;
        }
        case Action::Kind::scroll: sent=screen.scroll(a.position,a.value); break;
        case Action::Kind::fight: fight_.begin(a.activeDeadline); sent=fight_.active(); break;
        default: break;
    }
    confirmOnRelease_=clicked_ && (session_->job()==jobs::homeOrders || session_->job()==jobs::runRoute ||
        session_->job()==jobs::runPatrol || session_->job()==jobs::home || session_->job()==jobs::homeMill ||
        session_->runningSubtask()==jobs::home);
    if (!confirmOnRelease_) session_->acknowledge(sent);
    if (held_ || clicked_) { releaseAt_=realtime::nowMs()+a.holdMs; return wait(releaseAt_); }
    return fight_.active() ? ControllerTick{1} : wait(next_);
}
} // namespace lite::daily
