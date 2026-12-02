#include "manual_shot.h"
#include "login_image.h"
#include "selected_capture.h"
#include "../local_files.h"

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
} // namespace
struct ManualScreenshot::Job {
    SelectedCapture capture;
    std::vector<ScreenshotBox> boxes;
    std::filesystem::path file;
    std::atomic<ManualState> state{ManualState::idle};
    std::atomic<const wchar_t*> detail{L""};
    std::atomic<bool> stop{};
    std::mutex completion;
    void set(ManualState next, const wchar_t* text) {
        detail.store(text);
        state.store(next);
    }
    void run() {
        if (stop.load()) return;
        set(ManualState::capturing, L"正在获取游戏画面");
        bool written = false;
        const auto result = captureFresh(capture, stop, [&](const Image& img) {
            set(ManualState::saving, L"正在保存截图");
            const bool redact = maskLoginPanel(img);
            if (stop.load()) return false;
            written = saveGamePng(file, img, redact, physicalScreenshotBoxes(boxes, img.rect.w, img.rect.h));
            return written;
        });
        std::lock_guard<std::mutex> hold(completion);
        if (stop.load() || result == FreshResult::cancelled) {
            if (written) {
                std::error_code ec;
                std::filesystem::remove(file, ec);
                if (!boxes.empty()) {
                    auto base = file.stem().wstring();
                    if (base.size() > 9 && base.substr(base.size() - 9) == L"_original")
                        std::filesystem::remove(
                            file.parent_path() / (base.substr(0, base.size() - 9) + L"_boxes.json"), ec);
                }
            }
            set(ManualState::cancelled, L"已取消截图");
        } else if (result == FreshResult::complete)
            set(ManualState::done, L"截图已保存");
        else if (result == FreshResult::focusLost)
            set(ManualState::failed, L"游戏已失焦，截图已取消");
        else if (result == FreshResult::missingTarget)
            set(ManualState::failed, L"截图时游戏窗口已关闭");
        else if (result == FreshResult::noFrame)
            set(ManualState::failed, L"未能取得已选游戏的新画面");
        else
            set(ManualState::failed, L"截图保存失败");
    }
};

ManualScreenshot::~ManualScreenshot() { cancel(); }
bool ManualScreenshot::begin(HWND preferred, const std::wstring& gamePath, CaptureMode mode,
                             std::vector<ScreenshotBox> boxes, std::filesystem::path folder) {
    if (pending()) return false;
    try {
        job_ = std::make_shared<Job>();
        job_->capture = selectCapture(preferred, gamePath, mode);
        if (!job_->capture) {
            job_->set(ManualState::failed, L"请先连接已选游戏窗口");
            return false;
        }
        job_->file = outputFile(std::move(folder));
        if (job_->file.empty()) {
            job_->set(ManualState::failed, L"无法创建截图文件名");
            return false;
        }
        job_->boxes = std::move(boxes);
        job_->set(ManualState::focusing, L"等待游戏窗口置前");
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
