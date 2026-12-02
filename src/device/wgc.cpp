#include "wgc.h"
#include "../realtime/wake.h"
#include <d3d11.h>
#include <dxgi.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <utility>

namespace lite::device {
namespace {
// SDK WinRT ABI. Declaring the methods used here also supports the MinGW
// headers in Zig, without shipping a C++/WinRT runtime or linking D3D at boot.
struct Item : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE displayName(HSTRING*) = 0;
    virtual HRESULT STDMETHODCALLTYPE size(SIZE*) = 0;
};
struct Interop : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE forWindow(HWND, REFIID, void**) = 0;
};
struct Session : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE start() = 0;
};
struct Session2 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE cursor(BYTE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE setCursor(BYTE) = 0;
};
struct Session3 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE border(BYTE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE setBorder(BYTE) = 0;
};
struct Frame : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE surface(IInspectable**) = 0;
    virtual HRESULT STDMETHODCALLTYPE stamp(LONGLONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE size(SIZE*) = 0;
};
struct Pool : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE recreate(IInspectable*, int, int, SIZE) = 0;
    virtual HRESULT STDMETHODCALLTYPE next(Frame**) = 0;
    virtual HRESULT STDMETHODCALLTYPE add(IUnknown*, LONGLONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove(LONGLONG) = 0;
    virtual HRESULT STDMETHODCALLTYPE session(Item*, Session**) = 0;
};
struct Factory : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE createFreeThreaded(IInspectable*, int, int, SIZE, Pool**) = 0;
};
struct Access : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get(REFIID, void**) = 0;
};
struct Closable : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE close() = 0;
};

