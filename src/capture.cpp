#include "capture.h"
#include "ambient_colors.h"
#include "collection/collection_options.h"
#include "realtime/wake.h"

#include <algorithm>
#include <cwchar>
#include <cstdlib>

namespace lite {

CollectionLanguage gameLanguage(HWND game, int configured) {
    if (configured >= 1 && configured <= 6) return static_cast<CollectionLanguage>(configured-1);
    DWORD pid{};
    GetWindowThreadProcessId(game,&pid);
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (process) {
        wchar_t path[1024]{};
        DWORD size=1024;
        const bool found=QueryFullProcessImageNameW(process,0,path,&size)!=FALSE;
        CloseHandle(process);
        const auto* leaf=wcsrchr(path,L'\\');
        if (found && _wcsicmp(leaf ? leaf+1 : path,L"AzurPromiliaJP.exe")==0) return CollectionLanguage::jaJP;
    }
    return CollectionLanguage::zhCN;
}

bool isGameWindow(HWND window) {
    if (!window || !IsWindowVisible(window) || IsIconic(window)) return false;
    wchar_t cls[64]{};
    if (!GetClassNameW(window, cls, 64) || wcscmp(cls, L"UnityWndClass") != 0) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[1024];
    DWORD size = 1024;
    const BOOL found = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    if (!found) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"AzurPromilia.exe") == 0 || _wcsicmp(name, L"AzurPromiliaJP.exe") == 0;
}

BindResult ScreenReader::bind(HWND game, bool allowRhythmOnly) {
    return bindImpl(game,allowRhythmOnly,false,false);
}
BindResult ScreenReader::bindForLaunch(HWND game) {
    return bindImpl(game,false,true,true);
}
BindResult ScreenReader::bindForScreenshot(HWND game) {
    const auto result=bindImpl(game,true,true,false);
    return result==BindResult::rhythmOnly?BindResult::ready:result;
}
BindResult ScreenReader::bindToolWindow(HWND game,HWND child,bool requireGameForeground) {
    DWORD parentPid{},childPid{};
    const DWORD parentThread=GetWindowThreadProcessId(game,&parentPid);
    wchar_t cls[64]{};
    if(!parentThread || !isGameWindow(game) || !child || !IsChild(game,child) ||
       !GetWindowThreadProcessId(child,&childPid) || childPid!=parentPid ||
       !GetClassNameW(child,cls,64) || wcscmp(cls,L"Qt5152QWindowToolSaveBits") ||
       (requireGameForeground && GetForegroundWindow()!=game)) {release();return BindResult::unavailable;}
    // Qt tools are child HWNDs, where a documented rendered-client capture is
    // generally available even when CreateForWindow supports only the root.
    setCaptureMode(device::CaptureMode::renderFull);
    const auto result=bindImpl(child,true,true,true);
    toolOwner_=game;toolOwnerPid_=parentPid;toolOwnerThread_=parentThread;toolForeground_=requireGameForeground;
    if(!stillCurrent()){release();return BindResult::unavailable;}
    if(result==BindResult::rhythmOnly){referenceAspect_=true;return BindResult::ready;}
    return result;
}
BindResult ScreenReader::bindImpl(HWND game,bool allowRhythmOnly,bool preview,bool allowBackground) {
    game_ = nullptr;
    toolOwner_ = nullptr;
    referenceAspect_ = false;
    frameReady_ = false;
    previewOnly_ = preview;
    allowBackground_ = allowBackground;
    captureTime_.reset();
    RECT bounds{};
    POINT origin{};
    const bool foregroundRequired = !allowBackground_ || requestedMode_ == device::CaptureMode::foreground;
    if (!game || (foregroundRequired && game != GetForegroundWindow()) || IsIconic(game) || !IsWindowVisible(game) ||
        !GetClientRect(game, &bounds) || !ClientToScreen(game, &origin) ||
        bounds.right < 1 || bounds.bottom < 1) return BindResult::unavailable;
    const bool ratio = std::abs(std::int64_t(bounds.right) * 9 - std::int64_t(bounds.bottom) * 16) <= 32;
    if (!ratio && !allowRhythmOnly) return BindResult::wrongAspectRatio;
    thread_ = GetWindowThreadProcessId(game, &pid_);
    if (!thread_ || !pid_) return BindResult::unavailable;
    if (!screen_) screen_ = GetDC(nullptr);
    if (screen_ && !memory_) memory_ = CreateCompatibleDC(screen_);
    if (!memory_) return BindResult::unavailable;
    game_ = game;
    referenceAspect_ = ratio;
    origin_ = origin;
    client_ = {bounds.right, bounds.bottom};
    if (requestedMode_ != device::CaptureMode::foreground) {
        const auto frame = backends_.prepare(requestedMode_, game_, pid_, thread_, client_, origin_, realtime::nowMs(),
                                             foregroundRequired);
        if (!stillCurrent()) { game_ = nullptr; backends_.reset(); return BindResult::unavailable; }
        if (frame == device::FrameState::pending) return BindResult::capturePending;
        if (frame == device::FrameState::failed) return BindResult::unavailable;
    }
    if (!stillCurrent()) { game_ = nullptr; return BindResult::unavailable; }
    frameReady_ = true;
    return ratio ? BindResult::ready : BindResult::rhythmOnly;
}

