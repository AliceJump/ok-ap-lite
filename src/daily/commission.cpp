#include "commission.h"
#include "../collection/ocr_fix.h"
#include "../combat/hud.h"
#include "../text_button.h"
#include "perceptual_hash.h"
#include <cwctype>
#include <limits>

namespace lite::daily {
const CommissionStage* commissionStage(std::wstring_view name) {
    for (const auto& stage : commissionStages)
        if (stage.name == name)
            return &stage;
    return nullptr;
}
namespace {
using View = std::wstring_view;
const Rect labels = relative(.082, .52, .645, .743), title = relative(.681, .219, .981, .320);
const Rect objective = relative(.012, .110, .350, .150), power = relative(.8693, .0278, .9172, .0537);
const Rect startButton = relative(.728, .851, .914, .897), returnButton = relative(.608, .853, .727, .894);
const Rect soloBoxes[]{relative(.863, .716, .953, .746), relative(.837, .800, .956, .838)};
constexpr TextButtonStyle soloStyle = darkTextButton(.1, .9, .78), returnStyle = darkTextButton(.15, .85, .80);
constexpr TextButtonStyle startStyle = goldTextButton(.15, .85);

std::wstring compact(View value) {
    std::wstring result;
    for (auto ch : value)
        if (!std::iswspace(ch) && ch != L'　')
            result += ch;
    return result;
}
std::optional<Point> solo(Frame& frame) {
    for (auto box : soloBoxes)
        if (auto p = findTextButton(frame.pixels(), box, soloStyle))
            return p;
    return {};
}
enum class GameAuto { unavailable, off, on };
GameAuto readAuto(Frame& frame) {
    if (frame.find("auto_combat_setting"))
        return GameAuto::on;
    if (frame.find("auto_combat_check"))
        return GameAuto::off;
    return GameAuto::unavailable;
}
bool anyLabel(const std::vector<TextHit>& lines, const CommissionStage& stage) {
    return std::any_of(lines.begin(), lines.end(),
                       [&](const TextHit& hit) { return commissionStageMatches(stage, hit.text); });
}
bool matchesGroup(const std::vector<TextHit>& lines, Page page) {
    for (const auto& stage : commissionStages)
        if (stage.group == page && anyLabel(lines, stage))
            return true;
    return false;
}
std::optional<int> readPower(Frame& frame) {
    const auto words = frame.ocr(power);
    if (words.empty())
        return {};
    auto value = compact(words.front().text);
    for (auto& ch : value) {
        if (ch == L'／')
            ch = L'/';
        if (ch >= L'０' && ch <= L'９')
            ch = L'0' + (ch - L'０');
    }
    const auto slash = value.find(L'/');
    if (!slash || slash == std::wstring::npos || value.find(L'/', slash + 1) != std::wstring::npos)
        return {};
    int result = 0;
    for (size_t j = 0; j < slash; ++j) {
        wchar_t ch = value[j];
        if (ch < L'0' || ch > L'9' || result > (std::numeric_limits<int>::max() - (ch - L'0')) / 10)
            return {};
        result = result * 10 + (ch - L'0');
    }
    return result;
}
bool contains(View s, View token) { return s.find(token) != View::npos; }
bool follows(View s, View first, View second, size_t maxGap) {
    for (size_t p = s.find(first); p != View::npos; p = s.find(first, p + 1)) {
        const size_t start = p + first.size(), end = s.find(second, start);
        if (end != View::npos && end - start <= maxGap)
            return true;
    }
    return false;
}
bool word(View s, View token) {
    auto letter = [](wchar_t c) { return std::iswalnum(c) || c == L'_'; };
    for (size_t p = s.find(token); p != View::npos; p = s.find(token, p + 1)) {
        const auto end = p + token.size();
        if ((!p || !letter(s[p - 1])) && (end == s.size() || !letter(s[end])))
            return true;
    }
    return false;
}
enum class Goal { none, investigate, reward };
Goal readObjective(Frame& frame) {
    bool investigate = false;
    for (auto& hit : frame.ocr(objective)) {
        auto lower = hit.text;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        const auto tight = compact(lower);
        if (contains(tight, L"宝箱") || contains(tight, L"寶箱") || contains(tight, L"领取任务奖励") ||
            contains(tight, L"領取任務獎勵") || contains(tight, L"クエスト報酬") || contains(tight, L"보물상자") ||
            follows(lower, L"보상", L"받", 6) || word(lower, L"chest") ||
            follows(lower, L"claim", L"reward", 20) || follows(lower, L"collect", L"reward", 20) ||
            contains(lower, L"cofre") || follows(lower, L"recog", L"recompensa", 16))
            return Goal::reward;
        investigate |= contains(tight, L"前往调查") || contains(tight, L"前往調查") ||
                       contains(tight, L"調査へ") || contains(tight, L"調查へ") || contains(tight, L"调査へ") ||
                       contains(tight, L"调查へ") || contains(tight, L"조사") || contains(lower, L"investiga");
    }
    return investigate ? Goal::investigate : Goal::none;
}
} // namespace
bool commissionStageMatches(const CommissionStage& stage, std::wstring_view input) {
    const auto hit = compact(input);
    if(ocrfix::literal(stage.name,hit) || ocrfix::literal(stage.japanese,hit))return true;
    return stage.name==View(L"千锤百炼") && ocrfix::search(L"^千[錘鍾]百錬$",hit);
}
bool commissionPageFallback(Frame& frame, Page page) {
    if (page != Page::material && page != Page::boss && page != Page::equipment)
        return false;
    return solo(frame).has_value() && matchesGroup(frame.ocr(title), page);
}
Tick Commission::wait(std::uint64_t now, unsigned ms, Action action, const wchar_t* detail) {
    next_ = now + ms;
    return {Status::running, action, ms, detail};
}
Tick Commission::fail(const wchar_t* detail) {
    phase_ = Phase::failed;
    error_ = detail;
    return {Status::failed, {}, 0, detail};
}

Tick Commission::step(Frame& frame, Navigation& nav, const CommissionOptions& options, std::uint64_t now) {
    if (phase_ == Phase::failed)
        return {Status::failed, {}, 0, error_};
    if (phase_ == Phase::done)
        return {Status::done, {}, 0, L"委托每日已完成"};
    if (now < next_)
        return {Status::running, {}, static_cast<unsigned>(next_ - now), L""};
    if (phase_ == Phase::start) {
        stage_ = commissionStage(options.stage);
        if (!stage_)
            return fail(L"未识别的委托关卡");
        useGameAuto_ = options.gameAuto;
        phase_ = Phase::navigate;
        nav.reset();
    }
    if (phase_ == Phase::navigate) {
        auto tick = nav.go(frame, stage_->group, now);
        if (tick.status == Status::failed)
            return fail(tick.detail);
        if (tick.status != Status::done)
            return tick;
        phase_ = Phase::power;
        deadline_ = now + 3000;
    }
    if (phase_ == Phase::power) {
        auto value = readPower(frame);
        if (!value)
            return now >= deadline_ ? fail(L"无法读取委托体力") : wait(now, 100);
        if (*value < stage_->cost) {
            phase_ = Phase::exit;
            nav.reset();
        } else {
            phase_ = Phase::enter;
            deadline_ = now + 120000;
            scrolls_ = 0;
            lastHash_.reset();
        }
    }
    if (phase_ == Phase::enter) {
        if (now >= deadline_)
            return fail(L"进入委托超时");
        const auto current = readAuto(frame);
        if (current != GameAuto::unavailable) {
            phase_ = useGameAuto_ ? Phase::claim : Phase::fight;
            deadline_ = now + 480000;
            autoConfirmed_ = useGameAuto_ && current == GameAuto::on;
        } else {
            if (auto p = findTextButton(frame.pixels(), startButton, startStyle))
                return wait(now, 100, Action::click(*p), L"开始挑战");
            const auto titles = frame.ocr(title);
            if (anyLabel(titles, *stage_))
                if (auto p = solo(frame))
                    return wait(now, 1500, Action::click(*p), L"进入单人挑战");
            if (Navigation::visible(frame, stage_->group) ||
                (matchesGroup(titles, stage_->group) && solo(frame))) {
                for (const auto& hit : frame.ocr(labels))
                    if (commissionStageMatches(*stage_, hit.text)) {
                        scrolls_ = 0;
                        lastHash_.reset();
                        return wait(now, 100, Action::click(center(hit.box)), stage_->name);
                    }
                const auto hash = scrolls_ ? perceptualHash(frame.pixels(), labels) : std::nullopt;
                const auto delta = hash && lastHash_ ? *hash ^ *lastHash_ : 0;
                const bool unchanged = hash && lastHash_ && !(delta & (delta - 1));
                if (scrolls_ >= 5 || unchanged) {
                    scrolls_ = 0;
                    lastHash_.reset();

                    return wait(now, 200, Action::scroll(center(labels), -50), L"重新查找委托关卡");
                }
                lastHash_ = hash;
                ++scrolls_;
                return wait(now, 200, Action::scroll(center(labels), 10), L"查找委托关卡");
            }
            return wait(now, 100);
        }
    }
    if (phase_ == Phase::fight) {
        if (now >= deadline_)
            return fail(L"委托战斗超时");
        const auto current = readAuto(frame);
        if (current == GameAuto::unavailable)
            return wait(now, 100);
        if (current == GameAuto::on)
            return wait(now, 1500, Action::key(0x70), L"切换至脚本战斗");
        auto& pixels = frame.pixels();
        if (combat::readTeam(pixels) && combat::battleVisible(pixels))
            return wait(now, 60, Action::fight(deadline_), L"委托战斗");
        switch (readObjective(frame)) {
        case Goal::investigate:
            return wait(now, 600, Action::key('W', 600), L"前往调查");
        case Goal::none:
            return wait(now, 100);
        case Goal::reward:
            phase_ = Phase::claim;
            deadline_ = now + 480000;
            autoConfirmed_ = false;
            break;
        }
    }
    if (phase_ == Phase::claim) {
        if (now >= deadline_)
            return fail(L"等待委托结算超时");
        const auto current = readAuto(frame);
        if (current != GameAuto::unavailable) {
            if (current == GameAuto::on)
                autoConfirmed_ = true;
            return wait(now, 1500, !autoConfirmed_ ? Action::key(0x70) : Action{}, L"等待托管开箱");
        }
        if (auto p = findTextButton(frame.pixels(), returnButton, returnStyle))
            return wait(now, 100, Action::click(*p), L"返回委托列表");
        for (Page page : {Page::material, Page::boss, Page::equipment}) {
            if (Navigation::visible(frame, page) || commissionPageFallback(frame, page)) {
                phase_ = Phase::start;
                return wait(now, 100);
            }
        }
        return wait(now, 100);
    }
    if (phase_ == Phase::exit) {
        const auto tick = nav.go(frame, Page::main, now);
        if (tick.status == Status::failed)
            return fail(tick.detail);
        if (tick.status != Status::done)
            return tick;
        phase_ = Phase::done;
        return {Status::done, {}, 0, L"委托每日已完成"};
    }
    return wait(now, 100);
}
} // namespace lite::daily
