#include "menu_tip.h"
#include "i18n/text.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lite::menu {
namespace {
constexpr wchar_t tipClass[] = L"OkApMenuTip";
constexpr UINT textFlags = DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_EXTERNALLEADING;
constexpr UINT_PTR fadeTimerId = 1;
constexpr ULONGLONG fadeDurationMs = 120;

struct Layout { POINT position; SIZE size; RECT text; UINT flags; };

bool animationsAllowed(const Palette& colors) {
    BOOL enabled = TRUE;
    return !colors.highContrast && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

bool workAreaAtCursor(POINT cursor, RECT& work) {
    MONITORINFO monitor{sizeof(MONITORINFO), {}, {}, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    work = monitor.rcWork;
    return work.right > work.left && work.bottom > work.top;
}

bool intersects(const RECT& a, const RECT& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

POINT placeAtCursor(POINT cursor, SIZE size, UINT dpi, const RECT& work, const RECT* excludeRect) {
    const int dx = MulDiv(14, dpi, 96), dy = MulDiv(18, dpi, 96), flip = MulDiv(10, dpi, 96);
    LONG x = cursor.x + dx;
    if (x + size.cx > work.right) x = cursor.x - size.cx - flip;
    LONG y = cursor.y + dy;
    if (y + size.cy > work.bottom) y = cursor.y - size.cy - flip;
    x = std::clamp<LONG>(x, work.left, std::max<LONG>(work.left, work.right - size.cx));
    y = std::clamp<LONG>(y, work.top, std::max<LONG>(work.top, work.bottom - size.cy));
    if (excludeRect && !IsRectEmpty(excludeRect)) {
        RECT tip{x, y, x + size.cx, y + size.cy};
        if (intersects(tip, *excludeRect)) {
            const POINT candidates[]{
                {excludeRect->left - size.cx - MulDiv(8, dpi, 96), y},
                {excludeRect->right + MulDiv(8, dpi, 96), y},
                {x, excludeRect->bottom + MulDiv(6, dpi, 96)},
                {x, excludeRect->top - size.cy - MulDiv(6, dpi, 96)},
            };
            for (const POINT c : candidates) {
                const LONG cx = std::clamp<LONG>(c.x, work.left, std::max<LONG>(work.left, work.right - size.cx));
                const LONG cy = std::clamp<LONG>(c.y, work.top, std::max<LONG>(work.top, work.bottom - size.cy));
                const RECT test{cx, cy, cx + size.cx, cy + size.cy};
                if (!intersects(test, *excludeRect)) return {cx, cy};
            }
        }
    }
    return {x, y};
}

bool place(Layout& layout, HDC dc, const wchar_t* label, POINT cursor, UINT dpi, const RECT* excludeRect = nullptr) {
    RECT work{};
    if (!workAreaAtCursor(cursor, work)) return false;
    const int xPad = MulDiv(12, dpi, 96), yPad = MulDiv(9, dpi, 96);
    const LONG maxText = std::min<LONG>(MulDiv(260, dpi, 96), work.right - work.left - 2 * xPad);
    const LONG maxHeight = work.bottom - work.top - 2 * yPad;
    if (maxText <= 0 || maxHeight <= 0) return false;
    RECT text{0, 0, maxText, 0};
    if (!DrawTextW(dc, label, -1, &text, textFlags | DT_CALCRECT)) return false;
    UINT flags = textFlags;
    if (text.right > maxText || text.bottom > maxHeight) {
        // CALCRECT may widen an unbreakable word or wrap beyond the monitor.
        // Keep a readable one-line preview with an ellipsis instead of an
        // oversized popup or a partially visible final line.
        TEXTMETRICW metrics{};
        SIZE ellipsis{};
        if (!GetTextMetricsW(dc, &metrics) || !GetTextExtentPoint32W(dc, L"...", 3, &ellipsis)) return false;
        if (maxHeight < metrics.tmHeight || maxText < ellipsis.cx) return false;
        text.right = maxText;
        text.bottom = std::min<LONG>(metrics.tmHeight + metrics.tmExternalLeading, maxHeight);
        flags = DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    }
    const LONG w = text.right + 2 * xPad, h = text.bottom + 2 * yPad;
    const SIZE size{w, h};
    layout = {placeAtCursor(cursor, size, dpi, work, excludeRect), size, {xPad, yPad, w - xPad, h - yPad}, flags};
    return true;
}

bool render(HDC dc, const Layout& layout, UINT dpi, const Palette& colors, const wchar_t* text) {
    DIBSECTION dib{};
    if (GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof(dib), &dib) != sizeof(dib) || !dib.dsBm.bmBits)
        return false;
    const COLORREF bg = colors.highContrast ? GetSysColor(COLOR_INFOBK)
                          : colors.light ? RGB(255, 255, 255) : RGB(34, 42, 53);
    const COLORREF ink = colors.highContrast ? GetSysColor(COLOR_INFOTEXT)
                           : colors.light ? RGB(26, 38, 53) : RGB(237, 242, 249);
    const COLORREF border = colors.highContrast ? ink : colors.edge;
    const LONG w = layout.size.cx, h = layout.size.cy;
    RECT r{0, 0, w, h}, body = layout.text;
    SetDCBrushColor(dc, bg);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetTextColor(dc, ink);
    SetBkMode(dc, TRANSPARENT);
    std::wstring flattened;
    if (layout.flags & DT_SINGLELINE) {
        flattened = text;
        for (auto& c : flattened) if (c == L'\r' || c == L'\n') c = L' ';
        text = flattened.c_str();
    }
    if (!DrawTextW(dc, text, -1, &body, layout.flags)) return false;
    GdiFlush();

    auto* pixels = static_cast<std::uint32_t*>(dib.dsBm.bmBits);
    const int stride = dib.dsBm.bmWidthBytes / 4;
    const float stroke = dpi / 96.0f;
    const float radius = std::min({6.0f * stroke, w / 2.0f, h / 2.0f});
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            auto& pixel = pixels[y * stride + x];
            const float dx = std::min(x + 0.5f, w - x - 0.5f), dy = std::min(y + 0.5f, h - y - 0.5f);
            const float depth = dx < radius && dy < radius ? radius - std::hypot(radius - dx, radius - dy) : std::min(dx, dy);
            if (depth >= stroke + 0.5f) { pixel |= 0xff000000u; continue; }
            const float coverage = std::clamp(depth + 0.5f, 0.0f, 1.0f);
            const float edge = std::clamp(stroke + 0.5f - depth, 0.0f, 1.0f);
            auto channel = [=](BYTE fill, BYTE line) {
                return static_cast<unsigned>((fill + (line - fill) * edge) * coverage + 0.5f);
            };
            pixel = (static_cast<unsigned>(255 * coverage + 0.5f) << 24) |
                (channel(GetRValue(bg), GetRValue(border)) << 16) |
                (channel(GetGValue(bg), GetGValue(border)) << 8) | channel(GetBValue(bg), GetBValue(border));
        }
    }
    return true;
}
} // namespace

