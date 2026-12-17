"""Record real native Win32/C++20 UI & in-game effect GIFs for ok-ap-lite docs.

Runs the real compiled `ok-ap-tray.exe` + all 8 `.okpkg` packs inside an isolated
staging directory (`build/demo_stage/` with private `LOCALAPPDATA` so user settings
are never touched), paired with a 1920x1080 `UnityWndClass` (`AzurPromilia.exe`)
stage window rendering UID-redacted gameplay backdrops. Captures live DWM-composited
layered surfaces (`OkApGameHud`, `OkApRadialWheel`, `OkApDetectionOutlines`,
`OkApTaskFlyout`, `OkApTaskOptions`, `OkApTrayGuide`, `OkApRouteManager`) at 20 FPS
via lossless intermediate RGB (`libx264rgb -qp 0`) and encodes crisp two-pass palette
GIFs (`960x540`) into `docs/gifs/`.

Requires only `Pillow` (from `requirements-build.txt`), `ziglang`, and `ffmpeg` in PATH.

Usage:
    .venv\\Scripts\\python.exe tools/record_demo.py
    .venv\\Scripts\\python.exe tools/record_demo.py --only hud-radial-reticle
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
import os
import pathlib
import shutil
import subprocess
import time
import zipfile
from PIL import Image, ImageDraw, ImageFilter

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32
kernel32 = ctypes.windll.kernel32

user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # PER_MONITOR_AWARE_V2
user32.SetWindowPos.argtypes = [
    wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.UINT
]
user32.SetWindowPos.restype = wintypes.BOOL

STAGE_X = 180
STAGE_Y = 120
STAGE_W = 1920
STAGE_H = 1080
GIF_W = 960
GIF_H = 540
GIF_FPS = 20

WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WM_COMMAND = 0x0111
WM_MOUSEMOVE = 0x0200
WM_LBUTTONDOWN = 0x0201
WM_LBUTTONUP = 0x0202
WM_APP = 0x8000

BM_CLICK = 0x00F5

VK_RETURN = 0x0D
VK_RIGHT = 0x27
VK_F9 = 0x78

SRCCOPY = 0x00CC0020
CAPTUREBLT = 0x40000000

HWND_TOPMOST = ctypes.c_void_p(-1)
SWP_SHOWWINDOW = 0x0040

INPUT_MOUSE = 0
INPUT_KEYBOARD = 1
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
KEYEVENTF_KEYUP = 0x0002

K_PANEL_EXIT = WM_APP + 14
K_PANEL_OVERLAY = WM_APP + 16

WM_STAGE_SET_SCENE = WM_APP + 50
WM_STAGE_SET_SIZE = WM_APP + 51
WM_STAGE_RAISE = WM_APP + 52
WM_GUIDE_COLD = WM_APP + 60
WM_GUIDE_WAKE = WM_APP + 61
WM_RM_QUERY_HIT = WM_APP + 71


class RECT(ctypes.Structure):
    _fields_ = [("left", ctypes.c_long), ("top", ctypes.c_long),
                ("right", ctypes.c_long), ("bottom", ctypes.c_long)]


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize", ctypes.c_uint32), ("biWidth", ctypes.c_long), ("biHeight", ctypes.c_long),
        ("biPlanes", ctypes.c_uint16), ("biBitCount", ctypes.c_uint16), ("biCompression", ctypes.c_uint32),
        ("biSizeImage", ctypes.c_uint32), ("biXPelsPerMeter", ctypes.c_long), ("biYPelsPerMeter", ctypes.c_long),
        ("biClrUsed", ctypes.c_uint32), ("biClrImportant", ctypes.c_uint32),
    ]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", ctypes.c_uint32 * 3)]


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", ctypes.c_long), ("dy", ctypes.c_long), ("mouseData", ctypes.c_uint32),
                ("dwFlags", ctypes.c_uint32), ("time", ctypes.c_uint32), ("dwExtraInfo", ctypes.c_size_t)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", ctypes.c_uint16), ("wScan", ctypes.c_uint16), ("dwFlags", ctypes.c_uint32),
                ("time", ctypes.c_uint32), ("dwExtraInfo", ctypes.c_size_t)]


class _INPUTUNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", ctypes.c_uint32), ("u", _INPUTUNION)]


WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)


def ease_cubic(t: float) -> float:
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def makelparam(lo: int, hi: int) -> int:
    return ((int(hi) & 0xFFFF) << 16) | (int(lo) & 0xFFFF)


def send_vk(vk: int, down: bool) -> None:
    scan = user32.MapVirtualKeyW(vk, 0)
    inp = INPUT()
    inp.type = INPUT_KEYBOARD
    inp.u.ki.wVk = vk
    inp.u.ki.wScan = scan
    inp.u.ki.dwFlags = 0 if down else KEYEVENTF_KEYUP
    user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))


def send_mouse_click(x_screen: int, y_screen: int) -> None:
    user32.SetCursorPos(int(x_screen), int(y_screen))
    for flag in (MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP):
        inp = INPUT()
        inp.type = INPUT_MOUSE
        inp.u.mi.dwFlags = flag
        user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))


def build_cursor_image() -> Image.Image:
    """Super-sampled 2x anti-aliased high-DPI pointer sprite (36x46 RGBA)."""
    big = Image.new("RGBA", (72, 92), (0, 0, 0, 0))
    dr = ImageDraw.Draw(big)
    poly = [(4, 4), (4, 62), (20, 48), (32, 76), (42, 71), (30, 44), (50, 44)]
    dr.polygon(poly, fill=(252, 253, 255, 255), outline=(18, 22, 30, 255), width=4)
    tip = [(6, 7), (6, 22), (17, 17)]
    dr.polygon(tip, fill=(88, 238, 196, 255))
    return big.resize((36, 46), Image.Resampling.LANCZOS)


CURSOR_IMG = build_cursor_image()
RIPPLE_CACHE: dict[int, Image.Image] = {}


def get_ripple_image(step: int, total: int = 9) -> Image.Image:
    if step in RIPPLE_CACHE:
        return RIPPLE_CACHE[step]
    age = step / float(total)
    rad = 10.0 + age * 34.0
    alpha = int(round((1.0 - age) * 220))
    sz = 104
    big = Image.new("RGBA", (sz * 2, sz * 2), (0, 0, 0, 0))
    dr = ImageDraw.Draw(big)
    cx = cy = sz
    r2 = rad * 2.0
    dr.ellipse([cx - r2, cy - r2, cx + r2, cy + r2], outline=(96, 238, 210, alpha), width=5)
    im = big.resize((sz, sz), Image.Resampling.LANCZOS)
    RIPPLE_CACHE[step] = im
    return im


def overlay_cursor_and_ripple_pil(frame_rgb: Image.Image, lx: float, ly: float, ripple_step: int) -> None:
    ix, iy = int(round(lx)), int(round(ly))
    if 0 <= ripple_step < 9:
        rip = get_ripple_image(ripple_step, 9)
        frame_rgb.paste(rip, (ix - 52, iy - 52), rip)
    frame_rgb.paste(CURSOR_IMG, (ix - 2, iy - 2), CURSOR_IMG)


class ScreenCapturer:
    """Zero-jitter 1920x1080 desktop region BitBlt(SRCCOPY | CAPTUREBLT) capturer."""

    def __init__(self) -> None:
        self.scr_dc = user32.GetDC(0)
        self.mem_dc = gdi32.CreateCompatibleDC(self.scr_dc)
        bmi = BITMAPINFO()
        bmi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.bmiHeader.biWidth = STAGE_W
        bmi.bmiHeader.biHeight = -STAGE_H
        bmi.bmiHeader.biPlanes = 1
        bmi.bmiHeader.biBitCount = 32
        bmi.bmiHeader.biCompression = 0
        bits = ctypes.c_void_p()
        self.dib = gdi32.CreateDIBSection(self.scr_dc, ctypes.byref(bmi), 0, ctypes.byref(bits), None, 0)
        self.old = gdi32.SelectObject(self.mem_dc, self.dib)
        self.addr = int(bits.value)
        self.byte_len = STAGE_W * STAGE_H * 4

    def grab_rgb(self) -> Image.Image:
        gdi32.BitBlt(self.mem_dc, 0, 0, STAGE_W, STAGE_H, self.scr_dc, STAGE_X, STAGE_Y, SRCCOPY | CAPTUREBLT)
        gdi32.GdiFlush()
        raw = ctypes.string_at(self.addr, self.byte_len)
        return Image.frombuffer("RGB", (STAGE_W, STAGE_H), raw, "raw", "BGRX", 0, 1).copy()

    def close(self) -> None:
        if self.mem_dc:
            gdi32.SelectObject(self.mem_dc, self.old)
            gdi32.DeleteObject(self.dib)
            gdi32.DeleteDC(self.mem_dc)
            self.mem_dc = 0
        if self.scr_dc:
            user32.ReleaseDC(0, self.scr_dc)
            self.scr_dc = 0


def redact_and_prepare_scene(src_path: pathlib.Path | None, fallback_map: pathlib.Path,
                             stamp_star_icon: pathlib.Path | None = None,
                             add_taskbar: bool = False,
                             tray_ico: pathlib.Path | None = None) -> Image.Image:
    if src_path and src_path.exists():
        im = Image.open(src_path).convert("RGB").resize((STAGE_W, STAGE_H), Image.Resampling.LANCZOS)
    else:
        im = Image.open(fallback_map).convert("RGB").resize((STAGE_W, STAGE_H), Image.Resampling.LANCZOS)

    for box in [(0, 1028, 420, 1080), (1620, 1040, 1920, 1080)]:
        patch = im.crop(box).filter(ImageFilter.GaussianBlur(16))
        im.paste(patch, (box[0], box[1]))

    if stamp_star_icon and stamp_star_icon.exists():
        icon_im = Image.open(stamp_star_icon).convert("RGBA")
        im.paste(icon_im, (1723, 960), icon_im)

    if add_taskbar:
        tb = im.crop((0, 1016, STAGE_W, 1080)).filter(ImageFilter.GaussianBlur(18))
        overlay = Image.new("RGBA", (STAGE_W, 64), (18, 23, 32, 218))
        tb_rgba = Image.alpha_composite(tb.convert("RGBA"), overlay)
        dr = ImageDraw.Draw(tb_rgba)
        dr.line([(0, 0), (STAGE_W, 0)], fill=(255, 255, 255, 34), width=1)
        dr.rounded_rectangle([1648, 12, 1692, 52], radius=8, fill=(255, 255, 255, 18))
        dr.line([(1663, 36), (1670, 28), (1677, 36)], fill=(230, 238, 248, 230), width=2)
        if tray_ico and tray_ico.exists():
            ico = Image.open(tray_ico).convert("RGBA").resize((30, 30), Image.Resampling.LANCZOS)
            tb_rgba.paste(ico, (1716, 17), ico)
        dr.rounded_rectangle([1790, 14, 1894, 50], radius=6, fill=(255, 255, 255, 10))
        dr.rectangle([1814, 24, 1870, 28], fill=(225, 234, 245, 190))
        dr.rectangle([1804, 35, 1880, 38], fill=(160, 176, 196, 140))
        im.paste(tb_rgba.convert("RGB"), (0, 1016))

    return im


STAGE_CPP = r"""
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cmath>
#include <cwchar>

