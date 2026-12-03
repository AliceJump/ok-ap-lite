#include "flyout.h"
#include "../i18n/text.h"
#include "../tray_panel.h"
#include <algorithm>
#include <cwchar>

namespace lite::schedule {
namespace {
enum Row {
    plan=10000, frequency, clockTime, days, hours, limit, exitAfter, headless,
    enabled, create, more, refresh, remove, confirmRemove, cancelRemove,
    newDraft, state, lastRun, nextRun, lastResult, message, previousPage, nextPage, frequencyBegin=10100
};
constexpr std::size_t pageSize=12;
constexpr const wchar_t* frequencies[]{L"每天",L"每周一",L"每月 1 日",L"单次",L"自定义间隔"};
using Kind=TrayRowKind;
std::wstring clockLabel(const Timing& t) {
    wchar_t value[16]{};
    std::swprintf(value,std::size(value),L"%02d:%02d",t.hour,t.minute);
    return value;
}
bool decimal(std::wstring_view value,int maximum,int& result) {
    if(value.empty() || value.size()>3)return false;
    int n=0;
    for(const auto c:value) {
        if(c<L'0' || c>L'9')return false;
        n=n*10+int(c-L'0');
    }
    if(n>maximum)return false;
    result=n;return true;
}
bool readClock(std::wstring_view text,Timing& t) {
    std::wstring normalized(text);
    for (auto& ch : normalized) if (ch == L'：') ch = L':';
    const std::wstring_view view(normalized);
    const auto colon=view.find(L':');
    if(colon<1 || colon>2 || view.size()!=colon+3)return false;
    int h{},m{};
    if(!decimal(view.substr(0,colon),23,h) || !decimal(view.substr(colon+1),59,m))return false;
    t.hour=h;t.minute=m;return true;
}
}

const Flyout::Item* Flyout::selected() const {
    if(creating_)return nullptr;
    const auto it=std::find_if(items_.begin(),items_.end(),[&](const Item& i){return i.row==selectedRow_;});
    return it==items_.end()?nullptr:&*it;
}

bool Flyout::reload(const std::wstring& wanted,const std::wstring& group) {
    pendingRemoval_=0;
    std::vector<Entry> fresh;
    if(!backend_.list(fresh)) {feedback_=backend_.message();return false;}
    std::vector<Item> replacement;
    for(auto& entry:fresh) {
        const auto found=std::find_if(items_.begin(),items_.end(),[&](const Item& old){
            return old.plan.key==entry.key && old.plan.group==entry.group;
        });
        if(found==items_.end() && nextRow_>=20000) {feedback_=L"计划数量超出菜单范围";return false;}
        const int id=found!=items_.end()?found->row:nextRow_++;
        if(!wanted.empty() && entry.key==wanted && (group.empty()?entry.editable:entry.group==group)) {
            selectedRow_=id;creating_=false;
        }
        replacement.push_back({std::move(entry),id});
    }
    items_=std::move(replacement);
    firstVisible_=std::min(firstVisible_,(items_.empty()?0:(items_.size()-1)/pageSize)*pageSize);
    if(!creating_ && !selected()) {
        if(items_.empty()){creating_=true;selectedRow_=0;draft_=Timing{};}
        else selectedRow_=items_.front().row;
    }
    loaded_=true;feedback_.clear();return true;
}

bool Flyout::children(int parent,std::vector<TrayDetailRow>& rows) {
    if(parent!=kScheduleRow && parent!=plan && parent!=frequency && parent!=more && parent!=remove)return false;
    if(!loaded_)reload();
    const auto* item=selected();
    const bool canEdit=loaded_ && (creating_ || (item && item->plan.editable));
    const Timing& t=item?item->plan.timing:draft_;
    auto add=[&](int id,Kind kind,const wchar_t* label,std::wstring value={},bool on=false,bool disabled=false){
        rows.push_back({id,kind,i18n::tr(label),std::move(value),{},on,disabled});
    };
    const auto label=[&](const Item& i){return i.plan.editable ? i.plan.name : i.plan.group+L" · "+i.plan.name;};
    if(parent==kScheduleRow) {
        add(plan,Kind::branch,L"计划",item?label(*item):i18n::tr(L"新计划"));
        add(frequency,Kind::branch,L"重复",i18n::tr(frequencies[static_cast<unsigned>(t.frequency)]),false,!canEdit);
        add(clockTime,Kind::text,L"执行时间",clockLabel(t),false,!canEdit);
        if(t.frequency==Frequency::custom) {
            add(days,Kind::number,L"间隔天数",std::to_wstring(t.days),false,!canEdit);
            add(hours,Kind::number,L"间隔小时",std::to_wstring(t.hours),false,!canEdit);
        }
        add(limit,Kind::number,L"任务时限（小时）",std::to_wstring(t.timeoutHours),false,!canEdit);
        add(headless,Kind::toggle,L"无界面运行",{},t.headless,!canEdit);
        add(exitAfter,Kind::toggle,L"完成后退出",{},t.exitAfter,!canEdit);
        if(creating_)add(create,Kind::action,L"创建计划",{},false,!canEdit);
        else if(item)add(enabled,Kind::toggle,L"启用计划",{},item->plan.enabled,!canEdit);
        add(more,Kind::branch,L"更多操作");
        if(!feedback_.empty())add(message,Kind::action,feedback_.c_str(),{},false,true);
    } else if(parent==plan) {
        if(firstVisible_)add(previousPage,Kind::action,L"上一页");
        const auto end=std::min(firstVisible_+pageSize,items_.size());
        for(auto pos=firstVisible_;pos<end;++pos) {
            const auto& i=items_[pos];
            rows.push_back({i.row,Kind::choice,label(i),{},i.plan.group,!creating_ && i.row==selectedRow_,false});
        }
        if(end<items_.size())add(nextPage,Kind::action,L"下一页");
        add(newDraft,Kind::choice,L"新增计划",{},creating_);
    } else if(parent==frequency) {
        for(int i=0;i<static_cast<int>(std::size(frequencies));++i)
            add(frequencyBegin+i,Kind::choice,frequencies[i],{},static_cast<int>(t.frequency)==i,!canEdit);
    } else if(parent==more) {
        if(item) {
            if(!item->plan.state.empty())add(state,Kind::action,L"状态",i18n::tr(item->plan.state.c_str()),false,true);
            if(!item->plan.nextRun.empty())add(nextRun,Kind::action,L"下次运行",item->plan.nextRun,false,true);
            if(!item->plan.lastRun.empty()) {
                add(lastRun,Kind::action,L"上次运行",item->plan.lastRun,false,true);
                add(lastResult,Kind::action,L"结果",std::to_wstring(item->plan.lastResult),false,true);
            }
        }
        add(refresh,Kind::action,L"刷新");
        if(item)add(remove,Kind::branch,L"删除计划",{},false,!item->plan.editable);
    } else {
        if(!item || !item->plan.editable)return false;
        pendingRemoval_=item->row;
        add(confirmRemove,Kind::choice,L"确认删除",item->plan.name);
        add(cancelRemove,Kind::choice,L"取消");
    }
    return true;
}

bool Flyout::save(const Timing& t,std::wstring& error) {
    if(!loaded_ || !valid(t)) {error=L"请输入有效的时间、间隔和时限。";return false;}
    if(creating_) {draft_=t;feedback_.clear();return true;}
    const auto* entry=selected();
    if(!entry || !entry->plan.editable){error=L"只读";return false;}
    auto key=entry->plan.key;
    const auto group=entry->plan.group;
    if(!backend_.save(key,t)){error=backend_.message();feedback_=error;return false;}
    if(!reload(key,group)){error=feedback_;return false;}
    return true;
}

bool Flyout::activate(int row) {
    if(row<plan || row>=20000)return false;
    const int armed=pendingRemoval_;
    pendingRemoval_=0;
    if(row==refresh){reload();return true;}
    if(!loaded_)return false;
    if(row==previousPage && firstVisible_>=pageSize){firstVisible_-=pageSize;return true;}
    if(row==nextPage && firstVisible_+pageSize<items_.size()){firstVisible_+=pageSize;return true;}
    if(row==newDraft) {draft_=Timing{};selectedRow_=0;creating_=true;feedback_.clear();return true;}
    auto it=std::find_if(items_.begin(),items_.end(),[&](const Item& i){return i.row==row;});
    if(it!=items_.end()){selectedRow_=it->row;creating_=false;feedback_.clear();return true;}
    const auto* item=selected();
    if(row==cancelRemove)return true;
    if(!creating_ && (!item || !item->plan.editable))return false;
    if(row==create && creating_) {
        std::wstring key;
        if(!backend_.save(key,draft_))feedback_=backend_.message();
        else reload(key);
        return true;
    }
    if(row==enabled || row==confirmRemove) {
        if(!item || (row==confirmRemove && armed!=item->row))return false;
        const auto key=item->plan.key,group=item->plan.group;
        if(!(row==enabled ? backend_.enable(key,!item->plan.enabled) : backend_.erase(key)))feedback_=backend_.message();
        else reload(key,group);
        return true;
    }
    auto t=item?item->plan.timing:draft_;
    if(row==headless)t.headless=!t.headless;
    else if(row==exitAfter)t.exitAfter=!t.exitAfter;
    else if(row>=frequencyBegin && row<frequencyBegin+static_cast<int>(std::size(frequencies)))
        t.frequency=static_cast<Frequency>(row-frequencyBegin);
    else return false;
    std::wstring error;save(t,error);if(!error.empty())feedback_=std::move(error);
    return true;
}

bool Flyout::commit(int row,const std::wstring& value,std::wstring& error) {
    const auto* item=selected();
    auto t=item?item->plan.timing:draft_;
    if(row==clockTime){
        if(!readClock(value,t)){error=L"请输入 00:00 到 23:59 的时间。";return false;}
    } else if(row==days || row==hours || row==limit) {
        auto& target=row==days?t.days:row==hours?t.hours:t.timeoutHours;
        if(!decimal(value,row==days?365:row==hours?23:12,target)){
            error=L"请输入有效的时间、间隔和时限。";return false;
        }
    } else return false;
    return save(t,error);
}
} // namespace lite::schedule
