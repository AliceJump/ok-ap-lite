#include "key_mapping.h"
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace {
using namespace lite;
namespace fs = std::filesystem;

void check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "key_mapping_test FAILED: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() / (L"okap-km-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                           std::to_wstring(GetTickCount64()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};
} // namespace

int main() {
    try {
        check(normalizeKeyName("Escape") == "esc", "escape alias");
        check(normalizeKeyName("RETURN") == "enter", "return alias");
        check(normalizeKeyName("lshift") == "shift", "lshift alias");
        check(normalizeKeyName("shift_r") == "rshift", "shift_r alias");
        check(normalizeKeyName("lcontrol") == "ctrl", "lcontrol alias");
        check(normalizeKeyName("alt_gr") == "ralt", "alt_gr alias");
        check(normalizeKeyName(" ") == "space", "space alias");
        check(isSupportedKeyName("f24") && isSupportedKeyName("num9") && isSupportedKeyName("rshift"), "supported keys");
        check(!isSupportedKeyName("mouse4") && !isSupportedKeyName("nonexistent"), "unsupported keys");

        check(displayKeyName("f") == L"F", "display single letter");
        check(displayKeyName("shift") == L"L Shift" && displayKeyName("rshift") == L"R Shift", "display side shift");
        check(displayKeyName("up") == L"Up" && displayKeyName("space") == L"Space", "display named keys");

        check(flashKeyToVk(L"lshift") == VK_LSHIFT, "flash lshift");
        check(flashKeyToVk(L"mouse_right") == VK_RBUTTON, "flash mouse_right");
        check(flashKeyToVk(L"mouse_left") == VK_LBUTTON && flashKeyToVk(L"mouse_middle") == VK_MBUTTON, "flash mouse");
        check(!flashKeyToVk(L"mouse4").has_value() && !flashKeyToVk(L"xbutton1").has_value(), "reject mouse4/5");
        check(canonicalFlashKey(L"  LShift ", L"lshift") == L"shift", "canonical flash key");
        check(canonicalFlashKey(L"mouse_right", L"mouse_right") == L"mouse_right", "canonical mouse_right");

        TempDir tmp;
        const fs::path file = tmp.dir / L"key_mapping.json";
        KeyMapping km(file);
        check(km.empty(), "starts empty");
        check(km.resolveVk('F') == 'F', "identity resolve");
        check(km.recordingVk("ctrl") == VK_CONTROL, "unmapped ctrl keeps generic VK_CONTROL");

        // Reject invalid / duplicate / identity mappings.
        check(!km.save({{"f", "f"}}), "reject identity binding");
        check(!km.save({{"f", "g"}, {"f", "h"}}), "reject duplicate source");
        check(!km.save({{"f", "invalid_key"}}), "reject unknown target");

        // Save valid bindings and reload from disk.
        check(km.save({{"f", "g"}, {"shift", "c"}, {"ctrl", "rctrl"}, {"e", "num1"}}), "save valid bindings");
        check(km.resolveName("F") == "g", "resolveName F -> g");
        check(km.resolveVk('F') == 'G', "resolveVk F -> G");
        check(km.resolveVk(VK_LSHIFT) == 'C' && km.resolveVk(VK_SHIFT) == 'C', "resolveVk shift/lshift -> C");
        check(km.resolveVk(VK_RSHIFT) == VK_RSHIFT, "rshift unaffected by shift binding");
        check(km.resolveVk(VK_LCONTROL) == VK_RCONTROL && km.resolveVk(VK_CONTROL) == VK_RCONTROL,
              "ctrl -> rctrl");
        check(km.recordingVk("ctrl") == VK_RCONTROL, "mapped ctrl uses side-specific VK_RCONTROL");
        check(km.resolveVk('E') == VK_NUMPAD1, "resolveVk E -> num1");

        KeyMapping reloaded(file);
        check(reloaded.bindings().size() == 4, "reloaded count");
        check(reloaded.resolveVk('F') == 'G' && reloaded.resolveVk('E') == VK_NUMPAD1, "reloaded resolveVk");

        // Reset to empty.
        check(reloaded.save({}) && reloaded.empty() && reloaded.resolveVk('F') == 'F', "reset restores identity");

        std::puts("key_mapping_test passed.");
        return 0;
    } catch (...) {
        return 1;
    }
}
