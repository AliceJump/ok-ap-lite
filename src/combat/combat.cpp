#include "combat.h"
#include "ruby_ammo.h"
#include <algorithm>
#include <tuple>

namespace lite::combat {
namespace {
using Time = std::int64_t;
constexpr Time never = -1000000000;
constexpr int mouseLeft = 1;
enum class Op { cast, once, hits, hold, rest, branchNoBurst, branchFailed, fan, shalle, luruka, cathbelle, ruby, end };
struct Instruction {
    Op op;
    int arg = 0;
    unsigned settle = 0;
};
constexpr auto R = static_cast<int>(Skill::r);
constexpr auto E = static_cast<int>(Skill::e);
constexpr auto Q = static_cast<int>(Skill::q);
constexpr auto kFire = static_cast<int>(Element::fire);
constexpr auto kWater = static_cast<int>(Element::water);
constexpr auto kIce = static_cast<int>(Element::ice);
constexpr auto kLightning = static_cast<int>(Element::lightning);
constexpr auto kLight = static_cast<int>(Element::light);

constexpr Instruction standard[]{{Op::cast, R}, {Op::cast, E}, {Op::cast, Q}, {Op::end}};
constexpr Instruction metsa[]{{Op::cast, R}, {Op::cast, E}, {Op::cast, Q}, {Op::hold, 650, 350}, {Op::end}};
constexpr Instruction mitty[]{{Op::cast, E}, {Op::cast, Q}, {Op::hold, 1400, 250}, {Op::cast, R}, {Op::end}};
constexpr Instruction xiaoyu[]{{Op::cast, R}, {Op::cast, E}, {Op::cast, Q}, {Op::fan}, {Op::end}};
constexpr Instruction shalleProg[]{{Op::shalle}, {Op::end}};
constexpr Instruction lurukaProg[]{{Op::luruka}, {Op::end}};
constexpr Instruction cathbelleProg[]{{Op::cathbelle}, {Op::end}};
constexpr Instruction rubyProg[]{{Op::ruby}, {Op::end}};
constexpr Instruction morwyn[]{{Op::cast, Q},
                               {Op::branchNoBurst, 13},
                               {Op::hits, 3},
                               {Op::once, E, 350},
                               {Op::branchFailed, 6},
                               {Op::hits, 3},
                               {Op::cast, R},
                               {Op::branchFailed, 12},
                               {Op::rest, 450},
                               {Op::once, E, 350},
                               {Op::branchFailed, 12},
                               {Op::hits, 3},
                               {Op::end},
                               {Op::hits, 2},
                               {Op::once, E, 350},
                               {Op::branchFailed, 17},
                               {Op::hits, 2},
                               {Op::once, E, 350},
                               {Op::branchFailed, 20},
                               {Op::hits, 2},
                               {Op::hits, 5},
                               {Op::end}};
const Instruction* program(Character c) {
    switch (c) {
    case Character::metsa:
        return metsa;
    case Character::mitty:
        return mitty;
    case Character::morwyn:
        return morwyn;
    case Character::xiaoyu:
        return xiaoyu;
    case Character::shalle:
        return shalleProg;
    case Character::luruka:
        return lurukaProg;
    case Character::cathbelle:
        return cathbelleProg;
    case Character::ruby:
        return rubyProg;
    default:
        return standard;
    }
}
bool deferOpening(Character c) {
    return c == Character::morwyn || c == Character::xiaoyu || c == Character::cathbelle || c == Character::ruby ||
           c == Character::shalle;
}
constexpr int skillKeys[]{'R', 'E', 'Q'};
enum class Pending { none, cast, once, hits, hold, fanNormal, fanHeavy, fanBurst, rubyFire, shield, swap, flash };
struct Slot {
    Character character{};
    Time lastIn = never, lastOut = never, lastEnd = never;
    Time poiseUntil = never;
    Time lastQteSwitch = never;
};
} // namespace

struct Combat::State {
    std::array<Slot, 3> slots{};
    int count{}, current = -1, swap = -1;
    Time startedAt = never;
    Time lastBattle{}, swapStart = never, swapRemaining = 5000, lastSwapKey = never, lastShield = never;
    Time lurukaDefShredUntil = never;
    Time lastFlashYellowAt = never;
    int lastFlashYellowSlot = -1;
    FlashColor pendingFlashColor = FlashColor::none;
    FlashResponse flashResponse{60};
    bool frameActionBlocked{}, preemptBlocked{};
    std::optional<Time> exitCheckSince, swapVisibleSince;
    bool opening = true, rotation = false;
    int pc{}, hits{};
    unsigned pendingSettle{};
    Time operationStart = never, lastPress = never, nextInput = never, mouseUntil = never;
    bool lastSuccess{}, burstSuccess{}, onceSent{};
    Marks stable{}, previous{};
    bool firstMarks = true;
    Pending pending = Pending::none;
    Time pendingAt{};
    Action proposed{};

    struct FanState {
        bool started{}, sawBond{}, finishing{}, casting{};
        int emptyFrames{};
        Time burstUntil = never, nextHeavy{}, nextAttack{}, nextBurst{}, expectedEnd{}, obscuredUntil{}, castAt{},
             lastKey = never;
    } fan;

