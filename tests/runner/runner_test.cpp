#include "daily/runner.h"
#include "daily/account_login.h"
#include "daily/accounts_window.h"
#include "daily/json.h"
#include "game_screenshot.h"
#include "local_files.h"
#include "native_png.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <map>

namespace {
using namespace lite;
using namespace lite::daily;
namespace fs = std::filesystem;
void check(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
struct Sandbox {
    fs::path dir;
    Sandbox() {
        dir = fs::temp_directory_path() / (L"ok-ap-native-runner-" + files::fromUtf8(files::uniqueId()));
        check(fs::create_directory(dir), "test directory");
    }
    ~Sandbox() {
        std::error_code ec;
        if (dir.filename().wstring().rfind(L"ok-ap-native-runner-", 0) == 0 &&
            fs::weakly_canonical(dir.parent_path(), ec) == fs::weakly_canonical(fs::temp_directory_path(), ec) &&
            !ec)
            fs::remove_all(dir, ec);
    }
};
std::string bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
struct Game : Frame, Reader {
    enum class Screen {
        main,
        menu,
        commission,
        material,
        title,
        exitPrompt,
        records,
        list,
        selected,
        loading,
        unknown
    } screen = Screen::main;
    std::vector<unsigned> buffer = std::vector<unsigned>(1920 * 1080, 0xc86432);
    std::wstring chosen;
    size_t logins = 0;
    bool ambiguous = false;
    std::vector<int> moves;
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {buffer.data() + r.y * 1920 + r.x, 1920, r};
    }
    Reader& pixels() override { return *this; }
    bool loading() override { return false; }
    std::optional<Rect> find(const char* name, Rect, Filter, double) override {
        const std::string_view n(name);
        if (n == "char_button" && screen == Screen::main)
            return Rect{5, 6, 6, 6};
        if (n == "menu_backpack" && screen == Screen::menu)
            return Rect{5, 7, 6, 6};
        if (n == "commission_check" && screen == Screen::commission)
            return Rect{40, 40, 10, 10};
        if (n == "commission_daily_material_check" && screen == Screen::material)
            return Rect{21, 20, 10, 10};
        if (n == "login_out" && screen == Screen::title)
            return Rect{1800, 690, 40, 40};
        if (n == "confirm_button_2" && screen == Screen::exitPrompt)
            return Rect{1080, 652, 20, 20};
        if (n == "account_switch" && (screen == Screen::records || screen == Screen::selected))
            return Rect{1160, 480, 30, 25};
        if (n == "login_in" && (screen == Screen::records || screen == Screen::selected))
            return Rect{850, 690, 80, 30};
        return {};
    }
    std::vector<TextHit> ocr(Rect area) override {
        if (screen == Screen::material && area.x > 1600)
            return {{L"20/180", .92, {1675, 37, 84, 22}}};
        if (screen == Screen::menu)
            return {{L"返回登录界面", .95, {1400, 779, 220, 36}}};
        if (screen == Screen::list) {
            if (ambiguous)
                return {{L"138****1234", .99, {810, 636, 120, 38}}, {L"138***1234", .99, {810, 677, 120, 38}}};
            return {{L"138****1234", .99, {810, 630, 120, 38}}, {L"139****5678", .99, {810, 690, 120, 38}}};
        }
        if (screen == Screen::selected)
            return {{chosen, .98, {840, 495, 124, 35}}};
        return {};
    }
    void apply(Action action) {
        if (action.kind == Action::Kind::key) {
            moves.push_back(action.value);
            if (action.value == 0x73 && screen == Screen::main)
                screen = Screen::commission;
            else if (action.value == 27) {
                if (screen == Screen::main)
                    screen = Screen::menu;
                else if (screen == Screen::material)
                    screen = Screen::commission;
                else if (screen == Screen::commission)
                    screen = Screen::main;
            }
        } else if (action.kind == Action::Kind::click) {
            if (screen == Screen::commission)
                screen = Screen::material;
            else if (screen == Screen::menu || screen == Screen::title)
                screen = Screen::exitPrompt;
            else if (screen == Screen::exitPrompt)
                screen = Screen::records;
            else if (screen == Screen::records)
                screen = Screen::list;
            else if (screen == Screen::list) {
                chosen = action.position.y > 680 ? L"139****5678" : L"138****1234";
                screen = Screen::selected;
            } else if (screen == Screen::selected) {
                ++logins;
                screen = Screen::main;
            }
        }
    }
};
void accountSettingsRoute() {
    struct SettingsGame : Game {
        bool accountVisible{}, logoutVisible{};
        std::vector<TextHit> ocr(Rect) override {
            std::vector<TextHit> text{{L"Settings",.98,{100,100,20,20}}};
            if(accountVisible)text.push_back({L"Account",.99,{300,120,20,20}});
            if(logoutVisible)text.push_back({L"Log out",.99,{500,130,20,20}});
            return text;
        }
    } f;
    AccountLogin login;
    login.start(L"synthetic",0);
    f.screen=Game::Screen::menu;
    auto click=[&](unsigned now,int x,bool ack) {
        const auto t=login.step(f,now);
        check(t.action.kind==Action::Kind::click && t.action.position.x==x,
              "account settings navigation clicked the wrong control");
        login.acknowledge(ack);
    };
    click(0,110,false);
    click(1000,110,true);
    f.screen=Game::Screen::unknown;
    check(login.step(f,2000).action.kind==Action::Kind::none,"clicked the settings heading while a tab was loading");
    f.accountVisible=true;
    click(3000,310,false);
    click(4000,310,true);
    check(login.step(f,5000).action.kind==Action::Kind::none,"reopened settings after entering account tab");
    f.logoutVisible=true;
    click(6000,510,true);
    f.screen=Game::Screen::exitPrompt;
    click(7000,1090,true);
}
void storage(const fs::path& root) {
    const auto file = root / "store.json";
    AccountStore s(file);
    check(s.load() && s.accounts().empty(), "empty account registry");
    ListChanges stats;
    check(s.setList(L" 13800001234,pwd-secretdoNOTstore\n13900005678\n  ,invalid", &stats), "sync accounts");
    check(stats.valid == 2 && stats.created == 2 && stats.invalid == 1 &&
              bytes(file).find("pwd-secret") == std::string::npos,
          "clean names");
    auto id = s.ordered()[1].id;
    check(id.rfind(L"acc_", 0) == 0 && id.size() == 16, "stable id");
    AccountOverrides patch;
    patch.home = false;
    patch.commission = true;
    patch.stage = L"千锤百炼";
    patch.deleteReadMail = false;
    check(s.setOverrides(id, patch), "store overrides");
    AccountStore again(file);
    check(again.load() && again.ordered()[1].id == id && again.ordered()[1].overrides.home == false,
          "restart and false values");
    check(again.setList(L"13800001234", &stats) && stats.reused == 1 && again.accounts().size() == 2 &&
              again.ordered().size() == 1,
          "retain overridden inactive account");
    check(again.clearOverrides(id) && again.setList(L"13800001234") && again.accounts().size() == 1,
          "clear inactive account");
    const auto legacy = root / "legacy.json";
    check(files::write(legacy,
                       files::utf8(L"{\"account_list_text\":\"legacy\",\"accounts\":{\"legacy\":{\"DailyTask\":{"
                                   L"\"委托每日\":\"开启\"},\"UnknownTask\":{\"legacyKey\":[1,2]}}}}")),
          "stage legacy");
    AccountStore old(legacy);
    check(old.load() && old.ordered()[0].overrides.commission == true, "coerce legacy flag");
    check(old.setOverrides(old.ordered()[0].id, patch) && bytes(legacy).find("legacyKey") != std::string::npos,
          "preserve unrelated override");
    check(files::write(legacy, "broken") && !old.load() && fs::exists(legacy.wstring() + L".corrupt") &&
              bytes(legacy) == "broken",
          "corrupt backup");
    json::Value v;
    check(!json::parse(L"{\"a\":01}", v) && !json::parse(L"[\"\\ud800\"]", v) &&
              json::parse(L"{\"a\":[null,true,-2.1e2,\"\\ud83d\\udc27\"]}", v),
          "JSON validation");
}
void gameShot(const fs::path& root) {
    constexpr int w = 400, h = 220;
    std::vector<unsigned> pixels(w * h, 0x2299bb);
    Image img{pixels.data(), w, {0, 0, w, h}};
    const auto p = root / "sample_original.png";
    std::vector<ScreenshotBox> boxes{{{20, 20, 9, 12}, "raw-user-private", .92, {255, 0, 0, 255}},
                                     {{30, 10, 9, 9}, "treasure_key_icon", .8, {0, 128, 0, 255}}};
    check(saveGamePng(p, img, true, boxes), "write masked screenshot");
    std::vector<unsigned> loaded(w * h);
    NativePng png;
    check(png.read(p, loaded.data(), w, h), "decode screenshot");
    const auto UID = screenshotUidMask(w, h);
    check((loaded[UID.y * w + UID.x] & 0xffffff) == 0 && (loaded[(h - 1) * w + UID.x] & 0xffffff) == 0,
          "bottom anchored UID");
    check((loaded[1 * w + 4] & 0xffffff) == 0 && (loaded[(h / 2) * w + w / 2] & 0xffffff) == 0,
          "account panel concealed");
    check((loaded[(h - 1) * w + w - 1] & 0xffffff) == pixels.back() && pixels[UID.y * w + UID.x] == 0x2299bb,
          "unaltered source and unmasked neighbors");
    auto json = bytes(root / "sample_boxes.json");
    check(json.find("raw-user-private") == json.npos && json.find("treasure_key_icon_80") != json.npos,
          "no account/OCR sidecar leaks");
    check(!saveGamePng(p, img, false), "do not overwrite previous screenshot");
}
void runs(const fs::path& root) {
    AccountStore accounts(root / "rounds.json");
    check(accounts.setList(L"13800001234\n13900005678"), "prepare rounds");
    auto ids = accounts.ordered();
    AccountOverrides selected;
    selected.home = false;
    selected.commission = true;
    selected.claim = false;
    check(accounts.setOverrides(ids[1].id, selected), "override second account");
    Game f;
    f.screen = Game::Screen::title;
    DailyOptions opts;
    opts.multi = true;
    opts.independent = true;
    opts.home = false;
    DailyRunner r(root);
    Tick tick;
    std::uint64_t now = 0;
    for (int i = 0; i < 500; ++i) {
        tick = r.step(f, opts, {}, {}, accounts, now += 1500);
        if (tick.status != Status::running)
            break;
        if (tick.action.kind != Action::Kind::none) {
            f.apply(tick.action);
            r.acknowledge(true);
        }
    }
    check(tick.status == Status::done && f.logins == 2 && f.screen == Game::Screen::main,
          "two verified account logins");
    check(r.rounds().size() == 2 && r.rounds()[0].marks[1] == RunMark::skipped &&
              r.rounds()[1].marks[1] == RunMark::success,
          "account-scoped task plan");
    const auto report = bytes(r.reportFile());
    check(!report.empty() && report.find("13800001234") == report.npos &&
              report.find("13900005678") == report.npos,
          "per-round report redacts usernames");
    DailyRunner canceled(root);
    f.screen = Game::Screen::main;
    opts.multi = false;
    opts.home = true;
    canceled.step(f, opts, {}, {}, accounts, 0);
    canceled.cancel();
    check(!canceled.reportFile().empty() && canceled.rounds()[0].marks[0] == RunMark::aborted &&
              bytes(canceled.reportFile()).find("已中止") != std::string::npos,
          "cancel did not record aborted state in 5-state summary");
    DailyRunner failing(root);
    f.screen = Game::Screen::unknown;
    f.ambiguous = false;
    opts.home = true;
    opts.commission = false;
    failing.step(f, opts, {}, {}, accounts, 1000);
    tick = failing.step(f, opts, {}, {}, accounts, 91001);
    check(tick.status == Status::failed && failing.rounds()[0].marks[0] == RunMark::failed &&
              !failing.reportFile().empty(),
          "failure and diagnostic");
    size_t shots = 0;
    for (auto& fi : fs::directory_iterator(root / "screenshots"))
        if (fi.path().extension() == L".png")
            ++shots;
    check(shots == 1, "failure screenshot saved");
    AccountLogin ambiguity;
    f.screen = Game::Screen::records;
    f.ambiguous = true;
    ambiguity.start(L"1234", 0);
    auto toList = ambiguity.step(f, 0);
    f.apply(toList.action);
    ambiguity.acknowledge(true);
    check(ambiguity.step(f, 500).status == Status::failed, "ambiguous masked accounts never selected");
}
} // namespace
struct WindowInput {
    HDESK desktop;
    fs::path dir;
};
DWORD WINAPI checkAccountWindow(void* arg) {
    auto& input = *static_cast<WindowInput*>(arg);
    if (!SetThreadDesktop(input.desktop))
        return 1;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        AccountStore store(input.dir / "account-ui.json");
        check(store.setList(L"local_synthetic"), "prepare private account UI");
        HWND w = showAccountsWindow(nullptr, store, {}, {}, {}, true);
        check(w && accountsWindow() == w, "show account management window");
        check(SendDlgItemMessageW(w, 905, CB_GETCOUNT, 0, 0) == 1 &&
                  SendDlgItemMessageW(w, 907, CB_GETCOUNT, 0, 0) == 4,
              "account and task selectors");
        check(!IsWindowEnabled(GetDlgItem(w, 940)), "inherited flag disabled");
        SendDlgItemMessageW(w, 930, BM_CLICK, 0, 0);
        check(IsWindowEnabled(GetDlgItem(w, 940)), "checkbox enables override");
        SendDlgItemMessageW(w, 940, CB_SETCURSEL, 0, 0);
        SendMessageW(w, WM_COMMAND, MAKEWPARAM(940, CBN_SELCHANGE), reinterpret_cast<LPARAM>(GetDlgItem(w, 940)));
        SendDlgItemMessageW(w, 907, CB_SETCURSEL, 1, 0);
        SendMessageW(w, WM_COMMAND, MAKEWPARAM(907, CBN_SELCHANGE), reinterpret_cast<LPARAM>(GetDlgItem(w, 907)));
        check(store.ordered()[0].overrides.home == false, "save previous checkbox on task change");
        check(SendDlgItemMessageW(w, 940, CB_GETCOUNT, 0, 0) == 20, "commission overwrite exposes 20 stages");
        SendDlgItemMessageW(w, 911, BM_CLICK, 0, 0);
        check(store.ordered()[0].overrides.stage == L"银光闪闪" && store.ordered()[0].overrides.home == false,
              "snapshot preserves other tasks");
        SendDlgItemMessageW(w, 910, BM_CLICK, 0, 0);
        check(!store.ordered()[0].overrides.stage && store.ordered()[0].overrides.home == false,
              "inherit group only");
        SendDlgItemMessageW(w, 912, BM_CLICK, 0, 0);
        check(!store.ordered()[0].overrides.home.has_value(), "clear full account");
        SetDlgItemTextW(w, 902, L"one,discard\r\ntwo");
        SendDlgItemMessageW(w, 903, BM_CLICK, 0, 0);
        check(store.listText() == L"one\ntwo" && SendDlgItemMessageW(w, 905, CB_GETCOUNT, 0, 0) == 2,
              "save and refresh ordered list");
        DestroyWindow(w);
        check(!accountsWindow(), "account manager resources closed");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "account window: %s\n", ex.what());
        if (accountsWindow())
            DestroyWindow(accountsWindow());
        return 1;
    }
    return 0;
}
void accountWindowTest(const fs::path& root) {
    const auto name = L"OkApAccountsTest" + std::to_wstring(GetCurrentProcessId());
    WindowInput input{CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr), root};
    check(input.desktop != nullptr, "private account test desktop");
    HANDLE thread = CreateThread(nullptr, 0, checkAccountWindow, &input, 0, nullptr);
    DWORD rc = 1;
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        GetExitCodeThread(thread, &rc);
        CloseHandle(thread);
    }
    CloseDesktop(input.desktop);
    check(rc == 0, "account window test");
}
int main() {
    try {
        Sandbox profile;
        storage(profile.dir);
        gameShot(profile.dir);
        runs(profile.dir);
        accountSettingsRoute();
        accountWindowTest(profile.dir);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "runner regression: %s\n", e.what());
        return 1;
    }
    return 0;
}
