#include "game_keys.h"

#include <cstdio>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace lite;
using Edge = std::pair<int, bool>;

void require(bool result, const char* reason) { if (!result) throw std::runtime_error(reason); }

class TestKeys final : public KeyPort {
public:
    bool permitted = true, physicalF = false, physicalShift = false, failNext = false;
    std::vector<Edge> events;
    bool allowed() const override { return permitted; }
    bool keyDown(int vk) const override { return vk == 'F' ? physicalF : vk == VK_SHIFT && physicalShift; }
    bool emitKey(WORD vk, bool down) override {
        if (!permitted || std::exchange(failNext, false)) return false;
        events.emplace_back(vk, down);
        return true;
    }
    void releasePickup() override { events.emplace_back('F', false); }
};

void testShortHoldAndInheritedShift() {
    KeySequence s;
    TestKeys p;
    require(!s.shift(p, 1, true, 30), "short physical down must pass through");
    require(s.nextDue() == 530, "missing 500ms hold deadline");
    require(!s.shift(p, 1, true, 300) && s.nextDue() == 530, "repeat extended deadline");
    require(!s.shift(p, 1, false, 529), "short physical up must pass through");
    s.advance(p, 2000);
    require(p.events.empty() && !s.nextDue(), "short hold generated sprint");
    s.ignoreHeld(2);
    s.shift(p, 2, true, 2500);
    require(!s.nextDue(), "hook attached midway through physical hold");
    s.shift(p, 2, false, 2501);
    require(!s.shift(p, 2, true, 2502) && s.nextDue() == 3002, "fresh press did not rearm");
}

void testCadence() {
    KeySequence s; TestKeys p;
    s.shift(p, 1, true, 10);
    s.advance(p, 509); require(p.events.empty(), "early takeover");
    s.advance(p, 510);
    require(s.nextDue() == 545 && p.events == std::vector<Edge>{{VK_LSHIFT, false}}, "missing release gap");
    require(s.shift(p, 1, true, 525), "hardware repeat reopened the gap");
    s.advance(p, 544);
    require(p.events.size() == 1 && s.inSprintGap(), "gap not observable between timer ticks");
    s.advance(p, 545);
    require(p.events.back() == Edge{VK_LSHIFT, true} && s.nextDue() == 660, "missing restoration");
    s.advance(p, 712); // late dispatch: do not replay missed beats.
    require(p.events.back() == Edge{VK_LSHIFT, false} && s.nextDue() == 747, "invalid late gap");
    require(s.shift(p, 1, false, 725), "already-balanced physical release must be consumed");
    s.advance(p, 9000);
    require(p.events.size() == 3 && !s.nextDue(), "released key was restored");
}

void testTwoSidesAndLostFocus() {
    KeySequence s; TestKeys p;
    s.shift(p, 2, true, 50);
    s.shift(p, 1, true, 80);
    s.advance(p, 550);
    require(p.events == std::vector<Edge>{{VK_LSHIFT,false},{VK_RSHIFT,false}}, "incorrect two-sided release");
    require(s.shift(p, 1, false, 565), "left release was not balanced");
    s.advance(p, 585);
    require(p.events.size() == 3 && p.events.back() == Edge{VK_RSHIFT,true}, "released left Shift was restored");
    require(!s.shift(p, 2, false, 600), "restored right Shift must get its natural up");
    require(!s.nextDue(), "last key up did not stop timer");

    for (bool disable : {false, true}) {
        s.clear(p); p.events.clear(); p.permitted = true;
        s.shift(p, 1, true, 10); s.advance(p, 510);
        if (disable) s.clear(p);
        else p.permitted = false; // Alt/Ctrl/Win, native editor, lost focus, etc.
        s.advance(p, 545); s.advance(p, 695);
        require(p.events == std::vector<Edge>{{VK_LSHIFT,false}} && !s.nextDue(), "cancelled gap sent new Shift down");
    }
    s.clear(p); p.permitted = false; s.shift(p, 1, true, 10);
    p.permitted = true; s.shift(p, 1, true, 50);
    require(!s.nextDue(), "modifier/other-window hold rearmed without release");
}