    struct SubState {
        int stage{};
        int sub{};
        int counter{};
        bool flagA{}, flagB{}, flagC{};
        bool init{};
        Time turnStart = never;
        Time subStart = never;
        Time nextSample = never;
        Time nextClick = never;
        Time lastDecrease = never;
        Time fireDuration{};
        std::optional<int> observedAmmo;
        std::optional<int> prevAmmo;
        std::optional<Time> burstFireMs;
    } custom;

    void beginSwap(int slot, Time now) {
        swap = slot;
        swapStart = now;
        swapRemaining = 5000;
        swapVisibleSince = now;
        lastSwapKey = never;
    }
    void resetOp() {
        operationStart = never;
        lastPress = never;
        nextInput = never;
        onceSent = false;
        hits = 0;
        pendingSettle = 0;
    }
    void startTurn() {
        pc = 0;
        resetOp();
        lastSuccess = false;
        burstSuccess = false;
        rotation = true;
        frameActionBlocked = false;
        preemptBlocked = false;
        fan = {};
        custom = {};
    }
    void jump(int target) {
        pc = target;
        resetOp();
    }
    void next() { jump(pc + 1); }

    bool allActed(int actor, bool excludeDeferred) const {
        for (int i = 0; i < count; ++i)
            if (i != actor && (!excludeDeferred || !deferOpening(slots[i].character)) &&
                slots[i].lastEnd <= slots[actor].lastEnd)
                return false;
        return true;
    }
    int priority(int i, const BossHud& boss) const {
        const Character c = slots[i].character;
        if (c == Character::cathbelle) {
            bool hasOpeners = false, hasOtherCarry = false;
            for (int j = 0; j < count; ++j) {
                if (j == i)
                    continue;
                if (deferOpening(slots[j].character))
                    hasOtherCarry = true;
                else
                    hasOpeners = true;
            }
            const bool openersActed = allActed(i, true);
            if (boss.broken) {
                if (!hasOtherCarry && (!hasOpeners || openersActed))
                    return 315;
                return 100;
            }
            if (hasOpeners && !openersActed)
                return 100;
            if (allActed(i, false) || hasOpeners)
                return 310;
            return 200;
        }
        if (c == Character::ruby || c == Character::shalle) {
            if (boss.broken)
                return 310;
            return allActed(i, false) ? 300 : 100;
        }
        if (deferOpening(c))
            return allActed(i, false) ? 300 : 100;
        if (c == Character::mitty)
            return allActed(i, true) ? 200 : 100;
        return 200;
    }
    int target(Time now, const BossHud& boss, bool skipDeferred = false) const {
        int best = -1;
        auto rank = [&](int i) {
            return std::make_tuple(-priority(i, boss), now - slots[i].lastOut <= 1000, slots[i].lastIn, i);
        };
        for (int i = 0; i < count; ++i)
            if (i != current && (!skipDeferred || !deferOpening(slots[i].character)) &&
                (best < 0 || rank(i) < rank(best)))
                best = i;
        return best;
    }
    void updateMarks(const Marks& frame) {
        for (size_t i = 0; i < frame.size(); ++i)
            if (firstMarks || frame[i] == previous[i])
                stable[i] = frame[i];
        firstMarks = false;
        previous = frame;
    }
    void send(CombatStep& out, Pending kind, int vk, unsigned duration, Time now, unsigned settle = 0) {
        pending = kind;
        pendingAt = now;
        pendingSettle = settle;
        proposed = {vk, duration};
        out.action = proposed;
    }
    void acknowledged(bool sent) {
        const auto kind = pending;
        pending = Pending::none;
        const Time now = pendingAt;
        switch (kind) {
        case Pending::shield:
            lastShield = now;
            break;
        case Pending::swap:
            lastSwapKey = now;
            break;
        case Pending::flash:
            if (sent) {
                if (pendingFlashColor == FlashColor::yellow) {
                    lastFlashYellowAt = now;
                    lastFlashYellowSlot = current;
                }
                if (!preemptBlocked) {
                    rotation = false;
                    frameActionBlocked = false;
                    preemptBlocked = false;
                }
            } else {
                flashResponse.resetConfirmation();
            }
            pendingFlashColor = FlashColor::none;
            break;
        case Pending::cast:
            if (sent)
                lastPress = now;
            break;
        case Pending::once:
            if (sent) {
                onceSent = true;
                nextInput = now + pendingSettle;
            } else {
                lastSuccess = false;
                if (program(slots[current].character)[pc].op == Op::once)
                    next();
                else
                    onceSent = true, nextInput = now;
            }
            break;
        case Pending::hits:
            if (sent) {
                ++hits;
                mouseUntil = now + proposed.holdMs;
                nextInput = mouseUntil + 280;
            } else {
                lastSuccess = false;
                if (program(slots[current].character)[pc].op == Op::hits)
                    jump(slots[current].character == Character::morwyn ? 12 : 0);
                else
                    hits = -1; // signal custom routine failure
            }
            break;
        case Pending::hold:
            if (sent) {
                lastSuccess = true;
                mouseUntil = now + proposed.holdMs;
                nextInput = mouseUntil + pendingSettle;
            } else {
                lastSuccess = false;
                if (program(slots[current].character)[pc].op == Op::hold)
                    next();
                else
                    nextInput = now;
            }
            break;
        case Pending::fanNormal:
        case Pending::fanHeavy:
            if (sent)
                mouseUntil = now + proposed.holdMs;
            if (kind == Pending::fanHeavy)
                fan.nextHeavy = now + 1600;
            fan.nextAttack = (sent ? mouseUntil : now) + 150;
            break;
        case Pending::fanBurst:
            if (sent)
                fan.lastKey = now;
            break;
        case Pending::rubyFire:
            if (sent) {
                mouseUntil = now + proposed.holdMs;
                custom.nextClick = now + 200;
            } else {
                custom.sub = -1; // abort fire on send failure
            }
            break;
        case Pending::none:
            break;
        }
    }
    void interruptHold(CombatStep& out, Time now) {
        if (now >= mouseUntil)
            return;
        out.releaseAttack = true;
        mouseUntil = never;
        if (rotation && program(slots[current].character)[pc].op == Op::hold)
            next();
        if (fan.started)
            fan.nextAttack = now + 150;
    }

