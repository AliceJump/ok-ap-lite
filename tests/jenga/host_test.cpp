#include "jenga/hud.h"
#include "jenga/jenga.h"
#include "jenga/vision_module.h"
#include "../device/installed_vision.h"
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
        require(SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME", (root / L"private-components").c_str()) != FALSE,
                "could not isolate the component store");
    }
    ~Profile() { test_component::cleanProfile(root, L"okap-jenga-test-"); }
};

void verify() {
    Profile profile;
    Frame frame;
    JengaState state;
    require(!jenga::hudVisible(frame), "black screen matched the HUD");
    jengaStep(frame, state, GetTickCount64());
    require(!state.active() && frame.fullReads == 0 && !std::filesystem::exists(profile.root / L"ok-ap-lite"),
            "idle task captured the whole game or loaded the vision engine");
    require(!FindResourceW(nullptr, MAKEINTRESOURCEW(1100), MAKEINTRESOURCEW(10)),
            "the slim test host unexpectedly embeds the vision DLL");
    {
        VisionModule absent;
        require(!absent.load(), "missing vision was loaded outside the installed component");
    }
    require(test_component::installVision(), "could not install the real optional vision archive");
    const auto path = components::installedFile(components::PackId::vision, L"okap-vision.dll");
    require(!path.empty(), "vision installation did not publish its DLL");
    {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        BYTE initial{};
        DWORD n{};
        LARGE_INTEGER at{};
        at.QuadPart = sizeof(IMAGE_DOS_HEADER);
        IMAGE_DOS_HEADER header{};
        require(h != INVALID_HANDLE_VALUE && ReadFile(h, &header, sizeof(header), &n, nullptr) &&
                    n == sizeof(header) && header.e_magic == IMAGE_DOS_SIGNATURE && header.e_lfanew > at.QuadPart &&
                    SetFilePointerEx(h, at, nullptr, FILE_BEGIN) && ReadFile(h, &initial, 1, &n, nullptr) && n == 1,
                "read DOS stub");
        const BYTE altered = initial ^ 0xff;
        require(SetFilePointerEx(h, at, nullptr, FILE_BEGIN) && WriteFile(h, &altered, 1, &n, nullptr) && n == 1,
                "test DOS stub tamper");
        CloseHandle(h);
        VisionModule invalid;
        require(!invalid.load(), "modified package DLL was executed");
        // Restore the byte in this isolated package before checking normal task use.
        h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(h != INVALID_HANDLE_VALUE && SetFilePointerEx(h, at, nullptr, FILE_BEGIN) &&
                    WriteFile(h, &initial, 1, &n, nullptr) && n == 1,
                "restore private test package");
        CloseHandle(h);
    }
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
        require(first.load() && second.load(), "installed native vision module did not load");
        require(!components::removeLocal(components::PackId::vision),
                "component removal ignored a live consumer lease");
        const HANDLE writer =
            CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(writer == INVALID_HANDLE_VALUE && !DeleteFileW(path.c_str()),
                "live module was writable or replaceable");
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
