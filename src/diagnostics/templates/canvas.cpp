#include "canvas.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace lite::diagnostics::templates {
namespace {
constexpr wchar_t className[] = L"OkApTemplateCanvas";
POINT clientPoint(LPARAM lp) {
    return {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
}
} // namespace
bool Canvas::create(HWND parent) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = className;
    cls.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    cls.style = CS_DBLCLKS;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    window =
        CreateWindowExW(WS_EX_CLIENTEDGE, className, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                        0, 0, 1, 1, parent, nullptr, cls.hInstance, this);
    return window != nullptr;
}
void Canvas::reset() {
    zoom_ = 1;
    panX_ = panY_ = 0;
    InvalidateRect(window, nullptr, FALSE);
}
void Canvas::source(const Pixels* pixels) {
    image_ = pixels;
    drawing_ = panning_ = false;
    draft_.reset();
    reset();
}
void Canvas::annotations(const std::vector<Box>* boxes, int selected) {
    boxes_ = boxes;
    selected_ = selected;
    InvalidateRect(window, nullptr, FALSE);
}
void Canvas::draft(std::optional<Rect> rect) {
    draft_ = rect;
    InvalidateRect(window, nullptr, FALSE);
}
Canvas::Transform Canvas::transform() const {
    RECT c{};
    GetClientRect(window, &c);
    if (!image_ || image_->width <= 0 || image_->height <= 0)
        return {0, 0, 1};
    const double fit = std::min(double(c.right) / image_->width, double(c.bottom) / image_->height);
    const double scale = std::max(0.0001, fit * zoom_);
    return {(c.right - image_->width * scale) / 2 + panX_, (c.bottom - image_->height * scale) / 2 + panY_,
            scale};
}
POINT Canvas::pixel(POINT point, bool edge) const {
    auto t = transform();
    auto cv = [&](double n, int max) {
        return static_cast<LONG>(std::clamp(std::floor(n), 0., double(max - (edge ? 0 : 1))));
    };
    return {cv((point.x - t.x) / t.scale, image_->width), cv((point.y - t.y) / t.scale, image_->height)};
}
void Canvas::paint(HDC dc) {
    RECT client{};
    GetClientRect(window, &client);
    FillRect(dc, &client, GetSysColorBrush(COLOR_APPWORKSPACE));
    if (!image_ || image_->bgra.empty())
        return;
    const auto t = transform();
    auto xy = [&](double v) { return static_cast<int>(std::lround(v)); };
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = image_->width;
    bitmap.bmiHeader.biHeight = -image_->height;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, t.scale < 1 ? HALFTONE : COLORONCOLOR);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchDIBits(dc, xy(t.x), xy(t.y), xy(image_->width * t.scale), xy(image_->height * t.scale), 0, 0,
                  image_->width, image_->height, image_->bgra.data(), &bitmap, DIB_RGB_COLORS, SRCCOPY);
    auto pen = CreatePen(PS_SOLID, std::max(1, MulDiv(1, GetDpiForWindow(window), 96)), RGB(255, 207, 55));
    auto active = CreatePen(PS_SOLID, std::max(2, MulDiv(2, GetDpiForWindow(window), 96)), RGB(33, 232, 163));
    auto op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    auto rect = [&](Rect r) {
        Rectangle(dc, xy(t.x + r.x * t.scale), xy(t.y + r.y * t.scale), xy(t.x + (r.x + r.w) * t.scale),
                  xy(t.y + (r.y + r.h) * t.scale));
    };
    if (boxes_)
        for (const auto& b : *boxes_)
            if (b.id != selected_)
                rect(b.pixels);
    SelectObject(dc, active);
    if (draft_)
        rect(*draft_);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(active);
}
LRESULT CALLBACK Canvas::proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<Canvas*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Canvas*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!self)
        return DefWindowProcW(w, msg, wp, lp);
    auto& c = *self;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        auto dc = BeginPaint(w, &ps);
        c.paint(dc);
        EndPaint(w, &ps);
        return 0;
    }
    if (msg == WM_PRINTCLIENT) {
        c.paint(reinterpret_cast<HDC>(wp));
        return 0;
    }
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_SIZE) {
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    if (!c.image_ || c.image_->bgra.empty())
        return DefWindowProcW(w, msg, wp, lp);
    if (msg == WM_LBUTTONDBLCLK) {
        c.reset();
        return 0;
    }
    if (msg == WM_MOUSEWHEEL) {
        POINT pt = clientPoint(lp);
        ScreenToClient(w, &pt);
        auto t = c.transform();
        double x = (pt.x - t.x) / t.scale, y = (pt.y - t.y) / t.scale;
        c.zoom_ =
            std::clamp(c.zoom_ * std::pow(1.25, double(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA), 1., 24.);
        if (c.zoom_ == 1)
            c.reset();
        else {
            auto now = c.transform();
            c.panX_ += pt.x - now.x - x * now.scale;
            c.panY_ += pt.y - now.y - y * now.scale;
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }
    if (msg == WM_RBUTTONDOWN || msg == WM_LBUTTONDOWN) {
        auto pt = clientPoint(lp);
        auto t = c.transform();
        if (msg == WM_LBUTTONDOWN && (pt.x < t.x || pt.y < t.y || pt.x >= t.x + t.scale * c.image_->width ||
                                      pt.y >= t.y + t.scale * c.image_->height))
            return 0;
        SetFocus(w);
        SetCapture(w);
        c.panning_ = msg == WM_RBUTTONDOWN;
        c.drawing_ = !c.panning_;
        c.last_ = pt;
        c.anchor_ = c.pixel(pt, false);
        return 0;
    }
    if (msg == WM_MOUSEMOVE && (c.drawing_ || c.panning_)) {
        auto pt = clientPoint(lp);
        if (c.panning_) {
            c.panX_ += pt.x - c.last_.x;
            c.panY_ += pt.y - c.last_.y;
            c.last_ = pt;
            InvalidateRect(w, nullptr, FALSE);
        } else {
            auto p = c.pixel(pt, true);
            if (p.x != c.anchor_.x && p.y != c.anchor_.y)
                c.draft(Rect{int(std::min(p.x, c.anchor_.x)), int(std::min(p.y, c.anchor_.y)),
                             int(std::abs(p.x - c.anchor_.x)), int(std::abs(p.y - c.anchor_.y))});
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP && c.drawing_) {
        auto p = c.pixel(clientPoint(lp), true);
        auto start = c.anchor_;
        c.drawing_ = false;
        ReleaseCapture();
        if (p.x != start.x && p.y != start.y) {
            Rect r{int(std::min(p.x, start.x)), int(std::min(p.y, start.y)), int(std::abs(p.x - start.x)),
                   int(std::abs(p.y - start.y))};
            c.draft(r);
            SendMessageW(GetParent(w), drawnBox, 0, reinterpret_cast<LPARAM>(&r));
        } else if (c.boxes_) {
            for (auto it = c.boxes_->rbegin(); it != c.boxes_->rend(); ++it) {
                auto r = it->pixels;
                if (start.x >= r.x && start.y >= r.y && start.x < r.x + r.w && start.y < r.y + r.h) {
                    SendMessageW(GetParent(w), selectBox, it->id, 0);
                    break;
                }
            }
        }
        return 0;
    }
    if (msg == WM_RBUTTONUP && c.panning_) {
        c.panning_ = false;
        ReleaseCapture();
        return 0;
    }
    if (msg == WM_CAPTURECHANGED) {
        c.drawing_ = c.panning_ = false;
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace lite::diagnostics::templates