    // Reusable non-blocking primitives for custom character state machines.
    // Returns true when the primitive finishes (result in lastSuccess); false while still running/waiting.
    bool stepOnce(const Observations& f, int skill, unsigned settle, Time now, CombatStep& out) {
        if (operationStart == never) {
            operationStart = now;
            onceSent = false;
            lastSuccess = false;
        }
        if (onceSent && now >= nextInput) {
            lastSuccess = (nextInput != operationStart || lastPress != never) ? lastSuccess : lastSuccess;
            resetOp();
            return true;
        }
        if (!onceSent) {
            if (!f.ready[skill]) {
                lastSuccess = false;
                resetOp();
                return true;
            }
            lastSuccess = true;
            send(out, Pending::once, skillKeys[skill], 10, now, settle);
        }
        return false;
    }
    bool stepCast(const Observations& f, int skill, Time now, CombatStep& out) {
        if (operationStart == never) {
            operationStart = now;
            lastPress = never;
        }
        const bool ready = f.ready[skill];
        const bool expired = now - operationStart >= 5000;
        if (!ready || expired) {
            lastSuccess = !expired && lastPress != never;
            if (skill == R)
                burstSuccess = lastSuccess;
            resetOp();
            return true;
        }
        if (now - lastPress >= 220)
            send(out, Pending::cast, skillKeys[skill], 10, now);
        return false;
    }
    bool stepHits(int countNeeded, Time now, CombatStep& out) {
        if (operationStart == never) {
            operationStart = now;
            hits = 0;
            nextInput = never;
            lastSuccess = true;
        }
        if (hits < 0) {
            lastSuccess = false;
            resetOp();
            return true;
        }
        if (now < nextInput)
            return false;
        if (hits >= countNeeded) {
            lastSuccess = true;
            resetOp();
            return true;
        }
        send(out, Pending::hits, mouseLeft, 45, now);
        return false;
    }
    bool stepHold(unsigned holdMs, unsigned settleMs, Time now, CombatStep& out) {
        if (operationStart == never) {
            operationStart = now;
            nextInput = never;
            lastSuccess = false;
        }
        if (nextInput == never) {
            send(out, Pending::hold, mouseLeft, holdMs, now, settleMs);
            return false;
        }
        if (now < nextInput)
            return false;
        resetOp();
        return true;
    }
    bool stepRest(unsigned ms, Time now) {
        if (ms == 0)
            return true;
        if (operationStart == never)
            operationStart = now;
        if (now < operationStart + static_cast<Time>(ms))
            return false;
        resetOp();
        return true;
    }

    void shalleStep(const Observations& f, Time now, CombatStep& out) {
        auto waterLight = [&] { return stable[kWater] + stable[kLight]; };
        for (;;) {
            preemptBlocked = false;
            frameActionBlocked = false;
            switch (custom.stage) {
            case 0: // cast_skill_once("q")
                if (!stepOnce(f, Q, 0, now, out))
                    return;
                custom.stage = 1;
                break;
            case 1: // e_cast = cast_skill_once("e", settle=350).sent
                if (!stepOnce(f, E, 350, now, out))
                    return;
                custom.flagA = lastSuccess;
                custom.stage = waterLight() < 2 ? 2 : 3;
                break;
            case 2: // normal_attack(2) when water+light < 2
                if (!stepHits(2, now, out))
                    return;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 3;
                break;
            case 3: // throw_spear (uninterruptible PREEMPT only)
                preemptBlocked = true;
                if (!stepHold(850, 250, now, out))
                    return;
                preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = f.ready[R] ? 4 : 7;
                break;
            case 4: // cast_skill("r")
                if (!stepCast(f, R, now, out))
                    return;
                if (!lastSuccess) {
                    custom.stage = 7;
                    break;
                }
                custom.stage = 5;
                break;
            case 5: // post-burst delay 450ms
                if (!stepRest(450, now))
                    return;
                custom.stage = 6;
                break;
            case 6: // burst throw_spear -> end turn
                preemptBlocked = true;
                if (!stepHold(850, 250, now, out))
                    return;
                preemptBlocked = false;
                next();
                return;
            case 7: // if e_cast and water+light >= 2: 2 hits + throw_spear
                if (!(custom.flagA && waterLight() >= 2)) {
                    next();
                    return;
                }
                if (!stepHits(2, now, out))
                    return;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 8;
                break;
            case 8:
                preemptBlocked = true;
                if (!stepHold(850, 250, now, out))
                    return;
                preemptBlocked = false;
                next();
                return;
            default:
                next();
                return;
            }
        }
    }

