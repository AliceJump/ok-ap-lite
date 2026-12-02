#pragma once
#include "observation.h"
#include "../daily/navigation.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace lite::orders {
struct Rescan {};
struct Stopped {};
struct Unconfirmed {
    std::wstring message;
};

// The workflow thread sleeps during every game operation. The host UI thread
// supplies exactly one current frame, owns all input and reports whether it was sent.
class Channel {
  public:
    explicit Channel(std::uint64_t now) : now_(now), started_(now) {}
    using Operation = std::function<daily::Tick(Observation&, daily::Frame&, daily::Navigation&, bool&)>;

    // Called by the workflow thread. A request can hold references to its own stack
    // because the caller stays asleep until the host completes or rejects it.
    void exchange(Operation operation, std::uint64_t epoch, bool confirming);
    std::uint64_t now() const { return now_.load(std::memory_order_relaxed); }
    std::uint64_t epoch() const { return epoch_.load(std::memory_order_relaxed); }
    void progress(std::wstring text);
    void checkpoint(std::uint64_t epoch);
    void finish(daily::Status status, std::wstring text);

    // Called only on the host thread.
    daily::Tick advance(daily::Frame&, daily::Navigation&, std::uint64_t now);
    void acknowledge(bool sent);
    void suspend();
    void stop();

  private:
    enum class Result { pending, done, rescan, rejected, invalidView, uncertain, stopped, expired };
    struct Request {
        Operation call;
        bool confirming, awaitingAck{}, completeAfterAck{};
        Result result = Result::pending;
        std::wstring error;
    };
    void complete(Result result);
    std::mutex mutex_;
    std::condition_variable wake_;
    Request* request_{};
    bool stopped_{}, expired_{}, resetNav_{true};
    std::atomic<std::uint64_t> now_, epoch_{};
    std::uint64_t started_;
    daily::Status status_ = daily::Status::running;
    std::wstring text_ = L"正在读取家园订单", displayed_;
    WordCache cache_;
};
} // namespace lite::orders
