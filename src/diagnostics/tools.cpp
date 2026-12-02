#include "tools.h"
#include "../collection/ocr_fix.h"
#include "capture.h"
#include "local_files.h"
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace lite::diagnostics {
namespace {
using daily::Action;
using daily::Status;
using daily::Tick;
bool login(daily::Frame& frame) {
    return frame.find("account_switch").has_value() || frame.find("login_in").has_value() ||
           frame.find("login_out", {}, daily::Filter::inverseWhite).has_value();
}
const char* reason(TreasureBandReason value) {
    switch (value) {
    case TreasureBandReason::matched:
        return "treasure_band";
    case TreasureBandReason::area:
        return "rej_area";
    case TreasureBandReason::tooWide:
        return "rej_too_wide";
    case TreasureBandReason::tooShort:
        return "rej_too_short";
    case TreasureBandReason::notVertical:
        return "rej_not_vertical";
    case TreasureBandReason::onEdge:
        return "rej_on_edge";
    }
    return "region";
}
bool sameBand(const ScreenshotBox& a, const ScreenshotBox& b) {
    return a.feature == b.feature && a.rect.x == b.rect.x && a.rect.y == b.rect.y && a.rect.w == b.rect.w &&
           a.rect.h == b.rect.h;
}
} // namespace
struct Run::State {
    std::filesystem::path folder, saved;
    Tool tool = Tool::screenshot;
    Options options;
    std::uint64_t start{}, next{};
    bool initialized = false, finished = false, failed = false, pending = false, ack = false;
    bool navStarted = false;
    unsigned hits{};
    TreasureBandDetector detector;
    std::vector<ScreenshotBox> boxes;
    std::wstring info;
    explicit State(std::filesystem::path p) : folder(std::move(p)) {}
    bool shot(daily::Frame& f, const wchar_t* kind) {
        if (folder.empty())
            return false;
        SYSTEMTIME time{};
        GetLocalTime(&time);
        wchar_t name[64]{};
        std::swprintf(name, 64, L"%ls_%04u%02u%02u_%02u%02u%02u", kind, time.wYear, time.wMonth, time.wDay,
                      time.wHour, time.wMinute, time.wSecond);
        const auto id = files::uniqueId();
        if (id.empty())
            return false;
        const auto path =
            folder / (std::wstring(name) + L"_" + files::fromUtf8(id.substr(0, 8)) + L"_original.png");
        const bool redactAccount = login(f);
        if (!f.pixels().snapshotPhysical([&](const Image& img) {
                return saveGamePng(path,img,redactAccount || f.maskSnapshotLogin(img),
                                   physicalScreenshotBoxes(boxes,img.rect.w,img.rect.h));
            }))
            return false;
        saved = path;
        return true;
    }
    Tick end(bool good, const wchar_t* text) {
        finished = true;
        failed = !good;
        info = text;
        return {good ? Status::done : Status::failed, {}, 0, info.c_str()};
    }
    Tick run(daily::Frame& f, daily::Navigation& nav, std::uint64_t now) {
        if (!initialized)
            return end(false, L"调试任务未启动");
        if (finished)
            return {failed ? Status::failed : Status::done, {}, 0, info.c_str()};
        if (now < next)
            return {Status::running, {}, static_cast<unsigned>(next - now), info.c_str()};
        if (tool == Tool::screenshot) {
            if (!shot(f, L"test_shot"))
                return end(false, L"截图保存失败");
            return end(true, L"调试截图已保存");
        }
        if (tool == Tool::navigation) {
            if (!navStarted) {
                nav.reset();
                navStarted = true;
            }
            auto tick = nav.go(f, options.target, now, options.timeoutMs, options.settleMs);
            info = tick.detail;
            tick.detail = info.c_str();
            if (tick.status != Status::running) {
                finished = true;
                failed = tick.status == Status::failed;
            }
            return tick;
        }
        if (tool == Tool::interaction) {
            if (ack)
                return end(true, L"账号切换控件已点击");
            pending = false;
            if (now - start >= 10000)
                return end(false, L"未能在十秒内完成账号切换控件点击");
            std::optional<Point> point;
            if (options.method != Method::post && options.method != Method::foregroundPost) {
                // The three upstream Alt paths use this literal OCR matcher. The same annotated
                // icon also identifies builds that draw only a down arrow instead of text.
                for (auto& hit : f.ocr({0, 0, 1920, 1080}))
                    if (ocrfix::literal(L"account_switch",hit.text)) {
                        point = daily::center(hit.box);
                        break;
                    }
            }
            if (!point)
                if (auto hit = f.find("account_switch"))
                    point = daily::center(*hit);
            next = now + 150;
            if (point) {
                pending = true;
                return {Status::running, Action::click(*point), 150, L"测试点击账号切换控件"};
            }
            return {Status::running, {}, 150, L"查找账号切换控件"};
        }
        if (tool != Tool::bands)
            return end(false, L"未知调试任务");
        if (now - start >= options.bandDurationMs) {
            const auto final = L"颜色带检测结束，最后命中 " + std::to_wstring(hits) + L" 条";
            return end(true, final.c_str());
        }
        const auto input = f.pixels().read(treasureRail);
        if (input) {
            const auto result = detector.analyze(input, options.bandThresholds);
            std::vector<ScreenshotBox> current{{treasureRail, "treasure_roi", 0, {0, 255, 0, 255}}};
            hits = 0;
            std::array<unsigned, 6> rejected{};
            std::wstring detail;
            for (auto& band : result) {
                const bool matched = band.reason == TreasureBandReason::matched;
                if (matched) {
                    ++hits;
                    const auto& b = band.box;
                    wchar_t line[132]{};
                    std::swprintf(line, 132, L"\r\nX %d，Y %d–%d，宽 %d，高 %d，比例 %.3f–%.3f", b.x, b.y,
                                  b.y + b.h, b.w, b.h, b.y / 1080., (b.y + b.h) / 1080.);
                    detail += line;
                } else
                    ++rejected[static_cast<size_t>(band.reason)];
                if (matched || options.showRejected)
                    current.push_back(
                        {band.box, reason(band.reason), band.confidence,
                         matched ? std::array<int, 4>{255, 0, 0, 255} : std::array<int, 4>{0, 128, 255, 255}});
            }
            if (current.size() != boxes.size() ||
                !std::equal(current.begin(), current.end(), boxes.begin(), sameBand)) {
                info = L"命中 " + std::to_wstring(hits) + L" 条颜色带" + detail;
                for (size_t i = 1; i < rejected.size(); ++i)
                    if (rejected[i])
                        info += L"  " + files::fromUtf8(reason(static_cast<TreasureBandReason>(i))) + L" × " +
                                std::to_wstring(rejected[i]);
            }
            boxes = std::move(current);
            if (options.saveBands && saved.empty() && hits && !shot(f, L"treasure_band"))
                info += L"（截图保存失败）";
        }
        const unsigned interval = std::max(50u, options.bandIntervalMs);
        next = now + interval;
        return {Status::running, {}, interval, info.c_str()};
    }
};
Run::Run(std::filesystem::path dir) {
    if (dir.empty()) {
        const auto root = files::dataRoot();
        if (!root.empty())
            dir = root / L"screenshots";
    }
    state_ = std::make_unique<State>(std::move(dir));
}
Run::~Run() = default;
void Run::start(Tool t, const Options& opts, std::uint64_t now) {
    auto folder = state_->folder;
    state_ = std::make_unique<State>(std::move(folder));
    state_->tool = t;
    state_->options = opts;
    state_->start = now;
    state_->initialized = true;
    state_->next =
        now + (t == Tool::screenshot ? opts.screenshotDelayMs
               : t == Tool::interaction && (opts.method == Method::foregroundPost ||
                                            opts.method == Method::pynput || opts.method == Method::pydirect)
                   ? 500
                   : 0);
}
daily::Tick Run::step(daily::Frame& f, daily::Navigation& n, std::uint64_t now) { return state_->run(f, n, now); }
void Run::acknowledge(bool sent) {
    if (state_->pending)
        state_->ack = sent;
    state_->pending = false;
}
const std::vector<ScreenshotBox>& Run::boxes() const { return state_->boxes; }
const std::filesystem::path& Run::screenshotFile() const { return state_->saved; }
const std::wstring& Run::message() const { return state_->info; }

bool dispatchClick(HWND game, Point p, Method method) {
    if (!isGameWindow(game) || p.x < 0 || p.x >= 1920 || p.y < 0 || p.y >= 1080)
        return false;
    RECT bounds{};
    if (!GetClientRect(game, &bounds))
        return false;
    POINT client{MulDiv(p.x, bounds.right, 1920), MulDiv(p.y, bounds.bottom, 1080)}, screen = client;
    if (!ClientToScreen(game, &screen))
        return false;
    const bool post = method == Method::post || method == Method::foregroundPost || method == Method::altClick;
    if (method != Method::post &&
        (GetForegroundWindow() != game || GetAncestor(WindowFromPoint(screen), GA_ROOT) != game))
        return false;
    const bool alt = method == Method::pynput || method == Method::pydirect || method == Method::altClick;
    const bool heldAlt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    auto altKey = [&](bool down) {
        INPUT key{};
        key.type = INPUT_KEYBOARD;
        key.ki.wVk = VK_LMENU;
        if (!down)
            key.ki.dwFlags = KEYEVENTF_KEYUP;
        if (method == Method::pydirect) {
            key.ki.wVk = 0;
            key.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_LMENU, MAPVK_VK_TO_VSC));
            key.ki.dwFlags |= KEYEVENTF_SCANCODE;
        }
        return SendInput(1, &key, sizeof(key)) == 1;
    };
    if (alt && !heldAlt && !altKey(true))
        return false;
    bool ok = false;
    if (post) {
        const auto pos = MAKELPARAM(client.x, client.y);
        if (PostMessageW(game, WM_LBUTTONDOWN, MK_LBUTTON, pos))
            ok = PostMessageW(game, WM_LBUTTONUP, 0, pos) != FALSE;
    } else {
        POINT old{};
        if (GetForegroundWindow() == game && GetCursorPos(&old) && SetCursorPos(screen.x, screen.y)) {
            INPUT click[2]{};
            for (auto& e : click)
                e.type = INPUT_MOUSE;
            click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
            const UINT sent = SendInput(2, click, sizeof(INPUT));
            ok = sent == 2;
            if (sent == 1)
                SendInput(1, &click[1], sizeof(INPUT));
            POINT at{};
            if (GetCursorPos(&at) && at.x == screen.x && at.y == screen.y && GetForegroundWindow() == game)
                SetCursorPos(old.x, old.y);
        }
    }
    if (alt && !heldAlt && !altKey(false))
        ok = false;
    return ok;
}
} // namespace lite::diagnostics
