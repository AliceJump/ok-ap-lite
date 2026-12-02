#include "jenga/hud.h"
#include "jenga/jenga.h"
#include "jenga/vision_module.h"
#include "vision_build_id.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
using namespace lite;
struct Asset {
    const char* name;
    int w, h;
    const unsigned char* gray;
    const unsigned char* mask;
};
#include "jenga_hud.inc"

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Frame : Reader {
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(1920 * 1080);
    unsigned fullReads{};
    bool available = true;
    Image read(Rect r) override {
        if (!available || r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080) return {};
        if (r.w == 1920 && r.h == 1080) ++fullReads;
        return {pixels.data() + r.y * 1920 + r.x, 1920, r};
    }
    void stars(int left) {
        for (int y = 932; y < 1012; ++y)
            for (int x = left; x < left + 90; ++x)
                pixels[y * 1920 + x] = x < left + 24 ? 0x00ffc000 : (x < left + 31 ? 0x00ffffff : 0u);
    }
    void paste(const char* name, int x, int y) {
        for (const auto& p : packedAssets)
            if (std::string(p.name) == name) {
                for (int j = 0; j < p.h; ++j)
                    for (int i = 0; i < p.w; ++i) {
                        int at = j * p.w + i;
                        if (!p.mask || p.mask[at]) pixels[(y + j) * 1920 + x + i] = p.gray[at] * 0x010101u;
                    }
                return;
            }
        throw std::runtime_error("missing HUD template");
    }
};

struct Profile {
    std::filesystem::path root;
    Profile() {
        root =
            std::filesystem::temp_directory_path() /
            (L"okap-jenga-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        require(std::filesystem::create_directory(root), "could not isolate the test profile");
        require(SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()) != FALSE, "could not isolate the cache");
    }
    ~Profile() {
        const auto dir = root / L"ok-ap-lite" / L"vision";
        std::error_code ec;
        const auto library = dir / (std::wstring(L"okap-vision-") + OKAP_VISION_BUILD_ID + L".dll");
        // Background cancellation may still be returning from OpenCV.
        for (int i = 0; i < 200; ++i) {
            if (!std::filesystem::exists(library, ec) || std::filesystem::remove(library, ec)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::filesystem::remove(dir, ec);
        std::filesystem::remove(root / L"ok-ap-lite", ec);
        std::filesystem::remove(root, ec);
    }
};

void verify() {
    Profile profile;
    Frame frame;
    JengaState state;
    require(!jenga::hudVisible(frame), "black screen matched the HUD");
    jengaStep(frame, state, GetTickCount64());
    require(!state.active() && frame.fullReads == 0 && !std::filesystem::exists(profile.root / L"ok-ap-lite"),
            "idle task captured the whole game or loaded the vision engine");
    frame.paste("counter_divider", 1780, 106);
    require(!jenga::hudVisible(frame), "counter without star matched");
    frame.stars(48);
    require(jenga::hudVisible(frame), "Japanese retry HUD (no key prompt) missing");
    std::fill(frame.pixels.begin(), frame.pixels.end(), 0);
    frame.paste("controls_right", 1790, 730);
    frame.stars(48);
    require(jenga::hudVisible(frame), "masked right key prompt missing");
    std::fill(frame.pixels.begin(), frame.pixels.end(), 0);
    frame.paste("controls", 833, 50);
    frame.stars(1550);
    require(jenga::hudVisible(frame), "classic HUD missing");

    {
        VisionModule first, second;
        require(first.load() && second.load(), "embedded native vision module did not load");
        auto version = second.symbol<int (*)()>("okap_vision_abi");
        require(version && version() == 1, "loaded module has the wrong ABI");
        first.reset();
        require(version() == 1, "one user released another user's module");
    }
    require(!jengaStep(frame, state, GetTickCount64()) && state.active() && frame.fullReads == 0,
            "initial recognition did not start an isolated worker");
    state = {};
    require(!state.active() && !jengaDropValid(state, GetTickCount64()), "cancelled game retained its input");
    require(!jengaStep(frame, state, GetTickCount64()) && state.active(), "worker did not restart");
    const auto until = GetTickCount64() + 10000;
    while (state.active() && GetTickCount64() < until) {
        require(!jengaStep(frame, state, GetTickCount64()), "frozen synthetic screen requested F");
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    require(!state.active() && state.event != JengaEvent::unavailable && frame.fullReads > 1,
            "frozen frame did not retire the vision worker");
    jengaStep(frame, state, GetTickCount64());
    require(!state.active(), "identical track restarted a frozen session");
    frame.pixels[16 * 1920 + 16] = 0x011111;
    jengaStep(frame, state, GetTickCount64());
    require(state.active(), "changed track did not re-enter an eligible session");
    state = {};
}

} // namespace

int main() {
    try {
        verify();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Jenga host regression: %s\n", e.what());
        return 1;
    }
    std::puts("Native HUD, cold loading, concurrent references, cancellation and frozen-frame recovery passed.");
    return 0;
}
