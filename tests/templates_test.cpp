#include "vision.h"
#include "pickup.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

#include <windows.h>
#include <gdiplus.h>
#undef min
#undef max

namespace {

using namespace lite;

struct Fixture {
    const char* name;
    Rect box;
    const unsigned char* rgb;
};

#define LITE_TEMPLATE_TEST
#include "templates.inc"

std::uint32_t rgb(const unsigned char* pixel, bool dim) {
    std::uint32_t value = 0;
    for (int i = 0; i < 3; ++i) {
        value = (value << 8) | (dim ? pixel[i] * 3 / 4 + 12 : pixel[i]);
    }
    return value;
}

class Screen : public Reader {
public:
    explicit Screen(Rect area) : bounds(area), stride(area.w + 7), pixels(stride * area.h) {
        for (int y = 0; y < area.h; ++y) {
            for (int x = 0; x < area.w; ++x) {
                pixels[y * stride + x] = rgb(negativeRgb + ((y % 64) * 64 + x % 64) * 3, false);
            }
        }
    }

    void paste(const Fixture& fixture, int x, int y, bool dim = false) {
        for (int j = 0; j < fixture.box.h; ++j) {
            for (int i = 0; i < fixture.box.w; ++i) {
                pixels[(j + y - bounds.y) * stride + x + i - bounds.x] =
                    rgb(fixture.rgb + 3 * (j * fixture.box.w + i), dim);
            }
        }
    }

    Image read(Rect requested) override {
        ++reads;
        const int x = std::max(bounds.x, requested.x);
        const int y = std::max(bounds.y, requested.y);
        const int right = std::min(bounds.x + bounds.w, requested.x + requested.w);
        const int bottom = std::min(bounds.y + bounds.h, requested.y + requested.h);
        if (x >= right || y >= bottom) return {};
        return {pixels.data() + (y - bounds.y) * stride + x - bounds.x, stride,
                {x, y, right - x, bottom - y}};
    }

