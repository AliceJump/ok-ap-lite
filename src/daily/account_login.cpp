#include "account_login.h"
#include "../collection/ocr_fix.h"
#include <algorithm>
#include <cwctype>

namespace lite::daily {
namespace {
std::wstring normalize(std::wstring_view s) {
    std::wstring out;
    for (wchar_t c : s)
        if (!std::iswspace(c) && c != L'　') {
            if (c >= L'０' && c <= L'９')
                c = L'0' + (c - L'０');
            if (c == L'＊' || c == L'•' || c == L'●')
                c = L'*';
            out += static_cast<wchar_t>(std::towlower(c));
        }
    return out;
}
bool matches(std::wstring_view value, std::wstring_view user) {
    auto v = normalize(value), u = normalize(user);
    if (v.empty() || u.empty())
        return false;
    if (ocrfix::literal(u,v))
        return true;
    const auto first = v.find(L'*'), last = v.rfind(L'*');
    if (first != v.npos) {
        if (v.find_first_not_of(L'*', first) != last + 1)
            return false;
        const auto prefix = v.substr(0, first), suffix = v.substr(last + 1);
        if (suffix.size() >= 4 && u.size() == 4 && suffix.substr(suffix.size() - 4) == u)
            return true;
        return prefix.size() + suffix.size() >= 4 && u.size() >= prefix.size() + suffix.size() &&
               u.compare(0, prefix.size(), prefix) == 0 &&
               u.compare(u.size() - suffix.size(), suffix.size(), suffix) == 0;
    }
    return u.size() == 4 && std::all_of(u.begin(), u.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }) &&
           v.size() > 4 && v.compare(v.size() - 4, 4, u) == 0 &&
           std::all_of(v.begin(), v.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}
std::optional<Point> exact(const std::vector<TextHit>& lines, std::initializer_list<const wchar_t*> terms) {
    for (auto& line : lines) {
        const auto s = normalize(line.text);
        for (auto term : terms)
            if (s == normalize(term))
                return center(line.box);
    }
    return {};
}
std::optional<Point> exitWord(const std::vector<TextHit>& lines) {
    return exact(lines, {L"返回登录", L"返回登录界面", L"返回标题", L"返回标题界面", L"退出登录", L"登出",
                         L"返回登入", L"登出帳號", L"タイトルに戻る", L"タイトルへ戻る", L"ログアウト",
                         L"Return to title", L"Back to title screen", L"Log out", L"Sign out", L"Cerrar sesión",
                         L"로그아웃", L"타이틀로 돌아가기"});
}
std::optional<Rect> recordButton(Frame& f) { return f.find("login_in"); }
} // namespace
void AccountLogin::start(std::wstring username, std::uint64_t now) {
    *this = {};
    username_ = std::move(username);
    deadline_ = now + 600000;
}
Tick AccountLogin::send(Action a, Phase next, std::uint64_t now, unsigned delay) {
    needAck_ = true;
    pending_ = next;
    next_ = now + delay;
    return {Status::running, a, delay, L"切换日常账号"};
}
void AccountLogin::acknowledge(bool sent) {
    if (needAck_ && sent) {
        phase_ = pending_;
        if (hint_ == Acknowledged::more)
            openedMore_ = true;
        if (hint_ == Acknowledged::settings)
            openedSettings_ = true;
        if (hint_ == Acknowledged::account)
            openedAccount_ = true;
        if (hint_ == Acknowledged::title)
            returnedTitle_ = true;
    }
    hint_ = Acknowledged::none;
    needAck_ = false;
}
Tick AccountLogin::fail(const wchar_t* why) {
    phase_ = Phase::failed;
    reason_ = why;
    return {Status::failed, {}, 0, why};
}
Tick AccountLogin::step(Frame& f, std::uint64_t now) {
    if (phase_ == Phase::failed)
        return {Status::failed, {}, 0, reason_};
    if (phase_ == Phase::done)
        return {Status::done, {}, 0, L"已核对登录账号"};
    if (now >= deadline_)
        return fail(L"切换账号超时，未开始该账号任务");
    if (now < next_)
        return {Status::running, {}, static_cast<unsigned>(next_ - now), L"等待游戏界面"};
    acknowledge(false);
    auto wait = [&](const wchar_t* msg) {
        next_ = now + 200;
        return Tick{Status::running, {}, 200, msg};
    };
    if (f.loading())
        return wait(L"等待游戏加载");
    if (phase_ == Phase::world) {
        if (Navigation::visible(f, Page::main)) {
            phase_ = Phase::done;
            return {Status::done, {}, 0, L"已核对登录账号"};
        }
        if (Navigation::visible(f, Page::login))
            return send(Action::click(center(relative(.4786, .8722, .5245, .9120))), Phase::world, now, 1500);
        if (f.find("claim_popup", {}, Filter::color, .97))
            return send(Action::click(center(relative(.4786, .8722, .5245, .9120))), Phase::world, now);
        for (auto name : {"confirm_button", "confirm_button_2", "confirm_button_3"})
            if (auto r = f.find(name))
                return send(Action::click(center(*r)), Phase::world, now);
        return wait(L"等待账号进入游戏");
    }
    if (phase_ == Phase::choose) {
        const auto hits = f.ocr(relative(.3702, .5390, .5035, .7178));
        std::optional<Point> row;
        for (auto& hit : hits)
            if (matches(hit.text, username_)) {
                if (row)
                    return fail(L"登录列表中有多个匹配账号，未开始该账号任务");
                row = center(hit.box);
            }
        if (row)
            return send(Action::click(*row), Phase::verify, now);
        return wait(L"等待匹配的已保存账号");
    }
    if (phase_ == Phase::verify) {
        if (auto enter = recordButton(f)) {
            const auto hits = f.ocr(relative(.392, .435, .608, .520));
            if (std::any_of(hits.begin(), hits.end(), [&](auto& h) { return matches(h.text, username_); }))
                return send(Action::click(center(*enter)), Phase::world, now, 1000);
        }
        return wait(L"正在核对已选账号");
    }
    if (auto tab = f.find("account_switch"); tab && recordButton(f))
        return send(Action::click(center(*tab)), Phase::choose, now, 400);
    if (phase_ == Phase::exitPrompt) {
        if (auto accept = f.find("confirm_button_2", relative(.55, .58, .65, .66)))
            return send(Action::click(center(*accept)), Phase::records, now, 1000);
        return wait(L"等待退出确认");
    }
    if (auto logout = f.find("login_out", {}, Filter::inverseWhite)) {
        if (phase_ != Phase::records || !returnedTitle_) {
            if (phase_ == Phase::records)
                hint_ = Acknowledged::title;
            return send(Action::click(center(*logout)), Phase::exitPrompt, now, 350);
        }
    }
    if (phase_ == Phase::records)
        return wait(L"等待登录记录");
    const bool menu = Navigation::visible(f, Page::menu);
    if (phase_ == Phase::locate && !menu && Navigation::visible(f, Page::main))
        return send(Action::key(27), Phase::settings, now, 500);
    if (menu || phase_ == Phase::settings) {
        const auto lines = f.ocr(relative(.015, .04, .985, .976));
        if (auto p = exitWord(lines))
            return send(Action::click(*p), Phase::exitPrompt, now);
        if (!openedAccount_)
            if (auto p = exact(
                    lines, {L"账号", L"帐号", L"帳號", L"账户", L"アカウント", L"Account", L"Cuenta", L"계정"})) {
                hint_ = Acknowledged::account;
                return send(Action::click(*p), Phase::settings, now);
            }
        // Some layouts keep “Settings” as a non-interactive heading above the account tab.
        // Once inside, only the menu itself can justify retrying its Settings button.
        if (!openedAccount_ && (!openedSettings_ || menu))
            if (auto p = exact(lines, {L"设置", L"設定", L"Settings", L"Ajustes", L"설정"})) {
                hint_ = Acknowledged::settings;
                return send(Action::click(*p), Phase::settings, now, 650);
            }
        if (menu && !openedMore_)
            if (auto more = f.find("menu_more", {}, Filter::gray, .77)) {
                hint_ = Acknowledged::more;
                return send(Action::click(center(*more)), Phase::settings, now, 500);
            }
    }
    return wait(L"等待可识别的账号切换入口");
}
} // namespace lite::daily
