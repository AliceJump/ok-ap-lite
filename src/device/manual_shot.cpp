#include "manual_shot.h"
#include "login_image.h"
#include "../capture.h"
#include "../local_files.h"
#include "../realtime/wake.h"

#include <atomic>
#include <mutex>
#include <thread>
#include <cwchar>

namespace lite::device {
namespace {
std::filesystem::path outputFile(std::filesystem::path folder) {
    if (folder.empty()) {
        const auto root = files::dataRoot();
        if (root.empty()) return {};
        folder = root / L"screenshots";
    }
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t prefix[64]{};
    std::swprintf(prefix, std::size(prefix), L"manual_%04u%02u%02u_%02u%02u%02u_", t.wYear, t.wMonth, t.wDay, t.wHour,
                  t.wMinute, t.wSecond);
    const auto id = files::uniqueId();
    if (id.empty()) return {};
    return folder / (prefix + files::fromUtf8(id.substr(0, 8)) + L"_original.png");
}
bool sameWindow(GameWindow target) {
    DWORD pid{};
    return target && GetWindowThreadProcessId(target.hwnd, &pid) == target.thread && pid == target.pid;
}
} // namespace
struct ManualScreenshot::Job {
    GameWindow target;
    CaptureMode mode{};
    std::vector<ScreenshotBox> boxes;
    std::filesystem::path file;
    std::atomic<ManualState> state{ManualState::idle};
    std::atomic<const wchar_t*> detail{L""};
    std::atomic<bool> stop{};
    bool initialForeground{};
    std::mutex completion;
    void set(ManualState next, const wchar_t* text) {
        detail.store(text);
        state.store(next);
    }
    void run() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto desk = GetThreadDesktop(target.thread);
        if (!desk || !SetThreadDesktop(desk)) {
            set(ManualState::failed, L"无法访问已选游戏窗口");
            return;
        }
        bool acquired = initialForeground, restoredFocusAttempt = false;
        ScreenReader screen;
        screen.setCaptureMode(mode);
        const auto begin = realtime::nowMs();
        while (!stop.load()) {
            if (!sameWindow(target)) {
                set(ManualState::failed, L"截图时游戏窗口已关闭");
                return;
            }
            const auto now = realtime::nowMs();
            if (GetForegroundWindow() != target.hwnd || IsIconic(target.hwnd)) {
                if (acquired || now - begin >= 500) {
                    set(ManualState::failed, L"无法将已选游戏置于前台，截图已取消");
                    return;
                }
                if (!restoredFocusAttempt && !IsIconic(target.hwnd)) {
                    requestGameForeground(target);
                    restoredFocusAttempt = true;
                }
                Sleep(15);
                continue;
            }
            acquired = true;
            set(ManualState::capturing, L"正在获取游戏画面");
            const auto binding = screen.bindForScreenshot(target.hwnd);
            if (binding == BindResult::capturePending && now - begin < 5000) {
                Sleep(12);
                continue;
            }
            if (binding != BindResult::ready) {
                set(ManualState::failed, L"未能取得已选游戏的新画面");
                return;
            }
            const bool written = screen.snapshotPhysical([this](const Image& img) {
                if (stop.load() || !sameWindow(target) || GetForegroundWindow() != target.hwnd) return false;
                set(ManualState::saving, L"正在保存截图");
                VisionModule module;
                const bool loaded = module.load();
                const bool redact = !loaded || maskLoginPanel(img, module);
                if (stop.load()) return false;
                return saveGamePng(file, img, redact, physicalScreenshotBoxes(boxes, img.rect.w, img.rect.h));
            });
            std::lock_guard<std::mutex> hold(completion);
            if (stop.load()) {
                if (written) {
                    std::error_code ec;
                    std::filesystem::remove(file, ec);
                    if (!boxes.empty()) {
                        const auto base = file.stem().wstring();
                        if (base.size() > 9 && base.substr(base.size() - 9) == L"_original")
                            std::filesystem::remove(
                                file.parent_path() / (base.substr(0, base.size() - 9) + L"_boxes.json"), ec);
                    }
                }
                break;
            }
            set(written ? ManualState::done : ManualState::failed,
                written ? L"截图已保存" : L"截图时失焦或文件写入失败");
            return;
        }
        set(ManualState::cancelled, L"已取消截图");
    }
};

ManualScreenshot::~ManualScreenshot() { cancel(); }
bool ManualScreenshot::begin(HWND preferred, const std::wstring& gamePath, CaptureMode mode,
                             std::vector<ScreenshotBox> boxes, std::filesystem::path folder) {
    if (pending()) return false;
    try {
        job_ = std::make_shared<Job>();
        job_->target = findGameWindow(preferred, gamePath);
        if (!job_->target) {
            job_->set(ManualState::failed, L"请先连接已选游戏窗口");
            return false;
        }
        job_->file = outputFile(std::move(folder));
        if (job_->file.empty()) {
            job_->set(ManualState::failed, L"无法创建截图文件名");
            return false;
        }
        job_->mode = mode;
        job_->boxes = std::move(boxes);
        job_->set(ManualState::focusing, L"等待游戏窗口置前");
        if (GetForegroundWindow() != job_->target.hwnd || IsIconic(job_->target.hwnd))
            requestGameForeground(job_->target);
        job_->initialForeground = GetForegroundWindow() == job_->target.hwnd && !IsIconic(job_->target.hwnd);
        auto job = job_;
        std::thread([job] {
            try {
                job->run();
            } catch (...) {
                job->set(ManualState::failed, L"截图保存失败");
            }
        }).detach();
        return true;
    } catch (...) {
        if (job_) job_->set(ManualState::failed, L"无法启动截图");
        return false;
    }
}
void ManualScreenshot::cancel() {
    if (job_) {
        std::lock_guard<std::mutex> hold(job_->completion);
        if (pending()) {
            job_->stop.store(true);
            job_->set(ManualState::cancelled, L"已取消截图");
        }
    }
}
ManualState ManualScreenshot::status() const { return job_ ? job_->state.load() : ManualState::idle; }
bool ManualScreenshot::pending() const {
    const auto s = status();
    return s == ManualState::focusing || s == ManualState::capturing || s == ManualState::saving;
}
const wchar_t* ManualScreenshot::message() const { return job_ ? job_->detail.load() : L""; }
std::filesystem::path ManualScreenshot::savedPath() const {
    return status() == ManualState::done ? job_->file : std::filesystem::path{};
}
} // namespace lite::device
