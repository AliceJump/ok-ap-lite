#include "session.h"

namespace lite::daily {
Tick Session::advance(HWND target, Reader& screen, GameOcr& ocr, CollectionLanguage language, const diagnostics::Options& debug,
                      const DailyOptions& daily, const CommissionOptions& commission,
                      const ClaimOptions& claim, AccountStore& accounts, std::uint64_t now) {
    activeTime(now);
    // Screenshots, the Qt account-switch marker and treasure-band diagnostics
    // use the base detectors. The three OCR input methods request OCR directly.
    if ((job_<=4 || job_==8) && !vision_.load()) return {Status::failed,{},0,L"无法加载日常识别模块"};
    Reader* source=&screen;
    if(job_==6){
        if(!interactionStarted_)interactionStarted_=elapsed_;
        if(elapsed_-*interactionStarted_>=10000)return {Status::failed,{},0,L"输入测试未在十秒内取得已选窗口控件"};
        const auto selected=device::findInteractionTarget(target);
        interactionTarget_={};
        if(!selected)return {Status::running,{},100,L"等待已选游戏窗口"};
        if(selected.child()){
            if(!childCapture_)childCapture_=std::make_unique<ScreenReader>();
            const auto result=childCapture_->bindToolWindow(selected.game.hwnd,selected.receiver.hwnd,
                                                           debug.method!=diagnostics::Method::post);
            if(result!=BindResult::ready)return {Status::running,{},20,L"等待账号工具窗口画面"};
            source=childCapture_.get();
        } else childCapture_.reset();
        if(!selected.current(debug.method!=diagnostics::Method::post))return {Status::running,{},20,L"工具窗口已变化"};
        interactionTarget_=selected;
    }
    const auto image=source->read({0,0,1920,1080});
    if (!image) return {Status::running,{},100,L"等候游戏画面"};
    NativeFrame frame(vision_,ocr,language,image,source);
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
