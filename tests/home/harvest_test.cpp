#include "daily/frame.h"
#include "daily/home.h"
#include "daily/runner.h"
#include "local_files.h"
#include "native_png.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::daily;
namespace fs = std::filesystem;

void check(bool value, const char* reason) {
    if (!value)
        throw std::runtime_error(reason);
}
constexpr int width = 1920, height = 1080, atlasWidth = 121, atlasHeight = 309;
constexpr Rect ribbon{524, 276, 120, 86}, medal{900, 160, 121, 121}, cross{1843, 252, 25, 26};
constexpr Rect buildingBox{374, 725, 16, 14}, ranchBox{1657, 867, 15, 14};
constexpr Rect tiles[]{
    ribbon, medal, {1839, 250, 33, 30}, {1772, 941, 41, 36}, {370, 723, 24, 18}, {1653, 865, 23, 18}};
enum class Scene { home, result, level, transition, main };
enum class ActionExpected { wait, building, ranch, close, dismiss, escape, done, failed };

struct Frames {
    std::vector<std::uint32_t> surface = std::vector<std::uint32_t>(width * height);
    std::array<std::vector<std::uint32_t>, 3> strips;
    std::vector<std::uint32_t> mainMarker;
    explicit Frames(const fs::path& dir) {
        NativePng decoder;
        const wchar_t* files[]{L"home.png", L"result.png", L"levelup.png"};
        for (unsigned i = 0; i < strips.size(); ++i) {
            strips[i].resize(atlasWidth * atlasHeight);
            check(decoder.read(dir / files[i], strips[i].data(), atlasWidth, atlasHeight),
                  "missing recorded home screenshot crops");
        }
        const auto project = dir.parent_path().parent_path().parent_path();
        mainMarker.resize(23 * 31);
        check(decoder.read(project / L"assets/daily/char_button_1920x1080_1842_32.png", mainMarker.data(), 23, 31),
              "missing main HUD indicator");
    }
    Image image() const { return {surface.data(), width, {0, 0, width, height}}; }
    void paint(Scene scene) {
        std::fill(surface.begin(), surface.end(), 0);
        if (scene == Scene::transition)
            return;
        if (scene == Scene::main) {
            for (int y = 0; y < 31; ++y)
                std::copy_n(mainMarker.data() + y * 23, 23, surface.data() + (32 + y) * width + 1842);
            return;
        }
        int offset = 0;
        const auto& strip = strips[static_cast<unsigned>(scene)];
        for (const auto r : tiles) {
            for (int y = 0; y < r.h; ++y)
                std::copy_n(strip.data() + (offset + y) * atlasWidth, r.w,
                            surface.data() + (r.y + y) * width + r.x);
            offset += r.h;
        }
    }
    void clear(Rect r) {
        for (int y = 0; y < r.h; ++y)
            std::fill_n(surface.data() + (r.y + y) * width + r.x, r.w, 0);
    }
    void overlayResultCross() {
        const auto& strip = strips[static_cast<unsigned>(Scene::result)];
        const int start = ribbon.h + medal.h + cross.y - tiles[2].y;
        for (int y = 0; y < cross.h; ++y)
            std::copy_n(strip.data() + (start + y) * atlasWidth + cross.x - tiles[2].x, cross.w,
                        surface.data() + (cross.y + y) * width + cross.x);
    }
    void recolorMedal(unsigned variation) {
        for (int y = medal.y; y < medal.y + medal.h; ++y)
            for (int x = medal.x; x < medal.x + medal.w; ++x) {
                auto& pixel = surface[y * width + x];
                const int b = pixel & 255, g = (pixel >> 8) & 255, r = (pixel >> 16) & 255;
                const double gray = (4899 * r + 9617 * g + 1868 * b + 8192) >> 14;
                const double glare = std::min(255., gray * .55 + 206.);
                switch (variation) {
                case 1:
                    pixel = unsigned(gray * .92) | (unsigned(gray * .94) << 8) | (unsigned(gray * .96) << 16);
                    break;
                case 2:
                    pixel = unsigned(gray * .3) | (unsigned(gray * .7) << 8) | (unsigned(gray) << 16);
                    break;
                case 3:
                    pixel = unsigned(glare * .96) | (unsigned(glare * .97) << 8) | (unsigned(glare) << 16);
                    break;
                case 4:
                    pixel = unsigned(glare * .3) | (unsigned(glare * .74) << 8) | (unsigned(glare * .97) << 16);
                    break;
                case 5:
                    pixel = static_cast<unsigned>(gray);
                    break;
                case 6:
                    pixel ^= 0xffffff;
                    break;
                case 7:
                    pixel = 0xf0f0f0;
                    break;
                default:
                    break;
                }
            }
    }
};

