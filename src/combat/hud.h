#pragma once
#include "../vision.h"
#include <array>
#include <cstdint>
#include <optional>

namespace lite::combat {

struct TeamHud {
    int current = -1;
    int count{};
    explicit operator bool() const { return current >= 0 && current < count; }
};
struct BossHud {
    bool fury{}, breakPrompt{}, broken{}, present{};
};
struct BattleEvidenceOptions {
    double barThreshold = 0.55;
    double redThreshold = 1.0;
    bool detectTimer = true;
};
struct Fan {
    int angle{};
    bool lit{};
    bool bonded() const { return lit && angle <= 56; }
};
enum class Element { fire, water, ice, wind, wood, earth, lightning, light, dark, count };
using Marks = std::array<int, static_cast<int>(Element::count)>;

inline constexpr int kBossBarWidth = 610;

bool battleVisible(Reader& reader, BattleEvidenceOptions options = {});
bool onFootAttackVisible(Reader& reader);
std::optional<int> bossHealthWidth(Reader& reader);
std::array<double, 3> badgeContrasts(Reader& reader);
TeamHud readTeam(Reader& reader);
BossHud readBoss(Reader& reader);
enum class Skill { r, e, q };
bool skillReady(Reader& reader, Skill skill, bool smallClient = false);
Marks readMarks(Reader& reader);
std::optional<Fan> readFan(Reader& reader);

} // namespace lite::combat