void ScreenReader::setCaptureMode(device::CaptureMode mode) {
    if (requestedMode_ == mode) return;
    backends_.reset();
    ambient::clear();
    captureTime_.reset();
    requestedMode_ = mode;
    frameReady_ = false;
}

bool ScreenReader::stillCurrent() const {
    RECT bounds{};
    POINT origin{};
    DWORD pid{};
    if(toolOwner_){
        DWORD ownerPid{};
        if((toolForeground_ && GetForegroundWindow()!=toolOwner_) || !IsWindowVisible(toolOwner_) || IsIconic(toolOwner_) ||
           !IsChild(toolOwner_,game_) || GetWindowThreadProcessId(toolOwner_,&ownerPid)!=toolOwnerThread_ ||
           ownerPid!=toolOwnerPid_ || ownerPid!=pid_)return false;
    }
    const bool windowPreview = allowBackground_ && backends_.active() != device::CaptureMode::foreground;
    return game_ && (windowPreview || GetForegroundWindow() == game_) && IsWindowVisible(game_) && !IsIconic(game_) &&
        GetWindowThreadProcessId(game_, &pid) == thread_ && pid == pid_ &&
        GetClientRect(game_, &bounds) && ClientToScreen(game_, &origin) &&
        bounds.right == client_.cx && bounds.bottom == client_.cy &&
        origin.x == origin_.x && origin.y == origin_.y;
}

bool ScreenReader::reserve(int w, int h) {
    if (bitmap_ && capacityW_ >= w && capacityH_ >= h) return true;
    const int width = std::max(capacityW_, w);
    const int height = std::max(capacityH_, h);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP replacement = CreateDIBSection(screen_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!replacement) return false;
    HGDIOBJ previous = SelectObject(memory_, replacement);
    if (!previous || previous == HGDI_ERROR) {
        DeleteObject(replacement);
        return false;
    }
    if (bitmap_) DeleteObject(bitmap_);
    else original_ = previous;
    bitmap_ = replacement;
    pixels_ = static_cast<std::uint32_t*>(bits);
    capacityW_ = width;
    capacityH_ = height;
    return true;
}

Image ScreenReader::read(Rect r) {
    captureTime_.reset();
    if (!referenceAspect_ || r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 ||
        std::int64_t(r.x) + r.w > 1920 || std::int64_t(r.y) + r.h > 1080) return {};
    const int x = MulDiv(r.x, client_.cx, 1920);
    const int y = MulDiv(r.y, client_.cy, 1080);
    const int w = MulDiv(r.x + r.w, client_.cx, 1920) - x;
    const int h = MulDiv(r.y + r.h, client_.cy, 1080) - y;
    return copy(r, {x, y, w, h});
}

Image ScreenReader::readPhysical(Rect r) {
    captureTime_.reset();
    return copy(r, r);
}