void testPickup() {
    KeySequence s; TestKeys p;
    p.physicalF = true; require(!s.pickup(p, 1), "pickup competed with physical F");
    p.physicalF = false; p.physicalShift = true;
    require(!s.pickup(p, 1), "pickup sent Shift+F");
    p.physicalShift = false; p.permitted = false;
    require(!s.pickup(p, 1), "pickup sent a key to excluded target");
    p.permitted = true; p.failNext = true;
    require(!s.pickup(p, 2) && !s.nextDue(), "failed F down gained an up");
    require(s.pickup(p, 100) && !s.pickup(p, 101) && s.nextDue() == 120, "pickup duplicated the pending press");
    s.advance(p, 119); require(p.events == std::vector<Edge>{{'F',true}}, "F hold was too short");
    s.advance(p, 120); s.clear(p);
    require(p.events == std::vector<Edge>{{'F',true},{'F',false}} && !s.nextDue(), "F release mismatch");
    require(s.pickup(p, 200), "could not rearm pickup");
    p.permitted = false;
    s.clear(p); s.clear(p); s.advance(p, 250);
    require(p.events.size() == 4 && p.events.back() == Edge{'F',false}, "detach must release F exactly once");
}

void testShiftDuringPickupAndCancelledGap() {
    KeySequence s; TestKeys p;
    require(s.pickup(p, 100), "pickup did not start");
    require(!s.shift(p, 1, true, 110) && s.nextDue() == 120, "physical Shift interrupted F scheduling");
    s.advance(p, 120);
    require(s.nextDue() == 610, "pending F release prevented a full Shift hold from arming");
    s.advance(p, 610);
    require(p.events == std::vector<Edge>{{'F',true},{'F',false},{VK_LSHIFT,false}}, "overlapping tasks mixed key edges");
    s.clear(p); // Disable during the synthetic up gap; an obsolete WM_TIMER can still arrive.
    s.advance(p, 645);
    require(!s.nextDue() && p.events.size() == 3 && !s.holding(1), "old gap resurrected after detach");
    s.ignoreHeld(1);
    s.shift(p, 1, true, 660);
    require(!s.nextDue(), "reattached held Shift should not resume an old gesture");
    s.shift(p, 1, false, 670);
    s.shift(p, 1, true, 680);
    require(s.nextDue() == 1180, "fresh gesture failed after cancelling a gap");
}

void testPickupInSprintGap() {
    KeySequence s; TestKeys p;
    s.shift(p, 1, true, 100);
    require(!s.pickup(p, 101) && !s.inSprintGap(), "pickup was sent during physical Shift");
    s.advance(p, 600);
    p.physicalShift = true;
    require(!s.pickup(p, 612), "logical Shift state had not caught up with the gap");
    p.physicalShift = false;
    require(s.inSprintGap() && s.pickup(p, 634), "pickup failed inside a verified sprint gap");
    s.advance(p, 635);
    require(s.nextDue() == 654 && p.events.size() == 2, "Shift was restored while F was held");
    s.advance(p, 654);
    require(p.events == std::vector<Edge>{{VK_LSHIFT,false},{'F',true},{'F',false},{VK_LSHIFT,true}},
            "pickup and sprint must emit non-overlapping key edges");
    require(!s.inSprintGap() && s.nextDue() == 769, "sprint did not resume after pickup");
}
} // namespace

int main() {
    try {
        testShortHoldAndInheritedShift();
        testCadence();
        testTwoSidesAndLostFocus();
        testPickup();
        testShiftDuringPickupAndCancelledGap();
        testPickupInSprintGap();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "game_keys_test: %s\n", error.what());
        return 1;
    }
    return 0;
}
