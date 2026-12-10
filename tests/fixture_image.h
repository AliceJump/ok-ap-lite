#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <vector>

namespace lite::test {

struct Pixels {
    int width{};
    int height{};
    std::vector<std::uint32_t> bgra;
};

namespace detail {
template <class T> struct Com {
    T* p{};
    ~Com() {
        if (p)
            p->Release();
    }
    T* operator->() const { return p; }
};
template <class T> T function(HMODULE module, const char* symbol) {
    const auto addr = module ? GetProcAddress(module, symbol) : nullptr;
    T fn{};
    static_assert(sizeof(fn) == sizeof(addr));
    std::memcpy(&fn, &addr, sizeof(fn));
    return fn;
}
inline constexpr CLSID factoryClass{0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
inline constexpr IID factoryInterface{0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
inline constexpr GUID bgra{0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};

struct Imaging {
    HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&CoUninitialize) end = function<decltype(end)>(ole, "CoUninitialize");
    HRESULT apartment = E_FAIL;
    IWICImagingFactory* factory{};
    Imaging() {
        auto init = function<decltype(&CoInitializeEx)>(ole, "CoInitializeEx");
        auto make = function<decltype(&CoCreateInstance)>(ole, "CoCreateInstance");
        if (!init || !end || !make)
            return;
        apartment = init(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE)
            make(factoryClass, nullptr, CLSCTX_INPROC_SERVER, factoryInterface,
                 reinterpret_cast<void**>(&factory));
    }
    ~Imaging() {
        if (factory)
            factory->Release();
        if (SUCCEEDED(apartment))
            end();
        if (ole)
            FreeLibrary(ole);
    }
};

inline bool imageExtension(const std::filesystem::path& p) {
    auto ext = p.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" || ext == L".webp";
}
} // namespace detail

inline bool readImage(const std::filesystem::path& path, Pixels& result) {
    std::error_code ec;
    if (!detail::imageExtension(path) || !std::filesystem::is_regular_file(path, ec))
        return false;
    detail::Imaging api;
    detail::Com<IWICBitmapDecoder> decoder;
    detail::Com<IWICBitmapFrameDecode> frame;
    detail::Com<IWICFormatConverter> converted;
    UINT w{}, h{};
    if (!api.factory ||
        FAILED(api.factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnDemand, &decoder.p)) ||
        FAILED(decoder->GetFrame(0, &frame.p)) || FAILED(frame->GetSize(&w, &h)) || !w || !h ||
        w > 64000000u / h || FAILED(api.factory->CreateFormatConverter(&converted.p)) ||
        FAILED(converted->Initialize(frame.p, detail::bgra, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return false;
    Pixels image{static_cast<int>(w), static_cast<int>(h), std::vector<std::uint32_t>(std::size_t(w) * h)};
    if (FAILED(converted->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(image.bgra.data()))))
        return false;
    result = std::move(image);
    return true;
}

} // namespace lite::test
