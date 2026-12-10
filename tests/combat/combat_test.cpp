#include "frame.h"
#include "combat/combat.h"
#include "combat/characters_window.h"
#include <cstdio>
#include <fstream>

namespace {
using namespace lite::combat;
using combat_test::Frame;
namespace fs = std::filesystem;
void check(bool result, const char* label) {
    if (!result)
        throw std::runtime_error(label);
}
struct Sim {
    Combat combat;
    Observations f;
    std::array<Character, 3> chars{};
    std::uint64_t now = 0;
    Sim() {
        f.team = {0, 2};
        f.battle = true;
    }
    CombatStep tick(unsigned dt = 60, bool accept = true, const CombatConfig& cfg = {}) {
        now += dt;
        auto s = combat.advance(f, now, chars, cfg);
        if (s.action)
            combat.acknowledge(accept);
        return s;
    }
    std::vector<int> turn(std::vector<int>& durations, bool extraCharge = false, const CombatConfig& cfg = {}) {
        std::vector<int> keys;
        for (int i = 0; i < 600; ++i) {
            auto result = tick(60, true, cfg);
            check(result.active, "turn ended unexpectedly");
            if (!result.action)
                continue;
            auto act = *result.action;
            keys.push_back(act.vk);
            durations.push_back(act.holdMs);
            if (act.vk >= '1' && act.vk <= '3') {
                f.team.current = act.vk - '1';
                return keys;
            }
            for (int k = 0; k < 3; ++k)
                if (act.vk == "REQ"[k] && !(k == 1 && extraCharge))
                    f.ready[k] = false;
        }
        throw std::runtime_error("turn never reached confirmed switch");
    }
};
void rotations() {
    for (auto actor : {Character::base, Character::metsa, Character::mitty}) {
        Sim sim;
        sim.chars[0] = actor;
        sim.f.ready = {true, true, true};
        std::vector<int> durations;
        const auto keys = sim.turn(durations);
        if (actor == Character::base)
            check(keys == std::vector<int>({'R', 'E', 'Q', '2'}), "default ordered skills");
        if (actor == Character::metsa)
            check(keys == std::vector<int>({'R', 'E', 'Q', 1, '2'}) && durations[3] == 650, "Metsa heavy");
        if (actor == Character::mitty)
            check(keys == std::vector<int>({'E', 'Q', 1, 'R', '2'}) && durations[2] == 1400, "Mitty heavy");
    }
    for (bool burst : {false, true}) {
        Sim sim;
        sim.chars[0] = Character::morwyn;
        sim.chars[1] = Character::xiaoyu;
        // Both defer opening. The current character keeps her turn.
        sim.f.ready = {burst, true, true};
        std::vector<int> durations;
        const auto all = sim.turn(durations, true);
        std::vector<int> skills;
        for (int x : all)
            if (x != 1)
                skills.push_back(x);
        check(std::count(all.begin(), all.end(), 1) == (burst ? 9 : 11), "Morwyn count");
        check(skills ==
                  (burst ? std::vector<int>({'Q', 'E', 'R', 'E', '2'}) : std::vector<int>({'Q', 'E', 'E', '2'})),
              "Morwyn charges");
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i] == 1)
                check(durations[i] == 45, "normal attack pulse");
    }
    Sim rotation;
    rotation.chars = {Character::morwyn, Character::mitty, Character::metsa};
    rotation.f.team = {0, 3};
    std::vector<int> entered;
    for (int t = 0; t < 7; ++t) {
        std::vector<int> d;
        auto actions = rotation.turn(d);
        entered.push_back(actions.back() - '1');
    }
    check(entered == std::vector<int>({2, 1, 0, 2, 1, 0, 2}), "support order and deferred opener");
}
void interruptions() {
    Sim sim;
    sim.chars[0] = Character::mitty;
    auto heavy = sim.tick();
    check(heavy.action && heavy.action->holdMs == 1400, "charged attack missing");
    sim.f.boss.breakPrompt = true;
    auto shield = sim.tick();
    check(shield.releaseAttack && shield.action && shield.action->vk == 'F', "shield must cancel hold first");
    check(!sim.tick(200).action, "shield retry too soon");
    check(sim.tick(150).action->vk == 'F', "shield retry missing");
    sim.f.boss = {};
    sim.f.battle = false;
    sim.tick(801);
    check(!sim.combat.active(), "visible party 800ms leave");
    sim.f.battle = true;
    sim.tick();
    sim.f.team = {};
    sim.f.battle = false;
    check(sim.tick(3000).active, "cinematic grace");
    check(!sim.tick(3000).active, "hidden party 6s leave");
    sim.f.battle = true;
    check(!sim.tick().active, "battle HUD alone must not trigger");
    Sim rejected;
    rejected.chars[0] = Character::morwyn;
    rejected.chars[1] = Character::xiaoyu;
    rejected.f.ready = {false, true, false};
    int presses = 0, attacks = 0;
    for (int i = 0; i < 100; ++i) {
        auto out = rejected.combat.advance(rejected.f, rejected.now += 60, rejected.chars);
        if (!out.action)
            continue;
        if (out.action->vk == '2')
            break;
        if (out.action->vk == 'E')
            ++presses;
        if (out.action->vk == 1)
            ++attacks;
        rejected.combat.acknowledge(out.action->vk != 'E');
    }
    check(presses == 2 && attacks == 7, "failed E must skip charge-dependent attacks");
    Sim invalid;
    invalid.chars[0] = invalid.chars[1] = Character::mitty;
    check(!invalid.tick().active, "ambiguous team");
    Sim stalled;
    check(stalled.tick().action->vk == '2', "start switch");
    check(!stalled.tick(75).action, "switch retry rate");
    check(stalled.tick(25).action->vk == '2', "switch retry");
    check(!stalled.tick(5000).active, "unconfirmed switch timeout");
    Sim allDefault;
    allDefault.f.team = {0, 3};
    allDefault.chars = {Character::base, Character::base, Character::base};
    {
        const auto s = allDefault.tick();
        check(!s.active && s.error != nullptr, "all three default chars rejected");
    }
    for (int smallCount : {1, 2}) {
        Sim partialDefault;
        partialDefault.f.team = {0, smallCount};
        partialDefault.chars = {Character::base, Character::base, Character::base};
        check(partialDefault.tick().active, "small default team still enters");
    }
    {
        Sim burst;
        burst.f.team = {0, 3};
        burst.chars = {Character::metsa, Character::base, Character::base};
        check(burst.tick().active, "burst enter");
        burst.f.battle = false;
        burst.f.team = {};
        check(burst.tick(200).active, "burst hud hidden");
        burst.f.team = {0, 1};
        check(burst.tick(1800).active, "burst 1-slot flicker");
        burst.f.team = {0, 3};
        check(burst.tick(1000).active, "burst full party return");
        burst.f.battle = true;
        check(burst.tick(600).active, "burst boss bar returns");
        burst.f.battle = false;
        burst.f.team = {};
        check(burst.tick(200).active, "second burst hide");
        burst.f.team = {0, 3};
        check(burst.tick(3400).active, "party returned before boss check");
        check(!burst.tick(800).active, "clean leave after party returns");
    }
    {
        Sim flicker;
        flicker.f.team = {0, 3};
        flicker.chars = {Character::metsa, Character::base, Character::base};
        check(flicker.tick().active, "flicker enter");
        flicker.f.battle = false;
        flicker.f.team = {};
        check(flicker.tick(100).active, "flicker hide");
        flicker.f.team = {0, 3};
        check(flicker.tick(2900).active, "flicker show 1");
        flicker.f.team = {};
        check(flicker.tick(100).active, "flicker hide 2");
        flicker.f.team = {0, 3};
        check(flicker.tick(1900).active, "flicker show 2");
        flicker.f.team = {};
        check(!flicker.tick(1000).active, "flicker without battle signal times out at 6s");
    }
    {
        Sim swapBurst;
        swapBurst.f.team = {0, 2};
        swapBurst.chars[0] = Character::base;
        check(swapBurst.tick().action->vk == '2', "swapBurst start switch");
        swapBurst.f.team = {};
        check(swapBurst.tick(60).active, "swapBurst burst starts");
        check(swapBurst.tick(5200).active, "swap pauses timeout during hidden HUD");
        swapBurst.f.team = {1, 2};
        check(swapBurst.tick(60).active, "swap confirms after party returns");
    }
    {
        Sim swapTimeout;
        swapTimeout.f.team = {0, 2};
        swapTimeout.chars[0] = Character::base;
        check(swapTimeout.tick().action->vk == '2', "swapTimeout start");
        swapTimeout.f.team = {};
        check(swapTimeout.tick(60).active, "swapTimeout hide starts");
        check(swapTimeout.tick(5200).active, "swapTimeout waits past 5s while hidden");
        check(!swapTimeout.tick(5800).active, "hidden party switch still times out by 11s");
    }
    Sim state;
    state.f.marks[1] = 2;
    state.tick();
    check(state.combat.marks()[1] == 2, "first mark frame");
    state.f.marks[1] = 4;
    state.tick();
    check(state.combat.marks()[1] == 2, "unconfirmed marks");
    state.tick();
    check(state.combat.marks()[1] == 4, "confirmed marks");
}
void xiaoyu() {
    Sim sim;
    sim.f.team = {0, 1};
    sim.chars[0] = Character::xiaoyu;
    auto start = sim.tick();
    check(start.action && start.action->vk == 1 && start.action->holdMs == 45, "Xiaoyu normal");
    bool charged = false;
    for (int i = 0; i < 15; ++i) {
        auto s = sim.tick();
        if (s.action && s.action->holdMs == 650) {
            charged = true;
            break;
        }
    }
    check(charged, "Xiaoyu heavy charge");
    sim.f.fan = Fan{40, true};
    auto first = sim.tick(700);
    (void)first;
    sim.tick();
    bool heldAgain = false;
    for (int i = 0; i < 18; ++i) {
        auto s = sim.tick();
        heldAgain |= s.action && s.action->holdMs == 650;
    }
    check(!heldAgain, "bond normal attacks");
    sim.f.fan = Fan{8, true};
    sim.tick();
    sim.f.fan = Fan{60, false};
    sim.tick(1500);
    sim.tick();
    sim.tick();
    sim.tick(150);
    bool resumed = false;
    for (int i = 0; i < 30; ++i) {
        auto s = sim.tick();
        if (s.action && s.action->holdMs == 650) {
            resumed = true;
            break;
        }
    }
    check(resumed, "bond empty confirmation");
}
struct Profile {
    fs::path dir;
    Profile() {
        dir = fs::temp_directory_path() / (L"ok-ap-combat-regression-" + std::to_wstring(GetCurrentProcessId()) +
                                           L"-" + std::to_wstring(GetTickCount64()));
        check(fs::create_directory(dir), "private test profile");
    }
    ~Profile() {
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            fs::remove(it->path(), ec);
        fs::remove(dir, ec);
    }
};
void gameEntry(const fs::path& fixtures) {
    Profile profile;
    CharacterLibrary library(profile.dir);
    Frame f;
    f.place(fixtures / "team-jp.png", 1, 0, 1768, 215);
    Team captured{};
    check(library.capture(f, captured) && captured[0].index >= 0, "capture the active real HUD slot");
    check(library.bind(library.entries()[captured[0].index].id, Character::metsa),
          "bind form for end-to-end fight");
    Combat combat;
    check(!combat.step(f, 100, library).active, "party portraits without battle HUD never dispatch");
    f.place(fixtures / "timers.png", 3, 0, 835, 146);
    f.place(fixtures / "skills.png", 4, 0, 1584, 938);
    auto started = combat.step(f, 1000, library);
    check(started.active && started.action && started.action->vk == 'R',
          "battle entry from pixels through library/scheduler");
    combat.acknowledge(true);
    f.place(fixtures / "skills.png", 4, 3, 1584, 938);
    auto action = combat.step(f, 1300, library);
    check(action.action && action.action->vk == 1 && action.action->holdMs == 650,
          "recognized Metsa heavy from same party");
    combat.acknowledge(true);
    f.clear();
    f.place(fixtures / "team-jp.png", 1, 0, 1768, 215);
    check(!combat.step(f, 2200, library).active, "leave battle after HUD drops for 800 ms");
}
void portraits(const fs::path& fixtures) {
    Frame cn, jp;
    cn.place(fixtures / "team-cn.png", 1, 0, 1768, 215);
    jp.place(fixtures / "team-jp.png", 1, 0, 1768, 215);
    Profile profile;
    CharacterLibrary library(profile.dir);
    Team t{};
    check(library.capture(cn, t), "capture");
    check(library.entries().size() == 3 && t[0].index >= 0, "captured three party slots");
    const auto id = library.entries()[t[0].index].id;
    check(library.bind(id, Character::starborn), "bind Starborn");
    {
        auto path = profile.dir / (id + ".png");
        const auto original = GetFileAttributesW(path.c_str());
        check(original != INVALID_FILE_ATTRIBUTES &&
                  SetFileAttributesW(path.c_str(), original | FILE_ATTRIBUTE_READONLY),
              "stage protected PNG");
        const bool erased = library.erase(id);
        SetFileAttributesW(path.c_str(), original);
        check(!erased && library.reload() && library.entries().size() == 3 && fs::exists(path),
              "PNG failure rolls back index");
    }
    {
        auto path = profile.dir / L"bindings.json";
        const auto original = GetFileAttributesW(path.c_str());
        check(original != INVALID_FILE_ATTRIBUTES &&
                  SetFileAttributesW(path.c_str(), original | FILE_ATTRIBUTE_READONLY),
              "stage protected index");
        Team attempted{};
        const bool saved = library.capture(jp, attempted);
        SetFileAttributesW(path.c_str(), original);
        size_t pngCount = 0;
        for (const auto& item : fs::directory_iterator(profile.dir))
            pngCount += item.path().extension() == L".png";
        check(!saved && library.reload() && library.entries().size() == 3 && pngCount == 3,
              "failed batch leaves no orphan portraits");
    }
    CharacterLibrary opened(profile.dir);
    const auto team = opened.observe(jp);
    check(team[1].character == Character::starborn && team[1].similarity >= .82,
          "JP portrait matched different slot");
    Team newer{};
    check(opened.capture(jp, newer), "alternate capture");
    const auto second = opened.entries()[newer[1].index].id;
    check(second != id && opened.bind(second, Character::base), "alternate appearance has independent UUID");
    check(opened.observe(jp)[1].character == Character::base &&
              opened.observe(cn)[0].character == Character::starborn,
          "independent rebind");
    check(opened.erase(id) && !fs::exists(profile.dir / (id + ".png")), "erase");
    check(opened.observe(cn)[0].character == Character::base, "unbound fallback");
    auto oldCount = opened.entries().size();
    const auto missing = opened.entries().back().id;
    fs::remove(profile.dir / (missing + ".png"));
    check(opened.reload() && opened.entries().size() == oldCount && !opened.entries().back().image,
          "missing PNG retained as editable binding");
    std::ofstream(profile.dir / "bindings.json", std::ios::trunc) << "{broken";
    check(!opened.reload() && !opened.bind(second, Character::mitty), "malformed index never overwritten");
}
struct WindowTest {
    HDESK desktop;
    fs::path fixtures;
};
DWORD WINAPI windowTest(void* parameter) {
    auto& test = *static_cast<WindowTest*>(parameter);
    if (!SetThreadDesktop(test.desktop))
        return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        Frame screen;
        screen.place(test.fixtures / "team-cn.png", 1, 0, 1768, 215);
        Profile tmp;
        CharacterLibrary lib(tmp.dir);
        Team team{};
        check(lib.capture(screen, team), "prepare offline UI");
        HWND manager = showCharactersWindow(nullptr, lib);
        check(manager && charactersWindow() == manager, "open native character management window");
        HWND list = GetDlgItem(manager, 804), combo = GetDlgItem(manager, 805);
        check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 3, "manager library row count");
        check(SendMessageW(combo, CB_GETCOUNT, 0, 0) == 24, "all characters including default");
        const auto key = lib.entries()[1].id;
        SendMessageW(list, LB_SETCURSEL, 1, 0);
        SendMessageW(manager, WM_COMMAND, MAKEWPARAM(804, LBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
        SendMessageW(combo, CB_SETCURSEL, static_cast<int>(Character::mitty), 0);
        SendMessageW(manager, WM_COMMAND, MAKEWPARAM(805, CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
        SendMessageW(GetDlgItem(manager, 806), BM_CLICK, 0, 0);
        check(lib.entries()[1].id == key && lib.entries()[1].binding == "Mitty", "edit exact historical UUID");
        check(SendDlgItemMessageW(manager, 831, CB_GETCURSEL, 0, 0) == static_cast<int>(Character::mitty),
              "slot binding updated");
        SendMessageW(GetDlgItem(manager, 807), BM_CLICK, 0, 0);
        check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 2 && !IsWindowEnabled(GetDlgItem(manager, 831)),
              "deletion updates both views");
        SendMessageW(GetDlgItem(manager, 802), BM_CLICK, 0, 0);
        wchar_t info[128]{};
        GetDlgItemTextW(manager, 808, info, 128);
        check(!charactersCapturing() && std::wcsstr(info, L"请先打开游戏"), "capture without private test game");
        DestroyWindow(manager);
        check(!charactersWindow(), "manager closed");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "character window: %s\n", e.what());
        if (charactersWindow())
            DestroyWindow(charactersWindow());
        return 1;
    }
    return 0;
}
void privateWindow(const fs::path& fixtures) {
    const auto name = L"OkApCombatLibraryTest" + std::to_wstring(GetCurrentProcessId());
    WindowTest test{CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr), fixtures};
    check(test.desktop != nullptr, "private desktop");
    HANDLE thread = CreateThread(nullptr, 0, windowTest, &test, 0, nullptr);
    DWORD result = 1;
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        GetExitCodeThread(thread, &result);
        CloseHandle(thread);
    }
    CloseDesktop(test.desktop);
    check(result == 0, "private window test");
}
} // namespace
void newCharactersAndFlash(const fs::path& fixtures) {
    // 1. Shalle: Q -> E -> (<2 marks) 2 hits -> 850ms spear -> R -> 450ms -> 850ms spear -> switch.
    {
        Sim sim;
        sim.chars = {Character::shalle, Character::xiaoyu};
        sim.f.ready = {true, true, true};
        std::vector<int> d;
        const auto keys = sim.turn(d);
        check(keys == std::vector<int>({'Q', 'E', 1, 1, 1, 'R', 1, '2'}), "Shalle full burst rotation");
        check(d[2] == 45 && d[3] == 45 && d[4] == 850 && d[6] == 850, "Shalle spear hold durations");
    }
    // Shalle without R and >=2 water+light marks: Q -> E -> spear -> 2 hits -> spear -> switch.
    {
        Sim sim;
        sim.chars = {Character::shalle, Character::xiaoyu};
        sim.f.ready = {false, true, true};
        sim.f.marks[static_cast<int>(Element::water)] = 1;
        sim.f.marks[static_cast<int>(Element::light)] = 1;
        std::vector<int> d;
        const auto keys = sim.turn(d);
        check(keys == std::vector<int>({'Q', 'E', 1, 1, 1, 1, '2'}), "Shalle mark follow-up rotation");
        check(d[2] == 850 && d[3] == 45 && d[4] == 45 && d[5] == 850, "Shalle mark spear durations");
    }

    // 2. Luruka: default (Q + 2xE + R), half heavy (Q + hit + 1600ms + 2xE + R), and skipActiveShred.
    {
        Sim sim;
        sim.chars = {Character::luruka, Character::metsa};
        sim.f.ready = {true, true, true};
        std::vector<int> d;
        const auto keys = sim.turn(d, /*extraCharge=*/true);
        check(keys == std::vector<int>({'Q', 'E', 'E', 'R', '2'}), "Luruka default rotation");
    }
    {
        Sim sim;
        sim.chars = {Character::luruka, Character::metsa};
        sim.f.ready = {true, true, true};
        CombatConfig cfg{};
        cfg.lurukaHeavyMode = LurukaHeavyMode::half;
        cfg.lurukaSkipActiveShred = true;
        std::vector<int> d;
        const auto keys = sim.turn(d, true, cfg);
        check(keys == std::vector<int>({'Q', 1, 1, 'E', 'E', 'R', '2'}), "Luruka half-heavy debuff rotation");
        check(d[1] == 45 && d[2] == 1600, "Luruka pre-attack + 1600ms half heavy");
        // Confirm swap to Metsa (slot 1), finish Metsa's turn to swap back to Luruka (slot 0) while 24s def shred is active!
        std::vector<int> dm;
        sim.f.ready = {false, false, false};
        sim.turn(dm, false, cfg); // Metsa completes and switches back to slot 0
        sim.f.ready = {false, true, true};
        std::vector<int> d2;
        const auto keys2 = sim.turn(d2, true, cfg);
        check(keys2 == std::vector<int>({'Q', 'E', 'E', '2'}), "Luruka skips heavy while def-shred timer active");
    }

    // 3. Cathbelle: C1 uses 900ms heavy after E; yellow flash parry triggers 900ms heavy3 counterattack!
    {
        Sim sim;
        sim.chars = {Character::cathbelle, Character::xiaoyu};
        sim.f.ready = {false, true, true};
        CombatConfig cfg{};
        cfg.cathbelleC1 = true;
        std::vector<int> d;
        const auto keys = sim.turn(d, false, cfg);
        check(keys.size() >= 3 && keys[0] == 'Q' && keys[1] == 'E' && keys[2] == 1 && d[2] == 900,
              "Cathbelle C1 E -> 900ms heavy3");
    }
    {
        Sim sim;
        sim.chars = {Character::cathbelle, Character::xiaoyu};
        sim.f.ready = {false, false, false};
        CombatConfig cfg{};
        cfg.flashDefense = true;
        cfg.flashSampleHz = 60;
        cfg.flashDodgeVk = VK_LSHIFT;
        cfg.flashParryVk = VK_RBUTTON;
        // Start turn (normal attack hit 1), then trigger yellow flash while frameAction is unblocked.
        auto first = sim.tick(60, true, cfg);
        check(first.active && first.action && first.action->vk == 1, "Cathbelle starts combo");
        sim.f.flash = FlashColor::yellow;
        auto parry = sim.tick(60, true, cfg);
        check(parry.action && parry.action->vk == VK_RBUTTON && parry.action->holdMs == 80,
              "Yellow flash fires 80ms parry");
        sim.f.flash = FlashColor::none;
        // Next turn starts fresh, consumes recent parry event -> 80ms settle -> 900ms heavy3!
        bool sawParryHeavy = false;
        for (int i = 0; i < 10; ++i) {
            auto s = sim.tick(60, true, cfg);
            if (s.action && s.action->vk == 1 && s.action->holdMs == 900) {
                sawParryHeavy = true;
                break;
            }
        }
        check(sawParryHeavy, "Cathbelle follows yellow parry with 900ms heavy3");
    }

    // 4. Ruby: fires existing ammo until 0, then heavy/E reload, and prioritizes R burst on boss break.
    {
        Sim sim;
        sim.chars = {Character::ruby, Character::xiaoyu};
        sim.f.ready = {true, true, true};
        sim.f.marks[static_cast<int>(Element::fire)] = 1;
        sim.f.rubyAmmo = 3;
        bool sawQ = false, sawE = false, sawR = false, sawSwitch = false;
        int shots = 0;
        for (int i = 0; i < 400; ++i) {
            if (shots == 2) sim.f.rubyAmmo = 0; // empty existing magazine quickly
            if (sawE && shots >= 4) sim.f.rubyAmmo = 0; // empty reloaded magazine quickly
            auto s = sim.tick(100);
            if (!s.action) continue;
            if (s.action->vk == 'Q') { sawQ = true; sim.f.ready[2] = false; }
            else if (s.action->vk == 'E') { sawE = true; sim.f.ready[1] = false; sim.f.rubyAmmo = 2; }
            else if (s.action->vk == 'R') { sawR = true; sim.f.ready[0] = false; }
            else if (s.action->vk == 1) ++shots;
            else if (s.action->vk == '2') { sawSwitch = true; break; }
        }
        check(sawQ && sawE && sawR && shots >= 4 && sawSwitch, "Ruby ammo-driven magazine + burst rotation");
    }

    // 5. Built-in 24 character portraits recognize real party portraits with an empty user profile!
    {
        Profile empty;
        CharacterLibrary builtinLib(empty.dir, /*useBuiltins=*/true);
        Frame f;
        f.place(fixtures / "team-cn.png", 1, 0, 1768, 215);
        const auto observed = builtinLib.observe(f);
        int recognized = 0;
        for (const auto& m : observed)
            if (m.character != Character::base && m.index < 0 && m.similarity >= 0.78)
                ++recognized;
        check(recognized >= 1, "built-in portraits recognize characters without manual capture");
    }
}

int main(int argc, char** argv) {
    Gdiplus::GdiplusStartupInput opts;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &opts, nullptr) != Gdiplus::Ok)
        return 1;
    int status = 0;
    try {
        const fs::path fixtures = argc > 1 ? argv[1] : "tests/combat/fixtures";
        rotations();
        interruptions();
        xiaoyu();
        newCharactersAndFlash(fixtures);
        portraits(fixtures);
        gameEntry(fixtures);
        privateWindow(fixtures);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "combat regression: %s\n", e.what());
        status = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
