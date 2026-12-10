#include "daily/commission.h"
#include "daily/fight.h"
#include "collection/ocr_fix.h"
#include "text_button.h"
#include "../combat/frame.h"
#include <cstdio>
#include <cstring>

namespace {
using namespace lite;
using namespace lite::daily;
using Kind = Action::Kind;
namespace fs = std::filesystem;
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
struct Screen final : Frame {
    combat_test::Frame canvas;
    Page page = Page::material;
    int automatic = -1;
    enum class Text { ready, pending, unavailable } text = Text::ready;
    unsigned ocrCalls{};
    std::wstring energy = L"180/240", title = L"", listing = L"", objective = L"";
    std::vector<TextHit> rewardHits;
    bool useRewardHits{};
    Reader& pixels() override { return canvas; }
    bool loading() override { return false; }
    std::optional<Rect> find(const char* key, Rect, Filter, double) override {
        auto is = [&](const char* s) { return std::strcmp(key, s) == 0; };
        if ((automatic == 1 && is("auto_combat_setting")) || (automatic == 0 && is("auto_combat_check")) ||
            (page == Page::material && is("commission_daily_material_check")) ||
            (page == Page::equipment && is("commission_daily_equipment_check")) ||
            (page == Page::boss && is("commission_daily_boss_check")) || (page == Page::main && is("char_button")) ||
            (page == Page::shop && is("shop_check")))
            return Rect{100, 100, 8, 8};
        return {};
    }
    std::vector<TextHit> ocr(Rect r) override {
        ++ocrCalls;
        if(text==Text::pending)throw OcrPending{};
        if(text==Text::unavailable)throw OcrUnavailable{};
        if (useRewardHits && r.x >= 400 && r.x <= 440 && r.y >= 370 && r.y <= 390)
            return rewardHits;
        const auto& value = r.x > 1600 ? energy : r.x > 1200 ? title : r.x > 80 ? listing : objective;
        if (value.empty())
            return {};
        return {{value, .95, {r.x + 1, r.y + 2, 5, 6}}};
    }
    void clear() {
        automatic = -1;
        page = Page::unknown;
        canvas.clear();
        title.clear();
        listing.clear();
        objective.clear();
        rewardHits.clear();
        useRewardHits = false;
    }
    void erase(int x, int y, int w, int h, unsigned p) {
        for (int i = 0; i < h; ++i)
            std::fill_n(canvas.pixels.begin() + 1920 * (y + i) + x, w, p);
    }
};
void replay(const fs::path& dir, const char* locale) {
    Commission task;
    Navigation nav;
    Screen f;
    CommissionOptions options;
    options.gameAuto = true;
    const auto named = [&](const char* part) { return dir / (std::string(locale) + "-" + part + ".png"); };
    f.canvas.place(named("start"), 1, 0, 1100, 912);
    auto start = task.step(f, nav, options, 1000);
    expect(start.action.kind == Kind::click && start.action.position.x >= 1382 &&
               start.action.position.x <= 1771 && start.action.position.y >= 917 && start.action.position.y <= 972,
           "start button");
    f.clear();
    f.automatic = 0;
    auto initial = task.step(f, nav, options, 1500);
    expect(initial.action.kind == Kind::key && initial.action.value == 0x70, "enable F1");
    expect(task.step(f, nav, options, 2200).action.kind == Kind::none, "respect action settling");
    f.automatic = 1;
    expect(task.step(f, nav, options, 3100).action.kind == Kind::none, "confirmed game auto");
    f.automatic = 0;
    expect(task.step(f, nav, options, 4700).action.kind == Kind::none, "do not re-enable during chest animation");
    f.clear();
    f.canvas.place(named("result"), 1, 0, 1140, 910);
    auto result = task.step(f, nav, options, 6400);
    expect(result.action.kind == Kind::click && result.action.position.x >= 1153 &&
               result.action.position.x <= 1411,
           "return button");
    f.clear();
    f.page = Page::material;
    task.step(f, nav, options, 6600);
    f.energy = L"２９／２４０";
    auto exit = task.step(f, nav, options, 6800);
    expect(exit.status != Status::failed, "below power");
    f.clear();
    f.page = Page::main;
    expect(task.step(f, nav, options, 10000).status == Status::done, "finish at main page");
    // Remove only target text. Adjacent team/retry buttons remain visible.
    f.clear();
    f.canvas.place(named("start"), 1, 0, 1100, 912);
    f.erase(1500, 930, 150, 28, f.canvas.pixels[944 * 1920 + 1490]);
    expect(!findTextButton(f.canvas, relative(.728, .851, .914, .897), goldTextButton(.15, .85)), "blank start");
    f.clear();
    f.canvas.place(named("result"), 1, 0, 1140, 910);
    f.erase(1240, 930, 85, 28, f.canvas.pixels[944 * 1920 + 1230]);
    expect(!findTextButton(f.canvas, relative(.608, .853, .727, .894), darkTextButton(.15, .85, .80)),
           "blank return");
    f.clear();
    f.canvas.place(named("list"), 1, 0, 1590, 755);
    f.title = std::string(locale) == "jp" ? L"銀の輝き" : L"银光闪闪";
    expect(commissionPageFallback(f, Page::material) && !commissionPageFallback(f, Page::boss),
           "multilingual solo-page fallback");
}
void optionalPageFallback(const fs::path& fixtures) {
    Screen f;
    f.clear();f.page=Page::shop;
    // A genuine solo-button crop makes the optional commission recognizer
    // consult OCR before the routing graph reaches the shop's visual marker.
    f.canvas.place(fixtures/"cn-list.png",1,0,1590,755);
    Navigation nav;
    f.text=Screen::Text::unavailable;
    const auto step=nav.go(f,Page::home,1000);
    expect(f.ocrCalls && step.status==Status::running && step.action.kind==Kind::key && step.action.value==VK_ESCAPE,
           "optional text recognition aborted a visual navigation route");
    f.text=Screen::Text::pending;nav.reset();
    bool pending=false;
    try {nav.go(f,Page::home,1100);} catch(const OcrPending&) {pending=true;}
    expect(pending,"a pending recognition was treated as an unavailable component");
    f.text=Screen::Text::unavailable;nav.reset();
    Commission task;bool required=false;
    try {task.step(f,nav,CommissionOptions{},1200);} catch(const OcrUnavailable&) {required=true;}
    expect(required,"daily commission swallowed the missing OCR on its required destination");
}
void scriptFight(const fs::path& fixtures) {
    Commission task;
    Navigation nav;
    CommissionOptions options;
    Screen f;
    f.automatic = 1;
    auto a = task.step(f, nav, options, 1000);
    expect(a.action.kind == Kind::key && a.action.value == 0x70, "turn off game auto before fighting");
    f.clear();
    f.automatic = 0;
    f.objective = L"調査へ向かう";
    a = task.step(f, nav, options, 2600);
    expect(a.action.kind == Kind::key && a.action.value == 'W' && a.action.holdMs == 600, "investigate movement");
    f.canvas.place(fixtures / "team-jp.png", 1, 0, 1768, 215);
    f.canvas.place(fixtures / "enemy_bar.png", 1, 0, 936, 440);
    auto battle=task.step(f, nav, options, 3400).action;
    expect(battle.kind == Kind::fight && battle.activeDeadline > 3400 && battle.activeDeadline <= 483400,
           "real battle HUD must dispatch with the commission deadline");
    Commission timed=task;
    DelegatedFight delegation;
    delegation.begin(battle.activeDeadline);
    bool held=false;
    unsigned actions=0, releases=0;
    struct CombatTick { bool exclusive; unsigned nextMs; };
    auto step=[&] { ++actions; held=true; return CombatTick{true,60}; };
    auto stop=[&] { if(held) ++releases; held=false; };
    expect(delegation.poll(battle.activeDeadline-1,step,stop)==1 && held,"last combat tick must wake for the deadline");
    expect(!delegation.poll(battle.activeDeadline,step,stop) && !held && releases==1 && actions==1,
           "expired commission sent another attack or left a key held");
    expect(timed.step(f,nav,options,battle.activeDeadline).status==Status::failed,
           "commission resumed the same persistent combat HUD after its time limit");
    f.clear();
    f.automatic = 0;
    f.objective = L"Collect the reward";
    a = task.step(f, nav, options, 3700);
    expect(a.action.kind == Kind::key && a.action.value == 0x70, "enable game auto for chest");
    f.automatic = 1;
    expect(task.step(f, nav, options, 5300).action.kind == Kind::none, "wait for reward animation");
}
void stagesAndScroll(const fs::path& fixtures) {
    expect(commissionStages.size() == 20, "all stages");
    for (auto& s : commissionStages) {
        expect(commissionStage(s.name) == &s && commissionStageMatches(s, s.japanese) &&
                   commissionStageMatches(s, s.name),
               "stage metadata");
        expect(s.cost == (s.group == Page::equipment ? 40 : 30), "power cost");
    }
    expect(commissionStageMatches(commissionStages[2], L"千鍾百錬"), "alternative Japanese OCR glyph");
    expect(!commissionStageMatches(commissionStages[0], L"銀の輝き 別の項目"), "don't click partial OCR hits");
    Commission c;
    Navigation n;
    CommissionOptions opts;
    Screen f;
    f.energy = L"80/160";
    auto out = c.step(f, n, opts, 1000);
    expect(out.action.kind == Kind::scroll && out.action.value == 10, "scroll in stage list");
    c.step(f, n, opts, 1200);
    out = c.step(f, n, opts, 1400);
    expect(out.action.kind == Kind::scroll && out.action.value == -50, "unchanged list rewound");
    f.listing = L"銀の輝き";
    out = c.step(f, n, opts, 1600);
    expect(out.action.kind == Kind::click, "select stage by OCR");
    c.reset();n.reset();
    ocrfix::reload(fixtures.parent_path().parent_path()/"collection"/"fixtures"/"ocr_fix");
    f.listing=L"銀光閃閃";
    out=c.step(f,n,opts,1700);
    expect(out.action.kind==Kind::click && f.listing==L"銀光閃閃","custom OCR spelling did not reach the stage selection action");
    ocrfix::reload();
    c.reset();
    n.reset();
    f.energy = L"??";
    f.listing.clear();
    out = c.step(f, n, opts, 2000);
    expect(out.status == Status::running && out.action.kind == Kind::none, "unreadable stamina");
    expect(c.step(f, n, opts, 5100).status == Status::failed, "OCR timeout");
    c.reset();
    n.reset();
    opts.stage = L"unknown";
    expect(c.step(f, n, opts, 6000).status == Status::failed, "invalid stage");
}
void chestSettlementAndPower(const fs::path& fixtures) {
    for (const auto& stage : commissionStages) {
        expect(commissionStageMatches(stage, stage.traditional), "Traditional Chinese stage name did not match");
    }
    expect(commissionStageMatches(*commissionStage(L"千锤百炼"), L"千錘百錬"), "zh_TW variant 錬 did not match");
    expect(commissionStageMatches(*commissionStage(L"千锤百炼"), L"千錘百煉"), "zh_TW variant 煉 did not match");
    expect(commissionStageMatches(*commissionStage(L"急炽之御"), L"急熾之禦"), "zh_TW variant 禦 did not match");

    struct PowerCase {
        const wchar_t* text;
        std::optional<int> expected;
    } const powerCases[]{
        {L" 311 ／ 300 ", 311}, {L"01300", 0}, {L"11300", 1}, {L"101 1 300", 101},
        {L"3001300", 300},      {L"3011300", std::nullopt}, {L"1300", std::nullopt},
        {L"69300", std::nullopt}, {L"691200", std::nullopt}, {L"691300+", std::nullopt},
        {L"691300", 69},
    };
    for (const auto& pc : powerCases) {
        expect(parseCommissionPower(pc.text) == pc.expected, "commission power OCR normalization mismatch");
    }

    // 1. Replay zh_chest_default -> zh_chest_options -> zh_chest_selected -> duplicate frame -> result -> board.
    Commission task;
    Navigation nav;
    Screen f;
    CommissionOptions options;
    options.gameAuto = true;
    f.automatic = 1;
    expect(task.step(f, nav, options, 1000).action.kind == Kind::none, "confirm game auto");
    f.clear();

    const TextHit rewardNum{L"10", .95, {520, 460, 30, 22}}; // reward qty at y>=432 with x<=1056 must be ignored
    // State 1: zh_chest_default (3x selected, cost=90, power="46/300") -> must click selector (1227, 409).
    f.canvas.place(fixtures / "zh_chest_default.png", 1, 0, 0, 0);
    f.energy = L"46/300";
    f.useRewardHits = true;
    f.rewardHits = {{L"90", .95, {820, 400, 34, 22}}, {L"3", .95, {1215, 399, 24, 20}}, rewardNum};
    auto step1 = task.step(f, nav, options, 2600);
    expect(step1.action.kind == Kind::click && std::abs(step1.action.position.x - 1227) <= 10 &&
               std::abs(step1.action.position.y - 409) <= 10,
           "chest default did not click multiplier selector");

    // State 2: zh_chest_options (dropdown 1,2,3 open) -> must click option 1 at y≈457.
    f.canvas.place(fixtures / "zh_chest_options.png", 1, 0, 0, 0);
    f.rewardHits = {{L"90", .95, {820, 400, 34, 22}},  {L"3", .95, {1215, 399, 24, 20}},
                    {L"1", .95, {1240, 447, 24, 20}},   {L"2", .95, {1240, 492, 24, 20}},
                    {L"3", .95, {1240, 536, 24, 20}},   rewardNum};
    auto step2 = task.step(f, nav, options, 2800);
    expect(step2.action.kind == Kind::click && std::abs(step2.action.position.x - 1252) <= 10 &&
               std::abs(step2.action.position.y - 457) <= 10,
           "chest options did not select 1x option");

    // State 3: zh_chest_selected (1x selected, cost=30) -> clicks claim button at (1399, 749).
    f.canvas.place(fixtures / "zh_chest_selected.png", 1, 0, 0, 0);
    f.rewardHits = {{L"30", .95, {820, 400, 34, 22}}, {L"1", .95, {1215, 399, 24, 20}}, rewardNum};
    auto step3 = task.step(f, nav, options, 3000);
    expect(step3.action.kind == Kind::click && std::abs(step3.action.position.x - 1399) <= 10 &&
               std::abs(step3.action.position.y - 749) <= 10,
           "chest selected did not click claim button");

    // State 4: duplicate frame of zh_chest_selected after claim submission must NOT double-click claim.
    auto dup = task.step(f, nav, options, 3200);
    expect(dup.action.kind == Kind::none, "duplicate chest frame repeated claim submission");

    // Mismatched displayed cost (30 displayed when equipment cost is 40) and unreadable power must wait safely.
    {
        Commission equip;
        Navigation enav;
        CommissionOptions eopts;
        eopts.stage = L"长风之护"; // equipment stage, cost 40
        eopts.gameAuto = true;
        Screen ef;
        ef.page = Page::equipment;
        ef.automatic = 1;
        expect(equip.step(ef, enav, eopts, 1000).action.kind == Kind::none, "equip auto");
        ef.clear();
        ef.canvas.place(fixtures / "zh_chest_selected.png", 1, 0, 0, 0);
        ef.energy = L"46/300";
        ef.useRewardHits = true;
        ef.rewardHits = {{L"30", .95, {820, 400, 34, 22}}, {L"1", .95, {1215, 399, 24, 20}}};
        expect(equip.step(ef, enav, eopts, 2600).action.kind == Kind::none,
               "claimed equipment commission despite displayed cost 30");
        ef.energy = L"??";
        expect(equip.step(ef, enav, eopts, 2800).action.kind == Kind::none,
               "acted without readable stamina");
    }

    // State 5 & 6: jp-result.png return button -> board restarts next loop.
    f.clear();
    f.canvas.place(fixtures / "jp-result.png", 1, 0, 1140, 910);
    auto ret = task.step(f, nav, options, 3400);
    expect(ret.action.kind == Kind::click && ret.action.position.x >= 1153 && ret.action.position.x <= 1411,
           "chest return button");
    f.clear();
    f.page = Page::material;
    f.energy = L"10/300";
    expect(task.step(f, nav, options, 3600).status != Status::failed, "restart commission board");
}
} // namespace
int main(int argc, char** argv) {
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &init, nullptr) != Gdiplus::Ok)
        return 1;
    int rc = 0;
    try {
        fs::path dir = argc > 1 ? argv[1] : "tests/commission/fixtures";
        replay(dir, "cn");
        replay(dir, "jp");
        optionalPageFallback(dir);
        scriptFight(dir.parent_path().parent_path() / "combat" / "fixtures");
        stagesAndScroll(dir);
        chestSettlementAndPower(dir);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "commission regression: %s\n", e.what());
        rc = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    return rc;
}
