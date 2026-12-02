#include "device/manual_shot.h"
#include "installed_vision.h"
#include "device/selected_capture.h"
#include "device/login_image.h"
#include "capture.h"
#include "local_files.h"
#include "native_png.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace fixture {
using namespace lite;
struct Marker {
    Rect box;
    const unsigned char* rgb;
    const unsigned char* mask;
};
#include "login_markers.inc"
const HWND game = reinterpret_cast<HWND>(std::uintptr_t{0x711});
std::atomic<bool> foreground{true}, failFocus{}, login{}, holdPending{}, present{true}, loseWhileCapturing{};
std::atomic<int> probes{}, shots{}, focusRequests{};
DWORD uiThread{};
constexpr unsigned fill = 0x00469136;
DWORD WINAPI identity(HWND h, DWORD* pid) {
    if (h != game) return 0;
    *pid = GetCurrentProcessId();
    return uiThread;
}
HWND WINAPI current() { return foreground ? game : nullptr; }
BOOL WINAPI iconic(HWND) { return FALSE; }
device::GameWindow select(HWND, const std::wstring&) {
    return present ? device::GameWindow{game, GetCurrentProcessId(), uiThread, 1280, 720, false}
                   : device::GameWindow{};
}
bool focus(device::GameWindow) {
    ++focusRequests;
    if (!failFocus) foreground = true;
    return foreground;
}
class Source {
  public:
    void setCaptureMode(device::CaptureMode) {}
    BindResult bindForScreenshot(HWND) {
        ++probes;
        if (!foreground) return BindResult::unavailable;
        if (holdPending || probes < 3) return BindResult::capturePending;
        return BindResult::ready;
    }
    bool snapshotPhysical(const Reader::Snapshot& sink) {
        ++shots;
        if (loseWhileCapturing) {
            foreground = false;
            return false;
        }
        const int w = login ? 1920 : 1280, h = login ? 1080 : 720, stride = w + 5;
        std::vector<std::uint32_t> pixels(std::size_t(stride) * h, fill);
        if (login) {
            const Rect b = login_in.box;
            for (int y = 0; y < b.h; ++y)
                for (int x = 0; x < b.w; ++x) {
                    const auto* px = login_in.rgb + 3 * (y * b.w + x);
                    pixels[(b.y + y) * stride + b.x + x] = (unsigned(px[0]) << 16) | (unsigned(px[1]) << 8) | px[2];
                }
        }
        return sink({pixels.data(), stride, {0, 0, w, h}});
    }
};
} // namespace fixture

// The action under test still uses its real worker, filename, redaction,
// PNG and sidecar paths. Its only selectable window and frame source are
// controlled by this test; it cannot focus or capture a user application.
#define findGameWindow ::fixture::select
#define requestGameForeground ::fixture::focus
#define GetWindowThreadProcessId ::fixture::identity
#define GetForegroundWindow ::fixture::current
#define IsIconic ::fixture::iconic
#define ScreenReader ::fixture::Source
#include "../../src/device/selected_capture.cpp"
#include "../../src/device/manual_shot.cpp"
#undef ScreenReader
#undef IsIconic
#undef GetForegroundWindow
#undef GetWindowThreadProcessId
#undef requestGameForeground
#undef findGameWindow

