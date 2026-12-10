#include "daily/claim.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::daily;
using Kind = Action::Kind;
void check(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
struct Pixels : Reader {
    std::vector<unsigned> data = std::vector<unsigned>(1920 * 1080, 0xf0f0f0);
    Image read(Rect area) override {
        if (area.x < 0 || area.y < 0 || area.x + area.w > 1920 || area.y + area.h > 1080)
            return {};
        return {data.data() + 1920 * area.y + area.x, 1920, area};
    }
    void fill(int x, int y, int w, int h, unsigned color) {
        for (int j = 0; j < h; ++j)
            std::fill_n(data.begin() + (y + j) * 1920 + x, w, color);
    }
    void button(bool card, unsigned face, unsigned ink, int glyphs) {
        const int x = card ? 981 : 1004, y = card ? 366 : 652, w = card ? 202 : 382, h = card ? 45 : 53;
        fill(x, y, w, h, 0xf4d364);
        fill(x + 2, y + 2, w - 4, h - 4, face);
        const int cx = x + w / 2, cy = y + h / 2;
        for (int i = 0; i < glyphs; ++i) {
            const int left = cx - (19 * glyphs - 4) / 2 + 19 * i;
            fill(left, cy - 8, 15, 2, ink);
            fill(left, cy + 7, 15, 2, ink);
            fill(left, cy - 8, 2, 17, ink);
            fill(left + 13, cy - 8, 2, 17, ink);
            fill(left, cy - 1, 15, 3, ink);
        }
    }
};
struct Game : Frame {
    Pixels screen;
    std::map<std::string, Rect> features;
    bool loadingNow{};
    Reader& pixels() override { return screen; }
    std::vector<TextHit> ocr(Rect) override { return {}; }
    bool loading() override { return loadingNow; }
    std::optional<Rect> find(const char* name, Rect area, Filter filter, double threshold) override {
        auto hit = features.find(name);
        if (hit == features.end())
            return {};
        const auto box = hit->second;
        if (area.w > 0 && (box.x < area.x || box.y < area.y || box.x + box.w > area.x + area.w ||
                           box.y + box.h > area.y + area.h))
            return {};
        if (!strcmp(name, "shop_limited_tab_icon") && (filter != Filter::gray || threshold != .73))
            return {};
        if (!strcmp(name, "claim_popup") && threshold != .97)
            return {};
        if (strstr(name, "exclamation_mark") && filter != Filter::red)
            return {};
        return box;
    }
    void set(const char* n, int x = 5, int y = 5, int w = 3, int h = 3) { features[n] = {x, y, w, h}; }
    void shop(int icon = 1387, int marker = 1443) {
        features.clear();
        set("shop_check");
        set("shop_click_1_check", 710, 1020, 30, 24);
        if (icon >= 0)
            set("shop_limited_tab_icon", icon, 131, 35, 30);
        if (marker >= 0)
            set("shop_click_2_check", marker, 166);
    }
};
struct Sim {
    Claim c;
    Navigation nav;
    ClaimOptions opt{false};
    Game game;
    std::uint64_t now = 1000;
    Tick tick(unsigned dt = 100, bool sent = true) {
        now += dt;
        auto result = c.step(game, nav, opt, now);
        if (result.action.kind != Kind::none)
            c.acknowledge(sent);
        return result;
    }
    void toShop() {
        game.set("mail_button_claim_all");
        check(tick().action.kind == Kind::click, "mail claim all");
        check(tick(5000).status == Status::running && c.mailUnconfirmed(), "unconfirmed mail continues");
        game.shop();
        tick();
    }
};
void freeShop() {
    for (int glyphs : {4, 6}) {
        Sim sim;
        sim.toShop();
        sim.game.screen.button(true, 0xf4d364, 0x4d351c, glyphs);
        sim.game.screen.button(false, 0xf4d364, 0x4d351c, glyphs);
        const auto card = sim.tick(500);
        check(card.action.kind == Kind::click && card.action.position.y >= 366 && card.action.position.y <= 410,
              "free card");
        check(sim.tick().action.kind == Kind::none, "card and detail cannot be clicked on one shop page");
        sim.game.features.clear();
        const auto detail = sim.tick();
        check(detail.action.kind == Kind::click && detail.action.position.y >= 652 &&
                  detail.action.position.y <= 705,
              "free detail");
        sim.game.set("claim_popup");
        const auto popup = sim.tick();
        check(popup.action.kind == Kind::click && popup.action.position.y > 900, "reward popup");
    }
    for (auto face : {0x2f2f31u, 0x313131u, 0xf4d364u}) {
        Sim sim;
        sim.toShop();
        sim.game.screen.button(true, face, 0x4d351c, face == 0xf4d364u ? 0 : 6);
        sim.game.screen.button(false, 0xf4d364, 0x4d351c, 6);
        check(sim.tick(500).action.kind == Kind::none, "paid / locked / unlabelled products");
    }
    Sim bad;
    bad.toShop();
    bad.game.screen.button(true, 0xf4d364, 0x4d351c, 4);
    check(bad.tick(500, false).action.kind == Kind::click, "rejected card action proposed");
    bad.game.features.clear();
    bad.game.screen.button(false, 0xf4d364, 0x4d351c, 4);
    check(bad.tick(500).action.kind == Kind::none, "failed card delivery cannot authorize detail");
    Sim locked;
    locked.toShop();
    locked.game.screen.button(true, 0xf4d364, 0x4d351c, 6);
    locked.tick(500);
    locked.game.features.clear();
    locked.game.screen.button(false, 0x2f2f31, 0x4d351c, 6);
    check(locked.tick(100).action.kind == Kind::none, "black detail");
    const auto esc = locked.tick(5000);
    check(esc.action.kind == Kind::key && esc.action.value == 27, "close unclaimable details");
}
void tabsAndMail() {
    Sim sim;
    sim.game.set("mail_button_claim_all");
    sim.tick();
    sim.tick(5000);
    sim.game.shop(-1, -1);
    const auto first = sim.tick();
    check(first.action.kind == Kind::scroll && first.action.value == -5, "shop scan left");
    const auto second = sim.tick(300);
    check(second.action.kind == Kind::scroll && second.action.value == 5, "reverse at stable boundary");
    sim.game.shop(680, -1);
    const auto tab = sim.tick(300);
    check(tab.action.kind == Kind::click && tab.action.position.x == 697, "select detected moving tab");
    sim.game.shop(685, 741);
    check(sim.tick(400).action.kind == Kind::none, "selected marker");
    sim.game.shop(710, -1);
    sim.game.screen.button(true, 0xf4d364, 0x4d351c, 4);
    check(sim.tick(500).action.kind == Kind::none, "lost selection cannot click product");

    Sim mail;
    mail.opt.deleteReadMail = true;
    mail.game.set("mail_button_claim_all");
    mail.tick();
    mail.game.features.clear();
    mail.game.set("mail_claimed_popup");
    check(mail.tick(1000).action.kind == Kind::none, "mail receipt");
    mail.game.features.clear();
    mail.game.set("mail_button_claim_all");
    const auto del = mail.tick();
    check(del.action.kind == Kind::click && del.action.position.x > 450 && del.action.position.x < 490,
          "delete read flag");
    mail.game.features.clear();
    mail.game.set("confirm_button_3", 90, 90);
    check(mail.tick().action.kind == Kind::none, "unrelated confirm ignored");
    mail.game.set("confirm_button_3", 1100, 665);
    const auto confirm = mail.tick();
    check(confirm.action.kind == Kind::click && confirm.action.position.x == 1101, "specific delete confirm");
}
void activityAndPass() {
    Sim sim;
    sim.toShop();
    sim.game.features.clear();
    sim.game.set("active_check");
    sim.game.set("active_daily_check");
    sim.game.set("active_daily_claim_task", 1730, 200);
    auto task = sim.tick(2600);
    check(task.action.kind == Kind::click && task.action.position.x == 1731, "daily claims");
    sim.game.features.erase("active_daily_claim_task");
    sim.game.set("active_daily_exclamation_mark", 1200, 967);
    const auto reward = sim.tick();
    check(reward.action.kind == Kind::click && reward.action.position.x == 1201, "daily red marker");
    sim.game.features.erase("active_daily_exclamation_mark");
    sim.game.set("active_weekly_check");
    sim.game.set("active_weekly_claim_task", 1730, 220);
    const auto weekly = sim.tick(1100);
    check(weekly.action.kind == Kind::click && weekly.action.position.y == 221, "weekly claims");
    sim.game.features.erase("active_weekly_claim_task");
    sim.game.set("active_weekly_exclamation_mark", 1260, 969);
    check(sim.tick().action.position.x == 1261, "weekly reward marker");
    sim.game.features.erase("active_weekly_exclamation_mark");
    sim.game.set("big_month_card_task_check", 1060, 1040);
    sim.game.set("big_month_card_button_claim_all", 1750, 840);
    sim.game.set("big_month_card_check");
    check(sim.tick(1100).action.kind == Kind::none, "unlock decoration alone never clicked");
    sim.game.set("active_daily_exclamation_mark", 1840, 830);
    const auto pass = sim.tick();
    check(pass.action.kind == Kind::click && pass.action.position.x == 1751, "pass red marker + claim");
    sim.game.features.erase("active_daily_exclamation_mark");
    sim.game.set("big_month_card_levelup_popup");
    check(sim.tick().action.position.y > 900, "dismiss pass level-up");
    sim.game.features.erase("big_month_card_levelup_popup");
    sim.game.set("big_month_card_reward_check", 740, 1040);
    sim.tick(1100);
    sim.game.set("claim_popup");
    check(sim.tick().action.position.y > 900, "dismiss pass rewards");
    sim.game.features.erase("claim_popup");
    sim.game.set("char_button");
    check(sim.tick(1100).status == Status::done, "return to main");
}
void shopRecovery() {
    // 1. Shifted shop_click_1_check within (0.05, 0.93, 0.5, 0.99) avoids re-clicking tab 1.
    {
        Sim sim;
        sim.game.set("mail_button_claim_all");
        sim.tick();
        sim.tick(5000);
        sim.game.shop();
        sim.game.set("shop_click_1_check", 140, 1020, 28, 22);
        const auto next = sim.tick();
        check(next.action.kind == Kind::none, "shifted starlight check required tab re-click");
    }

    // 3. Empty mailbox skips claim/delete immediately, and deleting the last email finishes on empty list.
    {
        auto paintEmpty = [](Pixels& px) {
            px.fill(0, 0, 1920, 1080, 0xf0f0f0);
            // Put grey envelope hint (~10% dark ink) inside (0.25..0.38, 0.45..0.52).
            px.fill(520, 500, 60, 30, 0x606060);
        };
        for (bool del : {false, true}) {
            Sim sim;
            sim.opt.deleteReadMail = del;
            sim.game.set("mail_all_icon", 288, 252, 53, 41);
            paintEmpty(sim.game.screen);
            const auto t = sim.tick();
            check(t.action.kind == Kind::key && t.action.value == 27,
                  "empty mailbox did not skip straight to shop navigation");
        }
        Sim delLast;
        delLast.opt.deleteReadMail = true;
        delLast.game.set("mail_all_icon", 288, 252, 53, 41);
        delLast.game.set("mail_button_claim_all", 628, 805, 40, 20);
        check(delLast.tick().action.kind == Kind::click, "claim all before delete");
        delLast.game.set("mail_claimed_popup");
        delLast.tick(1000);
        delLast.game.features.erase("mail_claimed_popup");
        check(delLast.tick().action.kind == Kind::click, "click delete read mail");
        delLast.game.features.erase("mail_button_claim_all");
        delLast.game.set("confirm_button_3", 1112, 666, 24, 19);
        check(delLast.tick().action.kind == Kind::click, "confirm delete last mail");
        delLast.game.features.erase("confirm_button_3");
        paintEmpty(delLast.game.screen);
        const auto afterDelete = delLast.tick(200);
        check(afterDelete.action.kind == Kind::key && afterDelete.action.value == 27,
              "deleting last mail timed out instead of exiting on empty mailbox");
    }

    // 2. Stuck after confirmation recovers via a single Esc to either Page::shop or Page::main without re-clicking confirm.
    for (const char* dest : {"shop_check", "char_button"}) {
        Sim sim;
        sim.toShop();
        sim.game.screen.button(true, 0xf4d364, 0x4d351c, 4);
        sim.game.screen.button(false, 0xf4d364, 0x4d351c, 4);
        check(sim.tick(500).action.kind == Kind::click, "free card");
        sim.game.features.clear();
        check(sim.tick(200).action.kind == Kind::click, "free confirm");
        for (int i = 0; i < 99; ++i)
            check(sim.tick(100).action.kind == Kind::none, "premature escape or double confirm");
        const auto esc = sim.tick(100);
        check(esc.action.kind == Kind::key && esc.action.value == 27, "missing single recovery escape");
        sim.game.set(dest);
        if (std::strcmp(dest, "shop_check") == 0) {
            check(sim.tick(500).action.kind == Kind::none, "left shop before 1s stability check");
            check(sim.tick(900).action.kind == Kind::none, "left shop early at 900ms");
            const auto nav = sim.tick(100);
            check(nav.action.kind == Kind::key && nav.action.value == 27 &&
                      std::wcscmp(nav.detail, L"活跃") == 0,
                  "did not enter activity navigation after 1s on shop");
        } else {
            const auto nav = sim.tick(100);
            check(nav.action.kind == Kind::key && nav.action.value == 0x74,
                  "sent extra escape instead of navigating to activity from main");
        }
    }

    // 3. Late reward popup after 12s loading closes via safe click without Escape.
    {
        Sim sim;
        sim.toShop();
        sim.game.screen.button(true, 0xf4d364, 0x4d351c, 4);
        sim.game.screen.button(false, 0xf4d364, 0x4d351c, 4);
        check(sim.tick(500).action.kind == Kind::click, "late reward card");
        sim.game.features.clear();
        check(sim.tick(200).action.kind == Kind::click, "late reward confirm");
        sim.game.loadingNow = true;
        for (int i = 0; i < 48; ++i)
            check(sim.tick(250).action.kind == Kind::none, "loading screen interrupted recovery timer");
        sim.game.loadingNow = false;
        sim.game.set("claim_popup");
        const auto closePopup = sim.tick(100);
        check(closePopup.action.kind == Kind::click && closePopup.action.position.y > 900,
              "late reward popup was not clicked safely");
        sim.game.features.clear();
        sim.game.set("shop_check");
        check(sim.tick(1100).action.kind != Kind::key, "shop return failed after late popup");
    }

    // 4. Unrecoverable shop fails instead of reporting success.
    {
        Sim sim;
        sim.toShop();
        sim.game.screen.button(true, 0xf4d364, 0x4d351c, 4);
        sim.game.screen.button(false, 0xf4d364, 0x4d351c, 4);
        check(sim.tick(500).action.kind == Kind::click, "unrecoverable card");
        sim.game.features.clear();
        check(sim.tick(200).action.kind == Kind::click, "unrecoverable confirm");
        const auto esc = sim.tick(10000);
        check(esc.action.kind == Kind::key && esc.action.value == 27, "unrecoverable did not try Esc");
        const auto failed = sim.tick(10000);
        check(failed.status == Status::failed, "unrecoverable shop falsely reported completion");
    }
}
} // namespace
int main() {
    try {
        freeShop();
        tabsAndMail();
        activityAndPass();
        shopRecovery();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "claim regression: %s\n", e.what());
        return 1;
    }
    return 0;
}
