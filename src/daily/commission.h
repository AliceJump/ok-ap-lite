#pragma once
#include "navigation.h"
#include "options.h"
#include <optional>
#include <string_view>

namespace lite::daily {

const CommissionStage* commissionStage(std::wstring_view name);
bool commissionStageMatches(const CommissionStage& stage, std::wstring_view text);
bool commissionPageFallback(Frame& frame, Page page);
std::optional<int> parseCommissionPower(std::wstring_view raw);
class Commission {
  public:
    Tick step(Frame& frame, Navigation& nav, const CommissionOptions& options, std::uint64_t now);
    void reset() { *this = {}; }

  private:
    enum class Phase { start, navigate, power, enter, fight, claim, exit, done, failed };
    Phase phase_ = Phase::start;
    const CommissionStage* stage_ = nullptr;
    bool useGameAuto_{}, autoConfirmed_{}, chestSubmitted_{};
    std::uint64_t deadline_{}, next_{};
    unsigned scrolls_{};
    std::optional<std::uint64_t> lastHash_;
    const wchar_t* error_ = nullptr;
    Tick fail(const wchar_t* detail);
    Tick wait(std::uint64_t now, unsigned ms, Action action = {}, const wchar_t* detail = L"");
};
} // namespace lite::daily
