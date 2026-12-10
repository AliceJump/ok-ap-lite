#include "navigation.h"
#include "commission.h"
#include <array>
#include <algorithm>

namespace lite::daily {
namespace {
constexpr std::size_t size = static_cast<std::size_t>(Page::count);
std::optional<Rect> earlyHome(Frame& frame) {
    if(!frame.find("menu_backpack",{},Filter::white,.88)) return {};
    return frame.find("menu_home_legacy",{},Filter::gray,.88);
}
struct Edge {
    Page from, to;
    Action action;
    const char* scrollFeature{};
};
Edge key(Page from, Page to, int vk) { return {from, to, Action::key(vk)}; }
Edge click(Page from, Page to, double x, double y, double x2, double y2) {
    return {from, to, Action::click(center(relative(x,y,x2,y2)))};
}
const Edge edges[]{
    key(Page::main,Page::menu,0x1b), key(Page::menu,Page::main,0x1b),
    click(Page::menu,Page::home,.2932,.8861,.3099,.9204), key(Page::home,Page::menu,0x1b),
    click(Page::home,Page::buildings,.1010,.6648,.1292,.6907), key(Page::buildings,Page::home,0x1b),
    {Page::buildings,Page::crafting,{},"home_building_crafting_table"}, key(Page::crafting,Page::buildings,0x1b),
    {Page::buildings,Page::pot,{},"home_building_pot"}, key(Page::pot,Page::buildings,0x1b),
    click(Page::home,Page::restaurant,.7229,.8731,.7510,.9083), key(Page::restaurant,Page::home,0x1b),
    click(Page::home,Page::homeOrder,.7917,.8769,.8130,.9120), key(Page::homeOrder,Page::home,0x1b),
    key(Page::main,Page::commission,0x73), key(Page::commission,Page::main,0x1b),
    key(Page::material,Page::commission,0x1b), key(Page::boss,Page::commission,0x1b), key(Page::equipment,Page::commission,0x1b),
    click(Page::commission,Page::material,.6635,.6713,.7042,.7074),
    click(Page::boss,Page::material,.3000,.9398,.3208,.9565), click(Page::equipment,Page::material,.3000,.9398,.3208,.9565),
    click(Page::material,Page::boss,.4932,.9361,.5146,.9602), click(Page::equipment,Page::boss,.4932,.9361,.5146,.9602),
    click(Page::material,Page::equipment,.6885,.9389,.7089,.9593), click(Page::boss,Page::equipment,.6885,.9389,.7089,.9593),
    click(Page::menu,Page::mail,.1401,.0972,.1563,.1194), key(Page::mail,Page::menu,0x1b),
    key(Page::main,Page::shop,0x75), key(Page::shop,Page::main,0x1b),
    key(Page::main,Page::activity,0x74), key(Page::activity,Page::main,0x1b),
    key(Page::main,Page::pass,0x71), key(Page::pass,Page::main,0x1b),
    click(Page::login,Page::main,.4786,.8722,.5245,.9120),
    click(Page::smallMonthCard,Page::main,.4786,.8722,.5245,.9120)
};

std::array<const Edge*,size> routes(Page destination) {
    std::array<const Edge*,size> next{};
    std::array<Page,size> queue{};
    std::size_t count=1;
    queue[0]=destination;
    for (std::size_t i=0; i<count; ++i) {
        for (const auto& edge : edges) {
            auto& known=next[static_cast<std::size_t>(edge.from)];
            if (edge.to != queue[i] || edge.from == destination || known) continue;
            known=&edge;
            queue[count++]=edge.from;
        }
    }
    return next;
}
} // namespace

const wchar_t* Navigation::name(Page page) {
    constexpr const wchar_t* names[]{L"未知",L"主界面",L"菜单",L"家园",L"家园建筑",L"制作台",L"烹饪锅",L"餐厅",
        L"委托",L"材料委托",L"首领委托",L"装备委托",L"邮件",L"商店",L"活跃",L"大月卡",L"登录",L"小月卡",L"家园订单"};
    static_assert(std::size(names)==size);
    return static_cast<std::size_t>(page)<size ? names[static_cast<std::size_t>(page)] : names[0];
}

bool Navigation::visible(Frame& f,Page page) {
    auto seen=[&](const char* name, Rect area={}, Filter filter=Filter::color, double threshold=.8) {
        return f.find(name,area,filter,threshold).has_value();
    };
    switch(page) {
        case Page::main: return seen("char_button",{},Filter::white);
        case Page::menu: return seen("menu_backpack",relative(.55,.85,.65,.95),Filter::white) || earlyHome(f).has_value();
        case Page::home: return seen("home_kibo_manage");
        case Page::homeOrder: return seen("home_order_sell");
        case Page::buildings: return seen("home_building_check");
        case Page::crafting: return seen("home_building_crafting_table",relative(.1224,.3454,.2010,.4389),Filter::color,.6);
        case Page::pot: return seen("home_building_pot",relative(.1224,.3454,.2010,.4389),Filter::color,.6);
        case Page::restaurant: return seen("home_restaurant_check");
        case Page::commission: return seen("commission_check");
        case Page::material: return seen("commission_daily_material_check") || commissionPageFallback(f,page);
        case Page::boss: return seen("commission_daily_boss_check") || commissionPageFallback(f,page);
        case Page::equipment: return seen("commission_daily_equipment_check") || commissionPageFallback(f,page);
        case Page::mail: return seen("mail_all_icon",{},Filter::white) || seen("mail_button_claim_all",{},Filter::white);
        case Page::shop: return seen("shop_check",{},Filter::white);
        case Page::activity: return seen("active_check");
        case Page::pass:
            for (const char* name : {"big_month_card_task_check","big_month_card_reward_check","big_month_card_check"}) {
                Rect area{};
                if (const auto g=f.geometry(name)) area={g->x-31,g->y-5,g->w+62,g->h+10};
                if (seen(name,area)) return true;
            }
            return false;
        case Page::login: return seen("login_out");
        case Page::smallMonthCard: return seen("small_month_card");
        default: return false;
    }
}

Tick Navigation::go(Frame& frame,Page dest,std::uint64_t now,unsigned timeoutMs,unsigned settleMs) {
    return advance(frame,dest,now,timeoutMs,settleMs,false,false,false);
}

Tick Navigation::ensureMain(Frame& frame,std::uint64_t now,bool loggedIn,unsigned timeoutMs,bool allowEscape) {
    return advance(frame,Page::main,now,timeoutMs,1500,true,loggedIn,allowEscape);
}

Tick Navigation::advance(Frame& frame,Page dest,std::uint64_t now,unsigned timeoutMs,unsigned settleMs,
                         bool recoverMain,bool loggedIn,bool allowEscape) {
    if (dest==Page::unknown || dest==Page::count) return {Status::failed,{},0,L"目标界面无效"};
    if (destination_!=dest) { reset(); destination_=dest; started_=now; }
    if (now-started_ >= timeoutMs) {
        reset();
        return {Status::failed,{},0,recoverMain ? L"返回主界面超时" : L"切换界面超时"};
    }
    if (now<next_) return {Status::running,{},static_cast<unsigned>(next_-now),name(dest)};
    if (frame.loading()) {
        unknownSince_.reset();
        mainSince_.reset();
        return {Status::running,{},100,L"游戏加载中"};
    }
    if (recoverMain && dest == Page::main && awaitingReward_) {
        if (frame.find("claim_popup", {}, Filter::color, .97)) {
            awaitingReward_ = false;
            settlingLogin_ = true;
            mainSince_.reset();
            unknownSince_.reset();
            next_ = now + settleMs;
            return {Status::running, Action::click(center(relative(.4786, .8722, .5245, .9120))), settleMs, name(dest)};
        }
        return {Status::running, {}, 100, name(dest)};
    }
    if (visible(frame,dest)) {
        if (recoverMain && dest == Page::main && settlingLogin_) {
            unknownSince_.reset();
            if (!mainSince_ || now < lastMain_ || now - lastMain_ >= 1500)
                mainSince_ = now;
            lastMain_ = now;
            if (now - *mainSince_ < 1500)
                return {Status::running, {}, 100, name(dest)};
        }
        reset();
        return {Status::done,{},0,name(dest)};
    }
    mainSince_.reset();
    const auto next=routes(dest);
    for (std::size_t i=1; i<size; ++i) {
        const auto* edge=next[i];
        if (!edge)continue;
        try {
            if(!visible(frame,static_cast<Page>(i)))continue;
        } catch(const OcrUnavailable&) {
            // A candidate commission page can have a text fallback. Continue
            // looking for other routes recognized from their visual markers.
            continue;
        }
        unknownSince_.reset();
        if (recoverMain && dest == Page::main) {
            if (edge->from == Page::login)
                settlingLogin_ = true;
            else if (edge->from == Page::smallMonthCard) {
                settlingLogin_ = true;
                awaitingReward_ = true;
            }
        }
        Action action=edge->action;
        if (edge->from==Page::menu && edge->to==Page::home) {
            // In the earlier public menu frame the next slot is the handbook.
            // Click the matched home icon on that layout.
            if(auto home=earlyHome(frame))action=Action::click(center(*home));
        }
        if (edge->scrollFeature) {
            const auto area=relative(.0880,.1213,.7995,.8694);
            const auto item=frame.find(edge->scrollFeature,area);
            action=item ? Action::click(center(*item)) : Action::scroll(center(area),-3);
        }
        next_=now+settleMs;
        return {Status::running,action,settleMs,name(dest)};
    }
    if (!unknownSince_) unknownSince_=now;
    if (now-*unknownSince_>3000) {
        if (!recoverMain) { reset(); return {Status::failed,{},0,L"无法识别当前界面"}; }
        Action action;
        if (!loggedIn && frame.find("login_out",relative(.92,.65,.99,.99),Filter::white))
            action=Action::click({960,540});
        if (action.kind==Action::Kind::none) {
            for (const char* feature:{"confirm_button","confirm_button_2","confirm_button_3"}) {
                const auto box=frame.geometry(feature);
                if (!box) continue;
                // Same annotated game button and variance as the upstream
                // recovery. Other transactions have their own guarded state.
                const int x=std::max(0,box->x-38), y=std::max(0,box->y-11);
                const Rect area{x,y,std::min(1920,box->x+box->w+38)-x,std::min(1080,box->y+box->h+11)-y};
                if (auto match=frame.find(feature,area)) { action=Action::click(center(*match));break; }
            }
        }
        if (action.kind==Action::Kind::none && frame.find("claim_popup",{},Filter::color,.97))
            action=Action::click(center(relative(.4786,.8722,.5245,.9120)));
        if (action.kind==Action::Kind::none && allowEscape) action=Action::key(0x1b);
        unknownSince_.reset();
        next_=now+(action.kind==Action::Kind::none?100:settleMs);
        return {Status::running,action,static_cast<unsigned>(next_-now),L"正在恢复主界面"};
    }
    return {Status::running,{},100,name(dest)};
}
} // namespace lite::daily
