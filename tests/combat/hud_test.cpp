#include "scaled_frame.h"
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
