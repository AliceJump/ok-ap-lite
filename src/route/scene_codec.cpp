#include "scene_codec.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>

namespace lite::route {
namespace {
struct GpImage;
struct GpBitmap;
using GpStatus = int;
using PixelFormat = int;

constexpr GpStatus kOk = 0;
constexpr PixelFormat kPixelFormat32bppARGB = 0x26200A;
constexpr UINT kImageLockModeRead = 1;
constexpr ULONG kEncoderParameterValueTypeLong = 4;
constexpr int kMaxDim = 16384;
constexpr std::uint64_t kMaxPixels = 64000000ULL;

constexpr CLSID kJpegEncoderClsid = {0x557cf401, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
constexpr GUID kEncoderQuality = {0x1d5be4b5, 0xfa4a, 0x452d, {0x9c, 0xdd, 0x5d, 0xb3, 0x51, 0x05, 0xe7, 0xeb}};

struct GdiplusStartupInput {
    UINT32 GdiplusVersion{1};
    void* DebugEventCallback{};
    BOOL SuppressBackgroundThread{FALSE};
    BOOL SuppressExternalCodecs{FALSE};
};
struct GpRect {
    INT X{}, Y{}, Width{}, Height{};
};
struct GpBitmapData {
    UINT Width{}, Height{};
    INT Stride{};
    PixelFormat PixelFormatValue{};
    VOID* Scan0{};
    UINT_PTR Reserved{};
};
struct GpEncoderParameter {
    GUID Guid{};
    ULONG NumberOfValues{};
    ULONG Type{};
    VOID* Value{};
};
struct GpEncoderParameters {
    UINT Count{};
    GpEncoderParameter Parameter[1]{};
};

template <class T> T proc(HMODULE module, const char* name) {
    const FARPROC addr = module ? GetProcAddress(module, name) : nullptr;
    T fn{};
    static_assert(sizeof(addr) == sizeof(fn));
    std::memcpy(&fn, &addr, sizeof(fn));
    return fn;
}

struct Api {
    using StartupFn = GpStatus(WINAPI*)(ULONG_PTR*, const GdiplusStartupInput*, void*);
    using ShutdownFn = void(WINAPI*)(ULONG_PTR);
    using CreateFromScan0Fn = GpStatus(WINAPI*)(INT, INT, INT, PixelFormat, BYTE*, GpBitmap**);
    using CreateFromStreamFn = GpStatus(WINAPI*)(IStream*, GpBitmap**);
    using CreateFromFileFn = GpStatus(WINAPI*)(const WCHAR*, GpBitmap**);
    using SaveToStreamFn = GpStatus(WINAPI*)(GpImage*, IStream*, const CLSID*, const GpEncoderParameters*);
    using GetDimFn = GpStatus(WINAPI*)(GpImage*, UINT*);
    using LockBitsFn = GpStatus(WINAPI*)(GpBitmap*, const GpRect*, UINT, PixelFormat, GpBitmapData*);
    using UnlockBitsFn = GpStatus(WINAPI*)(GpBitmap*, GpBitmapData*);
    using DisposeFn = GpStatus(WINAPI*)(GpImage*);
    using CreateStreamFn = HRESULT(WINAPI*)(HGLOBAL, BOOL, LPSTREAM*);
    using GetHGlobalFn = HRESULT(WINAPI*)(LPSTREAM, HGLOBAL*);

    HMODULE gdiplus = LoadLibraryExW(L"gdiplus.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE ole32 = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    ULONG_PTR token{};

    StartupFn startup = proc<StartupFn>(gdiplus, "GdiplusStartup");
    ShutdownFn shutdown = proc<ShutdownFn>(gdiplus, "GdiplusShutdown");
    CreateFromScan0Fn createFromScan0 = proc<CreateFromScan0Fn>(gdiplus, "GdipCreateBitmapFromScan0");
    CreateFromStreamFn createFromStream = proc<CreateFromStreamFn>(gdiplus, "GdipCreateBitmapFromStream");
    CreateFromFileFn createFromFile = proc<CreateFromFileFn>(gdiplus, "GdipCreateBitmapFromFile");
    SaveToStreamFn saveToStream = proc<SaveToStreamFn>(gdiplus, "GdipSaveImageToStream");
    GetDimFn getWidth = proc<GetDimFn>(gdiplus, "GdipGetImageWidth");
    GetDimFn getHeight = proc<GetDimFn>(gdiplus, "GdipGetImageHeight");
    LockBitsFn lockBits = proc<LockBitsFn>(gdiplus, "GdipBitmapLockBits");
    UnlockBitsFn unlockBits = proc<UnlockBitsFn>(gdiplus, "GdipBitmapUnlockBits");
    DisposeFn disposeImage = proc<DisposeFn>(gdiplus, "GdipDisposeImage");
    CreateStreamFn createStreamOnHGlobal = proc<CreateStreamFn>(ole32, "CreateStreamOnHGlobal");
    GetHGlobalFn getHGlobalFromStream = proc<GetHGlobalFn>(ole32, "GetHGlobalFromStream");

    Api() {
        GdiplusStartupInput input;
        if (startup && shutdown && createFromScan0 && createFromStream && createFromFile && saveToStream && getWidth &&
            getHeight && lockBits && unlockBits && disposeImage && createStreamOnHGlobal && getHGlobalFromStream)
            startup(&token, &input, nullptr);
    }
    ~Api() {
        if (token)
            shutdown(token);
        if (ole32)
            FreeLibrary(ole32);
        if (gdiplus)
            FreeLibrary(gdiplus);
    }
    bool ready() const { return token != 0; }
};

bool validDimensions(std::uint64_t w, std::uint64_t h) {
    return w > 0 && h > 0 && w <= kMaxDim && h <= kMaxDim && w * h <= kMaxPixels;
}

bool readBitmapGrayscale(const Api& api, GpBitmap* bitmap, std::vector<unsigned char>& gray, int& width, int& height) {
    gray.clear();
    width = 0;
    height = 0;
    if (!bitmap)
        return false;
    UINT w = 0, h = 0;
    GpBitmapData data{};
    bool ok = false;
    auto* image = reinterpret_cast<GpImage*>(bitmap);
    if (api.getWidth(image, &w) == kOk && api.getHeight(image, &h) == kOk && validDimensions(w, h) &&
        api.lockBits(bitmap, nullptr, kImageLockModeRead, kPixelFormat32bppARGB, &data) == kOk) {
        gray.resize(static_cast<std::size_t>(w) * h);
        for (UINT y = 0; y < h; ++y) {
            const auto* row =
                static_cast<const unsigned char*>(data.Scan0) + static_cast<std::ptrdiff_t>(y) * data.Stride;
            auto* dst = gray.data() + static_cast<std::size_t>(y) * w;
            for (UINT x = 0; x < w; ++x) {
                const int b = row[x * 4 + 0];
                const int g = row[x * 4 + 1];
                const int r = row[x * 4 + 2];
                dst[x] = static_cast<unsigned char>((77 * r + 150 * g + 29 * b + 128) >> 8);
            }
        }
        api.unlockBits(bitmap, &data);
        width = static_cast<int>(w);
        height = static_cast<int>(h);
        ok = true;
    }
    api.disposeImage(image);
    return ok;
}
} // namespace

bool encodeGrayscaleJpeg(const unsigned char* gray, int width, int height, int quality, std::vector<unsigned char>& out) {
    out.clear();
    if (!gray || !validDimensions(static_cast<std::uint64_t>(width), static_cast<std::uint64_t>(height)) ||
        width > std::numeric_limits<INT>::max() / 4)
        return false;
    Api api;
    if (!api.ready())
        return false;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    std::vector<std::uint32_t> argb(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        const std::uint32_t v = gray[i];
        argb[i] = 0xff000000u | (v << 16) | (v << 8) | v;
    }
    GpBitmap* bitmap = nullptr;
    if (api.createFromScan0(width, height, width * 4, kPixelFormat32bppARGB, reinterpret_cast<BYTE*>(argb.data()),
                            &bitmap) != kOk ||
        !bitmap)
        return false;

    IStream* stream = nullptr;
    if (FAILED(api.createStreamOnHGlobal(nullptr, TRUE, &stream)) || !stream) {
        api.disposeImage(reinterpret_cast<GpImage*>(bitmap));
        return false;
    }

    LONG clampedQuality = static_cast<LONG>(std::clamp(quality, 1, 100));
    GpEncoderParameters params{};
    params.Count = 1;
    params.Parameter[0].Guid = kEncoderQuality;
    params.Parameter[0].NumberOfValues = 1;
    params.Parameter[0].Type = kEncoderParameterValueTypeLong;
    params.Parameter[0].Value = &clampedQuality;

    const bool saved =
        api.saveToStream(reinterpret_cast<GpImage*>(bitmap), stream, &kJpegEncoderClsid, &params) == kOk;
    api.disposeImage(reinterpret_cast<GpImage*>(bitmap));

    bool ok = false;
    if (saved) {
        STATSTG stat{};
        HGLOBAL hmem = nullptr;
        if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0 &&
            stat.cbSize.QuadPart <= 64ULL * 1024ULL * 1024ULL && SUCCEEDED(api.getHGlobalFromStream(stream, &hmem)) &&
            hmem) {
            if (const void* locked = GlobalLock(hmem)) {
                const auto size = static_cast<std::size_t>(stat.cbSize.QuadPart);
                out.resize(size);
                std::memcpy(out.data(), locked, size);
                GlobalUnlock(hmem);
                ok = true;
            }
        }
    }
    stream->Release();
    return ok;
}

bool decodeGrayscaleJpeg(const unsigned char* jpeg, std::size_t size, std::vector<unsigned char>& gray, int& width,
                         int& height) {
    gray.clear();
    width = 0;
    height = 0;
    if (!jpeg || size == 0 || size > 64ULL * 1024ULL * 1024ULL)
        return false;
    Api api;
    if (!api.ready())
        return false;
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hmem)
        return false;
    void* locked = GlobalLock(hmem);
    if (!locked) {
        GlobalFree(hmem);
        return false;
    }
    std::memcpy(locked, jpeg, size);
    GlobalUnlock(hmem);

    IStream* stream = nullptr;
    if (FAILED(api.createStreamOnHGlobal(hmem, TRUE, &stream)) || !stream) {
        GlobalFree(hmem);
        return false;
    }
    GpBitmap* bitmap = nullptr;
    const GpStatus status = api.createFromStream(stream, &bitmap);
    stream->Release();
    if (status != kOk || !bitmap)
        return false;
    return readBitmapGrayscale(api, bitmap, gray, width, height);
}

bool loadGrayscaleImageFile(const std::filesystem::path& path, std::vector<unsigned char>& gray, int& width,
                            int& height) {
    gray.clear();
    width = 0;
    height = 0;
    if (path.empty())
        return false;
    Api api;
    if (!api.ready())
        return false;
    GpBitmap* bitmap = nullptr;
    if (api.createFromFile(path.c_str(), &bitmap) != kOk || !bitmap)
        return false;
    return readBitmapGrayscale(api, bitmap, gray, width, height);
}
} // namespace lite::route
