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
    void releaseKey(WORD vk) override { events.emplace_back(vk, false); }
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
    require(s.nextDue() == 530 && p.events == std::vector<Edge>{{VK_LSHIFT,false},{'1',true}},
            "first multi-role cycle did not balance Shift and select slot one");
    s.advance(p, 530);
    require(s.inSprintGap() && s.nextDue() == 760 && p.events.back() == Edge{'1',false},
            "slot was not released before the 250ms switch delay");
    s.advance(p, 760); s.advance(p, 780);
    require(p.events.back() == Edge{VK_LSHIFT,false} && s.nextDue() == 910, "missing sprint pulse");
    s.advance(p, 1310); s.advance(p, 1330);
    require(s.nextDue() == 1460, "late timer replayed a backlog");
    s.advance(p,1460); s.advance(p,1480); s.advance(p,1610); s.advance(p,1630);
    require(s.shift(p, 1, false, 1650) && !s.nextDue(), "released Shift did not cancel hold");
}

void testTwoSidesAndLostFocus() {
    KeySequence s; TestKeys p;
    s.setSprintOptions({1,150,1000});
    s.shift(p,2,true,50); s.shift(p,1,true,80); s.advance(p,550);
    require(p.events == std::vector<Edge>{{VK_LSHIFT,false},{VK_RSHIFT,false},{VK_LSHIFT,true}},
            "two physical shifts were not balanced for the single-role sprint");
    require(s.shift(p,1,false,555), "first physical release escaped interception");
    require(s.sprinting() && s.shift(p,2,false,560), "right Shift did not own the remaining hold");
    require(p.events.back() == Edge{VK_LSHIFT,false} && !s.nextDue(), "in-flight pulse stuck on release");
    s.clear(p); p.events.clear();
    s.shift(p,1,true,1000); s.advance(p,1500);
    p.permitted = false; s.advance(p,1505);
    require(!s.nextDue() && p.events.back()==Edge{VK_LSHIFT,false}, "lost focus left an unbalanced pulse");
    p.permitted = true; s.shift(p,1,true,1510);
    require(!s.nextDue(), "repeat unexpectedly rearmed cancelled hold");
    s.shift(p,1,false,1520);
    s.shift(p,2,true,1600); s.advance(p,2100);
    require(s.shift(p,1,true,2101) && s.shift(p,2,false,2102) && s.sprinting(), "second shift did not sustain takeover");
    s.clear(p); require(!s.nextDue(), "disable retained a timer");
}

void testRoleRotation() {
    KeySequence s; TestKeys p;
    s.setSprintOptions({3,50,300});
    s.shift(p,1,true,100); s.advance(p,600);
    for (std::uint64_t t = 620; t <= 1520; t += 10) s.advance(p,t);
    std::vector<int> slots;
    for (auto [vk,down] : p.events) if (down && vk>='1' && vk<='3') slots.push_back(vk);
    require(slots==std::vector<int>({'1','2','3','1'}), "three-slot order or independently configured cadence changed");
    s.setSprintOptions({1,80,300});
    const auto before=p.events.size();
    for (std::uint64_t t=1530;t<=2010;t+=10) s.advance(p,t);
    for (auto i=before;i<p.events.size();++i) require(p.events[i].first==VK_LSHIFT, "single-role mode sent a slot key");

    auto afterSwitchDue = [](int configured) {
        KeySequence seq;
        TestKeys port;
        seq.setSprintOptions({2, 150, 3000, configured});
        seq.shift(port, 1, true, 100);
        seq.advance(port, 600);
        seq.advance(port, 620);
        return seq.nextDue() - 600;
    };
    require(afterSwitchDue(500) == 500 && afterSwitchDue(10) == 50 && afterSwitchDue(9999) == 2000,
            "configured after-switch sprint delay was not applied or clamped");

    KeySequence single;
    TestKeys singlePort;
    single.setSprintOptions({1, 150, 1000, 900});
    single.shift(singlePort, 1, true, 100);
    single.advance(singlePort, 600);
    single.advance(singlePort, 620);
    require(single.nextDue() == 750 && singlePort.events.front() == Edge{VK_LSHIFT, false} &&
                singlePort.events[1] == Edge{VK_LSHIFT, true},
            "after-switch delay unexpectedly affected single-role sprint cadence");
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
    require(s.pickup(p,100), "pickup did not start");
    s.shift(p,1,true,110);
    require(s.nextDue()==120, "Shift hid F release deadline");
    s.advance(p,120);
    require(s.nextDue()==610, "pickup prevented next hold");
    s.advance(p,610);
    require(p.events==std::vector<Edge>{{'F',true},{'F',false},{VK_LSHIFT,false},{'1',true}}, "mixed input edges");
    s.clear(p); s.advance(p,645);
    require(!s.nextDue() && p.events.back()==Edge{'1',false}, "detach failed to release role key");
    s.ignoreHeld(1); s.shift(p,1,true,650);
    require(!s.nextDue(), "inherited hold started a new gesture");
}

void testPickupInSprintGap() {
    KeySequence s; TestKeys p;
    s.setSprintOptions({1,100,1000});
    s.shift(p,1,true,100);
    require(!s.pickup(p,101), "pickup was sent during physical Shift");
    s.advance(p,600); s.advance(p,620);
    p.physicalShift=true; require(!s.pickup(p,630), "logical Shift had not been released");
    p.physicalShift=false;
    require(s.inSprintGap() && s.pickup(p,696), "pickup did not use gap");
    s.advance(p,700);
    require(s.nextDue()==716, "sprint could overlap F");
    s.advance(p,716);
    require(p.events==std::vector<Edge>{{VK_LSHIFT,false},{VK_LSHIFT,true},{VK_LSHIFT,false},{'F',true},{'F',false},{VK_LSHIFT,true}},
            "sprint resumed before pickup released");
}
} // namespace

int main() {
    try {
        testShortHoldAndInheritedShift();
        testCadence();
        testRoleRotation();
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
