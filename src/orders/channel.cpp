#include "channel.h"

namespace lite::orders {
void Channel::complete(Result result) {
    request_->result = result;
    request_ = nullptr;
    wake_.notify_one();
}

void Channel::exchange(Operation operation, std::uint64_t epoch, bool confirming) {
    Request request{std::move(operation), confirming, false, false, Result::pending, {}};
    std::unique_lock<std::mutex> lock(mutex_);
    if (stopped_)
        throw Stopped{};
    if (expired_)
        throw Unconfirmed{L"家园订单运行已达到 24 小时"};
    if (!confirming && epoch != epoch_.load(std::memory_order_relaxed))
        throw Rescan{};
    request_ = &request;
    wake_.wait(lock, [&] { return request.result != Result::pending; });
    switch (request.result) {
    case Result::done:
        return;
    case Result::rescan:
        throw Rescan{};
    case Result::rejected:
        throw ReadError{L"操作未能发送到已选游戏窗口"};
    case Result::invalidView:
        throw ReadError{std::move(request.error)};
    case Result::uncertain:
        throw Unconfirmed{L"失去窗口时操作尚未得到确认"};
    case Result::expired:
        throw Unconfirmed{L"家园订单运行已达到 24 小时"};
    default:
        throw Stopped{};
    }
}

void Channel::progress(std::wstring text) {
    std::lock_guard<std::mutex> lock(mutex_);
    text_ = std::move(text);
}
void Channel::checkpoint(std::uint64_t epoch) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopped_)
        throw Stopped{};
    if (expired_)
        throw Unconfirmed{L"家园订单运行已达到 24 小时"};
    if (epoch != epoch_.load(std::memory_order_relaxed))
        throw Rescan{};
}
void Channel::finish(daily::Status status, std::wstring text) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_ = status;
    text_ = std::move(text);
}

daily::Tick Channel::advance(daily::Frame& frame, daily::Navigation& nav, std::uint64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    now_.store(now, std::memory_order_relaxed);
    if (resetNav_) {
        nav.reset();
        resetNav_ = false;
    }
    if (status_ == daily::Status::running && now >= started_ && now - started_ >= 86400000ull) {
        expired_ = true;
        if (request_)
            complete(Result::expired);
        return {daily::Status::failed, {}, 0, L"家园订单运行已达到 24 小时"};
    }
    displayed_ = text_;
    if (status_ != daily::Status::running || !request_ || request_->awaitingAck)
        return {status_, {}, 10, displayed_.c_str()};

    Observation view(frame, &cache_);
    bool done = true;
    // OcrPending leaves the request intact. The host retries its read with a
    // fresh NativeFrame after OCR becomes available; no view outlives this call.
    daily::Tick tick;
    try {
        tick = request_->call(view, frame, nav, done);
    } catch (const ReadError& error) {
        request_->error = error.message;
        complete(Result::invalidView);
        return {daily::Status::running, {}, 1, displayed_.c_str()};
    }
    if (tick.action.kind != daily::Action::Kind::none) {
        request_->awaitingAck = true;
        request_->completeAfterAck = done;
    } else if (done)
        complete(Result::done);
    if (!tick.detail || !*tick.detail)
        tick.detail = displayed_.c_str();
    return tick;
}

void Channel::acknowledge(bool sent) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!request_ || !request_->awaitingAck)
        return;
    request_->awaitingAck = false;
    if (!sent || request_->completeAfterAck)
        complete(sent ? Result::done : Result::rejected);
}

void Channel::suspend() {
    std::lock_guard<std::mutex> lock(mutex_);
    epoch_.fetch_add(1, std::memory_order_relaxed);
    resetNav_ = true;
    cache_.clear();
    if (!request_)
        return;
    if (request_->awaitingAck)
        complete(Result::uncertain);
    else if (!request_->confirming)
        complete(Result::rescan);
}
void Channel::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = true;
    if (request_)
        complete(Result::stopped);
}
} // namespace lite::orders
