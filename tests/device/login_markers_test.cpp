#include "device/login_image.h"
#include "native_png.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace {
using namespace lite;
struct Marker {
    Rect box;
    const unsigned char* rgb;
    const unsigned char* mask;
};
#include "login_markers.inc"
struct Frame : Reader {
    int width = 1920, height = 1080;
    std::vector<std::uint32_t> data = std::vector<std::uint32_t>(1920 * 1080, 0x00192b44);
    bool available = true;
    int reads{};
    Image image() const { return {data.data(), width, {0, 0, width, height}}; }
    Image read(Rect r) override {
        ++reads;
        if (!available || r.x < 0 || r.y < 0 || r.x + r.w > width || r.y + r.h > height) return {};
        return {data.data() + r.y * width + r.x, width, r};
    }
    void clear() { std::fill(data.begin(), data.end(), 0x00192b44u); }
    void paste(const Marker& m, int dx = 0, int dy = 0, bool invertWhite = false) {
        const auto b = m.box;
        for (int y = 0; y < b.h; ++y)
            for (int x = 0; x < b.w; ++x) {
                const int i = y * b.w + x;
                const auto* p = m.rgb + 3 * i;
                std::uint32_t v = (unsigned(p[0]) << 16) | (unsigned(p[1]) << 8) | p[2];
                if (invertWhite && m.mask && !m.mask[i]) v ^= 0xffffffu;
                data[(b.y + y + dy) * width + b.x + x + dx] = v;
            }
    }
};
void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
void verify(const std::filesystem::path& fixtures) {
    Frame f;
    bool got{};
    check(!device::loginPageVisible(f, &got) && got && !device::maskLoginPanel(f.image()),
          "blank frame triggered login/privacy");
    f.available = false;
    check(!device::loginPageVisible(f, &got) && !got, "unavailable capture called ready");
    f.available = true;
    for (const auto* marker : {&account_switch, &login_in, &login_out}) {
        f.clear();
        f.paste(*marker, -4, 2);
        check(device::maskLoginPanel(f.image()), "shifted real account/login crop did not redact");
        check(device::loginPageVisible(f, &got) == (marker == &login_out) && got, "wrong startup marker");
        f.clear();
        f.paste(*marker, 25, 17);
        check(!device::maskLoginPanel(f.image()) && !device::loginPageVisible(f, &got),
              "out-of-region lookalike matched");
    }
    f.clear();
    f.paste(login_out, 0, 0, true);
    check(device::maskLoginPanel(f.image()), "inverse-white template mask was ignored");
    f.clear();
    check(!device::loginPageVisible(f, &got) && got, "previous login image reused for a newer blank frame");
    NativePng png;
    for (const auto* name : {"commission-jp.png", "story-skip.png", "star-link.png", "tutorial.png"}) {
        check(png.read(fixtures / name, f.data.data(), 1920, 1080), "real 1080p negative fixture unavailable");
        check(!device::loginPageVisible(f, &got) && got && !device::maskLoginPanel(f.image()),
              "real world/story HUD falsely matched");
    }
    f.width = 1280;
    f.height = 720;
    f.data.resize(f.width * f.height);
    check(png.read(fixtures / "forest-jp.png", f.data.data(), f.width, f.height) &&
              !device::maskLoginPanel(f.image()),
          "real 720p negative fixture was redacted");
}
} // namespace
int main(int argc, char** argv) {
    try {
        verify(argc > 1 ? argv[1] : "../tests/fixtures");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Native login marker: %s\n", e.what());
        return 1;
    }
    std::puts(
        "Three original login markers, five recorded negative scenes, masked colors and fresh-capture gates passed.");
    return 0;
}
