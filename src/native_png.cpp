#include "native_png.h"
#include "vision_color.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cstring>

namespace lite {
using namespace Gdiplus;
using namespace Gdiplus::DllExports;
namespace {
template <class T> T proc(HMODULE module, const char* name) {
    const FARPROC addr = module ? GetProcAddress(module, name) : nullptr;
    T fn{};
    static_assert(sizeof(addr) == sizeof(fn));
    std::memcpy(&fn, &addr, sizeof(fn));
    return fn;
}
} // namespace
struct NativePng::Api {
    HMODULE module = LoadLibraryExW(L"gdiplus.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    ULONG_PTR token{};
    decltype(&GdiplusStartup) startup = proc<decltype(startup)>(module, "GdiplusStartup");
    decltype(&GdiplusShutdown) shutdown = proc<decltype(shutdown)>(module, "GdiplusShutdown");
    decltype(&GdipCreateBitmapFromFile) load = proc<decltype(load)>(module, "GdipCreateBitmapFromFile");
    decltype(&GdipGetImageWidth) width = proc<decltype(width)>(module, "GdipGetImageWidth");
    decltype(&GdipGetImageHeight) height = proc<decltype(height)>(module, "GdipGetImageHeight");
    decltype(&GdipBitmapLockBits) lock = proc<decltype(lock)>(module, "GdipBitmapLockBits");
    decltype(&GdipBitmapUnlockBits) unlock = proc<decltype(unlock)>(module, "GdipBitmapUnlockBits");
    decltype(&GdipCreateBitmapFromScan0) create = proc<decltype(create)>(module, "GdipCreateBitmapFromScan0");
    decltype(&GdipSaveImageToFile) save = proc<decltype(save)>(module, "GdipSaveImageToFile");
    decltype(&GdipDisposeImage) dispose = proc<decltype(dispose)>(module, "GdipDisposeImage");
    Api() {
        GdiplusStartupInput options;
        if (startup && shutdown && load && width && height && lock && unlock && create && save && dispose)
            startup(&token, &options, nullptr);
    }
    ~Api() {
        if (token)
            shutdown(token);
        if (module)
            FreeLibrary(module);
    }
};
NativePng::NativePng() : api_(std::make_unique<Api>()) {}
NativePng::~NativePng() = default;
bool NativePng::write(const std::filesystem::path& path, std::uint32_t* pixels, int width, int height,
                      int stride) const {
    GpBitmap* bitmap = nullptr;
    if (!api_->token || !pixels || width <= 0 || height <= 0 || stride < width || stride > INT_MAX / 4 ||
        api_->create(width, height, stride * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(pixels), &bitmap) !=
            Ok)
        return false;
    constexpr CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    const bool saved = api_->save(bitmap, path.c_str(), &png, nullptr) == Ok;
    api_->dispose(bitmap);
    return saved;
}
bool NativePng::read(const std::filesystem::path& path, std::uint32_t* out, int width, int height) const {
    GpBitmap* bitmap = nullptr;
    if (!api_->token || !out || width <= 0 || height <= 0 || api_->load(path.c_str(), &bitmap) != Ok)
        return false;
    UINT w = 0, h = 0;
    BitmapData data{};
    bool ok = false;
    if (api_->width(bitmap, &w) == Ok && api_->height(bitmap, &h) == Ok && w && h &&
        api_->lock(bitmap, nullptr, ImageLockModeRead, PixelFormat32bppARGB, &data) == Ok) {
        if (w == static_cast<unsigned>(width) && h == static_cast<unsigned>(height)) {
            for (int y = 0; y < height; ++y)
                std::memcpy(out + size_t(y) * width,
                            static_cast<const BYTE*>(data.Scan0) + y * static_cast<std::ptrdiff_t>(data.Stride),
                            size_t(width) * 4);
        } else
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    // The upstream portrait library area-resamples imported PNGs.
                    const double x0 = double(x) * w / width, x1 = double(x + 1) * w / width,
                                 y0 = double(y) * h / height, y1 = double(y + 1) * h / height;
                    double R = 0, G = 0, B = 0;
                    for (unsigned j = static_cast<unsigned>(y0); j < static_cast<unsigned>(std::ceil(y1)); ++j) {
                        auto row = reinterpret_cast<const unsigned*>(static_cast<const BYTE*>(data.Scan0) +
                                                                     j * static_cast<std::ptrdiff_t>(data.Stride));
                        for (unsigned i = static_cast<unsigned>(x0); i < static_cast<unsigned>(std::ceil(x1));
                             ++i) {
                            const double weight = (std::min(x1, i + 1.) - std::max(x0, double(i))) *
                                                  (std::min(y1, j + 1.) - std::max(y0, double(j)));
                            R += weight * color::r(row[i]);
                            G += weight * color::g(row[i]);
                            B += weight * color::b(row[i]);
                        }
                    }
                    const double area = (x1 - x0) * (y1 - y0);
                    out[size_t(y) * width + x] = 0xff000000u | (color::nearest(R / area) << 16) |
                                                 (color::nearest(G / area) << 8) | color::nearest(B / area);
                }
        api_->unlock(bitmap, &data);
        ok = true;
    }
    api_->dispose(bitmap);
    return ok;
}
bool NativePng::loadPremul(const std::filesystem::path& path, int maxWidth, int maxHeight,
                           std::vector<std::uint32_t>& out, int& width, int& height) const {
    out.clear();
    width = height = 0;
    GpBitmap* bitmap = nullptr;
    if (!api_->token || maxWidth <= 0 || maxHeight <= 0 || api_->load(path.c_str(), &bitmap) != Ok)
        return false;
    UINT w = 0, h = 0;
    BitmapData data{};
    bool ok = false;
    if (api_->width(bitmap, &w) == Ok && api_->height(bitmap, &h) == Ok && w > 0 && h > 0 &&
        w <= static_cast<unsigned>(maxWidth) && h <= static_cast<unsigned>(maxHeight) &&
        api_->lock(bitmap, nullptr, ImageLockModeRead, PixelFormat32bppPARGB, &data) == Ok) {
        out.resize(static_cast<std::size_t>(w) * h);
        for (UINT y = 0; y < h; ++y)
            std::memcpy(out.data() + static_cast<std::size_t>(y) * w,
                        static_cast<const BYTE*>(data.Scan0) + y * static_cast<std::ptrdiff_t>(data.Stride),
                        static_cast<std::size_t>(w) * 4);
        api_->unlock(bitmap, &data);
        width = static_cast<int>(w);
        height = static_cast<int>(h);
        ok = true;
    }
    api_->dispose(bitmap);
    return ok;
}
} // namespace lite
