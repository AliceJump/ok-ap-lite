#pragma once

#include "device/selected_capture.h"
#include "collection/ocr.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

namespace lite::diagnostics {
enum class ManualAction { templateShot, fullOcr };
enum class AnalysisState { idle, capturing, recognizing, saving, done, failed, cancelled };

struct AnalysisResult {
    AnalysisState state=AnalysisState::idle;
    std::wstring message;
    std::filesystem::path folder,image,report;
    std::size_t recognized{};
};
bool openAnalysisFolder(HWND owner,const AnalysisResult& result);

// A selected-window source can also replay an independent captured frame in
// offline tests. Both operations read one physical frame and emit no game input.
struct AnalysisSource {
    std::function<device::FreshResult(const std::atomic<bool>&, const Reader::Snapshot&)> capture;
    std::function<bool()> foreground;
    std::function<bool(const Image&)> maskLogin;
};
class ManualAnalysis {
public:
    ManualAnalysis();
    ~ManualAnalysis();
    ManualAnalysis(const ManualAnalysis&)=delete;
    ManualAnalysis& operator=(const ManualAnalysis&)=delete;
    bool begin(ManualAction action,HWND preferred,const std::wstring& gamePath,device::CaptureMode mode,
               CollectionLanguage language,bool executorBusy,bool paused,std::filesystem::path outputRoot={});
    bool begin(ManualAction action,AnalysisSource source,CollectionLanguage language,bool executorBusy,bool paused,
               std::filesystem::path outputRoot={});
    void cancel();
    bool pending()const;
    AnalysisResult result()const;
private:
    struct Job;
    std::shared_ptr<Job> job_;
    std::thread worker_;
    bool allowed(ManualAction action,bool busy,bool paused,CollectionLanguage language);
    bool start(ManualAction,AnalysisSource,CollectionLanguage,std::filesystem::path);
};
} // namespace lite::diagnostics