void HoverTip::stepFade() {
    if (!hwnd_ || !fading_) return;
    HDC dc = frame_.dc();
    if (!dc) { hide(); return; }
    const ULONGLONG elapsed = GetTickCount64() - fadeStart_;
    const float t = std::min(1.0f, static_cast<float>(elapsed) / static_cast<float>(fadeDurationMs));
    const BYTE alpha = static_cast<BYTE>(t * 255.0f + 0.5f);
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(hwnd_, nullptr, &position_, &size_, dc, &origin, 0, &blend, ULW_ALPHA)) {
        hide();
        return;
    }
    if (elapsed >= fadeDurationMs) {
        KillTimer(hwnd_, fadeTimerId);
        fading_ = false;
    }
}

bool HoverTip::show(HWND row, POINT cursor, const wchar_t* text, const Palette& colors, bool fadeIn,
                    const RECT* excludeRect) {
    const i18n::Label label(text);
    text=label.get();
    hide();
    if (!row || !text || !*text || !IsWindowVisible(row)) return false;
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = tipClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const UINT dpi = GetDpiForWindow(row);
    HDC src = GetDC(row);
    if (!src || !dpi) { if (src) ReleaseDC(row, src); return false; }
    HGDIOBJ font = reinterpret_cast<HFONT>(SendMessageW(row, WM_GETFONT, 0, 0));
    if (!font) font = GetStockObject(DEFAULT_GUI_FONT);
    auto old = SelectObject(src, font);
    Layout layout{};
    HDC dc = place(layout, src, text, cursor, dpi, excludeRect) ? frame_.begin(src, layout.size.cx, layout.size.cy) : nullptr;
    SelectObject(src, old);
    ReleaseDC(row, src);
    if (!dc) return false;
    old = SelectObject(dc, font);
    const bool drawn = render(dc, layout, dpi, colors, text);
    SelectObject(dc, old);
    if (!drawn) { frame_.reset(); return false; }

    dpi_ = dpi;
    row_ = row;
    text_ = text;
    colors_ = colors;
    position_ = layout.position;
    size_ = layout.size;
    const DWORD style = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    if (!CreateWindowExW(style, tipClass, text, WS_POPUP, position_.x, position_.y, size_.cx, size_.cy,
                         GetParent(row), nullptr, wc.hInstance, this)) { hide(); return false; }

    const bool animate = fadeIn && animationsAllowed(colors);
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, static_cast<BYTE>(animate ? 0 : 255), AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(hwnd_, nullptr, &position_, &size_, dc, &origin, 0, &blend, ULW_ALPHA) ||
        !SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
        hide();
        return false;
    }
    if (animate) {
        fadeStart_ = GetTickCount64();
        fading_ = SetTimer(hwnd_, fadeTimerId, 16, nullptr) != 0;
        if (!fading_) {
            blend.SourceConstantAlpha = 255;
            if (!UpdateLayeredWindow(hwnd_, nullptr, &position_, &size_, dc, &origin, 0, &blend, ULW_ALPHA)) {
                hide();
                return false;
            }
        }
    }
    return true;
}