Image ScreenReader::copy(Rect r, Rect physical) {
    const int w = physical.w, h = physical.h;
    if (!frameReady_ || !memory_ || w <= 0 || h <= 0 || physical.x < 0 || physical.y < 0 ||
        std::int64_t(physical.x) + w > client_.cx || std::int64_t(physical.y) + h > client_.cy ||
        !stillCurrent() || !reserve(r.w, r.h)) return {};
    if (!transfer(r,physical,memory_,pixels_,capacityW_)) return {};
    if (!previewOnly_ && !toolOwner_) ambient::sampleTile(pixels_, capacityW_, r.w, r.h);
    captureTime_ = backends_.timestampSeconds();
    return {pixels_, capacityW_, r};
}

bool ScreenReader::transfer(Rect r,Rect physical,HDC destination,std::uint32_t* pixels,int stride) {
    if (!frameReady_ || !stillCurrent()) return false;
    if (backends_.active() != device::CaptureMode::foreground) {
        const bool copied = backends_.copy(physical, destination, pixels, stride, r);
        if (!stillCurrent()) return false;
        if (!copied || !GdiFlush()) { backends_.reject(); return false; }
        return stillCurrent();
    }
    const int w=physical.w,h=physical.h;
    const int sx = physical.x + origin_.x;
    const int sy = physical.y + origin_.y;
    POINT first{sx, sy};
    POINT last{sx + w - 1, sy + h - 1};
    if (!MonitorFromPoint(first, MONITOR_DEFAULTTONULL) ||
        !MonitorFromPoint(last, MONITOR_DEFAULTTONULL)) return {};
    BOOL copied;
    if (w == r.w && h == r.h) {
        copied = BitBlt(destination, 0, 0, r.w, r.h, screen_, sx, sy, SRCCOPY);
    } else {
        SetStretchBltMode(destination, HALFTONE);
        SetBrushOrgEx(destination, 0, 0, nullptr);
        copied = StretchBlt(destination, 0, 0, r.w, r.h, screen_, sx, sy, w, h, SRCCOPY);
    }
    if (!stillCurrent()) return {};
    if (!copied || !GdiFlush()) { backends_.reject(); return {}; }
    if (!stillCurrent()) return {};
    return true;
}

bool ScreenReader::snapshotPhysical(const Snapshot& save) {
    const HWND foreground=toolOwner_?toolOwner_:game_;
    if (!save || !frameReady_ || GetForegroundWindow()!=foreground || !stillCurrent()) return false;
    // A diagnostic may run in the middle of a recognition step. Preserve
    // the caller's normalized DIB and its existing Image views.
    struct Surface {
        HDC dc{}; HBITMAP bitmap{}; HGDIOBJ previous{};
        ~Surface(){if(previous && previous!=HGDI_ERROR) SelectObject(dc,previous);
                   if(bitmap)DeleteObject(bitmap);if(dc)DeleteDC(dc);}
    } image;
    const Rect full{0,0,static_cast<int>(client_.cx),static_cast<int>(client_.cy)};
    image.dc=CreateCompatibleDC(screen_);
    BITMAPINFO info{};auto& h=info.bmiHeader;h.biSize=sizeof(h);h.biWidth=full.w;h.biHeight=-full.h;
    h.biPlanes=1;h.biBitCount=32;h.biCompression=BI_RGB;
    void* bits{};
    if (!image.dc || !(image.bitmap=CreateDIBSection(image.dc,&info,DIB_RGB_COLORS,&bits,nullptr,0)) || !bits) return false;
    image.previous=SelectObject(image.dc,image.bitmap);
    if (!image.previous || image.previous==HGDI_ERROR || GetForegroundWindow()!=foreground) return false;
    const bool copied=transfer(full,full,image.dc,static_cast<std::uint32_t*>(bits),full.w);
    backends_.releasePixels(); // A one-off 4K screenshot should not pin a full-size staging texture.
    if (!copied || GetForegroundWindow()!=foreground) return false;
    return save({static_cast<const std::uint32_t*>(bits),full.w,full});
}

RECT ScreenReader::screenRect(Rect r) const {
    return {origin_.x + MulDiv(r.x, client_.cx, 1920), origin_.y + MulDiv(r.y, client_.cy, 1080),
            origin_.x + MulDiv(r.x + r.w, client_.cx, 1920), origin_.y + MulDiv(r.y + r.h, client_.cy, 1080)};
}

