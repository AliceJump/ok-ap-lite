#pragma once
#include "accounts.h"
#include "home.h"
#include "../notifications/round.h"

namespace lite::daily {
enum class RunMark { pending, success, failed, skipped, aborted };
struct RoundResult {
    unsigned round{};
    std::wstring accountId;
    std::array<RunMark, 3> marks{};
    std::array<std::wstring, 3> errors{};
};
class DailyRunner {
  public:
    explicit DailyRunner(std::filesystem::path dataRoot = {});
    ~DailyRunner();
    DailyRunner(const DailyRunner&) = delete;
    DailyRunner& operator=(const DailyRunner&) = delete;
    Tick step(Frame& frame, const DailyOptions& options, const CommissionOptions& commission,
              const ClaimOptions& claim, AccountStore& accounts, std::uint64_t activeMs,
              const HomeOptions& home = {false});
    int runningSubtask() const; // task registry number while a daily subtask is executing
    void acknowledge(bool sent);
    void missingFrame();
    void cancel(const wchar_t* reason = L"任务已停止");
    void reset();
    const std::vector<RoundResult>& rounds() const;
    std::optional<notices::Round> completedRound(unsigned number) const;
    const std::filesystem::path& reportFile() const;
    const std::wstring& reportError() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::daily