void HoverTip::moveTo(POINT cursor, const RECT* excludeRect) {
    if (!hwnd_ || !dpi_) return;
    RECT work{};
    if (!workAreaAtCursor(cursor, work)) { hide(); return; }
    if (size_.cx > work.right - work.left || size_.cy > work.bottom - work.top) {
        // Moving to a smaller monitor may require wrapping or the compact
        // preview. Copy these before show() clears the old window/state.
        const auto row = row_;
        const auto text = text_;
        const auto colors = colors_;
        show(row, cursor, text.c_str(), colors, false, excludeRect);
        return;
    }
    const POINT next = placeAtCursor(cursor, size_, dpi_, work, excludeRect);
    if (next.x == position_.x && next.y == position_.y) return;
    if (!SetWindowPos(hwnd_, HWND_TOPMOST, next.x, next.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER)) {
        hide();
        return;
    }
    position_ = next;
}

void HoverTip::hide() {
    if (hwnd_) {
        KillTimer(hwnd_, fadeTimerId);
        DestroyWindow(hwnd_);
    }
    dpi_ = 0;
    row_ = nullptr;
    text_.clear();
    fading_ = false;
    frame_.reset();
}

LRESULT CALLBACK HoverTip::proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<HoverTip*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_ = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<HoverTip*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_ERASEBKGND: return TRUE;
        case WM_TIMER:
            if (self && wp == fadeTimerId) { self->stepFade(); return 0; }
            break;
        case WM_PRINT:
        case WM_PRINTCLIENT:
            if (self) {
                HDC dst = reinterpret_cast<HDC>(wp);
                HDC src = self->frame_.dc();
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                if (!src || !GdiAlphaBlend(dst, 0, 0, self->size_.cx, self->size_.cy, src, 0, 0,
                                           self->size_.cx, self->size_.cy, blend)) {
                    self->frame_.present(dst, self->size_.cx, self->size_.cy);
                }
            }
            return 0;
        case WM_NCDESTROY:
            if (self) {
                self->hwnd_ = nullptr;
                self->dpi_ = 0;
                self->fading_ = false;
                self->frame_.reset();
            }
            break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

} // namespace lite::menu
