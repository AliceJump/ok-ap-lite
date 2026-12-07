#include "session.h"

namespace lite::daily {
Tick Session::advance(HWND target, Reader& screen, GameOcr& ocr, CollectionLanguage language, const diagnostics::Options& debug,
                      const DailyOptions& daily, const CommissionOptions& commission,
                      const ClaimOptions& claim, bool submitNormalOrders, AccountStore& accounts, std::uint64_t now) {
    activeTime(now);
    waitingSince_.reset();
    // Screenshots, the Qt account-switch marker and treasure-band diagnostics
    // use the base detectors. The three OCR input methods request OCR directly.
    if ((job_<=jobs::runRoute || job_==jobs::navigation || job_==jobs::teleport) && !vision_.load()) return {Status::failed,{},0,L"无法加载日常识别模块"};
    Reader* source=&screen;
    if(job_==jobs::interaction){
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
    if (!image) { missingFrame(); return {Status::running,{},100,L"等候游戏画面"}; }
    NativeFrame frame(vision_,ocr,language,image,source);
    try {
        Tick out;
        switch (job_) {
            case 1: out=runner_.step(frame,daily,commission,claim,accounts,elapsed_); break;
            case 2: out=home_.step(frame,navigation_,elapsed_); break;
            case 3: out=commission_.step(frame,navigation_,commission,elapsed_); break;
            case 4: out=claim_.step(frame,navigation_,claim,elapsed_); break;
            case jobs::homeOrders:
                if (!orders_) orders_=std::make_unique<orders::Task>();
                out=orders_->step(frame,navigation_,submitNormalOrders,elapsed_); break;
            case jobs::teleport:
                if (!teleport_) teleport_=std::make_unique<map::Teleport>();
                out=teleport_->step(frame,debug.teleportPoint,elapsed_); break;
            case jobs::screenshot: case jobs::interaction: case jobs::bands: case jobs::navigation:
                if (!diagnostic_) {
                    diagnostic_ = std::make_unique<diagnostics::Run>();
                    diagnostic_->start(static_cast<diagnostics::Tool>(job_),debug,elapsed_);
                }
                out=diagnostic_->step(frame,navigation_,elapsed_);
                if (job_==jobs::bands && debug.autoOverlay && out.status==Status::running) bands_.update(target,diagnostic_->boxes());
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

void Session::configureRoute(route::RouteRequest request) {
    pendingRoute_ = std::move(request);
    routeRunner_.reset();
}
void Session::notifyRouteControl() {
    if (routeRunner_)
        routeRunner_->notifyControl();
}
bool Session::isRecordingRoute() const {
    if (routeRunner_)
        return routeRunner_->isRecording();
    return pendingRoute_ && (pendingRoute_->mode == route::RouteRequest::Mode::createRoute ||
                             pendingRoute_->mode == route::RouteRequest::Mode::editSegment);
}
bool Session::routeFinished() const { return routeRunner_ && routeRunner_->isFinished(); }

Tick Session::advanceRoute(HWND owner, HWND target, ScreenReader& screen, GameKeys& keys, Gameplay& gameplay,
                           GameOcr& ocr, CollectionLanguage language, const TaskOptions& options,
                           combat::CharacterLibrary& library, std::uint64_t now) {
    activeTime(now);
    waitingSince_.reset();
    if (!vision_.load())
        return {Status::failed, {}, 0, L"无法加载日常识别模块"};
    const auto image = screen.read({0, 0, 1920, 1080});
    if (!image) {
        missingFrame();
        return {Status::running, {}, 100, L"等候游戏画面"};
    }
    NativeFrame frame(vision_, ocr, language, image, &screen);
    if (!routeRunner_) {
        routeRunner_ = std::make_unique<route::RouteRunner>();
        routeRunner_->start(pendingRoute_ ? std::move(*pendingRoute_) : route::RouteRequest{});
        pendingRoute_.reset();
    }
    return routeRunner_->step(target, frame, navigation_, keys, screen, gameplay, owner, options, library, now,
                              elapsed_);
}

void Session::suspendRoute(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay, std::uint64_t now) {
    if (routeRunner_)
        routeRunner_->suspend(keys, screen, gameplay);
    suspend(now);
}

void Session::cancelRoute(GameKeys& keys, ScreenReader& screen, Gameplay& gameplay) {
    if (routeRunner_)
        routeRunner_->cancel(keys, screen, gameplay);
    cancel();
}

void Session::acknowledge(bool sent) {
    if (job_==1) runner_.acknowledge(sent);
    if (job_==jobs::home) home_.acknowledge(sent);
    if (job_==jobs::claim) claim_.acknowledge(sent);
    if (orders_) orders_->acknowledge(sent);
    if (teleport_) teleport_->acknowledge(sent);
    if (routeRunner_) routeRunner_->acknowledge(sent);
    if (diagnostic_) diagnostic_->acknowledge(sent);
}
void Session::cancel() {
    if (job_==jobs::daily) runner_.cancel();
    if (orders_) orders_->cancel();
    if (teleport_) teleport_->cancel();
}
} // namespace lite::daily
