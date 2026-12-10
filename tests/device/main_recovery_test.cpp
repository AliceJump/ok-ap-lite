#include "daily/navigation.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::daily;
void check(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

class Scene final : public Frame, private Reader {
  public:
    bool login{}, confirm{}, reward{}, shop{}, loadingNow{}, offerWrongLocation{};
    unsigned loginProbes{}, confirmProbes{}, claimProbes{};
    std::optional<Rect> geometry(const char* name) override {
        if (std::strncmp(name, "confirm_button", 14) == 0) return Rect{1100, 650, 24, 18};
        return {};
    }
    std::optional<Rect> find(const char* feature, Rect area, Filter filter, double threshold) override {
        if (!std::strcmp(feature, "login_out") && filter == Filter::white) {
            ++loginProbes;
            check(area.x >= 1750 && area.y >= 690 && area.x + area.w <= 1910,
                  "login recovery escaped its white upper-right area");
            if (login) return Rect{1810, 796, 25, 25};
        }
        if (!std::strcmp(feature, "confirm_button_2")) {
            ++confirmProbes;
            check(area.x == 1062 && area.y == 639 && area.w == 100 && area.h == 40,
                  "wrong annotated reconnection search box");
            if (confirm && !offerWrongLocation) return Rect{1105, 652, 24, 18};
        }
        if (!std::strcmp(feature, "claim_popup")) {
            ++claimProbes;
            check(filter == Filter::color && threshold == .97, "reward diamonds threshold changed");
            if (reward) return Rect{936, 402, 43, 12};
        }
        if (!std::strcmp(feature, "shop_check") && shop) return Rect{5, 6, 10, 11};
        return {};
    }
    std::vector<TextHit> ocr(Rect) override { return {}; }
    Reader& pixels() override { return *this; }
    bool loading() override { return loadingNow; }

  private:
    Image read(Rect) override { return {}; }
};

Tick recover(Scene& scene, bool logged = false, bool escape = true) {
    Navigation nav;
    auto initial = nav.ensureMain(scene, 10000, logged, 90000, escape);
    check(initial.action.kind == Action::Kind::none, "unknown screen was not allowed time to settle");
    return nav.ensureMain(scene, 13001, logged, 90000, escape);
}
} // namespace
int main() {
    try {
        Scene login;
        login.login = login.confirm = login.reward = true;
        auto t = recover(login);
        check(t.action.kind == Action::Kind::click && t.action.position.x == 960 && t.action.position.y == 540 &&
                  login.confirmProbes == 0 && login.claimProbes == 0,
              "login did not short-circuit confirmation/reward/escape");
        Scene confirm;
        confirm.login = confirm.confirm = confirm.reward = true;
        t = recover(confirm, true);
        check(t.action.kind == Action::Kind::click && t.action.position.x == 1117 && confirm.loginProbes == 0 &&
                  !confirm.claimProbes,
              "logged-in state retried login or confirmation did not short circuit");
        Scene reward;
        reward.reward = true;
        t = recover(reward);
        check(t.action.kind == Action::Kind::click && t.action.position.y > 920,
              "claim not closed via verified safe area");
        Scene ordinary;
        ordinary.confirm = true;
        ordinary.offerWrongLocation = true;
        t = recover(ordinary);
        check(t.action.kind == Action::Kind::key && t.action.value == 0x1b,
              "unknown screen clicked an unverified confirmation");
        t = recover(ordinary, false, false);
        check(t.status == Status::running && t.action.kind == Action::Kind::none, "disabled Escape still sent input");
        Navigation nav;
        ordinary.shop = true;
        t = nav.ensureMain(ordinary, 10000, true);
        check(t.action.kind == Action::Kind::key && t.action.value == 0x1b,
              "known shop did not use its safe navigation edge");
        ordinary.shop = false;
        nav.reset();
        nav.go(ordinary, Page::menu, 10000);
        check(nav.go(ordinary, Page::menu, 13001).status == Status::failed,
              "non-main route unexpectedly entered recovery");
        nav.reset();
        ordinary.loadingNow = true;
        t = nav.ensureMain(ordinary, 10000, false);
        t = nav.ensureMain(ordinary, 15000, false);
        check(t.action.kind == Action::Kind::none, "loading screen received recovery input");

        // Long loading (>30s) inside caller's 90s shared timeout succeeds once main appears;
        // shorter caller timeout still applies during loading.
        struct MainOnly final : Frame, private Reader {
            bool loadingNow{};
            std::optional<Rect> find(const char* f, Rect, Filter, double) override {
                return !std::strcmp(f, "char_button") ? std::optional<Rect>{{10, 10, 8, 8}} : std::nullopt;
            }
            std::vector<TextHit> ocr(Rect) override { return {}; }
            Reader& pixels() override { return *this; }
            bool loading() override { return loadingNow; }
            Image read(Rect) override { return {}; }
        } realMain;
        realMain.loadingNow = true;
        Navigation shared;
        check(shared.ensureMain(realMain, 0, false, 90000).status == Status::running, "shared start");
        check(shared.ensureMain(realMain, 40000, false, 90000).status == Status::running, "shared 40s load");
        realMain.loadingNow = false;
        check(shared.ensureMain(realMain, 40100, false, 90000).status == Status::done,
              "shared timeout did not complete after 40s load");

        Navigation shortTimeout;
        realMain.loadingNow = true;
        check(shortTimeout.ensureMain(realMain, 0, false, 5000).status == Status::running, "short start");
        check(shortTimeout.ensureMain(realMain, 5000, false, 5000).status == Status::failed,
              "shorter caller timeout did not apply during loading");

        // Small month card -> waits through brief main flash until claim_popup -> settles on main.
        struct MonthCardScene final : Frame, private Reader {
            bool card{}, reward{}, mainHud{};
            std::optional<Rect> find(const char* f, Rect, Filter, double) override {
                if (card && !std::strcmp(f, "small_month_card")) return Rect{886, 135, 166, 96};
                if (reward && !std::strcmp(f, "claim_popup")) return Rect{936, 402, 43, 12};
                if (mainHud && !std::strcmp(f, "char_button")) return Rect{1842, 32, 23, 31};
                return {};
            }
            std::vector<TextHit> ocr(Rect) override { return {}; }
            Reader& pixels() override { return *this; }
            bool loading() override { return false; }
            Image read(Rect) override { return {}; }
        } mc;
        Navigation mcNav;
        mc.card = true;
        auto mcClick = mcNav.ensureMain(mc, 0, false, 90000);
        check(mcClick.action.kind == Action::Kind::click && mcClick.action.position.y > 920,
              "small month card did not click bottom blank");
        mc.card = false;
        mc.mainHud = true; // brief main flash before claim_popup appears must NOT complete early
        check(mcNav.ensureMain(mc, 1600, false, 90000).status == Status::running,
              "small month card completed prematurely on brief main flash");
        mc.mainHud = false;
        mc.reward = true;
        auto rwClick = mcNav.ensureMain(mc, 2000, false, 90000);
        check(rwClick.action.kind == Action::Kind::click && rwClick.action.position.y > 920,
              "small month card reward popup was not dismissed");
        mc.reward = false;
        mc.mainHud = true;
        check(mcNav.ensureMain(mc, 3600, false, 90000).status == Status::running, "main settle start");
        check(mcNav.ensureMain(mc, 4400, false, 90000).status == Status::running, "main settle mid");
        check(mcNav.ensureMain(mc, 5200, false, 90000).status == Status::done,
              "small month card did not complete once main stabilized");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Main recovery regression: %s\n", e.what());
        return 1;
    }
    std::puts("Main recovery verified login/confirmation/reward order, shop protections, Escape and loading.");
    return 0;
}
