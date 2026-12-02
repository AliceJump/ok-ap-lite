#pragma once
#include "../daily/navigation.h"
#include <memory>

namespace lite::orders {
class Task {
  public:
    Task();
    ~Task();
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    daily::Tick step(daily::Frame&, daily::Navigation&, bool submitNormal, std::uint64_t activeMs);
    void acknowledge(bool sent);
    void suspend();
    void cancel();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::orders
