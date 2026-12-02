#pragma once
#include "runtime.h"
#include <array>

namespace lite::daily {
struct DailyOptions {
    bool home = true, commission = false, claim = false;
    bool report = true, openReport = false, multi = false, independent = false;
};
struct CommissionOptions {
    std::wstring stage = L"银光闪闪";
    bool gameAuto = false;
};
struct ClaimOptions {
    bool deleteReadMail = true;
};
struct CommissionStage {
    const wchar_t* name; // upstream configuration key, stable across UI/game locales
    const wchar_t* japanese;
    Page group;
    int cost;
};
inline constexpr std::array<CommissionStage, 20> commissionStages{
    {{L"银光闪闪", L"銀の輝き", Page::material, 30},    {L"结晶萃取", L"結晶抽出", Page::material, 30},
     {L"千锤百炼", L"千錘百錬", Page::material, 30},    {L"无惧之战砧", L"恐れなき戦場", Page::boss, 30},
     {L"凋零的挽歌", L"凋落の挽歌", Page::boss, 30},    {L"温和的雷鸣", L"穏やかな雷鳴", Page::boss, 30},
     {L"深巢梦魇", L"深巣の悪夢", Page::boss, 30},      {L"林间幻梦", L"森に舞う幻夢", Page::boss, 30},
     {L"吞噬之渊", L"貪食の深淵", Page::boss, 30},      {L"焚灼之域", L"灼熱の領域", Page::boss, 30},
     {L"苍雷之卫", L"蒼雷の護り", Page::equipment, 40}, {L"烈炎之佑", L"烈炎の護り", Page::equipment, 40},
     {L"常青之庇", L"常青の庇護", Page::equipment, 40}, {L"湍流之守", L"急流の護り", Page::equipment, 40},
     {L"丘薮之陲", L"丘陵の辺境", Page::equipment, 40}, {L"长风之护", L"大気の護り", Page::equipment, 40},
     {L"厚岩之盾", L"厚岩の重盾", Page::equipment, 40}, {L"严寒之屏", L"厳寒の壁", Page::equipment, 40},
     {L"日月之捍", L"日月の守り", Page::equipment, 40}, {L"急炽之御", L"急熾の守り", Page::equipment, 40}}};
} // namespace lite::daily
