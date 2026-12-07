#include "combat.h"
#include <algorithm>
#include <tuple>

namespace lite::combat {
namespace {
using Time = std::int64_t;
constexpr Time never = -1000000000;
constexpr int mouseLeft = 1;
enum class Op { cast, once, hits, hold, rest, branchNoBurst, branchFailed, fan, end };
struct Instruction {
    Op op;
    int arg = 0;
    unsigned settle = 0;
};
constexpr auto R = static_cast<int>(Skill::r);
constexpr auto E = static_cast<int>(Skill::e);
constexpr auto Q = static_cast<int>(Skill::q);
constexpr Instruction standard[]{{Op::cast, R}, {Op::cast, E}, {Op::cast, Q}, {Op::end}};
constexpr Instruction metsa[]{{Op::cast, R}, {Op::cast, E}, {Op::cast, Q}, {Op::hold, 650, 350}, {Op::end}};
constexpr Instruction mitty[]{{Op::cast, E}, {Op::cast, Q}, {Op::hold, 1400, 250}, {Op::cast, R}, {Op::end}};
constexpr Instruction xiaoyu[]{{Op::cast, R}, {Op::cast, E}, {Op::cast, Q}, {Op::fan}, {Op::end}};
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
    default:
        return standard;
    }
}
bool deferOpening(Character c) { return c == Character::morwyn || c == Character::xiaoyu; }
constexpr int skillKeys[]{'R', 'E', 'Q'};
enum class Pending { none, cast, once, hits, hold, fanNormal, fanHeavy, fanBurst, shield, swap };
struct Slot {
    Character character{};
    Time lastIn = never, lastOut = never, lastEnd = never;
};
} // namespace

struct Combat::State {
    std::array<Slot, 3> slots{};
    int count{}, current = -1, swap = -1;
    Time lastBattle{}, swapStart = never, swapRemaining = 5000, lastSwapKey = never, lastShield = never;
    std::optional<Time> exitCheckSince, swapVisibleSince;
    bool opening = true, rotation = false;
    int pc{}, hits{};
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

    void beginSwap(int slot, Time now) {
        swap = slot;
        swapStart = now;
        swapRemaining = 5000;
        swapVisibleSince = now;
        lastSwapKey = never;
    }
    void startTurn() {
        pc = 0;
        operationStart = never;
        lastPress = never;
        nextInput = never;
        hits = 0;
        lastSuccess = false;
        onceSent = false;
        burstSuccess = false;
        rotation = true;
        fan = {};
    }
    void jump(int target) {
        pc = target;
        operationStart = never;
        lastPress = never;
        onceSent = false;
        hits = 0;
        nextInput = never;
    }
    void next() { jump(pc + 1); }
    bool allActed(int actor, bool excludeDeferred) const {
        for (int i = 0; i < count; ++i)
            if (i != actor && (!excludeDeferred || !deferOpening(slots[i].character)) &&
                slots[i].lastEnd <= slots[actor].lastEnd)
                return false;
        return true;
    }
    int priority(int i) const {
        const Character c = slots[i].character;
        if (deferOpening(c))
            return allActed(i, false) ? 300 : 100;
        if (c == Character::mitty)
            return allActed(i, true) ? 200 : 100;
        return 200;
    }
    int target(Time now) const {
        int best = -1;
        auto rank = [&](int i) {
            return std::make_tuple(-priority(i), now - slots[i].lastOut <= 1000, slots[i].lastIn, i);
        };
        for (int i = 0; i < count; ++i)
            if (i != current && (best < 0 || rank(i) < rank(best)))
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
    void send(CombatStep& out, Pending kind, int vk, unsigned duration, Time now) {
        pending = kind;
        pendingAt = now;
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
        case Pending::cast:
            if (sent)
                lastPress = now;
            break;
        case Pending::once:
            if (sent) {
                onceSent = true;
                nextInput = now + 350;
            } else {
                lastSuccess = false;
                next();
            }
            break;
        case Pending::hits:
            if (sent) {
                ++hits;
                mouseUntil = now + proposed.holdMs;
                nextInput = mouseUntil + 280;
            } else
                jump(slots[current].character == Character::morwyn ? 12 : 0);
            break;
        case Pending::hold:
            if (sent) {
                mouseUntil = now + proposed.holdMs;
                nextInput = mouseUntil + program(slots[current].character)[pc].settle;
            } else
                next();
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
    void perform(const Observations& f, Time now, CombatStep& out) {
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
                    send(out, Pending::once, skillKeys[op.arg], 10, now);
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
                    send(out, Pending::hold, mouseLeft, static_cast<unsigned>(op.arg), now);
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
            case Op::end:
                slots[current].lastEnd = now;
                rotation = false;
                if (const int nextTarget = target(now); nextTarget >= 0) {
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
                           const std::array<Character, 3>& identities) {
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
        state_->count = f.team.count;
        for (int i = 0; i < f.team.count; ++i)
            state_->slots[i].character = identities[i];
    }
    State& s = *state_;
    if (s.pending != Pending::none)
        s.acknowledged(false);
    if (f.battle) {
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
        }
        s.current = f.team.current;
        s.slots[s.current].lastIn = now;
    }
    if (f.boss.breakPrompt) {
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
            const int target = s.target(now);
            if (target >= 0 && !deferOpening(s.slots[target].character))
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
    s.perform(f, now, out);
    return out;
}
CombatStep Combat::step(Reader& reader, std::uint64_t now, CharacterLibrary& library, bool smallClient,
                        bool extraBattleSignal) {
    Observations f{};
    f.team = readTeam(reader);
    if (!state_ && !f.team)
        return {}; // entry requires both battle and controllable party HUD
    f.battle = extraBattleSignal || battleVisible(reader);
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
    }
    return advance(f, now, ids);
}
} // namespace lite::combat