constexpr GUID iidInterop{0x3628e81b, 0x3cac, 0x4c60, {0xb7, 0xf4, 0x23, 0xce, 0x0e, 0x0c, 0x33, 0x56}};
constexpr GUID iidItem{0x79c3f95b, 0x31f7, 0x4ec2, {0xa4, 0x64, 0x63, 0x2e, 0xf5, 0xd3, 0x07, 0x60}};
constexpr GUID iidFactory{0x589b103f, 0x6bbc, 0x5df5, {0xa9, 0x91, 0x02, 0xe2, 0x8b, 0x3b, 0x66, 0xd5}};
constexpr GUID iidSession2{0x2c39ae40, 0x7d2e, 0x5044, {0x80, 0x4e, 0x8b, 0x67, 0x99, 0xd4, 0xcf, 0x9e}};
constexpr GUID iidSession3{0xf2cdd966, 0x22ae, 0x5ea1, {0x95, 0x96, 0x3a, 0x28, 0x93, 0x44, 0xc3, 0xbe}};
constexpr GUID iidAccess{0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}};
constexpr GUID iidClose{0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
constexpr GUID iidDxgi{0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
constexpr GUID iidTexture{0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};

template <class T, bool closeFirst = false> struct Com {
    T* value{};
    ~Com() { reset(); }
    T* operator->() const { return value; }
    void reset(T* next = nullptr) {
        if (value) {
            if constexpr (closeFirst) {
                Closable* x{};
                if (SUCCEEDED(value->QueryInterface(iidClose, reinterpret_cast<void**>(&x)))) {
                    x->close();
                    x->Release();
                }
            }
            value->Release();
        }
        value = next;
    }
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
};
struct Library {
    HMODULE h{};
    explicit Library(const wchar_t* name) : h(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~Library() {
        if (h) FreeLibrary(h);
    }
    template <class F> F get(const char* name) const {
        const auto raw = h ? GetProcAddress(h, name) : nullptr;
        F fn{};
        static_assert(sizeof(raw) == sizeof(fn));
        std::memcpy(&fn, &raw, sizeof(fn));
        return fn;
    }
};

using CreateWinDevice = HRESULT(WINAPI*)(IDXGIDevice*, IInspectable**);
using DwmBounds = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
struct CaptureMta {
    SRWLOCK lock = SRWLOCK_INIT;
    HMODULE ole{};
    decltype(&CoDecrementMTAUsage) decrement{};
    CO_MTA_USAGE_COOKIE cookie{};
    unsigned users{};
    bool stopping{};
};
// Trivial storage only. COM teardown must never run from a DLL/TLS destructor.
CaptureMta captureMta;
bool retainMta() {
    auto& m = captureMta;
    AcquireSRWLockExclusive(&m.lock);
    if (!m.stopping && !m.cookie) {
        Library ole(L"ole32.dll");
        const auto increment = ole.get<decltype(&CoIncrementMTAUsage)>("CoIncrementMTAUsage");
        const auto decrement = ole.get<decltype(&CoDecrementMTAUsage)>("CoDecrementMTAUsage");
        CO_MTA_USAGE_COOKIE cookie{};
        if (increment && decrement && SUCCEEDED(increment(&cookie))) {
            m.ole = std::exchange(ole.h, nullptr);
            m.decrement = decrement;
            m.cookie = cookie;
        }
    }
    const bool acquired = !m.stopping && m.cookie;
    if (acquired) ++m.users;
    ReleaseSRWLockExclusive(&m.lock);
    return acquired;
}
void releaseMta(bool stopping) {
    auto& m = captureMta;
    HMODULE ole{};
    decltype(&CoDecrementMTAUsage) decrement{};
    CO_MTA_USAGE_COOKIE cookie{};
    AcquireSRWLockExclusive(&m.lock);
    if (stopping) m.stopping = true;
    else --m.users;
    if (m.stopping && !m.users && m.cookie) {
        cookie = std::exchange(m.cookie, nullptr);
        decrement = std::exchange(m.decrement, nullptr);
        ole = std::exchange(m.ole, nullptr);
    }
    ReleaseSRWLockExclusive(&m.lock);
    if (cookie) {
        decrement(cookie);
        FreeLibrary(ole);
    }
}
struct Runtime {
    Library combase{L"combase.dll"}, d3d{L"d3d11.dll"}, dwm{L"dwmapi.dll"};
    decltype(&RoInitialize) init = combase.get<decltype(init)>("RoInitialize");
    decltype(&RoUninitialize) uninit = combase.get<decltype(uninit)>("RoUninitialize");
    decltype(&WindowsCreateString) str = combase.get<decltype(str)>("WindowsCreateString");
    decltype(&WindowsDeleteString) del = combase.get<decltype(del)>("WindowsDeleteString");
    decltype(&RoGetActivationFactory) factory = combase.get<decltype(factory)>("RoGetActivationFactory");
    decltype(&D3D11CreateDevice) create = d3d.get<decltype(create)>("D3D11CreateDevice");
    CreateWinDevice convert = d3d.get<CreateWinDevice>("CreateDirect3D11DeviceFromDXGIDevice");
    DwmBounds bounds = dwm.get<DwmBounds>("DwmGetWindowAttribute");
    bool ownsApartment{}, hasMta{};
    bool initialize() {
        if (!init || !uninit || !str || !del || !factory || !create || !convert) return false;
        // WGC can return from Close and the final COM Release while a system
        // D3D worker is still executing d3d11.dll. Retain only its code for the
        // process lifetime, on the first WGC use. All COM/GPU objects still
        // belong to this capture instance. A normal foreground scan never
        // constructs Runtime or loads D3D in the first place.
        HMODULE pinned{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(d3d.h), &pinned))
            return false;
        const HRESULT hr = init(RO_INIT_MULTITHREADED);
        ownsApartment = SUCCEEDED(hr);
        if (!ownsApartment && hr != RPC_E_CHANGED_MODE) return false;
        // A short-lived screenshot thread may own the last MTA initialization.
        // Keep its WinRT activation server alive while asynchronous capture
        // work retires, even between separate short-lived worker threads.
        hasMta = retainMta();
        return hasMta;
    }
    ~Runtime() {
        if (ownsApartment) uninit();
        if (hasMta) releaseMta(false);
    }
    template <class T> HRESULT activate(const wchar_t* name, REFIID iid, Com<T>& object) {
        HSTRING key{};
        HRESULT created = str(name, static_cast<UINT32>(std::wcslen(name)), &key);
        if (FAILED(created)) return created;
        const HRESULT hr = factory(key, iid, reinterpret_cast<void**>(&object.value));
        del(key);
        return hr;
    }
};
} // namespace

struct WgcCapture::Impl {
    Runtime rt;
    HWND target{};
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    Com<IInspectable> direct;
    Com<Item> item;
    Com<Pool, true> pool;
    Com<Session, true> session;
    Com<Frame, true> frame;
    Com<ID3D11Texture2D> texture, staging;
    SIZE size{}, stageSize{};
    double stampSeconds{};
    std::optional<double> clockOffset;
    LONGLONG lastStamp{};
    bool initialize(HWND hwnd, const char*& step, HRESULT& result) {
        target = hwnd;
        auto check = [&](const char* name, HRESULT hr) {
            step = name;
            result = hr;
            return SUCCEEDED(hr);
        };
        if (!rt.initialize()) {
            check("Windows Runtime", E_NOINTERFACE);
            return false;
        }
        auto createDevice = [&](D3D_DRIVER_TYPE type) {
            return rt.create(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                             &device.value, nullptr, &context.value);
        };
        if (!check("D3D11 hardware device", createDevice(D3D_DRIVER_TYPE_HARDWARE)) &&
            !check("D3D11 WARP device", createDevice(D3D_DRIVER_TYPE_WARP)))
            return false;
        Com<IDXGIDevice> dxgi;
        if (!check("DXGI device", device->QueryInterface(iidDxgi, reinterpret_cast<void**>(&dxgi.value))) ||
            !check("Direct3D WinRT device", rt.convert(dxgi.value, &direct.value)))
            return false;
        Com<Interop> interop;
        Com<Factory> factory;
        if (!check("GraphicsCaptureItem interop",
                   rt.activate(L"Windows.Graphics.Capture.GraphicsCaptureItem", iidInterop, interop)) ||
            !check("CreateForWindow", interop->forWindow(hwnd, iidItem, reinterpret_cast<void**>(&item.value))) ||
            !check("CaptureItem.Size", item->size(&size)) || size.cx <= 0 || size.cy <= 0 ||
            !check("free-threaded pool factory",
                   rt.activate(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", iidFactory, factory)) ||
            !check("CreateFreeThreaded",
                   factory->createFreeThreaded(direct.value, DXGI_FORMAT_B8G8R8A8_UNORM, 2, size, &pool.value)) ||
            !check("CreateCaptureSession", pool->session(item.value, &session.value)))
            return false;
        Com<Session2> cursor;
        if (SUCCEEDED(session->QueryInterface(iidSession2, reinterpret_cast<void**>(&cursor.value))))
            cursor->setCursor(false);
        Com<Session3> border;
        if (SUCCEEDED(session->QueryInterface(iidSession3, reinterpret_cast<void**>(&border.value))))
            border->setBorder(false);
        return check("StartCapture", session->start());
    }

    FrameState fresh() {
        texture.reset();
        frame.reset();
        for (int n = 0; n < 3; ++n) {
            Com<Frame, true> next;
            if (FAILED(pool->next(&next.value))) return FrameState::failed;
            if (!next.value) break;
            frame.reset(std::exchange(next.value, nullptr));
        }
        if (!frame.value) return FrameState::pending;
        SIZE content{};
        LONGLONG stamp{};
        if (FAILED(frame->size(&content)) || content.cx <= 0 || content.cy <= 0 || FAILED(frame->stamp(&stamp)))
            return FrameState::failed;
        if (content.cx != size.cx || content.cy != size.cy) {
            size = content;
            frame.reset();
            staging.reset();
            stageSize = {};
            return SUCCEEDED(pool->recreate(direct.value, DXGI_FORMAT_B8G8R8A8_UNORM, 2, size)) ? FrameState::pending
                                                                                                : FrameState::failed;
        }
        if (stamp <= lastStamp) {
            frame.reset();
            return FrameState::pending;
        }
        LARGE_INTEGER qpc{}, freq{};
        if (!QueryPerformanceCounter(&qpc) || !QueryPerformanceFrequency(&freq)) return FrameState::failed;
        const double qpcSeconds = double(qpc.QuadPart) / freq.QuadPart;
        const double age = qpcSeconds - double(stamp) / 1e7;
        if (!std::isfinite(age) || age < -.01 || age > 2) {
            frame.reset();
            return FrameState::pending;
        }
        Com<IInspectable> surface;
        Com<Access> access;
        if (FAILED(frame->surface(&surface.value)) ||
            FAILED(surface->QueryInterface(iidAccess, reinterpret_cast<void**>(&access.value))) ||
            FAILED(access->get(iidTexture, reinterpret_cast<void**>(&texture.value))))
            return FrameState::failed;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (desc.Width < UINT(content.cx) || desc.Height < UINT(content.cy) ||
            desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
            return FrameState::failed;
        // Preserve sub-millisecond frame intervals rather than relabeling a
        // GPU frame with the time at which the ROI was copied to the CPU.
        const double offset = realtime::nowSeconds() - qpcSeconds;
        if (!clockOffset || std::abs(*clockOffset - offset) > .05) clockOffset = offset;
        stampSeconds = double(stamp) / 1e7 + *clockOffset;
        lastStamp = stamp;
        return FrameState::fresh;
    }
    bool roi(Rect area, SIZE client, POINT origin, HDC dc, std::uint32_t* pixels, int stride, Rect out) {
        if (!texture.value || !pixels || stride < out.w) return false;
        LONG x = (size.cx - client.cx) / 2, y = (size.cy - client.cy) - x;
        if (size.cx == client.cx && size.cy == client.cy) {
            x = 0;
            y = 0;
        } else {
            RECT rect{};
            auto same = [&] {
                return std::abs((rect.right - rect.left) - size.cx) <= 1 &&
                       std::abs((rect.bottom - rect.top) - size.cy) <= 1;
            };
            if ((rt.bounds && SUCCEEDED(rt.bounds(target, 9, &rect, sizeof(rect))) && same()) ||
                (GetWindowRect(target, &rect) && same())) {
                x = origin.x - rect.left;
                y = origin.y - rect.top;
            }
        }
        x += area.x;
        y += area.y;
        if (x < 0 || y < 0 || area.w <= 0 || area.h <= 0 || std::int64_t(x) + area.w > size.cx ||
            std::int64_t(y) + area.h > size.cy)
            return false;
        if (!staging.value || stageSize.cx < area.w || stageSize.cy < area.h) {
            stageSize = {std::max<LONG>(area.w, stageSize.cx), std::max<LONG>(area.h, stageSize.cy)};
            D3D11_TEXTURE2D_DESC description{};
            description.Width = stageSize.cx;
            description.Height = stageSize.cy;
            description.MipLevels = 1;
            description.ArraySize = 1;
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            description.SampleDesc.Count = 1;
            description.Usage = D3D11_USAGE_STAGING;
            description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging.reset();
            if (FAILED(device->CreateTexture2D(&description, nullptr, &staging.value))) return false;
        }
        D3D11_BOX src{UINT(x), UINT(y), 0, UINT(x + area.w), UINT(y + area.h), 1};
        context->CopySubresourceRegion(staging.value, 0, 0, 0, 0, texture.value, 0, &src);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.value, 0, D3D11_MAP_READ, 0, &mapped))) return false;
        bool ok = true;
        if (area.w == out.w && area.h == out.h) {
            for (int row = 0; row < out.h; ++row)
                std::memcpy(pixels + row * stride, static_cast<const BYTE*>(mapped.pData) + row * mapped.RowPitch,
                            std::size_t(out.w) * 4);
        } else {
            BITMAPINFO info{};
            auto& h = info.bmiHeader;
            h.biSize = sizeof(h);
            h.biWidth = static_cast<LONG>(mapped.RowPitch / 4);
            h.biHeight = -area.h;
            h.biPlanes = 1;
            h.biBitCount = 32;
            h.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            const int rows = StretchDIBits(dc, 0, 0, out.w, out.h, 0, 0, area.w, area.h, mapped.pData, &info,
                                           DIB_RGB_COLORS, SRCCOPY);
            ok = rows > 0 && GdiFlush();
        }
        context->Unmap(staging.value, 0);
        return ok;
    }
};

WgcCapture::WgcCapture() = default;
void shutdownWgcRuntime() { releaseMta(true); }
WgcCapture::~WgcCapture() = default;
void WgcCapture::reset() { impl_.reset(); }
void WgcCapture::releasePixels() {
    if (impl_) {
        impl_->staging.reset();
        impl_->stageSize = {};
    }
}
bool WgcCapture::open(HWND target) {
    if (impl_ && impl_->target == target) return true;
    reset();
    if (!target) {
        operation_ = "target HWND";
        result_ = E_INVALIDARG;
        return false;
    }
    auto state = std::make_unique<Impl>();
    if (!state->initialize(target, operation_, result_)) return false;
    impl_ = std::move(state);
    return true;
}
FrameState WgcCapture::next() { return impl_ ? impl_->fresh() : FrameState::failed; }
bool WgcCapture::copy(Rect area, SIZE client, POINT origin, HDC dc, std::uint32_t* pixels, int stride, Rect out) {
    return impl_ && impl_->roi(area, client, origin, dc, pixels, stride, out);
}
std::optional<double> WgcCapture::timestampSeconds() const {
    return impl_ && impl_->frame.value && impl_->texture.value ? std::optional<double>(impl_->stampSeconds)
                                                               : std::nullopt;
}
} // namespace lite::device