    void lurukaStep(const Observations& f, Time now, const CombatConfig& cfg, CombatStep& out) {
        auto hasDefShred = [&] { return cfg.trackTimers && now < lurukaDefShredUntil; };
        auto hasBurstMark = [&] { return stable[kWater] > 0 || stable[kIce] > 0; };
        auto shouldSkipHeavy = [&] {
            if (!hasDefShred())
                return false;
            return !f.ready[R] || hasBurstMark();
        };
        for (;;) {
            preemptBlocked = true;
            frameActionBlocked = true;
            switch (custom.stage) {
            case 0: // Q
                if (!stepOnce(f, Q, 0, now, out))
                    return;
                if (cfg.lurukaHeavyMode != LurukaHeavyMode::none &&
                    !(cfg.lurukaSkipActiveShred && shouldSkipHeavy())) {
                    custom.stage = 1;
                } else {
                    custom.stage = 3;
                    custom.counter = 0;
                }
                break;
            case 1: // pre-heavy normal attack (1 hit)
                if (!stepHits(1, now, out))
                    return;
                if (!lastSuccess) {
                    frameActionBlocked = preemptBlocked = false;
                    next();
                    return;
                }
                custom.stage = 2;
                break;
            case 2: // hold heavy (half=1600ms, full=3200ms, settle=250ms)
                if (!stepHold(cfg.lurukaHeavyMode == LurukaHeavyMode::half ? 1600u : 3200u, 250u, now, out))
                    return;
                if (!lastSuccess) {
                    frameActionBlocked = preemptBlocked = false;
                    next();
                    return;
                }
                if (cfg.trackTimers)
                    lurukaDefShredUntil = now + 24000;
                custom.stage = 3;
                custom.counter = 0;
                break;
            case 3: // cast_wisdom_spirits (up to 2 E casts, 450ms settle)
                if (custom.counter >= 2) {
                    custom.stage = 4;
                    break;
                }
                if (operationStart == never && !f.ready[E]) {
                    custom.stage = 4;
                    break;
                }
                if (!stepOnce(f, E, 450, now, out))
                    return;
                if (!lastSuccess) {
                    custom.stage = 4;
                    break;
                }
                ++custom.counter;
                break;
            case 4: // cast R if ready
                if (operationStart == never && !f.ready[R]) {
                    frameActionBlocked = preemptBlocked = false;
                    next();
                    return;
                }
                if (!stepCast(f, R, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                next();
                return;
            default:
                frameActionBlocked = preemptBlocked = false;
                next();
                return;
            }
        }
    }

    void cathbelleStep(const Observations& f, Time now, const CombatConfig& cfg, CombatStep& out) {
        if (!custom.init) {
            custom.init = true;
            custom.turnStart = slots[current].lastIn >= 0 ? slots[current].lastIn : now;
            if (lastFlashYellowSlot == current && now - lastFlashYellowAt <= 1500) {
                custom.flagA = true; // parried
                lastFlashYellowSlot = -1;
            }
            const Time sw = slots[current].lastIn;
            if (sw > startedAt + 50 && sw > slots[current].lastEnd && sw != slots[current].lastQteSwitch &&
                now - custom.turnStart <= 2000) {
                custom.flagB = true; // should QTE heavy 2
            }
        }
        auto hasPoise = [&] { return now < slots[current].poiseUntil; };
        auto markPoise = [&] { slots[current].poiseUntil = now + 12000; };
        const unsigned eHeavyMs = cfg.cathbelleC1 ? 900u : 850u;
        for (;;) {
            frameActionBlocked = false;
            preemptBlocked = false;
            switch (custom.stage) {
            case 0: // parry settle (80ms)
                if (!custom.flagA) {
                    custom.stage = 2;
                    break;
                }
                if (!stepRest(80, now))
                    return;
                custom.stage = 1;
                break;
            case 1: // parry heavy 3 (900ms, settle 250ms)
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(900, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 2;
                break;
            case 2: // QTE heavy 2 (850ms, settle 250ms)
                if (!custom.flagB) {
                    custom.stage = 3;
                    break;
                }
                slots[current].lastQteSwitch = slots[current].lastIn;
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(850, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                markPoise();
                custom.stage = 3;
                break;
            case 3: // Q if ready (settle 350ms)
                if (operationStart == never && !f.ready[Q]) {
                    custom.stage = 4;
                    break;
                }
                frameActionBlocked = preemptBlocked = true;
                if (!stepOnce(f, Q, 350, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                custom.stage = 4;
                break;
            case 4: // E + heavy 2 (or 3 if C1)
                if (operationStart == never && !f.ready[E]) {
                    custom.stage = 6;
                    break;
                }
                frameActionBlocked = preemptBlocked = true;
                if (!stepCast(f, E, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                custom.stage = lastSuccess ? 5 : 6;
                break;
            case 5:
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(eHeavyMs, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                markPoise();
                custom.stage = 6;
                break;
            case 6: // if !poise: 2 hits + heavy 2
                if (operationStart == never && hasPoise()) {
                    custom.stage = 8;
                    break;
                }
                if (!stepHits(2, now, out))
                    return;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 7;
                break;
            case 7:
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(850, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                markPoise();
                custom.stage = 8;
                break;
            case 8: // R + ultAxeDelay + heavy 3
                if (operationStart == never && !f.ready[R]) {
                    custom.stage = 11;
                    break;
                }
                frameActionBlocked = preemptBlocked = true;
                if (!stepCast(f, R, now, out))
                    return;
                if (!lastSuccess) {
                    frameActionBlocked = preemptBlocked = false;
                    custom.stage = 11;
                    break;
                }
                custom.stage = 9;
                break;
            case 9:
                frameActionBlocked = preemptBlocked = true;
                if (!stepRest(cfg.cathbelleUltAxeDelayMs, now))
                    return;
                custom.stage = 10;
                break;
            case 10:
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(900, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 11;
                break;
            case 11: // if !parried && turnElapsed < 10s: 4 hits + heavy 3
                if (operationStart == never && (custom.flagA || now - custom.turnStart >= 10000)) {
                    custom.stage = 13;
                    break;
                }
                if (!stepHits(4, now, out))
                    return;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 12;
                break;
            case 12:
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(900, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 13;
                break;
            case 13: // trailing E + heavy 2 (or 3 if C1)
                if (operationStart == never && !f.ready[E]) {
                    next();
                    return;
                }
                frameActionBlocked = preemptBlocked = true;
                if (!stepCast(f, E, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (!lastSuccess) {
                    next();
                    return;
                }
                custom.stage = 14;
                break;
            case 14:
                frameActionBlocked = preemptBlocked = true;
                if (!stepHold(eHeavyMs, 250, now, out))
                    return;
                frameActionBlocked = preemptBlocked = false;
                if (lastSuccess)
                    markPoise();
                next();
                return;
            default:
                next();
                return;
            }
        }
    }

    // Returns: 0 = still running, 1 = finished ok, -1 = failed/aborted.
    int stepRubyFireRounds(const Observations& f, Time now, Time duration, bool stopOnEmpty, bool prioritizeBurst,
                           CombatStep& out) {
        if (custom.sub == -1) {
            custom.sub = 0;
            return -1;
        }
        if (custom.sub == 0) {
            custom.sub = 1;
            custom.subStart = custom.nextClick = custom.nextSample = custom.lastDecrease = now;
            custom.prevAmmo.reset();
            custom.fireDuration = duration;
        }
        if (prioritizeBurst && f.boss.broken && f.ready[R]) {
            custom.sub = 0;
            return 1;
        }
        const Time timeout = stopOnEmpty ? 12000 : duration;
        if (now - custom.subStart >= timeout) {
            custom.sub = 0;
            return 1;
        }
        if (stopOnEmpty) {
            if (now >= custom.nextSample) {
                custom.nextSample = now + 250;
                if (f.rubyAmmo) {
                    const int ammo = *f.rubyAmmo;
                    if (ammo == 0 && ((custom.prevAmmo && *custom.prevAmmo > 0) || now - custom.subStart >= 650)) {
                        custom.sub = 0;
                        return 1;
                    }
                    if (ammo > 0 && (!custom.prevAmmo || *custom.prevAmmo == 0 || ammo < *custom.prevAmmo))
                        custom.lastDecrease = now;
                    custom.prevAmmo = ammo;
                }
            }
            if (now - custom.lastDecrease >= duration) {
                custom.sub = 0;
                return 1;
            }
            if (custom.prevAmmo && *custom.prevAmmo == 0 && now - custom.subStart < 650)
                return 0;
        }
        if (now < custom.nextClick || now < mouseUntil)
            return 0;
        send(out, Pending::rubyFire, mouseLeft, 45, now);
        return 0;
    }

    // Sub-machine for _shoot_magazine(useExisting, allowHeavy, prioritizeBurst).
    // custom.counter tracks sub-phase: 0=init/probe, 1=fireExisting, 2=heavy, 3=fallbackHits, 4=castE, 5=fireMag.
    // Returns 0=running, 1=done ok, -1=failed.
    int stepRubyMagazine(const Observations& f, Time now, bool useExisting, bool& allowHeavy, bool prioritizeBurst,
                         CombatStep& out) {
        for (;;) {
            switch (custom.counter) {
            case 0: // probe existing ammo for up to 650ms
                if (!useExisting) {
                    custom.counter = 2;
                    break;
                }
                if (custom.sub == 0) {
                    custom.sub = 1;
                    custom.subStart = custom.nextSample = now;
                    custom.observedAmmo.reset();
                }
                if (now >= custom.nextSample) {
                    custom.nextSample = now + 250;
                    if (f.rubyAmmo) {
                        custom.observedAmmo = *f.rubyAmmo;
                        custom.sub = 0;
                        custom.counter = (*custom.observedAmmo > 0) ? 1 : 2;
                        break;
                    }
                }
                if (now - custom.subStart >= 650) {
                    custom.sub = 0;
                    custom.counter = 1; // unobserved -> fallback fire
                    break;
                }
                return 0;
            case 1: { // fire existing magazine
                const int r = stepRubyFireRounds(f, now, 4000, true, prioritizeBurst, out);
                if (r == 0)
                    return 0;
                if (r < 0)
                    return -1;
                allowHeavy = false;
                custom.counter = 2;
                break;
            }
            case 2: // allowHeavy && !fire && !boss.broken -> hold(650, 250)
                if (operationStart == never) {
                    if (!(allowHeavy && stable[kFire] == 0 && !f.boss.broken)) {
                        custom.counter = 4;
                        break;
                    }
                }
                if (!stepHold(650, 250, now, out))
                    return 0;
                if (!lastSuccess)
                    return -1;
                if (stable[kFire] == 0) {
                    custom.counter = 3;
                    break;
                }
                custom.counter = 4;
                break;
            case 3: // normal_attack(3) fallback
                if (!stepHits(3, now, out))
                    return 0;
                return lastSuccess ? 1 : -1;
            case 4: // burst priority check & E reload
                if (operationStart == never) {
                    if (prioritizeBurst && f.boss.broken && f.ready[R])
                        return 1;
                    if (stable[kFire] == 0 || !f.ready[E]) {
                        if (allowHeavy) {
                            custom.counter = 3;
                            break;
                        }
                        return 1;
                    }
                }
                if (!stepOnce(f, E, 0, now, out))
                    return 0;
                if (!lastSuccess) {
                    if (allowHeavy) {
                        custom.counter = 3;
                        break;
                    }
                    return 1;
                }
                custom.sub = 0;
                custom.counter = 5;
                break;
            case 5: { // fire reloaded magazine
                const int r = stepRubyFireRounds(f, now, 4000, true, prioritizeBurst, out);
                if (r == 0)
                    return 0;
                return r;
            }
            default:
                return 1;
            }
        }
    }

    void rubyStep(const Observations& f, Time now, CombatStep& out) {
        if (!custom.init) {
            custom.init = true;
            custom.flagA = f.boss.broken; // broken_on_entry
            custom.flagB = true;          // allowHeavy for first magazine
            custom.stage = custom.flagA ? 2 : 0;
        }
        for (;;) {
            switch (custom.stage) {
            case 0: // Q before first magazine (when !brokenOnEntry)
                if (!stepOnce(f, Q, 0, now, out))
                    return;
                custom.counter = 0;
                custom.sub = 0;
                custom.stage = 1;
                break;
            case 1: { // first magazine
                const int r = stepRubyMagazine(f, now, true, custom.flagB, true, out);
                if (r == 0)
                    return;
                if (r < 0) {
                    next();
                    return;
                }
                custom.stage = 2;
                break;
            }
            case 2: { // burst R if (fire||lightning||broken) && ready[R]
                if (operationStart == never) {
                    const int mc = (stable[kFire] > 0 ? 1 : 0) + (stable[kLightning] > 0 ? 1 : 0);
                    custom.counter = mc;
                    if ((mc == 0 && !f.boss.broken) || !f.ready[R]) {
                        custom.burstFireMs.reset();
                        custom.stage = custom.flagA ? 3 : 4;
                        break;
                    }
                }
                if (!stepOnce(f, R, 450, now, out))
                    return;
                if (lastSuccess)
                    custom.burstFireMs = static_cast<Time>(custom.counter) * 5000;
                else
                    custom.burstFireMs.reset();
                custom.stage = custom.flagA ? 3 : 4;
                break;
            }
            case 3: // Q after burst when brokenOnEntry
                if (!stepOnce(f, Q, 0, now, out))
                    return;
                custom.stage = 4;
                break;
            case 4: // burst fire settle 450ms
                if (!(custom.burstFireMs && *custom.burstFireMs > 0)) {
                    custom.stage = 6;
                    break;
                }
                if (!stepRest(450, now))
                    return;
                custom.sub = 0;
                custom.stage = 5;
                break;
            case 5: { // burst fire rounds
                const int r = stepRubyFireRounds(f, now, *custom.burstFireMs, false, false, out);
                if (r == 0)
                    return;
                if (r < 0) {
                    next();
                    return;
                }
                custom.stage = 6;
                break;
            }
            case 6: // trailing magazine when brokenOnEntry || burst cast
                if (!(custom.flagA || custom.burstFireMs.has_value())) {
                    next();
                    return;
                }
                custom.flagC = false; // allowHeavy = false
                custom.counter = 0;
                custom.sub = 0;
                custom.stage = 7;
                break;
            case 7: {
                const int r = stepRubyMagazine(f, now, true, custom.flagC, false, out);
                if (r == 0)
                    return;
                next();
                return;
            }
            default:
                next();
                return;
            }
        }
    }

    void fanStep(const Observations& f, Time now, CombatStep& out) {
        if (!fan.started) {
            fan.started = true;
            fan.burstUntil = burstSuccess ? now + 6000 : never;
            fan.nextHeavy = now + 450;
        }
        if (fan.casting) {
            if (!f.ready[R] || now - fan.castAt >= 5000) {
                if (!f.ready[R] && fan.lastKey != never)
                    fan.burstUntil = now + 6000;
                fan.nextBurst = now + 2000;
                fan.casting = false;
            } else if (now - fan.lastKey >= 220)
                send(out, Pending::fanBurst, 'R', 10, now);
            return;
        }
        if (now < mouseUntil)
            return;
        const bool bonded = f.fan && (f.fan->bonded() || (now < fan.burstUntil && f.fan->lit));
        if (!fan.finishing) {
            if (bonded && fan.sawBond) {
                fan.finishing = true;
                fan.obscuredUntil = now + 10000;
                fan.expectedEnd = now + 10000 * f.fan->angle / 60;
                fan.emptyFrames = 0;
                fan.nextAttack = now;
            }
            fan.sawBond = bonded;
        }
        if (fan.finishing) {
            if (bonded) {
                fan.expectedEnd = now + 10000 * f.fan->angle / 60;
                fan.emptyFrames = 0;
            } else {
                fan.emptyFrames = f.fan && !f.fan->lit && f.fan->angle >= 58 ? fan.emptyFrames + 1 : 0;
                if (now >= fan.expectedEnd && (fan.emptyFrames >= 2 || now >= fan.obscuredUntil)) {
                    next();
                    return;
                }
            }
        }
        const bool charging = !fan.finishing && !bonded && now >= fan.burstUntil;
        if (charging && now >= fan.nextBurst && f.ready[R]) {
            fan.casting = true;
            fan.castAt = now;
            fan.lastKey = never;
            send(out, Pending::fanBurst, 'R', 10, now);
            return;
        }
        if (now < fan.nextAttack)
            return;
        const bool heavy = charging && now >= fan.nextHeavy;
        send(out, heavy ? Pending::fanHeavy : Pending::fanNormal, mouseLeft, heavy ? 650 : 45, now);
    }

    void perform(const Observations& f, Time now, const CombatConfig& cfg, CombatStep& out) {
        if (!rotation)
            startTurn();
        // All immediate branches move forward. An input, wait or end yields
        // the current frame, so no action loop can block the host's window thread.
        for (;;) {
            const auto op = program(slots[current].character)[pc];
            if (operationStart == never)
                operationStart = now;
            switch (op.op) {
            case Op::cast: {
                const bool ready = f.ready[op.arg], expired = now - operationStart >= 5000;
                if (!ready || expired) {
                    lastSuccess = !expired && lastPress != never;
                    if (op.arg == R)
                        burstSuccess = lastSuccess;
                    next();
                    break;
                }
                if (now - lastPress >= 220)
                    send(out, Pending::cast, skillKeys[op.arg], 10, now);
                return;
            }
            case Op::once:
                if (onceSent && now >= nextInput) {
                    lastSuccess = true;
                    next();
                    break;
                }
                if (!onceSent && !f.ready[op.arg]) {
                    lastSuccess = false;
                    next();
                    break;
                }
                if (!onceSent)
                    send(out, Pending::once, skillKeys[op.arg], 10, now, op.settle ? op.settle : 350u);
                return;
            case Op::hits:
                if (now < nextInput)
                    return;
                if (hits >= op.arg) {
                    next();
                    break;
                }
                send(out, Pending::hits, mouseLeft, 45, now);
                return;
            case Op::hold:
                if (nextInput == never) {
                    send(out, Pending::hold, mouseLeft, static_cast<unsigned>(op.arg), now, op.settle);
                    return;
                }
                if (now < nextInput)
                    return;
                next();
                break;
            case Op::rest:
                if (now < operationStart + op.arg)
                    return;
                next();
                break;
            case Op::branchNoBurst:
                jump(f.ready[R] ? pc + 1 : op.arg);
                break;
            case Op::branchFailed:
                jump(lastSuccess ? pc + 1 : op.arg);
                break;
            case Op::fan:
                fanStep(f, now, out);
                return;
            case Op::shalle:
                shalleStep(f, now, out);
                if (program(slots[current].character)[pc].op == Op::shalle)
                    return;
                break;
            case Op::luruka:
                lurukaStep(f, now, cfg, out);
                if (program(slots[current].character)[pc].op == Op::luruka)
                    return;
                break;
            case Op::cathbelle:
                cathbelleStep(f, now, cfg, out);
                if (program(slots[current].character)[pc].op == Op::cathbelle)
                    return;
                break;
            case Op::ruby:
                rubyStep(f, now, out);
                if (program(slots[current].character)[pc].op == Op::ruby)
                    return;
                break;
            case Op::end:
                slots[current].lastEnd = now;
                rotation = false;
                frameActionBlocked = false;
                preemptBlocked = false;
                if (const int nextTarget = target(now, f.boss); nextTarget >= 0) {
                    beginSwap(nextTarget, now);
                    send(out, Pending::swap, '1' + swap, 10, now);
                } else {
                    swap = -1;
                    out.nextMs = 100;
                }
                return;
            }
        }
    }
};

Combat::Combat() = default;
Combat::~Combat() = default;
void Combat::reset() { state_.reset(); }
bool Combat::active() const { return static_cast<bool>(state_); }
const Marks& Combat::marks() const {
    static const Marks empty{};
    return state_ ? state_->stable : empty;
}
void Combat::acknowledge(bool sent) {
    if (state_)
        state_->acknowledged(sent);
}

CombatStep Combat::advance(const Observations& f, std::uint64_t clock,
                           const std::array<Character, 3>& identities, const CombatConfig& config) {
    const Time now = static_cast<Time>(clock);
    CombatStep out;
    if (!state_) {
        if (!f.battle || !f.team || f.team.count > 3)
            return out;
        if (f.team.count == 3 &&
            std::all_of(identities.begin(), identities.end(),
                        [](Character c) { return c == Character::base; })) {
            out.error = L"队伍中的三名角色均为「默认」，任务已停止。请在「角色管理」中截图并绑定至少一名角色后重试。";
            return out;
        }
        // Recognized duplicates cannot identify a unique actor for the rotation.
        for (int i = 0; i < f.team.count; ++i)
            for (int j = 0; j < i; ++j)
                if (identities[i] != Character::base && identities[i] == identities[j])
                    return out;
        state_ = std::make_unique<State>();
        state_->startedAt = now;
        state_->count = f.team.count;
        for (int i = 0; i < f.team.count; ++i)
            state_->slots[i].character = identities[i];
    }
    State& s = *state_;
    if (s.pending != Pending::none)
        s.acknowledged(false);
    if (f.battle || f.boss.present) {
        s.lastBattle = now;
        s.exitCheckSince = now;
    } else if (!f.team || f.team.count < s.count) {
        s.exitCheckSince.reset();
        if (now - s.lastBattle >= 6000) {
            s.interruptHold(out, now);
            reset();
            return out;
        }
    } else {
        if (!s.exitCheckSince)
            s.exitCheckSince = now;
        if (now - *s.exitCheckSince >= 800) {
            s.interruptHold(out, now);
            reset();
            return out;
        }
    }
    out.active = true;
    out.nextMs = 60;
    if (config.flashDefense) {
        s.flashResponse.setHz(config.flashSampleHz);
        out.nextMs = std::min(out.nextMs, s.flashResponse.intervalMs());
    }
    const bool fullTeam = f.team && f.team.count == s.count;
    if (s.swap >= 0) {
        if (s.swapVisibleSince)
            s.swapRemaining -= now - *s.swapVisibleSince;
        s.swapVisibleSince = fullTeam ? std::optional<Time>{now} : std::nullopt;
        const bool confirmed = fullTeam && f.team.current == s.swap;
        if (now - s.swapStart >= 11000 || (s.swapRemaining <= 0 && !confirmed)) {
            s.interruptHold(out, now);
            reset();
            out.active = false;
            out.nextMs = 250;
            return out;
        }
    }
    if (!fullTeam) {
        s.interruptHold(out, now);
        return out;
    }
    s.updateMarks(f.marks);
    const bool manuallySwitched = s.current >= 0 && s.current != f.team.current && s.swap < 0;
    if (s.current != f.team.current) {
        if (s.current >= 0) {
            s.interruptHold(out, now);
            s.slots[s.current].lastOut = now;
            s.rotation = false;
            s.frameActionBlocked = false;
            s.preemptBlocked = false;
        }
        s.current = f.team.current;
        s.slots[s.current].lastIn = now;
    }
    if (config.flashDefense && !s.frameActionBlocked) {
        const auto fired = s.flashResponse.observe(f.flash, now);
        if (fired != FlashColor::none) {
            const int vk = fired == FlashColor::red ? config.flashDodgeVk : config.flashParryVk;
            if (vk > 0) {
                s.interruptHold(out, now);
                s.pendingFlashColor = fired;
                s.send(out, Pending::flash, vk, 80, now);
                return out;
            }
        }
    }
    if (f.boss.breakPrompt && !s.frameActionBlocked) {
        s.interruptHold(out, now);
        if (now - s.lastShield >= 350)
            s.send(out, Pending::shield, 'F', 10, now);
        return out;
    }
    if (manuallySwitched)
        return out;
    if (s.opening) {
        s.opening = false;
        if (deferOpening(s.slots[s.current].character)) {
            const int target = s.target(now, f.boss, /*skipDeferred=*/true);
            if (target >= 0)
                s.beginSwap(target, now);
        }
    }
    if (s.swap >= 0) {
        if (s.current == s.swap) {
            s.swap = -1;
            s.rotation = false;
        } else {
            if (now - s.lastSwapKey >= 100)
                s.send(out, Pending::swap, '1' + s.swap, 10, now);
            return out;
        }
    }
    s.perform(f, now, config, out);
    return out;
}

CombatStep Combat::step(Reader& reader, std::uint64_t now, CharacterLibrary& library, bool smallClient,
                        bool extraBattleSignal, const CombatConfig& config) {
    Observations f{};
    f.team = readTeam(reader);
    if (!state_ && !f.team)
        return {}; // entry requires both battle and controllable party HUD
    const auto& evidence = state_ ? config.exit : config.enter;
    f.battle = extraBattleSignal || battleVisible(reader, evidence);
    if (!state_ && !f.battle)
        return {};
    std::array<Character, 3> ids{};
    if (!state_) {
        const auto observed = library.observe(reader);
        for (int i = 0; i < f.team.count; ++i) {
            if (observed[i].index >= 0)
                for (int j = 0; j < i; ++j)
                    if (observed[i].index == observed[j].index)
                        return {};
            ids[i] = observed[i].character;
        }
    }
    if (f.team && (!state_ || state_->count == f.team.count)) {
        f.boss = readBoss(reader);
        f.marks = readMarks(reader);
        for (int i = 0; i < 3; ++i)
            f.ready[i] = skillReady(reader, static_cast<Skill>(i), smallClient);
        const Character actor = state_ ? state_->slots[f.team.current].character : ids[f.team.current];
        if (actor == Character::xiaoyu)
            f.fan = readFan(reader);
        else if (actor == Character::ruby)
            f.rubyAmmo = readRubyAmmo(reader);
        if (config.flashDefense && state_)
            f.flash = readCombatFlash(reader);
    }
    return advance(f, now, ids, config);
}
} // namespace lite::combat