static HBITMAP g_scenes[5]{};
static int g_sceneIdx = 0;
static int g_ringRadius = 0;
static int g_ringColorMode = 0;
static int g_winW = 1920;
static int g_winH = 1080;
static HWND g_backdrop = nullptr;

static void raiseStagePair(HWND hw) {
    if (g_backdrop) {
        SetWindowPos(g_backdrop, HWND_TOPMOST, 180, 120, 1920, 1080, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowPos(g_backdrop, HWND_NOTOPMOST, 180, 120, 1920, 1080, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SetWindowPos(hw, HWND_TOPMOST, 180, 120, g_winW, g_winH, SWP_SHOWWINDOW);
    SetWindowPos(hw, HWND_NOTOPMOST, 180, 120, g_winW, g_winH, SWP_SHOWWINDOW);
    InvalidateRect(g_backdrop, nullptr, FALSE);
    InvalidateRect(hw, nullptr, FALSE);
    if (g_backdrop) UpdateWindow(g_backdrop);
    UpdateWindow(hw);
}

LRESULT CALLBACK BackdropProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hw, &ps);
        RECT rc{};
        GetClientRect(hw, &rc);
        HBRUSH br = CreateSolidBrush(RGB(14, 18, 26));
        FillRect(dc, &rc, br);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(38, 48, 66));
        HGDIOBJ oldP = SelectObject(dc, pen);
        MoveToEx(dc, 1480, 0, nullptr);
        LineTo(dc, 1480, 1080);
        SelectObject(dc, oldP);
        DeleteObject(pen);
        DeleteObject(br);
        EndPaint(hw, &ps);
        return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

LRESULT CALLBACK GameProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_APP + 50) {
        int idx = static_cast<int>(wp);
        if (idx >= 0 && idx < 5 && g_scenes[idx]) g_sceneIdx = idx;
        g_ringRadius = static_cast<int>(lp & 0xFFFF);
        g_ringColorMode = static_cast<int>((lp >> 16) & 0xFFFF);
        InvalidateRect(hw, nullptr, FALSE);
        UpdateWindow(hw);
        return 0;
    }
    if (msg == WM_APP + 51) {
        g_winW = static_cast<int>(wp);
        g_winH = static_cast<int>(lp);
        raiseStagePair(hw);
        return 0;
    }
    if (msg == WM_APP + 52) {
        raiseStagePair(hw);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hw, &ps);
        RECT rc{};
        GetClientRect(hw, &rc);
        int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP buf = CreateCompatibleBitmap(hdc, cw, ch);
        HGDIOBJ oldBuf = SelectObject(mem, buf);

        if (g_scenes[g_sceneIdx]) {
            HDC sdc = CreateCompatibleDC(hdc);
            HGDIOBJ oldS = SelectObject(sdc, g_scenes[g_sceneIdx]);
            if (cw == 1920 && ch == 1080) {
                BitBlt(mem, 0, 0, 1920, 1080, sdc, 0, 0, SRCCOPY);
            } else {
                SetStretchBltMode(mem, HALFTONE);
                StretchBlt(mem, 0, 0, cw, ch, sdc, 0, 0, 1920, 1080, SRCCOPY);
            }
            SelectObject(sdc, oldS);
            DeleteDC(sdc);
        }

        if (g_ringRadius >= 24 && g_ringRadius <= 80) {
            int cx = MulDiv(968, cw, 1920);
            int cy = MulDiv(542, ch, 1920 == cw ? 1080 : ch);
            int r = MulDiv(g_ringRadius, cw, 1920);
            COLORREF c = (g_ringColorMode == 1) ? RGB(255, 226, 48) : RGB(56, 252, 118);
            HPEN pen = CreatePen(PS_SOLID, 5, c);
            HGDIOBJ oldPen = SelectObject(mem, pen);
            HGDIOBJ oldBr = SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
            Ellipse(mem, cx - r, cy - r, cx + r, cy + r);
            SelectObject(mem, oldBr);
            SelectObject(mem, oldPen);
            DeleteObject(pen);
        }

        BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBuf);
        DeleteObject(buf);
        DeleteDC(mem);
        EndPaint(hw, &ps);
        return 0;
    }
    if (msg == WM_CLOSE) {
        if (g_backdrop) DestroyWindow(g_backdrop);
        DestroyWindow(hw);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    for (int i = 0; i < 5; ++i) {
        wchar_t name[64]{};
        std::swprintf(name, 64, L"scene_%d.bmp", i);
        g_scenes[i] = static_cast<HBITMAP>(LoadImageW(nullptr, name, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION));
    }

    WNDCLASSEXW bc{sizeof(bc)};
    bc.lpfnWndProc = BackdropProc;
    bc.hInstance = hInst;
    bc.lpszClassName = L"OkApDemoBackdrop";
    RegisterClassExW(&bc);
    g_backdrop = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, bc.lpszClassName, L"",
                                 WS_POPUP | WS_VISIBLE, 180, 120, 1920, 1080, nullptr, nullptr, hInst, nullptr);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = GameProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"UnityWndClass";
    RegisterClassExW(&wc);

    HWND hw = CreateWindowExW(0, L"UnityWndClass", L"AzurPromilia", WS_POPUP | WS_VISIBLE,
                              180, 120, 1920, 1080, nullptr, nullptr, hInst, nullptr);
    raiseStagePair(hw);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
