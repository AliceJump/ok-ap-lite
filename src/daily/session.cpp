#include "session.h"

namespace lite::daily {
Tick Session::advance(HWND target, Reader& screen, GameOcr& ocr, CollectionLanguage language, const diagnostics::Options& debug,
                      const DailyOptions& daily, const CommissionOptions& commission,
                      const ClaimOptions& claim, AccountStore& accounts, std::uint64_t now) {
    if (previous_ && !pendingSince_) elapsed_ += now - *previous_;
    previous_=now;
    if (!vision_.load()) return {Status::failed,{},0,L"无法加载日常识别模块"};
    const auto image=screen.read({0,0,1920,1080});
    if (!image) return {Status::running,{},100,L"等候游戏画面"};
    NativeFrame frame(vision_,ocr,language,image,&screen);
    try {
        Tick out;
        switch (job_) {
            case 1: out=runner_.step(frame,daily,commission,claim,accounts,elapsed_); break;
            case 2: out=home_.step(frame,navigation_,elapsed_); break;
            case 3: out=commission_.step(frame,navigation_,commission,elapsed_); break;
            case 4: out=claim_.step(frame,navigation_,claim,elapsed_); break;
            case 5: case 6: case 7: case 8:
                if (!diagnostic_) {
                    diagnostic_ = std::make_unique<diagnostics::Run>();
                    diagnostic_->start(static_cast<diagnostics::Tool>(job_),debug,elapsed_);
                }
                out=diagnostic_->step(frame,navigation_,elapsed_);
                if (job_==7 && debug.autoOverlay && out.status==Status::running) bands_.update(target,diagnostic_->boxes());
                else bands_.hide();
                break;
            default: return {Status::failed,{},0,L"未知的日常任务"};
        }
        pendingSince_.reset();
        return out;
    } catch (const OcrPending&) {
        if (!pendingSince_) pendingSince_=now;
        if (now - *pendingSince_ > 30000) return {Status::failed,{},0,L"等待文字识别超时"};
        return {Status::running,{},50,L"正在识别文字"};
    } catch (const OcrUnavailable&) {
        return {Status::failed,{},0,L"无法加载文字识别资源"};
    }
}

void Session::acknowledge(bool sent) {
    if (job_==1) runner_.acknowledge(sent);
    if (job_==4) claim_.acknowledge(sent);
    if (diagnostic_) diagnostic_->acknowledge(sent);
}
void Session::cancel() { if (job_==1) runner_.cancel(); }
} // namespace lite::daily
