#include "map/catalog.h"
#include "components/catalog.h"
#include "diagnostics/templates/project.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace lite;
using namespace lite::map;
using diagnostics::templates::Pixels;
void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}
Image asImage(const Pixels& p) {
    return {p.bgra.data(), p.width, {0, 0, p.width, p.height}};
}
Pixels original(const fs::path& folder, const char* name) {
    Pixels crop;
    check(diagnostics::templates::readImage(folder / (std::string(name) + ".png"), crop),
          "read lossless upstream map crop");
    check(crop.width == 824 && crop.height == 484, "original map fixture dimensions");
    Pixels out{1920, 1080, std::vector<std::uint32_t>(1920 * 1080)};
    for (int y = 0; y < crop.height; ++y)
        std::copy_n(crop.bgra.data() + y * crop.width, crop.width, out.bgra.data() + (y + 298) * 1920 + 548);
    return out;
}
Pixels moveAndResize(const Pixels& source, int dx, int dy, int w, int h) {
    Pixels result{w, h, std::vector<std::uint32_t>(std::size_t(w) * h)};
    auto at = [&](int x, int y) -> unsigned {
        if (x < 0 || y < 0 || x >= source.width || y >= source.height)
            return 0;
        return source.bgra[std::size_t(y) * source.width + x];
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double fx = (x + .5) * source.width / w - .5 - dx, fy = (y + .5) * source.height / h - .5 - dy;
            int sx = static_cast<int>(std::floor(fx)), sy = static_cast<int>(std::floor(fy));
            fx -= sx;
            fy -= sy;
            unsigned adjacent[]{at(sx, sy), at(sx + 1, sy), at(sx, sy + 1), at(sx + 1, sy + 1)}, rgb = 0;
            double mix[]{(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
            for (int channel : {0, 8, 16}) {
                double value = 0.;
                for (int i = 0; i < 4; ++i)
                    value += mix[i] * ((adjacent[i] >> channel) & 255);
                rgb |= static_cast<unsigned>(std::nearbyint(value)) << channel;
            }
            result.bgra[std::size_t(y) * w + x] = rgb;
        }
    return result;
}

struct Plugin {
    HMODULE dll{};
    decltype(&okap_map_create) create{};
    decltype(&okap_map_reference) reference{};
    decltype(&okap_map_view) view{};
    decltype(&okap_map_arrow) arrow{};
    decltype(&okap_map_destroy) destroy{};
    void* context{};
    ~Plugin() {
        if (context)
            destroy(context);
        if (dll)
            FreeLibrary(dll);
    }
    template <class T> void entry(T& fn, const char* name) {
        auto address = GetProcAddress(dll, name);
        std::memcpy(&fn, &address, sizeof(fn));
        check(fn != nullptr, "map plugin entry");
    }
    void open(const fs::path& path) {
        dll = LoadLibraryExW(fs::absolute(path).c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        check(dll != nullptr, "map plugin");
        decltype(&okap_map_abi) abi{};
        entry(abi, "okap_map_abi");
        check(abi() == 3, "map plugin ABI");
        entry(create, "okap_map_create");
        entry(reference, "okap_map_reference");
        entry(view, "okap_map_view");
        entry(arrow, "okap_map_arrow");
        entry(destroy, "okap_map_destroy");
        context = create(nullptr, nullptr);
        check(context != nullptr, "map context");
    }
};
void comparePose(Plugin& plugin, const Catalog& catalog, const Pixels& frame, int area, int id, double heading,
                 double error, double yaw) {
    const auto image = asImage(frame);
    View view{};
    Marker arrow{};
    check(plugin.view(plugin.context, &image, 0, &view) == 1 && view.area == area && view.inliers >= 12,
          "register real upstream terrain");
    check(plugin.arrow(&image, 0, &arrow) == 1, "detect unique arrow");
    const auto pose = position(catalog, view, arrow, frame.width, frame.height, true);
    const Area* owner{};
    const auto* point = catalog.destination(std::to_wstring(area) + L"/" + std::to_wstring(id), owner);
    check(pose && point && point->spawn && distance(pose->world, *point->spawn) < error,
          "measured world position");
    check(std::abs(std::remainder(pose->heading - heading, 360.)) <= yaw, "measured world heading");
    check(owner && owner->waypoint(point->name) == point && pose->mapName == owner->name &&
              pose->inliers == view.inliers && pose->residual == view.residual &&
              distance(owner->pixel(pose->world), pose->pixel) < 1e-8,
          "catalogue-name addressing, registration confidence and projection round trip");
}
void run(const fs::path& dll, const fs::path& data, const fs::path& fixtures) {
    Plugin plugin;
    plugin.open(dll);
    Catalog catalog;
    check(catalog.load(data), "load map and language data");
    int points = 0;
    for (const auto& area : catalog.areas()) {
        std::vector<unsigned char> bank;
        const auto path = components::installedFile(components::PackId::maps,
                                                    fs::path(std::to_wstring(area.id)) / "reference.sift");
        check(readReferenceBank(path, bank), "read the installed precompiled descriptors");
        if (bank.size() > 24 && !std::memcmp(bank.data(), "OKAPSFT2", 8)) {
            auto invalid = bank;
            invalid.back() ^= 1;
            check(!plugin.reference(plugin.context, area.id, area.width, area.height, invalid.data(),
                                    unsigned(invalid.size())),
                  "reject a corrupt compressed index before registering its area");
            invalid = bank;
            invalid.push_back(0);
            check(!plugin.reference(plugin.context, area.id, area.width, area.height, invalid.data(),
                                    unsigned(invalid.size())) &&
                      !plugin.reference(plugin.context, area.id, area.width, area.height, bank.data(),
                                        unsigned(bank.size() - 1)),
                  "reject trailing or truncated compressed data");
        }
        check(plugin.reference(plugin.context, area.id, area.width, area.height, bank.data(),
                               unsigned(bank.size())) == 1,
              "supply compiled reference");
        check(plugin.reference(plugin.context, area.id + 1, area.width, area.height, bank.data(),
                               unsigned(bank.size())) == 0 &&
                  plugin.reference(plugin.context, area.id, area.width, area.height, bank.data(),
                                   unsigned(bank.size() - 1)) == 0,
              "reject a misplaced or truncated reference bank");
        points += static_cast<int>(area.points.size());
    }
    check(catalog.areas().size() == 4 && points == 44, "complete upstream registry");
    comparePose(plugin, catalog, original(fixtures, "valley"), 100000, 1000001, 108, .25, 3);
    comparePose(plugin, catalog, original(fixtures, "ranch"), 701001, 70103, 225, .25, 3);
    auto village = original(fixtures, "village");
    comparePose(plugin, catalog, village, 200000, 2000001, 106, .25, 3);
    comparePose(plugin, catalog, moveAndResize(village, -244, 97, 2560, 1440), 200000, 2000001, 106, .30, 4);
    std::vector<std::uint32_t> arrowPixels(52 * 52);
    for (int y = 0; y < 52; ++y) {
        auto* row = village.bgra.data() + (514 + y) * 1920 + 1045;
        std::copy_n(row, 52, arrowPixels.data() + y * 52);
        std::fill_n(row, 52, 0);
    }
    View view;
    Marker marker;
    const Image image = asImage(village);
    check(plugin.view(plugin.context, &image, 0, &view) == 1 && view.area == 200000 &&
              plugin.arrow(&image, 0, &marker) == 0,
          "registered terrain without reliable marker");
    for (int y = 0; y < 52; ++y)
        for (Point dest : {Point{845, 414}, Point{934, 514}})
            std::copy_n(arrowPixels.data() + y * 52, 52, village.bgra.data() + (dest.y + y) * 1920 + dest.x);
    check(plugin.arrow(&image, 0, &marker) == 0, "duplicate arrow must not fall back to center");
    {
        Pixels recenter{1920, 1080, std::vector<std::uint32_t>(1920 * 1080, 0xd8d8d8)};
        const int cx = 100, cy = 540;
        for (int dy = -34; dy <= 34; ++dy)
            for (int dx = -34; dx <= 34; ++dx)
                if (dx * dx + dy * dy <= 34 * 34)
                    recenter.bgra[std::size_t(cy + dy) * 1920 + (cx + dx)] = 0x202020;
        for (int y = 0; y < 52; ++y)
            for (int x = 0; x < 52; ++x) {
                const auto p = arrowPixels[y * 52 + x];
                if (p & 0xffffff)
                    recenter.bgra[std::size_t(cy - 26 + y) * 1920 + (cx - 26 + x)] = p;
            }
        const Image btnImg = asImage(recenter);
        check(plugin.arrow(&btnImg, 0, &marker) == 0 && plugin.arrow(&btnImg, 1, &marker) == 1,
              "offscreen recenter button distinguished from on-map arrow");
    }
    auto ranch = original(fixtures, "ranch");
    const auto r = asImage(ranch);
    check(plugin.view(plugin.context, &r, 100000, &view) == 0, "reject wrong region");
    std::fill(village.bgra.begin(), village.bgra.end(), 0);
    check(plugin.view(plugin.context, &image, 0, &view) == 0, "occluded terrain");
    Pixels city;
    check(diagnostics::templates::readImage(data / L"101000/reference.jpg", city), "city reference");
    // This target has no public live frame. Use actual city terrain clipped at a known camera transform.
    Pixels crop{960, 540, std::vector<std::uint32_t>(960 * 540)};
    for (int y = 0; y < 540; ++y)
        std::copy_n(city.bgra.data() + (360 + y) * city.width + 220, 960, crop.bgra.data() + 960 * y);
    const Image c = asImage(crop);
    check(plugin.view(plugin.context, &c, 0, &view) == 1 && view.area == 101000, "fourth atlas identification");
}
} // namespace
int main(int argc, char** argv) {
    try {
        check(argc == 4, "map_vision_test <okap-vision.dll> <assets/map> <map-fixtures>");
        run(argv[1], argv[2], argv[3]);
        std::puts("Registered four atlases; live CN clamped/centered, resized, missing/duplicate arrow, yaw and "
                  "spawn regressions passed.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Map registration: %s\n", e.what());
        return 1;
    }
    return 0;
}