"""

GUIDE_DEMO_CPP = r"""
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

static inline BOOL WINAPI OkApDemo_SystemParametersInfoW(UINT uiAction, UINT uiParam, PVOID pvParam, UINT fWinIni) {
    if (uiAction == SPI_GETCLIENTAREAANIMATION && pvParam) {
        *static_cast<BOOL*>(pvParam) = TRUE;
        return TRUE;
    }
    return SystemParametersInfoW(uiAction, uiParam, pvParam, fWinIni);
}

#define SystemParametersInfoW OkApDemo_SystemParametersInfoW
#include "tray_guide.cpp"
#undef SystemParametersInfoW

#include "tray_panel.h"
#include "theme_config.h"

using namespace lite;

static HICON g_icon = nullptr;
static TaskSwitches g_tasks{true, true, true, false, false, true};
static TaskOptions g_opts{};
static PanelCommands g_cmds{};

static void onWakeArrived(void* ctx) {
    HWND hw = static_cast<HWND>(ctx);
    RECT anchor{180 + 1712, 120 + 1016, 180 + 1748, 120 + 1076};
    showTrayPanel(hw, {180 + 1730, 120 + 1020}, g_tasks, L"ok-ap", true, g_opts, &anchor, g_cmds);
}

LRESULT CALLBACK HostProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kPanelToggle) {
        for (const auto& t : trayTasks) {
            if (static_cast<int>(wp) == t.id) {
                bool& v = g_tasks.*t.enabled;
                v = !v;
            }
        }
        updateTrayPanel(g_tasks, L"ok-ap", true, g_opts, g_cmds);
        return 0;
    }
    if (msg == kPanelPageChanged) {
        g_cmds.page = static_cast<PanelPage>(wp);
        updateTrayPanel(g_tasks, L"ok-ap", true, g_opts, g_cmds);
        return 0;
    }
    if (msg == WM_APP + 60) {
        hideTrayPanel();
        TrayGuideTarget tgt{};
        tgt.center = {180 + 1670, 120 + 1046};
        tgt.anchor = {180 + 1648, 120 + 1018, 180 + 1692, 120 + 1072};
        tgt.inOverflow = true;
        showTrayGuide(hw, g_icon, {180 + 540, 120 + 460}, tgt, TrayGuideMode::coldLaunch, true);
        return 0;
    }
    if (msg == WM_APP + 61) {
        dismissTrayGuideCallout();
        hideTrayGuide();
        TrayGuideTarget tgt{};
        tgt.center = {180 + 1731, 120 + 1046};
        tgt.anchor = {180 + 1712, 120 + 1018, 180 + 1748, 120 + 1074};
        tgt.inOverflow = false;
        showTrayGuide(hw, g_icon, {180 + 920, 120 + 510}, tgt, TrayGuideMode::repeatWake, false, onWakeArrived, hw);
        return 0;
    }
    if (msg == WM_CLOSE) {
        hideTrayGuide();
        hideTrayPanel();
        DestroyWindow(hw);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    theme::ensureDefaults();
    g_cmds.installedComponents = ~0u;
    g_cmds.lockKeyAvailable = true;
    g_cmds.pauseKeyAvailable = true;
    g_icon = static_cast<HICON>(LoadImageW(nullptr, L"tray.ico", IMAGE_ICON, 32, 32, LR_LOADFROMFILE));
    if (!g_icon) {
        g_icon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, 0));
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = HostProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"OkApGuideDemoHost";
    RegisterClassW(&wc);
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 180, 120, 1, 1, nullptr, nullptr, hInst, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
"""


def write_utf16_ini(path: pathlib.Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    text = content.replace("\r\n", "\n").replace("\n", "\r\n")
    with open(path, "wb") as f:
        f.write(b"\xff\xfe" + text.encode("utf-16-le"))


def seed_routes_and_settings(appdata_dir: pathlib.Path, repo_root: pathlib.Path) -> None:
    ok_root = appdata_dir / "ok-ap-lite"
    (ok_root / "routes").mkdir(parents=True, exist_ok=True)
    (ok_root / "configs").mkdir(parents=True, exist_ok=True)

    def pick_valid_waypoint(area_id: int, preferred_wp: int) -> tuple[int, list[float]]:
        mp = json.loads((repo_root / "assets" / "map" / str(area_id) / "map.json").read_text(encoding="utf-8"))
        scene_id = int(mp["scene_id"])
        valid_tps = []
        for tp in mp["teleports"]:
            sp = tp.get("spawn_world_pos")
            tgt_scene = int(tp.get("target_scene_id", scene_id))
            if sp and len(sp) >= 3 and tgt_scene == scene_id:
                valid_tps.append((int(tp["id"]), [round(float(sp[0]), 3), round(float(sp[2]), 3)]))
        for wid, coords in valid_tps:
            if wid == preferred_wp:
                return wid, coords
        assert valid_tps, f"No valid same-scene teleport found in area {area_id}"
        return valid_tps[0]

    routes_spec = [
        ("01_valley_shiny_kibo", "狼嚎平原·闪光奇波巡猎", "shiny", 100000, 1000001,
         [(18.5, -14.0), (46.2, -32.5), (84.0, -18.4), (112.6, 15.2)]),
        ("02_fris_lake_crystal", "融冬湖·晶矿采集环线", "walk", 101000, 1010002,
         [(22.0, 16.5), (58.4, 41.0), (92.8, 28.5)]),
        ("03_charle_timber_run", "夏露露村·林木牧场巡回", "walk", 200000, 2000001,
         [(-16.0, 24.5), (-42.5, 52.0), (-68.0, 36.2)]),
    ]

    for key, name, rtype, area_id, pref_wp, offsets in routes_spec:
        wp_id, origin = pick_valid_waypoint(area_id, pref_wp)
        rdir = ok_root / "routes" / key
        rdir.mkdir(parents=True, exist_ok=True)
        manifest = {
            "version": 3,
            "type": rtype,
            "name": name,
            "area": area_id,
            "waypoint": wp_id,
            "origin": origin,
            "options": {},
        }
        (rdir / "route.json").write_text(json.dumps(manifest, ensure_ascii=False) + "\n", encoding="utf-8")
        prev = origin
        for idx, (dx, dz) in enumerate(offsets, start=1):
            nxt = [round(origin[0] + dx, 2), round(origin[1] + dz, 2)]
            hdr = {"start": prev, "end": nxt, "options": {}}
            p0 = [prev, False, False, "", 0]
            pmid = [[round((prev[0] + nxt[0]) * 0.5, 2), round((prev[1] + nxt[1]) * 0.5, 2)], False, False, "", 0]
            p1 = [nxt, False, False, "", 0]
            lines = "\n".join(json.dumps(row, ensure_ascii=False) for row in (hdr, p0, pmid, p1)) + "\n"
            (rdir / f"{idx:04d}.jsonl").write_text(lines, encoding="utf-8")
            prev = nxt

    plans = {
        "每日刷闪与晶矿连跑": {
            "queue": ["01_valley_shiny_kibo", "02_fris_lake_crystal"],
            "repeat": True,
        },
        "三图全资源巡回": {
            "queue": ["01_valley_shiny_kibo", "02_fris_lake_crystal", "03_charle_timber_run"],
            "repeat": False,
        },
    }
    plans_json = json.dumps(plans, ensure_ascii=False, indent=2) + "\n"
    (ok_root / "route_plans.json").write_text(plans_json, encoding="utf-8")
    (ok_root / "configs" / "route_plans.json").write_text(plans_json, encoding="utf-8")

    write_utf16_ini(ok_root / "themes" / "sakura" / "theme.ini", """
