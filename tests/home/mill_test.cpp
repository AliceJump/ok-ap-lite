#include "daily/home_mill.h"
#include "daily/navigation.h"
#include <cmath>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace lite;
using namespace lite::daily;

void check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "mill_test FAILED: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

void testParsingAndLocales() {
    auto a = parseMillAmounts(L"3/5");
    check(a && std::abs(a->owned - 3.0) < 1e-6 && a->required == 5, "basic fraction");
    a = parseMillAmounts(L"1,234/10");
    check(a && std::abs(a->owned - 1234.0) < 1e-6 && a->required == 10, "grouped integer");
    a = parseMillAmounts(L"1.5k/2");
    check(a && std::abs(a->owned - 1500.0) < 1e-6 && a->required == 2, "k suffix decimal");
    a = parseMillAmounts(L"2.5万/3");
    check(a && std::abs(a->owned - 25000.0) < 1e-6 && a->required == 3, "wan suffix");
    a = parseMillAmounts(L"2.5萬⁄4");
    check(a && std::abs(a->owned - 25000.0) < 1e-6 && a->required == 4, "traditional wan + unicode slash");
    a = parseMillAmounts(L"120", 4);
    check(a && std::abs(a->owned - 120.0) < 1e-6 && a->required == 4, "unitCost denominator fill");
    check(!parseMillAmounts(L"1.5/2").has_value(), "reject decimal without unit");
    check(!parseMillAmounts(L"10/0").has_value(), "reject zero required");

    // All 6 locales + suffix disambiguation
    check(matchesMillKey(MillKey::working, L"工作中") && matchesMillKey(MillKey::working, L"Working") &&
              matchesMillKey(MillKey::working, L"作業中") && matchesMillKey(MillKey::working, L"작업중") &&
              matchesMillKey(MillKey::working, L"Trabajando"),
          "working 6 locales");
    check(matchesMillKey(MillKey::ready, L"待收取") && matchesMillKey(MillKey::ready, L"Ready") &&
              matchesMillKey(MillKey::ready, L"受取待ち") && matchesMillKey(MillKey::ready, L"수령대기") &&
              matchesMillKey(MillKey::ready, L"Listo"),
          "ready 6 locales");
    check(matchesMillKey(MillKey::crafted, L"制作完成！") && matchesMillKey(MillKey::crafted, L"製作完成!") &&
              matchesMillKey(MillKey::crafted, L"Completed!") && matchesMillKey(MillKey::crafted, L"生産完了") &&
              matchesMillKey(MillKey::crafted, L"제작완료") && matchesMillKey(MillKey::crafted, L"Completado"),
          "crafted 6 locales");
    check(matchesMillKey(MillKey::salt, L"盐") && matchesMillKey(MillKey::salt, L"鹽") &&
              matchesMillKey(MillKey::salt, L"Salt") && matchesMillKey(MillKey::salt, L"塩") &&
              matchesMillKey(MillKey::salt, L"소금") && matchesMillKey(MillKey::salt, L"Sal"),
          "salt 6 locales");
    check(matchesMillKey(MillKey::salt, L"精制盐", true), "salt suffix match");
    check(!matchesMillKey(MillKey::salt, L"Salsa de tomate", true), "es_ES sal must not match salsa de tomate");
    check(matchesMillKey(MillKey::tomatoSauce, L"红茄酱") && matchesMillKey(MillKey::tomatoSauce, L"紅茄醬") &&
              matchesMillKey(MillKey::tomatoSauce, L"潤いトマトソース") &&
              matchesMillKey(MillKey::tomatoSauce, L"潤いトマトソ...") &&
              matchesMillKey(MillKey::tomatoSauce, L"Salsa de tomate"),
          "tomato sauce locales + JP ellipsis");
    check(matchesMillKey(MillKey::wheatFlour, L"Golden Wheat Flour") &&
              matchesMillKey(MillKey::moonPotato, L"イモペースト") &&
              matchesMillKey(MillKey::wolfPepper, L"レッチルフの粉") &&
              matchesMillKey(MillKey::cornFlour, L"Harina de maíz") &&
              matchesMillKey(MillKey::pieFlour, L"ペペパウダー"),
          "remaining products");

    // Word joining
    std::vector<TextHit> words{
        {L"金麦", 0.9, {500, 300, 40, 24}},
        {L"面粉", 0.8, {542, 301, 40, 24}},
        {L"盐", 0.95, {800, 300, 24, 24}},
    };
    const auto joined = joinMillWords(std::move(words));
    check(joined.size() == 2 && joined[0].text == L"金麦面粉" && joined[1].text == L"盐", "joinMillWords");
}

