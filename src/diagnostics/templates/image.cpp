#include "detail.h"
#include <wincodec.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <iterator>

namespace lite::diagnostics::templates {
namespace {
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
constexpr CLSID factoryClass{0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
constexpr IID factoryInterface{0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
constexpr GUID bgra{0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};
constexpr GUID bgr{0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0c}};
constexpr GUID png{0x1b7cfaf4, 0x713f, 0x473c, {0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf}};

// Load Windows Imaging Component only for an open authoring operation.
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
bool encode(const fs::path& path, const Pixels& image, Rect rect, bool blank) {
    Imaging api;
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> encoder;
    Com<IWICBitmapFrameEncode> frame;
    GUID format = bgr;
    if (!api.factory || FAILED(api.factory->CreateStream(&stream.p)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(api.factory->CreateEncoder(png, nullptr, &encoder.p)) ||
        FAILED(encoder->Initialize(stream.p, WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame.p, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(rect.w, rect.h)) || FAILED(frame->SetPixelFormat(&format)) ||
        !IsEqualGUID(format, bgr))
        return false;
    std::vector<BYTE> row(std::size_t(rect.w) * 3, 255);
    const auto stride = static_cast<UINT>(row.size());
    for (int y = 0; y < rect.h; ++y) {
        if (!blank)
            for (int x = 0; x < rect.w; ++x) {
                auto pixel = image.bgra[std::size_t(rect.y + y) * image.width + rect.x + x];
                row[x * 3] = BYTE(pixel);
                row[x * 3 + 1] = BYTE(pixel >> 8);
                row[x * 3 + 2] = BYTE(pixel >> 16);
            }
        if (FAILED(frame->WritePixels(1, stride, stride, row.data())))
            return false;
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
void bigEndian(std::string& out, std::uint32_t n) {
    for (int shift : {24, 16, 8, 0})
        out.push_back(static_cast<char>(n >> shift));
}
void textChunk(std::string& out, std::string_view key, std::string_view value) {
    const auto length = std::uint32_t(key.size() + 1 + value.size());
    bigEndian(out, length);
    auto begin = out.size();
    out += "tEXt";
    out += key;
    out.push_back('\0');
    out += value;
    std::uint32_t crc = UINT32_MAX;
    for (std::size_t i = begin; i < out.size(); ++i) {
        crc ^= static_cast<unsigned char>(out[i]);
        for (int k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    bigEndian(out, ~crc);
}
} // namespace
bool imageExtension(const fs::path& p) {
    auto ext = p.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" || ext == L".webp";
}
bool readImage(const fs::path& path, Pixels& result) {
    if (!imageExtension(path) || !ordinary(path, false))
        return false;
    Imaging api;
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICFormatConverter> converted;
    UINT w{}, h{};
    if (!api.factory ||
        FAILED(api.factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnDemand, &decoder.p)) ||
        FAILED(decoder->GetFrame(0, &frame.p)) || FAILED(frame->GetSize(&w, &h)) || !w || !h ||
        w > 64000000u / h || FAILED(api.factory->CreateFormatConverter(&converted.p)) ||
        FAILED(converted->Initialize(frame.p, bgra, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return false;
    Pixels image{static_cast<int>(w), static_cast<int>(h), std::vector<std::uint32_t>(std::size_t(w) * h)};
    if (FAILED(converted->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(image.bgra.data()))))
        return false;
    result = std::move(image);
    return true;
}
bool writeFeature(const fs::path& path, const Pixels& image, Rect rect, bool blank) {
    if (!inside(rect, image.width, image.height) ||
        image.bgra.size() != std::size_t(image.width) * image.height || !encode(path, image, rect, blank))
        return false;
    // Match the three textual fields written by ok.feature.FeatureSet.save_image_with_metadata.
    std::optional<std::string> bytes;
    if (!readBytes(path, bytes) || !bytes || bytes->size() < 33 || bytes->compare(12, 4, "IHDR") != 0)
        return false;
    std::string metadata;
    textChunk(metadata, "ok_compressed", "1");
    textChunk(metadata, "Author", "ok_compress");
    textChunk(metadata, "Description", "This is a sample image");
    bytes->insert(33, metadata);
    return files::write(path, *bytes);
}
} // namespace lite::diagnostics::templates
