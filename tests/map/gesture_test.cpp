#include "daily/gesture.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::daily;
void check(bool value, const char* why) {
    if (!value)
        throw std::runtime_error(why);
}

struct Port final : GesturePort {
    bool foreground = true, moving = true, userAlt{}, physicalLeft{}, ownedAlt{}, clickDown{}, canClick = true;
    int restores{}, altEvents{}, leftEvents{}, posted{};
    Point last{};
    bool current() const override {
        return foreground;
    }
    bool move(Point p) override {
        if (!moving)
            return false;
        last = p;
        return true;
    }
    bool left(bool down) override {
        physicalLeft = down;
        ++leftEvents;
        return true;
    }
    bool alt(bool down) override {
        ownedAlt = down;
        ++altEvents;
        return true;
    }
    bool altHeld() const override {
        return userAlt || ownedAlt;
    }
    bool click(Point p) override {
        if (!canClick)
            return false;
        last = p;
        clickDown = true;
        ++posted;
        return true;
    }
    bool releaseClick() override {
        clickDown = false;
        ++posted;
        return true;
    }
    void restoreCursor() override {
        ++restores;
    }
};
void dragging() {
    Port p;
    Gesture g;
    const auto drag = Action::drag({500, 300}, {800, 600}, 450);
    check(g.start(drag, p, 0) && !p.physicalLeft, "position before pressing mouse");
    check(g.advance(p, 149).waitMs == 1 && !p.physicalLeft, "settle before mouse down");
    g.advance(p, 150);
    check(p.physicalLeft && p.leftEvents == 1, "did not acquire button");
    g.advance(p, 300);
    g.advance(p, 525);
    check(p.last.x == 650 && p.last.y == 450, "interpolate in game coordinates");
    g.advance(p, 750);
    check(p.last.x == 800 && p.last.y == 600 && p.physicalLeft, "hold over endpoint");
    check(g.advance(p, 900).delivered.value_or(false) && !p.physicalLeft && p.restores == 1,
          "complete and restore drag");
    check(g.start(drag, p, 1000), "second drag");
    g.advance(p, 1150);
    p.foreground = false;
    auto ended = g.advance(p, 1200);
    check(ended.delivered && !*ended.delivered && !g.active() && !p.physicalLeft,
          "lost foreground keeps button held");
    p.foreground = true;
    check(g.start(drag, p, 1500), "drag after reconnect");
    g.advance(p, 1650);
    p.moving = false;
    check(g.advance(p, 1800).delivered == false && !p.physicalLeft, "user pointer takeover did not cancel");
    check(!g.start(Action::drag({1, 2}, {1920, 50}, 5), p, 2500), "accepted out-of-client endpoint");
}
void altClicks() {
    Port p;
    Gesture g;
    const auto action = Action::altClick({100, 200});
    check(g.start(action, p, 0) && p.ownedAlt && !p.clickDown, "Alt lead-in");
    g.advance(p, 499);
    check(!p.clickDown, "early Alt click");
    g.advance(p, 500);
    check(p.clickDown && p.ownedAlt && p.last.y == 200, "posted Alt click");
    g.advance(p, 510);
    check(!p.clickDown && p.ownedAlt, "settle while Alt is held");
    check(g.advance(p, 1060).delivered == true && !p.ownedAlt && p.altEvents == 2, "balanced Alt");
    p.userAlt = true;
    check(g.start(action, p, 1200), "borrow held Alt");
    g.advance(p, 1700);
    g.cancel(p);
    check(p.userAlt && !p.clickDown && p.altEvents == 2, "released user-owned Alt");
    p.userAlt = false;
    p.canClick = false;
    check(g.start(action, p, 2000), "start rejected-click case");
    check(g.advance(p, 2500).delivered == false && !p.ownedAlt, "failed click left Alt held");
    p.canClick = true;
    check(g.start(action, p, 3000), "resume");
    g.advance(p, 3500);
    p.foreground = false;
    check(g.advance(p, 3505).delivered == false && !p.clickDown && !p.ownedAlt,
          "interrupted click left inputs held");
}
} // namespace
int main() {
    try {
        dragging();
        altClicks();
        std::puts("Map gestures, foreground ownership, delayed acknowledgement and cancellation passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "map gesture: %s\n", e.what());
        return 1;
    }
    return 0;
}