// Synthetic mock Frame simulating Home -> Buildings -> Mill -> Collect -> Produce -> Exit -> Main.
class MillMockFrame final : public Frame, private Reader {
  public:
    enum class Screen { home, buildings, mill, detailPopup, main };
    Screen screen{Screen::home};
    std::array<std::wstring, 4> queueLabels{L"待收取", L"工作中", L"空闲中", L"空闲中"};
    std::wstring selectedTitle{L"盐"};
    int quantity{1};
    int owned{20};
    int unitCost{2};
    bool saltDimmed{false};
    bool wheatDimmed{true};
    std::vector<std::uint32_t> buf{std::vector<std::uint32_t>(1920 * 1080, 0xffe8e8e8u)};

    void paintCardBrightness(int cx, int cy, unsigned char level) {
        const std::uint32_t px = 0xff000000u | (unsigned(level) << 16) | (unsigned(level) << 8) | unsigned(level);
        for (int y = std::max(0, cy - 50); y < std::min(1080, cy); ++y)
            for (int x = std::max(0, cx - 60); x < std::min(1920, cx + 60); ++x)
                buf[static_cast<std::size_t>(y) * 1920 + x] = px;
    }

    void paintDetailPopup() {
        auto fill = [&](double fx, double fy, unsigned char v) {
            const int cx = int(fx * 1920), cy = int(fy * 1080);
            const std::uint32_t px = 0xff000000u | (unsigned(v) << 16) | (unsigned(v) << 8) | unsigned(v);
            for (int y = cy - 10; y <= cy + 10; ++y)
                for (int x = cx - 10; x <= cx + 10; ++x)
                    if (x >= 0 && x < 1920 && y >= 0 && y < 1080)
                        buf[static_cast<std::size_t>(y) * 1920 + x] = px;
        };
        fill(0.300, 0.325, 40);
        fill(0.720, 0.321, 245);
        fill(0.500, 0.669, 210);
    }

    void clearPopupPixels() {
        std::fill(buf.begin(), buf.end(), 0xffe8e8e8u);
        paintCardBrightness(600, 300, saltDimmed ? 160 : 240);
        paintCardBrightness(800, 300, wheatDimmed ? 160 : 240);
    }

    std::optional<Rect> find(const char* feature, Rect area, Filter, double) override {
        const std::string f(feature);
        if (screen == Screen::main && f == "char_button") return Rect{100, 100, 40, 40};
        if (screen == Screen::home && f == "home_kibo_manage") return Rect{100, 100, 40, 40};
        if (screen == Screen::home && f == "home_building_manage") return Rect{200, 720, 50, 40};
        if (screen == Screen::buildings && f == "home_building_check") return Rect{100, 100, 40, 40};
        if (screen == Screen::buildings && f == "home_building_mill") {
            // Put mill in row 0, col 1 (x ~ 0.35, y ~ 0.30)
            const Rect hit{640, 310, 60, 60};
            if (!area.w || (hit.x >= area.x && hit.x < area.x + area.w && hit.y >= area.y && hit.y < area.y + area.h))
                return hit;
        }
        if ((screen == Screen::mill || screen == Screen::detailPopup) && f == "home_building_mill") {
            return Rect{260, 400, 50, 50};
        }
        return std::nullopt;
    }

    std::vector<TextHit> ocr(Rect area) override {
        std::vector<TextHit> hits;
        if (screen != Screen::mill)
            return hits;
        // Queue box: x in [286..455], y in [540..944]
        if (area.x < 460 && area.y >= 500) {
            constexpr int ys[4]{597, 697, 796, 895};
            for (int i = 0; i < 4; ++i)
                hits.push_back({queueLabels[i], 0.95, {310, ys[i] - 12, 90, 24}});
            return hits;
        }
        // Recipe grid: x in [460..1209]
        if (area.x >= 450 && area.x < 500 && area.w > 600) {
            hits.push_back({L"盐", 0.95, {580, 288, 40, 24}});
            hits.push_back({L"金麦面粉", 0.95, {760, 288, 80, 24}});
            return hits;
        }
        // Detail title: x ~ 1257, y ~ 200
        if (area.x >= 1200 && area.y < 300) {
            hits.push_back({selectedTitle, 0.95, {1280, 205, 80, 24}});
            return hits;
        }
        // Ingredient count: x ~ 1215, y ~ 369
        if (area.x >= 1200 && area.y >= 350 && area.y < 500) {
            hits.push_back({std::to_wstring(owned) + L"/" + std::to_wstring(quantity * unitCost), 0.95,
                            {1240, 400, 80, 24}});
            return hits;
        }
        // Quantity box: x ~ 1401, y ~ 806
        if (area.x >= 1350 && area.y >= 750) {
            hits.push_back({std::to_wstring(quantity), 0.95, {1420, 815, 40, 24}});
            return hits;
        }
        return hits;
    }

