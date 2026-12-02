#pragma once
#include "capture_mode.h"
#include "launcher.h"
#include "../game_screenshot.h"
#include <memory>

namespace lite::device {
enum class ManualState { idle, focusing, capturing, saving, done, failed, cancelled };

class ManualScreenshot {
  public:
    ManualScreenshot() = default;
    ~ManualScreenshot();
    ManualScreenshot(const ManualScreenshot&) = delete;
    ManualScreenshot& operator=(const ManualScreenshot&) = delete;
    bool begin(HWND preferred, const std::wstring& gamePath, CaptureMode mode,
               std::vector<ScreenshotBox> normalizedBoxes = {}, std::filesystem::path outputFolder = {});
    void cancel();
    bool pending() const;
    ManualState status() const;
    const wchar_t* message() const;
    std::filesystem::path savedPath() const;

  private:
    struct Job;
    std::shared_ptr<Job> job_;
};

} // namespace lite::device
