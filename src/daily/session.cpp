#include "session.h"

namespace lite::daily {
Tick Session::advance(HWND, Reader& screen, GameOcr& ocr, CollectionLanguage language,
                      const DailyOptions& daily, const CommissionOptions& commission,
                      const ClaimOptions& claim, bool submitNormalOrders, AccountStore& accounts, std::uint64_t now,
                      const HomeOptions& homeOpt) {
    activeTime(now);
    waitingSince_.reset();
    if (job_ <= jobs::runRoute && !vision_.load()) return {Status::failed,{},0,L"无法加载日常识别模块"};
    const auto image=screen.read({0,0,1920,1080});
    if (!image) { missingFrame(); return {Status::running,{},100,L"等候游戏画面"}; }
    NativeFrame frame(vision_,ocr,language,image,&screen);
    try {
        Tick out;
        switch (job_) {
            case 1: out=runner_.step(frame,daily,commission,claim,accounts,elapsed_,homeOpt); break;
            case 2: out=home_.step(frame,navigation_,elapsed_,homeOpt.hatch); break;
            case 3: out=commission_.step(frame,navigation_,commission,elapsed_); break;
            case 4: out=claim_.step(frame,navigation_,claim,elapsed_); break;
            case jobs::homeOrders:
                if (!orders_) orders_=std::make_unique<orders::Task>();
                out=orders_->step(frame,navigation_,submitNormalOrders,elapsed_); break;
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
    if (routeRunner_) routeRunner_->acknowledge(sent);
}
void Session::cancel() {
    if (job_==jobs::daily) runner_.cancel();
    if (orders_) orders_->cancel();
}
} // namespace lite::daily
