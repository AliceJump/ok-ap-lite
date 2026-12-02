#pragma once
#include "accounts.h"
#include "home.h"

namespace lite::daily {
enum class RunMark { pending, success, failed, skipped };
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
              const ClaimOptions& claim, AccountStore& accounts, std::uint64_t activeMs);
    void acknowledge(bool sent);
    void cancel(const wchar_t* reason = L"任务已停止");
    void reset();
    const std::vector<RoundResult>& rounds() const;
    const std::filesystem::path& reportFile() const;
    const std::wstring& reportError() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::daily