bool ScreenReader::moveCursor(Point p) {
    if (pressed_ || previewOnly_ || !referenceAspect_ || !stillCurrent() ||
        p.x<0 || p.x>=1920 || p.y<0 || p.y>=1080) return false;
    const POINT target{origin_.x+MulDiv(p.x,client_.cx,1920),origin_.y+MulDiv(p.y,client_.cy,1080)};
    POINT previous{};
    if (GetAncestor(WindowFromPoint(target),GA_ROOT)!=game_ || !GetCursorPos(&previous)) return false;
    // If the user takes the pointer back during a drag, stop moving it.
    if (originalCursor_ && (previous.x!=clickCursor_.x || previous.y!=clickCursor_.y)) return false;
    if (!SetCursorPos(target.x,target.y)) return false;
    if (!originalCursor_) originalCursor_=previous;
    clickCursor_=target;
    if (stillCurrent()) return true;
    finishCursorMove();
    return false;
}

ClickResult ScreenReader::press(Point p) {
    if (originalCursor_ || !moveCursor(p)) return ClickResult::skipped;
    const LPARAM position=MAKELPARAM(clickCursor_.x-origin_.x,clickCursor_.y-origin_.y);
    DWORD pid{};
    const DWORD thread = GetWindowThreadProcessId(game_, &pid);
    if (thread && PostMessageW(game_, WM_LBUTTONDOWN, MK_LBUTTON, position)) {
        pressed_ = PressedButton{game_, pid, thread, position};
        return ClickResult::posted;
    }
    const DWORD error = GetLastError();
    finishCursorMove();
    return error == ERROR_ACCESS_DENIED ? ClickResult::accessDenied : ClickResult::skipped;
}

ClickResult ScreenReader::releaseButton() {
    if (!pressed_) return ClickResult::skipped;
    const auto press = *pressed_;
    pressed_.reset();
    // Release against the original target even if another window now has focus.
    DWORD pid{};
    if (GetWindowThreadProcessId(press.window, &pid) != press.thread || pid != press.pid)
        return ClickResult::skipped;
    if (PostMessageW(press.window, WM_LBUTTONUP, 0, press.position)) return ClickResult::posted;
    return GetLastError() == ERROR_ACCESS_DENIED ? ClickResult::accessDenied : ClickResult::skipped;
}

bool ScreenReader::scroll(Point p, int notches) {
    if (!notches || previewOnly_ || !referenceAspect_ || !stillCurrent() || p.x < 0 || p.x >= 1920 ||
        p.y < 0 || p.y >= 1080) return false;
    const POINT location{origin_.x + MulDiv(p.x, client_.cx, 1920), origin_.y + MulDiv(p.y, client_.cy, 1080)};
    if (GetAncestor(WindowFromPoint(location), GA_ROOT) != game_) return false;
    return PostMessageW(game_, WM_MOUSEWHEEL, MAKEWPARAM(0, std::clamp(notches, -100, 100) * WHEEL_DELTA),
                        MAKELPARAM(location.x, location.y)) != FALSE;
}

void ScreenReader::finishCursorMove() {
    if (!originalCursor_) return;
    const POINT previous = *originalCursor_;
    originalCursor_.reset();
    POINT current{};
    if (GetCursorPos(&current) && current.x == clickCursor_.x && current.y == clickCursor_.y && stillCurrent())
        SetCursorPos(previous.x, previous.y);
}

void ScreenReader::releasePixels() {
    backends_.releasePixels();
    if (original_) SelectObject(memory_, original_);
    if (bitmap_) DeleteObject(bitmap_);
    bitmap_ = nullptr;
    original_ = nullptr;
    pixels_ = nullptr;
    capacityW_ = capacityH_ = 0;
}

void ScreenReader::release() {
    releaseButton();
    finishCursorMove();
    releasePixels();
    backends_.reset();
    ambient::clear();
    captureTime_.reset();
    if (memory_) DeleteDC(memory_);
    if (screen_) ReleaseDC(nullptr, screen_);
    memory_ = screen_ = nullptr;
    game_ = nullptr;
    pid_ = thread_ = 0;
    toolOwner_=nullptr;toolOwnerPid_=toolOwnerThread_=0;
    referenceAspect_ = false;
    frameReady_ = false;
    previewOnly_ = false;
    allowBackground_ = false;
}

} // namespace lite
