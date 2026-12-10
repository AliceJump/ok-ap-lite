#include "scaled_frame.h"
#include "combat/flash.h"
#include "combat/ruby_ammo.h"
#include <cstdio>

namespace {
using namespace lite;
using namespace lite::combat;

using combat_test::Frame;
void check(bool ok, const char* name, int index = 0) {
    if (!ok) {
        std::fprintf(stderr, "combat HUD: %s sample %d\n", name, index);
        throw std::runtime_error("mismatch");
    }
}
void checkHud(const std::filesystem::path& fixtures, int width) {
    combat_test::ScaledFrame f(width);
    check(!battleVisible(f), "empty");
    for (int i = 0; i < 3; ++i) {
        f.clear();
        f.place(fixtures / "timers.png", 3, i, 835, 146);
        check(battleVisible(f), "timer", i);
    }
    f.clear();
    f.place(fixtures / "enemy_bar.png", 1, 0, 936, 440);
    check(battleVisible(f), "enemy");
    // Removing the nearby element badge above the bar must reject a lone red bar.
    for (int y = 462; y < 488; ++y)
        for (int x = 936; x < 964; ++x)
            f.pixels[y * 1920 + x] = 0;
    f.changed = true;
    check(!battleVisible(f), "enemy bar without element badge");
    f.clear();
    f.place(fixtures / "wood_enemy_bar.png", 1, 0, 637, 313);
    check(battleVisible(f), "wood enemy bar");
    f.clear();
    f.place(fixtures / "bright_enemy_badges.png", 1, 0, 648, 400);
    check(battleVisible(f), "bright enemy badges");
    f.clear();
    f.place(fixtures / "distant_enemy.png", 1, 0, 862, 444);
    check(battleVisible(f), "distant enemy");
    f.clear();
    f.place(fixtures / "tilted_enemy.png", 1, 0, 1160, 408);
    check(battleVisible(f), "tilted enemy");
    f.clear();
    f.place(fixtures / "boss_bar.png", 1, 0, 643, 82);
    check(battleVisible(f), "boss");
    const auto fullBossWidth = bossHealthWidth(f);
    check(fullBossWidth.has_value() && *fullBossWidth >= 445 && *fullBossWidth <= 485, "boss health width full");
    for (int y = 94; y < 103; ++y)
        for (int x = 1020; x < 1265; ++x)
            f.pixels[y * 1920 + x] = 0;
    f.changed = true;
    const auto partialBossWidth = bossHealthWidth(f);
    check(partialBossWidth.has_value() && *partialBossWidth < *fullBossWidth && *partialBossWidth >= 340,
          "boss health width partial");
    f.clear();
    check(!bossHealthWidth(f).has_value(), "boss health width absent");
    check(!onFootAttackVisible(f), "on-foot attack absent");
    f.place(fixtures / "attack_mouse.png", 1, 0, 1437, 1028);
    check(onFootAttackVisible(f), "on-foot attack mouse");
    f.clear();
    f.place(fixtures / "boss_bar.png", 1, 0, 643, 82);
    // Low-HP boss and white damage flash must still register battle visibility.
    for (int y = 93; y < 104; ++y)
        for (int x = 678; x < 1266; ++x)
            f.pixels[y * 1920 + x] = 0;
    f.changed = true;
    check(battleVisible(f), "boss low hp");
    for (int y = 93; y < 104; ++y)
        for (int x = 643; x < 678; ++x)
            f.pixels[y * 1920 + x] = 0xffffff;
    f.changed = true;
    check(battleVisible(f), "boss damage flash");
    if (width == 1920) {
        f.clear();
        for (int offset = 0; offset < 3; ++offset)
            for (int x = 655 + offset; x < 1265; x += 3) {
                f.pixels[(88 + offset) * 1920 + x] = 0xffffff;
                f.pixels[(106 + offset) * 1920 + x] = 0xffffff;
            }
        f.changed = true;
        check(!battleVisible(f), "scattered highlights");
    }
    for (int i = 0; i < 3; ++i) {
        f.clear();
        f.place(fixtures / "xiaoyu_attacks.png", 3, i, 860, 600);
        check(!battleVisible(f), "xiaoyu attack trail", i);
    }
    for (int i = 0; i < 7; ++i) {
        f.clear();
        f.place(fixtures / "shield_prompts.png", 7, i, 1005, 389);
        check(!readBoss(f).breakPrompt, "bare F prompt", i);
        f.place(fixtures / "boss_states.png", 7, i, 640, 72);
        const auto boss = readBoss(f);
        check(boss.fury == (i == 3) && boss.breakPrompt == (i == 2) && boss.broken == (i >= 4), "boss state", i);
    }
    const bool ready[][3]{{true, true, true}, {false, false, true}, {false, true, false}, {false, false, false}};
    for (int i = 0; i < 4; ++i) {
        f.clear();
        f.place(fixtures / "skills.png", 4, i, 1584, 938);
        for (int j = 0; j < 3; ++j)
            check(skillReady(f, static_cast<Skill>(j), width < 1920) == ready[i][j], "skill", 3 * i + j);
        f.clear();
        f.place(fixtures / "fan_states.png", 4, i, 1100, 650);
        auto fan = readFan(f);
        check(fan && fan->bonded() == (i >= 2) && (i != 3 || fan->angle < 30), "fan", i);
    }
    const Marks marks[]{{},
                        {{0, 1}},
                        {{0, 2}},
                        {{0, 3}},
                        {{0, 4, 0, 2, 1, 0, 0, 1}},
                        {{1, 5, 0, 0, 2, 0, 0, 1}},
                        {{0, 5, 0, 3, 3, 0, 0, 2}},
                        {{0, 4, 0, 0, 2, 0, 1, 5}},
                        {{0, 1, 0, 2, 3, 0, 0, 1}},
                        {{0, 4, 0, 0, 2, 0, 0, 5, 1}}};
    for (int i = 0; i < 10; ++i) {
        f.clear();
        f.place(fixtures / "element_marks.png", 10, i, 750, 943);
        check(readMarks(f) == marks[i], "marks", i);
    }
    // The help illustrations describe the nine source colors. Their crops
    // are aligned to the reference HUD only at 1080p in the upstream test.
    for (int i = 0; width == 1920 && i < 8; ++i) {
        f.clear();
        f.place(fixtures / "mark_colors.png", 9, i, 919, 943);
        Marks expected{};
        expected[i] = 5;
        check(readMarks(f) == expected, "element help", i);
    }
    f.clear();
    f.place(fixtures / "team-jp.png", 1, 0, 1768, 215);
    const auto team = readTeam(f);
    check(team.count == 3 && team.current == 0, "party");

    if (width == 1920) {
        // Timer toggle in BattleEvidenceOptions.
        f.clear();
        f.place(fixtures / "timers.png", 3, 0, 835, 146);
        BattleEvidenceOptions noTimer{};
        noTimer.detectTimer = false;
        check(battleVisible(f), "timer default on");
        check(!battleVisible(f, noTimer), "timer disabled suppresses timer-only battle");

        // Flash detector: draw synthetic red & yellow crosses in 1920x1080 space.
        auto drawCross = [&](int cx960, int cy540, std::uint32_t armRgb, std::uint32_t coreRgb) {
            f.clear();
            auto put960 = [&](int x, int y, std::uint32_t c) {
                if (x < 0 || x >= 960 || y < 0 || y >= 540) return;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx)
                        f.pixels[(2 * y + dy) * 1920 + (2 * x + dx)] = c;
            };
            for (int dx = -70; dx <= 70; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    put960(cx960 + dx, cy540 + dy, armRgb);
            for (int dy = -70; dy <= 70; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    put960(cx960 + dx, cy540 + dy, armRgb);
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                    put960(cx960 + dx, cy540 + dy, coreRgb);
            f.changed = true;
        };
        drawCross(480, 270, 0xffff3030u, 0xfffff8f8u);
        check(readCombatFlash(f) == FlashColor::red, "red flash cross interior");
        // Red cross outside centerBounds (x < 112) must be rejected.
        drawCross(80, 270, 0xffff3030u, 0xfffff8f8u);
        check(readCombatFlash(f) == FlashColor::none, "red flash outside centerBounds rejected");
        // Yellow cross interior & edge-clipped yellow cross both accepted.
        drawCross(480, 270, 0xffffe040u, 0xffffffe0u);
        check(readCombatFlash(f) == FlashColor::yellow, "yellow flash cross interior");
        drawCross(30, 270, 0xffffe040u, 0xffffffe0u);
        check(readCombatFlash(f) == FlashColor::yellow, "yellow flash cross edge-clipped");

        // FlashResponse debounce state machine.
        FlashResponse fr(60);
        check(fr.observe(FlashColor::red, 100) == FlashColor::red, "flash fires on first match");
        check(fr.observe(FlashColor::red, 120) == FlashColor::none, "flash suppressed inside window");
        fr.resetConfirmation();
        check(fr.observe(FlashColor::red, 140) == FlashColor::red, "flash retries after resetConfirmation");
        check(fr.observe(FlashColor::none, 200) == FlashColor::none, "none within window");
        check(fr.observe(FlashColor::none, 500) == FlashColor::none, "none clears after window");
        check(fr.observe(FlashColor::red, 520) == FlashColor::red, "next flash fires after expiry");

        // Ruby ammo HUD: synthetic gear + star + arc + digit '0' (hole rule, no OCR) & '12' (mock OCR).
        auto drawRubyHudBase = [&](int gx, int gy) {
            f.clear();
            auto put = [&](int rx, int ry) {
                if (rx >= 0 && rx < 340 && ry >= 0 && ry < 345)
                    f.pixels[(545 + ry) * 1920 + (1010 + rx)] = 0xffffffffu;
            };
            // Gear: 24x21 hollow ring (~210px area, inside 160..270)
            for (int y = 0; y < 21; ++y)
                for (int x = 0; x < 24; ++x)
                    if (x < 3 || x >= 21 || y < 3 || y >= 18)
                        put(gx + x, gy + y);
            // Star: >=17 pixels in [gy-5..gy+9, gx+31..gx+50]
            for (int y = 0; y < 5; ++y)
                for (int x = 0; x < 5; ++x)
                    put(gx + 35 + x, gy + y);
            // Arc: >=13 pixels in [gy-28..gy-13, gx+5..gx+30]
            for (int x = 8; x < 25; ++x)
                put(gx + x, gy - 20);
        };
        drawRubyHudBase(120, 120);
        // Draw hollow '0' digit (w=18, h=28) at dx=gx-22, dy=gy-24 so bottom=gy+4
        for (int y = 0; y < 28; ++y)
            for (int x = 0; x < 18; ++x)
                if (x < 3 || x >= 15 || y < 3 || y >= 25)
                    f.pixels[(545 + 120 - 24 + y) * 1920 + (1010 + 120 - 22 + x)] = 0xffffffffu;
        f.changed = true;
        check(readRubyAmmo(f) == 0, "ruby ammo zero detected via hole rule");

        drawRubyHudBase(120, 120);
        // Draw two digits: '1' (w=6, h=28) + '2' (w=16, h=28)
        for (int y = 0; y < 28; ++y)
            for (int x = 0; x < 6; ++x)
                f.pixels[(545 + 120 - 24 + y) * 1920 + (1010 + 120 - 30 + x)] = 0xffffffffu;
        for (int y = 0; y < 28; ++y)
            for (int x = 0; x < 16; ++x)
                if (y < 3 || y >= 25 || (y >= 12 && y < 15) || (y < 14 && x >= 13) || (y >= 14 && x < 3))
                    f.pixels[(545 + 120 - 24 + y) * 1920 + (1010 + 120 - 20 + x)] = 0xffffffffu;
        f.changed = true;
        check(readRubyAmmo(f) == 12, "ruby ammo 12 via built-in structural fallback");
        check(readRubyAmmo(f, [](const Image&) { return std::pair<std::string, float>{"11", 0.95f}; }) == 11,
              "ruby ammo custom recognizer");
    }
}
} // namespace
int main(int argc, char** argv) {
    Gdiplus::GdiplusStartupInput opts;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &opts, nullptr) != Gdiplus::Ok)
        return 1;
    int status = 0;
    try {
        for (int width : {1280, 1920, 2560})
            checkHud(argc > 1 ? argv[1] : "tests/combat/fixtures", width);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        status = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