    Reader& pixels() override { return *this; }
    bool loading() override { return false; }

    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {buf.data() + static_cast<std::size_t>(r.y) * 1920 + r.x, 1920, r};
    }

    void apply(const Action& a) {
        if (a.kind == Action::Kind::click) {
            const int x = a.position.x, y = a.position.y;
            if (screen == Screen::home && x >= 190 && x <= 260 && y >= 700) {
                screen = Screen::buildings;
            } else if (screen == Screen::buildings && x >= 600 && x <= 740 && y >= 280 && y <= 400) {
                screen = Screen::mill;
                clearPopupPixels();
            } else if (screen == Screen::mill) {
                if (x < 300 && y > 550 && y < 650 && queueLabels[0] == L"待收取") {
                    queueLabels[0] = L"空闲中";
                } else if (x >= 550 && x <= 820 && y >= 260 && y <= 340) {
                    selectedTitle = L"盐";
                } else if (x >= 1250 && x <= 1310 && y >= 810 && y <= 855) { // MIN
                    quantity = 1;
                } else if (x >= 1630 && x <= 1700 && y >= 810 && y <= 855) { // MAX
                    quantity = owned / unitCost;
                } else if (x >= 1270 && x <= 1330 && y >= 340 && y <= 385) { // Ingredient -> fixed detail popup
                    screen = Screen::detailPopup;
                    paintDetailPopup();
                } else if (x >= 1430 && x <= 1510 && y >= 880 && y <= 930) { // START
                    for (auto& slot : queueLabels) {
                        if (slot == L"空闲中") {
                            slot = L"工作中";
                            owned -= quantity * unitCost;
                            break;
                        }
                    }
                }
            }
        } else if (a.kind == Action::Kind::key && a.value == 0x1b) {
            if (screen == Screen::detailPopup) {
                screen = Screen::mill;
                clearPopupPixels();
            } else if (screen == Screen::mill) {
                screen = Screen::buildings;
            } else if (screen == Screen::buildings) {
                screen = Screen::home;
            } else if (screen == Screen::home) {
                screen = Screen::main;
            }
        }
    }
};

void testMillWorkflow() {
    MillMockFrame frame;
    frame.clearPopupPixels();
    HomeMill mill;
    Navigation nav;
    HomeMillOptions opt{};
    opt.claimHomeFirst = false;
    opt.salt = true;
    opt.wheatFlour = true; // dimmed, must be skipped!
    opt.moonPotato = opt.wolfPepper = opt.tomatoSauce = opt.cornFlour = opt.pieFlour = false;
    opt.useMax = true;
    opt.loop = false;

    std::uint64_t now = 1000;
    bool finished = false;
    for (int step = 0; step < 200; ++step) {
        const auto t = mill.step(frame, nav, opt, now);
        if (t.status == Status::failed) {
            std::fwprintf(stderr, L"mill workflow failed: %ls\n", t.detail);
            throw std::runtime_error("mill workflow failed");
        }
        if (t.status == Status::done) {
            finished = true;
            break;
        }
        if (t.action.kind != Action::Kind::none) {
            frame.apply(t.action);
            mill.acknowledge(true);
        }
        now += std::max(100u, t.nextMs);
    }
    check(finished, "mill workflow reached done");
    check(frame.screen == MillMockFrame::Screen::main, "returned to main screen");
    check(mill.totalStarted() == 1, "started 1 batch of salt (consumed all 20 stock) and skipped dimmed wheat");
    check(frame.owned == 0, "consumed full MAX stock");
}

} // namespace

int main() {
    try {
        testParsingAndLocales();
        testMillWorkflow();
        std::puts("mill_test passed.");
        return 0;
    } catch (...) {
        return 1;
    }
}