    int reads = 0;
private:
    Rect bounds;
    int stride;
    std::vector<std::uint32_t> pixels;
};

bool centered(std::optional<Point> hit, int left, int top, Rect shape) {
    return hit && hit->x == left + shape.w / 2 && hit->y == top + shape.h / 2;
}

int fail(const char* name, const char* test) {
    std::fprintf(stderr, "%s failed: %s\n", name, test);
    return 1;
}

class MemoryBitmap {
public:
    MemoryBitmap(int w, int h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* memory = nullptr;
        select(CreateDIBSection(dc, &info, DIB_RGB_COLORS, &memory, nullptr, 0));
        pixels = static_cast<const std::uint32_t*>(memory);
    }
    explicit MemoryBitmap(HBITMAP source) { select(source); }
    MemoryBitmap(const MemoryBitmap&) = delete;
    ~MemoryBitmap() {
        if (previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    HDC dc = CreateCompatibleDC(nullptr);
    const std::uint32_t* pixels = nullptr;
private:
    void select(HBITMAP inserted) {
        bitmap = inserted;
        if (dc && bitmap) previous = SelectObject(dc, bitmap);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
    }
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
};

// Fixtures keep the original search regions on an otherwise black canvas.
// Resize the sparse frame to client size. Match the production reader's
// ROI rounding and HALFTONE capture on the trip back to normalized coordinates.
class ScaledFrame : public Reader {
public:
    ScaledFrame(MemoryBitmap& source, int sourceWidth, int sourceHeight, int width)
        : width(width), height(width * 9 / 16), client(width, height) {
        ready = StretchBlt(client.dc, 0, 0, width, height, source.dc, 0, 0,
                           sourceWidth, sourceHeight, SRCCOPY) && GdiFlush();
    }
    Image read(Rect r) override {
        ++reads;
        if (!ready) return {};
        capture = std::make_unique<MemoryBitmap>(r.w, r.h);
        const int x = MulDiv(r.x, width, 1920), y = MulDiv(r.y, height, 1080);
        const int w = MulDiv(r.x + r.w, width, 1920) - x;
        const int h = MulDiv(r.y + r.h, height, 1080) - y;
        if (!StretchBlt(capture->dc, 0, 0, r.w, r.h, client.dc, x, y, w, h, SRCCOPY) || !GdiFlush())
            return {};
        return {capture->pixels, r.w, r};
    }
    bool ready = false;
    int reads = 0;
private:
    int width, height;
    MemoryBitmap client;
    std::unique_ptr<MemoryBitmap> capture;
};

struct Scene {
    const char* file;
    const char* target;
    Rect alternateSearch = {};
    Point expectedCenter = {};
};

int testPickupRows(const std::filesystem::path& fixtureDirectory) {
    // Only the interaction badge and the F column from upstream's recorded
    // screenshot_20261127_005435.png are included in this sparse fixture.
    Gdiplus::Bitmap image((fixtureDirectory / "pickup-prompt.png").c_str());
    HBITMAP handle{};
    if (image.GetHBITMAP(Gdiplus::Color::Black, &handle) != Gdiplus::Ok)
        return fail("pickup-prompt", "unable to load scene");
    MemoryBitmap original(handle);
    struct RowCase { int keyRow, collectRow; bool extraCollect, expected; };
    // -1 means absent. Each row step is 54 reference pixels.
    constexpr RowCase cases[] = {
        {0, 0, false, true}, {5, 5, true, true}, {1, 0, false, false},
        {0, 1, false, false}, {-1, 0, false, false}, {0, -1, false, false},
    };
    for (auto item : cases) {
        MemoryBitmap scene(1920, 1080);
        if (!PatBlt(scene.dc, 0, 0, 1920, 1080, BLACKNESS)) return fail("pickup", "blank scene");
        auto copyColumn = [&](int x, int w, int row) {
            return row < 0 || BitBlt(scene.dc, x, 534 + row * 54, w, 68, original.dc, x, 534, SRCCOPY);
        };
        if (!copyColumn(1068, 48, item.keyRow) || !copyColumn(1116, 100, item.collectRow) ||
            (item.extraCollect && !copyColumn(1116, 100, 0))) return fail("pickup", "compose interaction list");
        // An unrelated interaction on the selected row, with a collectible
        // still visible on its neighbour. This speech bubble is synthetic.
        if (item.keyRow >= 0 && item.collectRow >= 0 && item.keyRow != item.collectRow) {
            const int y = 552 + item.keyRow * 54;
            RoundRect(scene.dc, 1156, y + 2, 1184, y + 24, 6, 6);
            POINT tail[]{{1160,y+22},{1160,y+30},{1169,y+22}};
            Polygon(scene.dc, tail, 3);
        }
        for (int width : {1280, 1536, 1920, 2560}) {
            ScaledFrame frame(scene, 1920, 1080, width);
            if (!frame.ready || hasPickupPrompt(frame) != item.expected || frame.reads != 1) {
                std::fprintf(stderr, "pickup at width %d: key row %d, resource row %d, expected %d, reads %d\n",
                             width, item.keyRow, item.collectRow, int(item.expected), frame.reads);
                return 1;
            }
        }
    }
    return 0;
}

int realScenes(const std::filesystem::path& fixtureDirectory) {
    const Scene scenes[] = {
        {"story-skip.png", "skip_dialog"},
        {"tutorial.png", "tutorial_arrow_right"},
        {"unchecked.png", "dialog_remember_uncheck"},
        {"checked.png", "dialog_remember_check"},
        {"confirm.png", "confirm_button_2"},
        {"star-link.png", "star_link_icon"},
        // Independent captures, separate from the template source annotation.
        {"tutorial-alt.png", "tutorial_arrow_right"},
        {"star-link-alt.png", "star_link_icon"},
        {"star-link-alt-2.png", "star_link_icon"},
        {"confirm-alt.png", "confirm_button_2"},
        {"confirm-lower.png", "confirm_button_2", {1104, 640, 44, 47}, {1124, 676}},
        {"checked.png", "confirm_button_2", {1104, 640, 44, 47}, {1125, 664}},
        {"unchecked.png", "dialog_remember_uncheck", {829, 543, 72, 25}, {889, 555}},
        {"checked.png", "dialog_remember_check", {829, 543, 72, 25}, {889, 556}},
        {"forest-jp.png", nullptr},
        // The source commission crop covers only the lower HUD. The forest captures
        // also exercise every detector against nonblank, unrelated game pixels.
        {"commission-jp.png", nullptr},
        {"forest-jp-alt.png", nullptr},
    };
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &init, nullptr) != Gdiplus::Ok) return fail("GDI+", "startup");
    int errors = testPickupRows(fixtureDirectory);
    for (const auto& scene : scenes) {
        Gdiplus::Bitmap image((fixtureDirectory / scene.file).c_str());
        HBITMAP handle = nullptr;
        if (image.GetHBITMAP(Gdiplus::Color::Black, &handle) != Gdiplus::Ok) {
            errors += fail(scene.file, "unable to load scene");
            continue;
        }
        MemoryBitmap source(handle);
        for (const int width : {1920, 1536, 1280, 2560}) {
            ScaledFrame screen(source, image.GetWidth(), image.GetHeight(), width);
            if (!screen.ready) { errors += fail(scene.file, "GDI scaling"); break; }
            if (scene.target && std::strcmp(scene.target, "dialog_remember_check") == 0 &&
                findTemplate(screen, "dialog_remember_uncheck", scene.alternateSearch))
                errors += fail(scene.file, "scaled checked box mistaken for unchecked");
            if (scene.target && std::strcmp(scene.target, "dialog_remember_uncheck") == 0 &&
                findTemplate(screen, "dialog_remember_check", scene.alternateSearch))
                errors += fail(scene.file, "scaled unchecked box mistaken for checked");
            for (const auto& fixture : fixtures) {
                if (scene.target && std::strcmp(scene.target, fixture.name) != 0) continue;
                auto hit = findTemplate(screen, fixture.name, scene.alternateSearch);
                Point expected = scene.expectedCenter;
                if (!scene.alternateSearch.w) {
                    const auto b = fixture.box;
                    expected = {b.x + b.w / 2, b.y + b.h / 2};
                }
                const bool correct = scene.target
                    ? hit && std::abs(hit->x - expected.x) <= 1 && std::abs(hit->y - expected.y) <= 1
                    : !hit;
                if (!correct) {
                    std::fprintf(stderr, "%s at %d: %s returned (%d, %d)\n",
                                 scene.file, width, fixture.name, hit ? hit->x : -1, hit ? hit->y : -1);
                    ++errors;
                }
            }
        }
    }
    Gdiplus::GdiplusShutdown(token);
    return errors == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    const auto fixtureDirectory = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path("tests/fixtures");
    for (const auto& fixture : fixtures) {
        const Rect b = fixture.box;
        Screen screen({b.x - 30, b.y - 18, b.w + 60, b.h + 36});
        if (findTemplate(screen, fixture.name)) return fail(fixture.name, "unrelated game UI");
        screen.paste(fixture, b.x + 13, b.y - 7, true);
        if (!centered(findTemplate(screen, fixture.name), b.x + 13, b.y - 7, b))
            return fail(fixture.name, "shifted and dimmed atlas crop");
        Screen exact(b);
        exact.paste(fixture, b.x, b.y);
        if (!centered(findTemplate(exact, fixture.name), b.x, b.y, b))
            return fail(fixture.name, "original atlas position");
        Screen moved({100, 100, 120, 100});
        moved.paste(fixture, 100, 100);
        if (findTemplate(moved, fixture.name)) return fail(fixture.name, "outside default search");
        if (!centered(findTemplate(moved, fixture.name, {100, 100, b.w, b.h}), 100, 100, b))
            return fail(fixture.name, "explicit search at exact boundary");
        if (findTemplate(moved, fixture.name, {101, 100, b.w - 1, b.h}))
            return fail(fixture.name, "cropped template");
        if (std::strcmp(fixture.name, "dialog_remember_check") == 0 &&
            findTemplate(screen, "dialog_remember_uncheck"))
            return fail(fixture.name, "checked box mistaken for unchecked");
        if (std::strcmp(fixture.name, "dialog_remember_uncheck") == 0 &&
            findTemplate(screen, "dialog_remember_check"))
            return fail(fixture.name, "unchecked box mistaken for checked");
    }
    Screen empty({0, 0, 1, 1});
    if (findTemplate(empty, "unknown") || empty.reads != 0) return fail("unknown", "captured pixels");
    if (findTemplate(empty, "skip_dialog")) return fail("skip_dialog", "unavailable capture");
    if (hasPickupPrompt(empty)) return fail("pickup", "unavailable capture");
    if (realScenes(fixtureDirectory)) return 1;
    std::puts("Matched eight native templates at four GDI client widths and rejected unselected pickup rows.");
    return 0;
}