[General]
HudTheme=dark
CapsuleTheme=dark
[Capsule]
MarqueeHead=#FFAFCD
MarqueeTail=#F5C682
JobHead=#FF9EC4
JobTail=#B491FF
MarqueeSpeed=0.36
[CapsuleScene]
RunScene=clouds
ParticleCount=6
ParticleColor=#FFD7E8
[Palette.Dark]
Surface=#241320
Ink=#FFF0F6
Hover=#381E33
Edge=#6B385E
Muted=#D1A3C1
Accent=#FF7EB3
Ok=#34D399
Warn=#FBBF24
Error=#FB7185
Idle=#8C6D82
""")
    write_utf16_ini(ok_root / "themes" / "neon" / "theme.ini", """
[General]
HudTheme=dark
CapsuleTheme=dark
[Capsule]
MarqueeHead=#38F8E2
MarqueeTail=#A855F7
JobHead=#38F8E2
JobTail=#F472B6
MarqueeSpeed=0.55
[CapsuleScene]
RunScene=silk
ParticleCount=7
ParticleColor=#AFFFFF
[Palette.Dark]
Surface=#0C1122
Ink=#EFF9FF
Hover=#172446
Edge=#2B4682
Muted=#86A8D4
Accent=#22D3EE
Ok=#34D399
Warn=#F59E0B
Error=#F43F5E
Idle=#64748B
""")
    write_utf16_ini(ok_root / "themes" / "pearl" / "theme.ini", """
[General]
HudTheme=light
CapsuleTheme=light
[Capsule]
MarqueeHead=#10B981
MarqueeTail=#258BE6
[Palette.Light]
Surface=#F8FAFD
Ink=#18202C
Hover=#E6EFFB
Edge=#C5D4E8
Muted=#64748B
Accent=#258BE6
Ok=#10B981
Warn=#D97706
Error=#DC2626
Idle=#94A3B8
""")

    write_utf16_ini(ok_root / "settings.ini", """[Tasks]