struct Dib {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ previous{};
    std::uint32_t* data{};
    int w, h;
    Dib(int width, int height) : w(width), h(height) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* pixels{};
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (dc && bitmap)
            previous = SelectObject(dc, bitmap);
        data = static_cast<std::uint32_t*>(pixels);
    }
    ~Dib() {
        if (previous && previous != HGDI_ERROR)
            SelectObject(dc, previous);
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
    }
    bool valid() const { return dc && bitmap && data && previous && previous != HGDI_ERROR; }
    void stretch(const Dib& source) {
        check(SetStretchBltMode(dc, HALFTONE) && SetBrushOrgEx(dc, 0, 0, nullptr) &&
                  StretchBlt(dc, 0, 0, w, h, source.dc, 0, 0, source.w, source.h, SRCCOPY) && GdiFlush(),
              "GDI ribbon resampling");
    }
};
void normalizedRibbon(Frames& frames, int physicalHeight) {
    // Only this ribbon search influences the level-up detector. Exercise the real
    // HALFTONE scale-back path without building a 4K fixture or accessing a desktop.
    Dib logical(ribbon.w, ribbon.h),
        physical(MulDiv(ribbon.w, physicalHeight, height), MulDiv(ribbon.h, physicalHeight, height));
    check(logical.valid() && physical.valid(), "private DIBs for scaled ribbon");
    for (int y = 0; y < ribbon.h; ++y)
        for (int x = 0; x < ribbon.w; ++x) {
            auto value = frames.surface[(ribbon.y + y) * width + ribbon.x + x];
            if (ribbon.x + x >= 528 && ribbon.x + x < 1392 && ribbon.y + y >= 274 && ribbon.y + y < 354)
                value ^= 0xffffff;
            logical.data[y * ribbon.w + x] = value;
        }
    physical.stretch(logical);
    logical.stretch(physical);
    for (int y = 0; y < ribbon.h; ++y)
        std::copy_n(logical.data + y * ribbon.w, ribbon.w,
                    frames.surface.data() + (ribbon.y + y) * width + ribbon.x);
}
void expect(const Tick& t, ActionExpected expected) {
    using K = Action::Kind;
    const auto p = t.action.position;
    auto target = [&](int x, int y) {
        // The source rounds half-pixel centers and Win32 uses integral pixel coordinates.
        return t.status == Status::running && t.action.kind == K::click && std::abs(p.x - x) <= 2 &&
               std::abs(p.y - y) <= 2;
    };
    bool ok = false;
    switch (expected) {
    case ActionExpected::building:
        ok = target(382, 732);
        break;
    case ActionExpected::ranch:
        ok = target(1664, 874);
        break;
    case ActionExpected::close:
        ok = target(1856, 265);
        break;
    case ActionExpected::dismiss:
        ok = target(963, 964);
        break;
    case ActionExpected::wait:
        ok = t.status == Status::running && t.action.kind == K::none;
        break;
    case ActionExpected::escape:
        ok = t.status == Status::running && t.action.kind == K::key && t.action.value == VK_ESCAPE;
        break;
    case ActionExpected::done:
        ok = t.status == Status::done && t.action.kind == K::none;
        break;
    case ActionExpected::failed:
        ok = t.status == Status::failed && t.action.kind == K::none;
        break;
    }
    if (!ok)
        throw std::runtime_error("expected event " + std::to_string(int(expected)) + ", observed " +
                                 std::to_string(int(t.status)) + "/" + std::to_string(int(t.action.kind)) + " at " +
                                 std::to_string(p.x) + "," + std::to_string(p.y));
}
struct Harvest {
    Frames& images;
    NativeFrame& frame;
    Home task;
    Navigation nav;
    void step(std::uint64_t now, ActionExpected wanted, bool delivered = true) {
        const auto t = task.step(frame, nav, now);
        expect(t, wanted);
        if (t.action.kind != Action::Kind::none)
            task.acknowledge(delivered);
    }
    void at(Scene scene, std::uint64_t now, ActionExpected wanted, bool delivered = true) {
        images.paint(scene);
        step(now, wanted, delivered);
    }
};
using A = ActionExpected;
void levelups(Frames& imgs, NativeFrame& frame) {
    for (unsigned i = 0; i <= 6; ++i) {
        Harvest h{imgs, frame, {}, {}};
        imgs.paint(Scene::level);
        imgs.recolorMedal(i);
        h.step(0, A::dismiss);
    }
    for (int resolution : {1080, 1440, 2160}) {
        Harvest h{imgs, frame, {}, {}};
        imgs.paint(Scene::level);
        imgs.recolorMedal(7);
        normalizedRibbon(imgs, resolution);
        h.step(0, A::dismiss);
    }
    Harvest mixed{imgs, frame, {}, {}};
    imgs.paint(Scene::level);
    imgs.overlayResultCross();
    mixed.step(0, A::dismiss);
    mixed.at(Scene::result, 600, A::close);
    mixed.at(Scene::home, 1200, A::building);
}
void delayedAndPersistent(Frames& imgs, NativeFrame& frame) {
    Harvest h{imgs, frame, {}, {}};
    h.at(Scene::home, 0, A::building);
    h.at(Scene::home, 600, A::wait);
    h.at(Scene::transition, 1200, A::wait);
    h.at(Scene::transition, 1800, A::wait);
    h.at(Scene::level, 2400, A::dismiss);
    h.at(Scene::result, 3000, A::close);
    h.at(Scene::home, 3600, A::ranch);
    h.at(Scene::result, 4200, A::close);
    h.at(Scene::home, 4800, A::wait);
    h.at(Scene::home, 5400, A::wait);
    h.at(Scene::home, 6000, A::escape);
    h.at(Scene::main, 7600, A::done);
    h.at(Scene::result, 8200, A::done); // trailing untouched harvest marker
    Harvest quick{imgs, frame, {}, {}};
    quick.at(Scene::home, 0, A::building);
    quick.at(Scene::result, 150, A::close);
    quick.at(Scene::home, 300, A::ranch); // a verified result ended the pending-building wait
    quick.at(Scene::level, 450, A::dismiss);
    quick.at(Scene::result, 600, A::close);
    quick.at(Scene::home, 750, A::wait);
}
void unresponsiveAndMissing(Frames& imgs, NativeFrame& frame) {
    Harvest h{imgs, frame, {}, {}};
    h.at(Scene::home, 0, A::building, false);
    h.at(Scene::home, 100, A::building, true);
    h.at(Scene::home, 699, A::wait);
    h.task.missingFrame();
    h.at(Scene::home, 1099, A::wait);
    h.at(Scene::home, 1100, A::ranch, false); // unchanged screen for a full second
    h.at(Scene::home, 1200, A::ranch, true);
    h.at(Scene::home, 1300, A::wait);
    h.task.missingFrame();
    h.at(Scene::home, 2500, A::wait);
    h.at(Scene::home, 3499, A::wait);
    h.at(Scene::home, 3500, A::escape);
    h.at(Scene::main, 5100, A::done);
    h.task.reset();
    h.nav.reset();
    h.at(Scene::home, 5200, A::building);
    h.at(Scene::transition, 15199, A::wait);
    h.at(Scene::transition, 15200, A::failed);
}
void visibleGuards(Frames& imgs, NativeFrame& frame) {
    Harvest h{imgs, frame, {}, {}};
    imgs.paint(Scene::home);
    imgs.clear(buildingBox);
    h.step(0, A::ranch);
    imgs.paint(Scene::result);
    imgs.clear(cross);
    h.step(600, A::wait); // the harvest medal alone is never the dismiss button
    h.at(Scene::result, 1200, A::close);
    imgs.paint(Scene::home);
    imgs.clear(buildingBox);
    h.step(1800, A::wait);
    h.step(2400, A::wait);
    h.step(3000, A::escape);
    h.at(Scene::main, 4600, A::done);
    Harvest idle{imgs, frame, {}, {}};
    imgs.paint(Scene::home);
    imgs.clear(buildingBox);
    imgs.clear(ranchBox);
    idle.step(0, A::wait);
    idle.step(600, A::wait);
    idle.at(Scene::transition, 900, A::wait);
    imgs.paint(Scene::home);
    imgs.clear(buildingBox);
    imgs.clear(ranchBox);
    idle.step(1400, A::wait);
    idle.step(2300, A::wait);
    idle.step(2400, A::escape);
    idle.at(Scene::home, 2500, A::wait); // badges appearing during return must not start another cycle
    idle.at(Scene::main, 4000, A::done);
}
void composite(Frames& images, NativeFrame& frame, const fs::path& root) {
    DailyRunner runner(root);
    AccountStore accounts(root / L"account.json");
    DailyOptions options;
    options.report = false;
    auto at = [&](Scene scene, unsigned now, A action, bool delivered = true) {
        images.paint(scene);
        const auto tick = runner.step(frame, options, {}, {}, accounts, now);
        expect(tick, action);
        if (tick.action.kind != Action::Kind::none)
            runner.acknowledge(delivered);
    };
    at(Scene::main, 0, A::escape);
    at(Scene::home, 1600, A::building, false);
    at(Scene::home, 1800, A::building);
    at(Scene::home, 2250, A::wait);
    at(Scene::result, 2400, A::close);
    at(Scene::home, 3000, A::ranch);
    at(Scene::result, 3600, A::close);
    at(Scene::home, 4000, A::wait);
    runner.missingFrame();
    at(Scene::home, 5200, A::wait);
    at(Scene::home, 5800, A::wait);
    at(Scene::home, 6300, A::escape);
    at(Scene::main, 7900, A::done);
    check(runner.rounds().size() == 1 && runner.rounds()[0].marks[0] == RunMark::success &&
              runner.rounds()[0].marks[1] == RunMark::skipped && runner.rounds()[0].marks[2] == RunMark::skipped,
          "one-click daily did not preserve its harvest result");
}
void hatchFlow() {
    struct HatchFrame final : Frame, Reader {
        std::vector<std::uint32_t> buf = std::vector<std::uint32_t>(1920 * 1080, 0x303030);
        bool homeHud{}, buildingManage{}, buildingsHud{}, stationVisible{}, tutorialClose{}, collectBtn{}, resultPage{}, mainHud{};
        std::optional<Rect> find(const char* f, Rect area, Filter, double) override {
            auto match = [&](Rect r) -> std::optional<Rect> {
                if (area.w > 0 && (r.x < area.x || r.y < area.y || r.x + r.w > area.x + area.w || r.y + r.h > area.y + area.h))
                    return {};
                return r;
            };
            if (homeHud && !std::strcmp(f, "home_kibo_manage")) return match({1776, 943, 30, 30});
            if (buildingManage && !std::strcmp(f, "home_building_manage")) return match({23, 652, 146, 128});
            if (buildingsHud && !std::strcmp(f, "home_building_check")) return match({1689, 157, 40, 30});
            if (stationVisible && !std::strcmp(f, "home_hatch_station")) return match({220, 220, 79, 77});
            if (tutorialClose && !std::strcmp(f, "tutorial_close")) return match({1220, 860, 40, 30});
            if (collectBtn && !std::strcmp(f, "home_hatch_collect")) return match({380, 600, 45, 40});
            if (resultPage && !std::strcmp(f, "home_hatch_result")) return match({592, 917, 32, 28});
            if (mainHud && !std::strcmp(f, "char_button")) return match({1842, 32, 23, 31});
            return {};
        }
        std::vector<TextHit> ocr(Rect) override { return {}; }
        Reader& pixels() override { return *this; }
        bool loading() override { return false; }
        Image read(Rect r) override {
            if (r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080) return {};
            return {buf.data() + static_cast<std::size_t>(r.y) * 1920 + r.x, 1920, r};
        }
    } hf;
    Home home;
    Navigation nav;
    hf.homeHud = true;
    hf.buildingManage = true;
    // Empty harvest waits 1s then opens home_building_manage.
    check(home.step(hf, nav, 0, true).action.kind == Action::Kind::none, "hatch harvest idle start");
    const auto openBld = home.step(hf, nav, 1100, true);
    check(openBld.action.kind == Action::Kind::click && openBld.action.position.x == 96,
          "hatch did not click home_building_manage");
    hf.homeHud = hf.buildingManage = false;
    hf.buildingsHud = true;
    hf.stationVisible = true;
    // Scan row 2s -> clicks station in col 0.
    home.step(hf, nav, 2200, true);
    const auto openSt = home.step(hf, nav, 4300, true);
    check(openSt.action.kind == Action::Kind::click && openSt.action.position.x == 259,
          "hatch did not click detected station");
    hf.buildingsHud = hf.stationVisible = false;
    hf.tutorialClose = true;
    hf.collectBtn = true;
    const auto claimClick = home.step(hf, nav, 5400, true);
    check(claimClick.action.kind == Action::Kind::click && claimClick.action.position.x == 402,
          "hatch did not click home_hatch_collect");
    hf.tutorialClose = hf.collectBtn = false;
    hf.resultPage = true;
    const auto closeRes = home.step(hf, nav, 6500, true);
    check(closeRes.action.kind == Action::Kind::click && closeRes.action.position.x == 960 &&
              closeRes.action.position.y == 1004,
          "hatch result did not click safe bottom close hint");
    // While neither tutorial_close nor home_hatch_result is visible, do not click blindly.
    hf.resultPage = false;
    check(home.step(hf, nav, 7600, true).action.kind == Action::Kind::none,
          "hatch clicked blindly when result page was not visible");
    hf.tutorialClose = true;
    check(home.step(hf, nav, 7800, true).action.kind == Action::Kind::none, "returned to station");
    const auto escSt = home.step(hf, nav, 9900, true);
    check(escSt.action.kind == Action::Kind::key && escSt.action.value == 0x1b, "hatch did not Esc out of station");
    hf.tutorialClose = false;
    hf.buildingsHud = true;
    const auto scrollTick = home.step(hf, nav, 11000, true);
    check(scrollTick.action.kind == Action::Kind::scroll && scrollTick.action.value == -9,
          "hatch did not scroll building list");
    // Unchanged frame hash -> end of list -> scans last two rows -> leaves to Page::main.
    home.step(hf, nav, 11300, true);
    home.step(hf, nav, 13400, true);
    home.step(hf, nav, 15500, true);
    hf.buildingsHud = false;
    hf.mainHud = true;
    check(home.step(hf, nav, 17000, true).status == Status::done, "hatch did not finish cleanly on main");
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    fs::path temp;
    int result = 0;
    try {
        const auto token = files::uniqueId();
        check(!token.empty(), "temporary profile name");
        auto dir = fs::temp_directory_path() / ("okap-home-replay-" + token);
        check(fs::create_directory(dir), "private home replay directory");
        temp = std::move(dir);
        Frames images(argv[1]);
        VisionModule vision;
        check(vision.load(), "could not load installed visual component");
        GameOcr ocr;
        NativeFrame frame(vision, ocr, CollectionLanguage::zhCN, images.image());
        levelups(images, frame);
        delayedAndPersistent(images, frame);
        unresponsiveAndMissing(images, frame);
        visibleGuards(images, frame);
        composite(images, frame, temp);
        hatchFlow();
        std::puts("Three recorded home views passed ribbon and harvest detection, acknowledged clicks, transitions "
                  "and one-click daily recovery.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Home harvest: %s\n", e.what());
        result = 1;
    }
    std::error_code ec;
    if (!temp.empty())
        fs::remove_all(temp, ec);
    return result;
}
