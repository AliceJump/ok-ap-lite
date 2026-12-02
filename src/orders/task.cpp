#include "task.h"
#include "screen.h"
#include <thread>

namespace lite::orders {
struct Task::State {
    std::atomic<bool> normal;
    Channel channel;
    std::thread worker;
    State(bool submitNormal, std::uint64_t now)
        : normal(submitNormal), channel(now), worker([this] { run(); }) {}
    ~State() {
        channel.stop();
        if (worker.joinable())
            worker.join();
    }
    void run() {
        try {
            Screen screen(channel);
            Workflow task(screen);
            for (;;) {
                try {
                    const auto remaining = task.run(normal.load(std::memory_order_relaxed));
                    channel.finish(daily::Status::done,
                                   L"家园订单完成，已提交 " + std::to_wstring(task.submitted()) +
                                       L" 单，剩余 " + std::to_wstring(remaining) + L" 单");
                    return;
                } catch (const Rescan&) {
                    // Resume from the actual board, inventory and queues rather than replaying stale coordinates.
                    screen.restart();
                }
            }
        } catch (const Stopped&) {
            channel.finish(daily::Status::failed, L"家园订单已停止");
        } catch (const ReadError& error) {
            channel.finish(daily::Status::failed, error.message);
        } catch (const Unconfirmed& error) {
            channel.finish(daily::Status::failed, error.message);
        } catch (const std::exception&) {
            channel.finish(daily::Status::failed, L"处理家园订单时发生异常");
        }
    }
};
Task::Task() = default;
Task::~Task() = default;
daily::Tick Task::step(daily::Frame& frame, daily::Navigation& nav, bool submitNormal, std::uint64_t now) {
    if (!state_) {
        try {
            state_ = std::make_unique<State>(submitNormal, now);
        } catch (const std::exception&) {
            return {daily::Status::failed, {}, 0, L"无法启动家园订单任务"};
        }
    }
    if (state_->normal.exchange(submitNormal, std::memory_order_relaxed) != submitNormal)
        state_->channel.suspend();
    return state_->channel.advance(frame, nav, now);
}
void Task::acknowledge(bool sent) {
    if (state_)
        state_->channel.acknowledge(sent);
}
void Task::suspend() {
    if (state_)
        state_->channel.suspend();
}
void Task::cancel() {
    state_.reset();
}
} // namespace lite::orders