Dialogs=1
Star=1
Pickup=0
Sprint=1
Minigame=0
Combat=1
[General]
StartStopKey=1
TriggerIntervalMs=25
AutoRecordGamePath=0
[StarLink]
HitFrames=1
CooldownMs=220
[Collection]
FilterNames=1
Mining=1
Logging=1
Pickup=1
[Route]
Repeat=1
Queue=01_valley_shiny_kibo\\n02_fris_lake_crystal
""")


def prepare_stage(repo_root: pathlib.Path) -> pathlib.Path:
    stage = repo_root / "build" / "demo_stage"
    if stage.exists():
        shutil.rmtree(stage, ignore_errors=True)
    app_dir = stage / "app"
    appdata_dir = stage / "appdata"
    game_dir = stage / "game"
    app_dir.mkdir(parents=True, exist_ok=True)
    appdata_dir.mkdir(parents=True, exist_ok=True)
    game_dir.mkdir(parents=True, exist_ok=True)

    full_zip = repo_root / "build" / "distributions" / "ok-ap-lite-dev-full-windows-x64.zip"
    assert full_zip.exists(), f"Missing full distribution ZIP: {full_zip}"
    with zipfile.ZipFile(full_zip) as zf:
        zf.extractall(app_dir)

    seed_routes_and_settings(appdata_dir, repo_root)

    shots_env = os.environ.get("OKAP_DEMO_SCREENSHOTS")
    shots_root = pathlib.Path(shots_env) if shots_env else (pathlib.Path.home() / "Pictures" / "Screenshots")
    local_shots = (
        sorted(shots_root.glob("*.png"), key=lambda p: p.stat().st_mtime, reverse=True)
        if shots_root.is_dir() else []
    )
    pick_shot = lambda i: local_shots[i % len(local_shots)] if local_shots else None
    candidates = [
        (pick_shot(0), repo_root / "assets/map/100000/reference.jpg", True, False),
        (pick_shot(1), repo_root / "assets/map/101000/reference.jpg", False, False),
        (pick_shot(2), repo_root / "assets/map/200000/reference.jpg", False, False),
        (pick_shot(3), repo_root / "assets/map/701001/reference.jpg", False, False),
        (pick_shot(2), repo_root / "assets/map/100000/reference.jpg", False, True),
    ]
    star_tpl = repo_root / "assets" / "templates" / "star_link_icon.png"
    tray_ico = repo_root / "assets" / "tray.ico"
    shutil.copy2(tray_ico, stage / "tray.ico")
    for idx, (src_p, fb_p, want_star, want_tb) in enumerate(candidates):
        im = redact_and_prepare_scene(
            src_p if src_p.exists() else None,
            fb_p,
            stamp_star_icon=star_tpl if want_star else None,
            add_taskbar=want_tb,
            tray_ico=tray_ico,
        )
        im.save(game_dir / f"scene_{idx}.bmp", format="BMP")

    zig = repo_root / ".venv" / "Lib" / "site-packages" / "ziglang" / "zig.exe"
    assert zig.exists(), f"Missing zig compiler at {zig}"

    stage_cpp = stage / "stage_game.cpp"
    stage_cpp.write_text(STAGE_CPP, encoding="utf-8")
    subprocess.run(
        [str(zig), "c++", "-target", "x86_64-windows-gnu", "-std=c++17", "-O2", "-municode",
         "-Wl,--subsystem,windows", str(stage_cpp), "-luser32", "-lgdi32",
         "-o", str(game_dir / "AzurPromilia.exe")],
        check=True,
    )

    guide_cpp = stage / "guide_demo.cpp"
    guide_cpp.write_text(GUIDE_DEMO_CPP, encoding="utf-8")
    manifest = (repo_root / "build" / "include" / "runtime_sources.txt").read_text(encoding="ascii").splitlines()
    obj_dir = repo_root / "build" / "obj"
    needed_objs: list[str] = []
    for rel in manifest:
        if not rel or rel.startswith("jenga/vision/") or rel in ("src/main.cpp", "src/base/runtime.cpp",
                                                                 "src/tray_guide.cpp",
                                                                 "src/daily/vision_plugin.cpp",
                                                                 "src/daily/uid_plugin.cpp"):
            continue
        short = rel.replace("/", "_") + ".obj"
        cand = obj_dir / short
        if cand.exists():
            needed_objs.append(str(cand))

    subprocess.run(
        [str(zig), "c++", "-target", "x86_64-windows-gnu", "-std=c++17", "-Oz",
         "-ffunction-sections", "-fdata-sections", "-DUNICODE", "-D_UNICODE", "-DOKAP_RUNTIME_LIBRARY",
         f"-I{repo_root / 'src'}", f"-I{repo_root / 'build' / 'include'}",
         "-municode", "-Wl,--subsystem,windows", "-Wl,--gc-sections", "-static",
         str(guide_cpp), *needed_objs,
         "-luser32", "-lgdi32", "-limm32", "-lshell32", "-lole32", "-luuid", "-lwinhttp", "-ladvapi32",
         "-o", str(stage / "tray_guide_demo.exe")],
        cwd=str(repo_root / "build"),
        check=True,
    )
    return stage


def find_window_by_class_and_pid(cls_name: str, pid: int | None = None, visible_only: bool = True) -> int:
    found = 0

    def _cb(hw: int, _: int) -> bool:
        nonlocal found
        if visible_only and not user32.IsWindowVisible(hw):
            return True
        buf = ctypes.create_unicode_buffer(128)
        user32.GetClassNameW(hw, buf, 128)
        if buf.value == cls_name:
            if pid is not None:
                wpid = wintypes.DWORD()
                user32.GetWindowThreadProcessId(hw, ctypes.byref(wpid))
                if wpid.value != pid:
                    return True
            found = hw
            return False
        return True

    user32.EnumWindows(WNDENUMPROC(_cb), 0)
    return found


def find_control_anywhere(ctrl_id: int, owner_pid: int | None = None) -> int:
    result = 0

    def _enum_top(top_hw: int, _: int) -> bool:
        nonlocal result
        if not user32.IsWindowVisible(top_hw):
            return True
        if owner_pid is not None:
            wpid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(top_hw, ctypes.byref(wpid))
            if wpid.value != owner_pid:
                return True
        direct = user32.GetDlgItem(top_hw, ctrl_id)
        if direct and user32.IsWindowVisible(direct):
            result = direct
            return False

        def _enum_child(ch: int, __: int) -> bool:
            nonlocal result
            if user32.IsWindowVisible(ch) and user32.GetDlgCtrlID(ch) == ctrl_id:
                result = ch
                return False
            return True

        user32.EnumChildWindows(top_hw, WNDENUMPROC(_enum_child), 0)
        return result == 0

    user32.EnumWindows(WNDENUMPROC(_enum_top), 0)
    return result


def hwnd_center_local(hw: int) -> tuple[float, float] | None:
    if not hw or not user32.IsWindow(hw):
        return None
    rc = RECT()
    if not user32.GetWindowRect(hw, ctypes.byref(rc)):
        return None
    cx = (rc.left + rc.right) * 0.5 - STAGE_X
    cy = (rc.top + rc.bottom) * 0.5 - STAGE_Y
    return (max(8.0, min(STAGE_W - 8.0, cx)), max(8.0, min(STAGE_H - 8.0, cy)))


def rm_hit_local(rm_hwnd: int, hit_id: int) -> tuple[float, float] | None:
    packed = user32.SendMessageW(rm_hwnd, WM_RM_QUERY_HIT, hit_id, 0)
    if not packed:
        return None
    cx = packed & 0xFFFF
    cy = (packed >> 16) & 0xFFFF
    rc = RECT()
    if not user32.GetWindowRect(rm_hwnd, ctypes.byref(rc)):
        return None
    return (float(rc.left + cx - STAGE_X), float(rc.top + cy - STAGE_Y))


def click_rm_hit(rec: "GifRecorder", rm_hwnd: int, hit_id: int,
                 move_s: float = 0.25, hold_s: float = 0.48) -> bool:
    pt = rm_hit_local(rm_hwnd, hit_id)
    if not pt:
        return False
    rec.move_to(pt[0], pt[1], duration=move_s, move_os=True)
    rc = RECT()
    user32.GetWindowRect(rm_hwnd, ctypes.byref(rc))
    cx = int(round(STAGE_X + pt[0] - rc.left))
    cy = int(round(STAGE_Y + pt[1] - rc.top))
    lp = makelparam(cx, cy)
    user32.SendMessageW(rm_hwnd, WM_MOUSEMOVE, 0, lp)
    rec.mark_click()
    user32.SendMessageW(rm_hwnd, WM_LBUTTONDOWN, 1, lp)
    user32.SendMessageW(rm_hwnd, WM_LBUTTONUP, 0, lp)
    rec.wait(hold_s, move_os=True)
    return True


class GifRecorder:
    def __init__(self, ffmpeg_exe: str, cap: ScreenCapturer, out_gif: pathlib.Path, tmp_dir: pathlib.Path) -> None:
        self.ffmpeg_exe = ffmpeg_exe
        self.cap = cap
        self.out_gif = out_gif
        self.raw_mkv = tmp_dir / f"_tmp_{out_gif.stem}.mkv"
        self.raw_mkv.unlink(missing_ok=True)
        self.ff = subprocess.Popen(
            [
                ffmpeg_exe, "-y",
                "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{STAGE_W}x{STAGE_H}",
                "-r", str(GIF_FPS), "-i", "-",
                "-vf", f"scale={GIF_W}:{GIF_H}:flags=lanczos",
                "-c:v", "libx264rgb", "-qp", "0", "-preset", "ultrafast",
                "-loglevel", "error",
                str(self.raw_mkv),
            ],
            stdin=subprocess.PIPE,
        )
        self.dt = 1.0 / GIF_FPS
        self.t0 = time.perf_counter()
        self.frame_idx = 0
        self.last_click_frame = -999
        self.cur_x = 420.0
        self.cur_y = 320.0
        self.show_cursor = True

    def set_cursor(self, lx: float, ly: float, move_os: bool = True) -> None:
        self.cur_x, self.cur_y = float(lx), float(ly)
        if move_os:
            user32.SetCursorPos(int(round(STAGE_X + lx)), int(round(STAGE_Y + ly)))

    def mark_click(self) -> None:
        self.last_click_frame = self.frame_idx

    def step_frames(self, count: int, move_os: bool = False, per_frame=None) -> None:
        assert self.ff.stdin is not None
        for i in range(max(1, count)):
            if per_frame is not None:
                per_frame(i, count)
            if move_os:
                user32.SetCursorPos(int(round(STAGE_X + self.cur_x)), int(round(STAGE_Y + self.cur_y)))
            target_t = self.t0 + (self.frame_idx + 1) * self.dt
            now = time.perf_counter()
            if target_t > now:
                time.sleep(target_t - now)
            frame_rgb = self.cap.grab_rgb()
            if self.show_cursor:
                rstep = (self.frame_idx - self.last_click_frame) if 0 <= (self.frame_idx - self.last_click_frame) < 9 else -1
                overlay_cursor_and_ripple_pil(frame_rgb, self.cur_x, self.cur_y, rstep)
            self.ff.stdin.write(frame_rgb.tobytes())
            self.frame_idx += 1

    def wait(self, seconds: float, move_os: bool = False, per_frame=None) -> None:
        self.step_frames(max(1, int(round(seconds * GIF_FPS))), move_os=move_os, per_frame=per_frame)

    def move_to(self, lx: float, ly: float, duration: float = 0.30, move_os: bool = True) -> None:
        n = max(1, int(round(duration * GIF_FPS)))
        sx, sy = self.cur_x, self.cur_y
        tx, ty = float(lx), float(ly)

        def _interp(i: int, total: int) -> None:
            u = ease_cubic((i + 1) / total)
            self.cur_x = sx + (tx - sx) * u
            self.cur_y = sy + (ty - sy) * u

        self.step_frames(n, move_os=move_os, per_frame=_interp)

    def move_and_click_ctrl(self, ctrl_id: int, pid: int | None = None,
                            move_s: float = 0.28, hold_s: float = 0.42,
                            use_bm_click: bool = True) -> int:
        hw = 0
        for _ in range(15):
            hw = find_control_anywhere(ctrl_id, pid)
            if hw:
                break
            time.sleep(0.03)
        assert hw, f"Control ID {ctrl_id} not found"
        pt = hwnd_center_local(hw)
        assert pt is not None
        self.move_to(pt[0], pt[1], duration=move_s, move_os=True)
        self.mark_click()
        if use_bm_click:
            user32.PostMessageW(hw, BM_CLICK, 0, 0)
        else:
            send_mouse_click(int(round(STAGE_X + pt[0])), int(round(STAGE_Y + pt[1])))
        self.wait(hold_s, move_os=True)
        return hw

    def move_to_ctrl(self, ctrl_id: int, pid: int | None = None,
                     move_s: float = 0.26, hold_s: float = 0.36) -> int:
        hw = 0
        for _ in range(15):
            hw = find_control_anywhere(ctrl_id, pid)
            if hw:
                break
            time.sleep(0.03)
        assert hw, f"Control ID {ctrl_id} not found for hover"
        pt = hwnd_center_local(hw)
        assert pt is not None
        self.move_to(pt[0], pt[1], duration=move_s, move_os=True)
        user32.PostMessageW(hw, WM_MOUSEMOVE, 0, makelparam(10, 10))
        self.wait(hold_s, move_os=True)
        return hw

    def finish(self) -> None:
        assert self.ff.stdin is not None
        self.ff.stdin.close()
        self.ff.wait(timeout=45)
        assert self.ff.returncode == 0, f"Lossless capture failed for {self.out_gif.name}"
        self.out_gif.parent.mkdir(parents=True, exist_ok=True)
        vf = (
            "split[s0][s1];"
            "[s0]palettegen=max_colors=256:stats_mode=full:reserve_transparent=0[p];"
            "[s1][p]paletteuse=dither=bayer:bayer_scale=5:diff_mode=rectangle"
        )
        subprocess.run(
            [self.ffmpeg_exe, "-y", "-i", str(self.raw_mkv), "-vf", vf, "-loop", "0",
             "-loglevel", "error", str(self.out_gif)],
            check=True,
        )
        self.raw_mkv.unlink(missing_ok=True)
        print(
            f"  [GIF] {self.out_gif.name}: {self.out_gif.stat().st_size / 1024:.1f} KiB "
            f"({self.frame_idx} frames, {self.frame_idx / GIF_FPS:.2f}s, {GIF_W}x{GIF_H} @ {GIF_FPS}fps)",
            flush=True,
        )


class DemoRuntime:
    def __init__(self, stage: pathlib.Path) -> None:
        self.stage = stage
        self.game_proc: subprocess.Popen | None = None
        self.tray_proc: subprocess.Popen | None = None
        self.game_hwnd = 0
        self.host_hwnd = 0
        self.host_pid = 0

    def start_game(self) -> None:
        self.game_proc = subprocess.Popen(
            [str(self.stage / "game" / "AzurPromilia.exe")],
            cwd=str(self.stage / "game"),
        )
        for _ in range(50):
            time.sleep(0.05)
            hw = find_window_by_class_and_pid("UnityWndClass", self.game_proc.pid)
            if hw:
                self.game_hwnd = hw
                break
        assert self.game_hwnd, "Failed to launch stage AzurPromilia.exe"
        self.activate_stage_foreground()
        time.sleep(0.25)

    def start_tray(self) -> None:
        env = os.environ.copy()
        env["LOCALAPPDATA"] = str(self.stage / "appdata")
        env["OKAP_SKIP_TRAY_PRUNE"] = "1"
        self.tray_proc = subprocess.Popen(
            [str(self.stage / "app" / "ok-ap-tray.exe")],
            cwd=str(self.stage / "app"),
            env=env,
        )
        time.sleep(0.9)
        for _ in range(50):
            hw = user32.FindWindowW("OkApLiteOverlay", None)
            if hw:
                self.host_hwnd = hw
                wpid = wintypes.DWORD()
                user32.GetWindowThreadProcessId(hw, ctypes.byref(wpid))
                self.host_pid = wpid.value
                break
            time.sleep(0.08)
        assert self.host_hwnd, "Failed to locate OkApLiteOverlay host window"
        self.activate_stage_foreground()
        time.sleep(0.6)

    def set_scene(self, idx: int, ring_r: int = 0, ring_color: int = 0) -> None:
        user32.SendMessageW(self.game_hwnd, WM_STAGE_SET_SCENE, idx, (ring_color << 16) | (ring_r & 0xFFFF))

    def set_game_size(self, w: int, h: int) -> None:
        user32.SendMessageW(self.game_hwnd, WM_STAGE_SET_SIZE, w, h)

    def activate_stage_foreground(self, click_x: int = 380, click_y: int = 320) -> None:
        user32.SendMessageW(self.game_hwnd, WM_STAGE_RAISE, 0, 0)
        send_mouse_click(STAGE_X + click_x, STAGE_Y + click_y)
        user32.SetForegroundWindow(self.game_hwnd)
        time.sleep(0.10)

    def stop(self) -> None:
        send_vk(VK_F9, False)
        rm = user32.FindWindowW("OkApRouteManager", None)
        if rm:
            user32.PostMessageW(rm, WM_CLOSE, 0, 0)
        if self.host_hwnd and user32.IsWindow(self.host_hwnd):
            user32.PostMessageW(self.host_hwnd, K_PANEL_EXIT, 0, 0)
        for p in (self.tray_proc, self.game_proc):
            if p is not None:
                if p is self.game_proc and self.game_hwnd:
                    user32.PostMessageW(self.game_hwnd, WM_CLOSE, 0, 0)
                try:
                    p.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    p.kill()
        for _ in range(10):
            hw = user32.FindWindowW("OkApLiteOverlay", None)
            if not hw:
                break
            user32.PostMessageW(hw, K_PANEL_EXIT, 0, 0)
            time.sleep(0.1)
        self._cleanup_stage_tray_registry()

    def _cleanup_stage_tray_registry(self) -> None:
        import winreg
        stage_exe = os.path.normcase(os.path.abspath(str(self.stage / "app" / "ok-ap-tray.exe")))
        root_path = r"Control Panel\NotifyIconSettings"
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, root_path, 0, winreg.KEY_READ | winreg.KEY_WRITE) as root:
                names = []
                idx = 0
                while True:
                    try:
                        names.append(winreg.EnumKey(root, idx))
                        idx += 1
                    except OSError:
                        break
                for name in names:
                    try:
                        with winreg.OpenKey(root, name, 0, winreg.KEY_QUERY_VALUE) as sub:
                            exe_path, _ = winreg.QueryValueEx(sub, "ExecutablePath")
                    except OSError:
                        continue
                    if isinstance(exe_path, str) and os.path.normcase(os.path.abspath(exe_path)) == stage_exe:
                        try:
                            winreg.DeleteKey(root, name)
                        except OSError:
                            pass
        except OSError:
            pass


def record_hud_radial_reticle(rt: DemoRuntime, cap: ScreenCapturer, ffmpeg_exe: str,
                              gifs_dir: pathlib.Path, stage: pathlib.Path) -> None:
    rt.set_game_size(STAGE_W, STAGE_H)
    rt.set_scene(0, 0, 0)
    rt.activate_stage_foreground(360, 340)
    for _ in range(30):
        if find_window_by_class_and_pid("OkApGameHud", rt.host_pid):
            break
        time.sleep(0.08)

    rec = GifRecorder(ffmpeg_exe, cap, gifs_dir / "hud-radial-reticle.gif", stage)
    rec.set_cursor(320, 300)
    rec.wait(0.45)

    def _green_ring(i: int, total: int) -> None:
        r = int(round(48 - (48 - 35) * (i / max(1, total - 1))))
        rt.set_scene(0, r, 0)

    rec.step_frames(15, per_frame=_green_ring)
    rt.set_scene(0, 0, 0)
    rec.wait(0.45)

    def _gold_ring(i: int, total: int) -> None:
        r = int(round(46 - (46 - 34) * (i / max(1, total - 1))))
        rt.set_scene(0, r, 1)

    rec.step_frames(14, per_frame=_gold_ring)
    rt.set_scene(0, 0, 0)
    rec.wait(0.40)

    cx, cy = 1040.0, 520.0
    rec.move_to(cx, cy, duration=0.28, move_os=True)
    user32.SetForegroundWindow(rt.game_hwnd)
    user32.SetCursorPos(int(STAGE_X + cx), int(STAGE_Y + cy))
    send_vk(VK_F9, True)
    try:
        rec.wait(0.34, move_os=True)
        for sx, sy, hold in [
            (cx + 108, cy - 62, 0.28),
            (cx + 108, cy + 64, 0.34),
            (cx,       cy + 122, 0.28),
            (cx - 108, cy + 64, 0.28),
            (cx + 108, cy + 64, 0.34),
        ]:
            rec.move_to(sx, sy, duration=0.20, move_os=True)
            rec.wait(hold, move_os=True)
    finally:
        send_vk(VK_F9, False)
    rec.mark_click()
    rec.wait(0.55, move_os=True)

    rt.set_game_size(1480, 1080)
    send_mouse_click(STAGE_X + 300, STAGE_Y + 300)
    rec.move_to(220, 180, duration=0.26, move_os=True)
    rec.wait(1.10)

    rt.set_game_size(STAGE_W, STAGE_H)
    send_mouse_click(STAGE_X + 300, STAGE_Y + 300)
    rec.wait(0.70)
    rec.finish()


def record_rotary_themes_regex(rt: DemoRuntime, cap: ScreenCapturer, ffmpeg_exe: str,
                               gifs_dir: pathlib.Path, stage: pathlib.Path) -> None:
    rt.set_game_size(STAGE_W, STAGE_H)
    rt.set_scene(1, 0, 0)
    rt.activate_stage_foreground(360, 340)
    time.sleep(0.3)

    rec = GifRecorder(ffmpeg_exe, cap, gifs_dir / "rotary-themes-regex.gif", stage)
    rec.set_cursor(160, 200)
    rec.wait(0.35)

    user32.PostMessageW(rt.host_hwnd, K_PANEL_OVERLAY, 1, 0)
    rec.wait(0.45)

    for _ in range(3):
        if find_control_anywhere(827, rt.host_pid):
            break
        rec.move_and_click_ctrl(701, rt.host_pid, move_s=0.24, hold_s=0.38)

    rec.move_and_click_ctrl(827, rt.host_pid, move_s=0.26, hold_s=0.32)

    for choice_id, hold_t in [
        (1501, 0.62),
        (1502, 0.62),
        (1503, 0.55),
        (1500, 0.42),
    ]:
        if not find_control_anywhere(choice_id, rt.host_pid):
            rec.move_and_click_ctrl(396, rt.host_pid, move_s=0.20, hold_s=0.22)
        rec.move_and_click_ctrl(choice_id, rt.host_pid, move_s=0.22, hold_s=hold_t)

    for _ in range(3):
        if find_control_anywhere(103, rt.host_pid):
            break
        rec.move_and_click_ctrl(701, rt.host_pid, move_s=0.24, hold_s=0.32)

    if find_control_anywhere(603, rt.host_pid):
        rec.move_and_click_ctrl(603, rt.host_pid, move_s=0.24, hold_s=0.35)
    if not find_control_anywhere(353, rt.host_pid):
        p_hw = rec.move_to_ctrl(103, rt.host_pid, move_s=0.22, hold_s=0.15)
        user32.SendMessageW(p_hw, WM_KEYDOWN, VK_RIGHT, 0)
        rec.wait(0.35)

    if find_control_anywhere(353, rt.host_pid):
        rec.move_and_click_ctrl(353, rt.host_pid, move_s=0.26, hold_s=0.32)
        edit_hw = find_control_anywhere(2198, rt.host_pid)
        if edit_hw:
            user32.SetWindowTextW(edit_hw, "^普通矿石[")
            rec.wait(0.30)
            user32.SendMessageW(edit_hw, WM_KEYDOWN, VK_RETURN, 0)
            user32.SendMessageW(edit_hw, WM_KEYUP, VK_RETURN, 0)
            rec.mark_click()
            rec.wait(0.95)

            edit_hw = find_control_anywhere(2198, rt.host_pid)
            if edit_hw:
                user32.SetWindowTextW(edit_hw, "^普通矿石$\r\n发光蘑菇")
                rec.wait(0.35)
                user32.SendMessageW(edit_hw, WM_KEYDOWN, VK_RETURN, 0)
                user32.SendMessageW(edit_hw, WM_KEYUP, VK_RETURN, 0)
                rec.mark_click()
                rec.wait(0.60)

    if find_control_anywhere(405, rt.host_pid):
        rec.move_and_click_ctrl(405, rt.host_pid, move_s=0.28, hold_s=0.50)
    else:
        user32.PostMessageW(rt.host_hwnd, K_PANEL_OVERLAY, 1, 0)
        rec.wait(0.50)

    rec.finish()


def record_tray_comet_wakeup(rt: DemoRuntime, cap: ScreenCapturer, ffmpeg_exe: str,
                             gifs_dir: pathlib.Path, stage: pathlib.Path) -> None:
    if rt.host_hwnd and user32.IsWindow(rt.host_hwnd):
        user32.PostMessageW(rt.host_hwnd, K_PANEL_OVERLAY, 0, 0)
        time.sleep(0.15)
    rt.set_game_size(STAGE_W, STAGE_H)
    rt.set_scene(4, 0, 0)
    rt.activate_stage_foreground(540, 460)

    env = os.environ.copy()
    env["LOCALAPPDATA"] = str(stage / "appdata")
    guide_proc = subprocess.Popen([str(stage / "tray_guide_demo.exe")], cwd=str(stage), env=env)
    guide_hwnd = 0
    for _ in range(40):
        time.sleep(0.05)
        guide_hwnd = user32.FindWindowW("OkApGuideDemoHost", None)
        if guide_hwnd:
            break
    assert guide_hwnd, "Failed to start tray_guide_demo.exe"

    try:
        rec = GifRecorder(ffmpeg_exe, cap, gifs_dir / "tray-comet-wakeup.gif", stage)
        rec.set_cursor(540, 460)
        rec.wait(0.25)

        rec.mark_click()
        user32.PostMessageW(guide_hwnd, WM_GUIDE_COLD, 0, 0)
        rec.wait(2.40)

        rec.move_to(920, 510, duration=0.26, move_os=True)
        rec.mark_click()
        user32.PostMessageW(guide_hwnd, WM_GUIDE_WAKE, 0, 0)
        rec.wait(1.05)

        if find_control_anywhere(104, guide_proc.pid):
            rec.move_and_click_ctrl(104, guide_proc.pid, move_s=0.28, hold_s=0.40)
        if find_control_anywhere(701, guide_proc.pid):
            rec.move_and_click_ctrl(701, guide_proc.pid, move_s=0.25, hold_s=0.50)

        rec.finish()
    finally:
        user32.PostMessageW(guide_hwnd, WM_CLOSE, 0, 0)
        try:
            guide_proc.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            guide_proc.kill()
        if rt.host_hwnd and user32.IsWindow(rt.host_hwnd):
            user32.PostMessageW(rt.host_hwnd, K_PANEL_OVERLAY, 0, 0)
            time.sleep(0.2)


def record_components_routes_daily(rt: DemoRuntime, cap: ScreenCapturer, ffmpeg_exe: str,
                                   gifs_dir: pathlib.Path, stage: pathlib.Path) -> None:
    rt.set_game_size(STAGE_W, STAGE_H)
    rt.set_scene(3, 0, 0)
    rt.activate_stage_foreground(360, 340)
    time.sleep(0.25)

    if not find_window_by_class_and_pid("OkApGameHud", rt.host_pid):
        user32.PostMessageW(rt.host_hwnd, K_PANEL_OVERLAY, 0, 0)
        time.sleep(0.2)
    user32.PostMessageW(rt.host_hwnd, K_PANEL_OVERLAY, 1, 0)
    time.sleep(0.3)

    rec = GifRecorder(ffmpeg_exe, cap, gifs_dir / "components-routes-daily.gif", stage)
    rec.set_cursor(180, 200)
    rec.wait(0.25)

    # 1. Manage -> 功能组件 (830): inspect installed .okpkg packs + click pack submenu
    for _ in range(3):
        if find_control_anywhere(830, rt.host_pid):
            break
        rec.move_and_click_ctrl(701, rt.host_pid, move_s=0.20, hold_s=0.28)

    rec.move_and_click_ctrl(830, rt.host_pid, move_s=0.24, hold_s=0.40)
    for pack_row in (2500, 2507):
        if find_control_anywhere(pack_row, rt.host_pid):
            rec.move_to_ctrl(pack_row, rt.host_pid, move_s=0.18, hold_s=0.25)
    if find_control_anywhere(2507, rt.host_pid):
        rec.move_and_click_ctrl(2507, rt.host_pid, move_s=0.14, hold_s=0.42)

    # 2. Open compact custom-drawn Route Manager (835)
    rec.move_and_click_ctrl(835, rt.host_pid, move_s=0.24, hold_s=0.35)
    rm = 0
    for _ in range(25):
        rm = user32.FindWindowW("OkApRouteManager", None)
        if rm and user32.IsWindowVisible(rm):
            break
        time.sleep(0.05)
    assert rm, "OkApRouteManager did not open"

    # Pin compact Route Manager (984x736 px at 192 DPI) right beside the flyout over gameplay
    rc_rm = RECT()
    user32.GetWindowRect(rm, ctypes.byref(rc_rm))
    rm_w = rc_rm.right - rc_rm.left
    rm_h = rc_rm.bottom - rc_rm.top
    user32.SetWindowPos(rm, HWND_TOPMOST.value, STAGE_X + 860, STAGE_Y + 148, rm_w, rm_h, SWP_SHOWWINDOW)
    rec.wait(0.55)

    # 3. Open custom-drawn themed Route Dropdown (201) -> switch routes
    click_rm_hit(rec, rm, 201, move_s=0.26, hold_s=0.50)
    click_rm_hit(rec, rm, 9001, move_s=0.18, hold_s=0.48)
    click_rm_hit(rec, rm, 201, move_s=0.18, hold_s=0.38)
    click_rm_hit(rec, rm, 9000, move_s=0.18, hold_s=0.45)

    # 4. Switch segmented header tab to 运行队列 (102), open saved plan dropdown (301) & load 3-map plan (302)
    click_rm_hit(rec, rm, 102, move_s=0.24, hold_s=0.45)
    click_rm_hit(rec, rm, 301, move_s=0.22, hold_s=0.42)
    click_rm_hit(rec, rm, 9001, move_s=0.18, hold_s=0.35)
    click_rm_hit(rec, rm, 302, move_s=0.20, hold_s=0.52)

    # Reorder 3rd queued route upward via inline [↑] pill (6502) & toggle repeat switch (309)
    click_rm_hit(rec, rm, 6502, move_s=0.22, hold_s=0.48)
    click_rm_hit(rec, rm, 309, move_s=0.22, hold_s=0.45)

    # 5. Live Theme Sync Finale: switch theme in flyout (827 -> 396 -> 1502 Neon -> 1501 Sakura -> 1500 Default)
    # while Route Manager stays open beside it so both surfaces hot-swap palettes in unison!
    if find_control_anywhere(827, rt.host_pid):
        rec.move_and_click_ctrl(827, rt.host_pid, move_s=0.26, hold_s=0.28)
        for cid, hold in [(1502, 0.78), (1501, 0.78), (1500, 0.48)]:
            if not find_control_anywhere(cid, rt.host_pid):
                rec.move_and_click_ctrl(396, rt.host_pid, move_s=0.18, hold_s=0.20)
            rec.move_and_click_ctrl(cid, rt.host_pid, move_s=0.20, hold_s=hold)

    user32.PostMessageW(rm, WM_CLOSE, 0, 0)
    rec.wait(0.25)
    rec.finish()


def main() -> None:
    parser = argparse.ArgumentParser(description="Record real native Win32 GIFs for ok-ap-lite docs.")
    parser.add_argument(
        "--only",
        default="all",
        choices=[
            "all",
            "hud-radial-reticle",
            "rotary-themes-regex",
            "tray-comet-wakeup",
            "components-routes-daily",
        ],
    )
    args = parser.parse_args()

    repo_root = pathlib.Path(__file__).resolve().parent.parent
    ffmpeg_exe = shutil.which("ffmpeg")
    assert ffmpeg_exe, "ffmpeg not found in PATH"
    gifs_dir = repo_root / "docs" / "gifs"
    gifs_dir.mkdir(parents=True, exist_ok=True)

    print(f"[1/3] Preparing isolated demo stage (target={args.only})...", flush=True)
    stage = prepare_stage(repo_root)
    cap = ScreenCapturer()
    rt = DemoRuntime(stage)
    try:
        print("[2/3] Launching stage AzurPromilia.exe & isolated ok-ap-tray.exe...", flush=True)
        rt.start_game()
        rt.start_tray()

        if args.only in ("all", "hud-radial-reticle"):
            record_hud_radial_reticle(rt, cap, ffmpeg_exe, gifs_dir, stage)
        if args.only in ("all", "rotary-themes-regex"):
            record_rotary_themes_regex(rt, cap, ffmpeg_exe, gifs_dir, stage)
        if args.only in ("all", "tray-comet-wakeup"):
            record_tray_comet_wakeup(rt, cap, ffmpeg_exe, gifs_dir, stage)
        if args.only in ("all", "components-routes-daily"):
            record_components_routes_daily(rt, cap, ffmpeg_exe, gifs_dir, stage)

        print("[3/3] ALL_OKAP_GIFS_RECORDED_OK", flush=True)
    finally:
        rt.stop()
        cap.close()
        shutil.rmtree(stage, ignore_errors=True)


if __name__ == "__main__":
    main()