namespace {
using namespace lite;
using namespace lite::device;
namespace fs = std::filesystem;
void require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
void wait(const ManualScreenshot& shot) {
    const auto deadline = GetTickCount64() + 8000;
    while (shot.pending() && GetTickCount64() < deadline)
        Sleep(2);
    require(!shot.pending(), "manual snapshot never finished");
}
void cleanup(const fs::path& file) {
    std::error_code ec;
    const auto stem = file.stem().wstring();
    if (stem.size() > 9) fs::remove(file.parent_path() / (stem.substr(0, stem.size() - 9) + L"_boxes.json"), ec);
    fs::remove(file, ec);
}
void verify() {
    fixture::uiThread = GetCurrentThreadId();
    const auto folder = fs::temp_directory_path() / (L"OkApManual-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                                     std::to_wstring(GetTickCount64()));
    require(fs::create_directory(folder), "private screenshot profile");
    struct Clean {
        fs::path root;
        ~Clean() { test_component::cleanProfile(root, L"OkApManual-"); }
    } clean{folder};
    SetEnvironmentVariableW(L"LOCALAPPDATA", folder.c_str());
    require(SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME", (folder / L"private-components").c_str()) != FALSE,
            "isolated component store unavailable");
    require(!components::installed(components::PackId::vision),
            "ordinary manual screenshot should run without installing a vision package");
    const auto output = folder / L"results";
    ManualScreenshot shot;
    fixture::present = false;
    require(!shot.begin(nullptr, L"", CaptureMode::foreground, {}, output) && shot.status() == ManualState::failed,
            "missing target was accepted");
    fixture::present = true;
    const std::vector<ScreenshotBox> boxes{{{192, 108, 96, 54}, "region", .8}};
    for (bool login : {false, true}) {
        fixture::login = login;
        fixture::probes = 0;
        require(shot.begin(fixture::game, L"", CaptureMode::wgc, boxes, output) && shot.pending(),
                "manual action did not begin");
        require(!shot.begin(fixture::game, L"", CaptureMode::wgc, {}, output), "duplicate screenshot started");
        wait(shot);
        require(shot.status() == ManualState::done && fixture::probes >= 3 && fs::exists(shot.savedPath()),
                "asynchronous WGC handoff/save");
        const auto path = shot.savedPath();
        const int w = login ? 1920 : 1280, h = login ? 1080 : 720;
        std::vector<std::uint32_t> image(std::size_t(w) * h);
        NativePng png;
        require(png.read(path, image.data(), w, h), "saved screenshot was resized or invalid");
        auto at = [&](int x, int y) { return image[y * w + x] & 0xffffff; };
        const auto uid = screenshotUidMask(w, h);
        require(at(uid.x + uid.w / 2, uid.y + uid.h / 2) == 0 && at(w - 10, h / 2) == fixture::fill,
                "UID or unaffected pixels");
        require(at(w / 2, h / 2) == (login ? 0 : fixture::fill), "actual login snapshot/account panel redaction");
        auto stem = path.stem().wstring();
        stem.resize(stem.size() - 9);
        std::ifstream metadata(output / (stem + L"_boxes.json"));
        const std::string data{std::istreambuf_iterator<char>(metadata), {}};
        metadata.close();
        const auto scaled = physicalScreenshotBoxes(boxes, w, h);
        require(scaled.size() == 1 && scaled[0].rect.x == w / 10 && scaled[0].rect.y == h / 10 &&
                    data.find("region") != std::string::npos &&
                    data.find(std::to_string(w / 10)) != std::string::npos,
                "sidecar did not describe physical coordinates");
        cleanup(path);
    }
    fixture::holdPending = true;
    fixture::probes = 0;
    require(shot.begin(fixture::game, L"", CaptureMode::wgc, {}, output), "pending test start");
    while (!fixture::probes)
        Sleep(1);
    shot.cancel();
    require(shot.status() == ManualState::cancelled && shot.savedPath().empty(), "pending cancellation");
    fixture::holdPending = false;
    Sleep(40);
    fixture::loseWhileCapturing = true;
    fixture::probes = 3;
    require(shot.begin(fixture::game, L"", CaptureMode::foreground, {}, output), "interrupted capture start");
    wait(shot);
    require(shot.status() == ManualState::failed && fs::is_empty(output),
            "interrupted capture saved unrelated pixels");
    std::error_code ec;
    fs::remove(output, ec);
    const auto vision = folder / L"ok-ap-lite" / L"vision";
    if (fs::exists(vision))
        for (const auto& file : fs::directory_iterator(vision))
            if (file.path().extension() == L".dll") fs::remove(file.path(), ec);
    fs::remove(vision, ec);
    fs::remove(folder / L"ok-ap-lite", ec);
    fs::remove(folder, ec);
}
} // namespace
int main() {
    try {
        verify();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Manual screenshot: %s\n", e.what());
        return 1;
    }
    std::puts(
        "Manual snapshot physical dimensions, UID/login privacy, sidecar, delayed frame and cancellation passed.");
    return 0;
}
