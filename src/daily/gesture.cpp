#include "gesture.h"
#include <algorithm>
#include <cmath>

namespace lite::daily {
namespace {
bool inFrame(Point p) { return p.x>=0 && p.x<1920 && p.y>=0 && p.y<1080; }
}
bool Gesture::start(const Action& action,GesturePort& port,std::uint64_t now) {
    if (active() || !port.current() || !inFrame(action.position)) return false;
    if (action.kind==Action::Kind::drag) {
        if (!action.holdMs || !inFrame(action.end) || !port.move(action.position)) return false;
        phase_=Phase::positioned;
        due_=now+150;
    } else if (action.kind==Action::Kind::altClick) {
        if (!port.altHeld()) {
            if (!port.alt(true)) return false;
            alt_=true;
        }
        phase_=Phase::altLead;
        due_=now+500;
    } else return false;
    action_=action;
    return true;
}

void Gesture::cancel(GesturePort& port) {
    if (!active()) return;
    if (click_) port.releaseClick();
    if (left_) port.left(false);
    if (alt_) port.alt(false);
    port.restoreCursor();
    phase_=Phase::idle;
    left_=alt_=click_=false;
}

GestureUpdate Gesture::advance(GesturePort& port,std::uint64_t now) {
    if (!active()) return {};
    auto end=[&](bool delivered) -> GestureUpdate { cancel(port); return {0,delivered}; };
    if (!port.current()) return end(false);
    if (now<due_) return {static_cast<unsigned>(std::min<std::uint64_t>(due_-now,50)),{}};
    switch (phase_) {
    case Phase::positioned:
        if (!port.move(action_.position) || !port.left(true)) return end(false);
        left_=true;
        phase_=Phase::held;
        due_=now+150;
        break;
    case Phase::held:
        motionStart_=now;
        phase_=Phase::moving;
        [[fallthrough]];
    case Phase::moving: {
        const auto elapsed=std::min<std::uint64_t>(now-motionStart_,action_.holdMs);
        auto coordinate=[&](int first,int last) {
            return first+static_cast<int>(std::lround(double(last-first)*elapsed/action_.holdMs));
        };
        if (!port.move({coordinate(action_.position.x,action_.end.x),coordinate(action_.position.y,action_.end.y)}))
            return end(false);
        if (elapsed==action_.holdMs) {
            phase_=Phase::arrived;
            due_=now+150;
        } else due_=now+std::min<std::uint64_t>(8,action_.holdMs-elapsed);
        break;
    }
    case Phase::arrived: {
        const bool released=port.left(false);
        if(released)left_=false;
        return end(released);
    }
    case Phase::altLead:
        if ((!alt_ && !port.altHeld()) || !port.click(action_.position)) return end(false);
        click_=true;
        phase_=Phase::clicked;
        due_=now+action_.holdMs;
        break;
    case Phase::clicked: {
        const bool released=port.releaseClick();
        click_=false;
        if (!released) return end(false);
        phase_=Phase::altTail;
        due_=now+550;
        break;
    }
    case Phase::altTail: return end(true);
    case Phase::idle: return {};
    }
    return {static_cast<unsigned>(std::clamp<std::uint64_t>(due_-now,1,50)),{}};
}
} // namespace lite::daily
