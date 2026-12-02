#include "schedule/flyout.h"
#include "tray_panel.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::schedule;
void check(bool yes,const char* what){if(!yes)throw std::runtime_error(what);}
struct Store final : Backend {
    std::vector<Entry> rows;
    int writes{}, opens{};
    bool reject{};
    bool list(std::vector<Entry>& out) override {++opens;out=rows;return true;}
    bool save(std::wstring& key,const Timing& t) override {
        if(reject)return false;
        if(key.empty()){
            key=L"local";Entry e;e.key=key;e.name=L"我的日常";e.group=L"ok-ap-lite";e.timing=t;
            rows.push_back(std::move(e));++writes;return true;
        }
        for(auto& e:rows)if(e.key==key && e.editable){e.timing=t;++writes;return true;}
        return false;
    }
    bool enable(const std::wstring& key,bool set) override {
        for(auto& e:rows)if(e.key==key && e.editable){e.enabled=set;++writes;return true;}
        return false;
    }
    bool erase(const std::wstring& key) override {
        const auto it=std::find_if(rows.begin(),rows.end(),[&](const Entry& e){return e.key==key && e.editable;});
        if(it==rows.end())return false;
        rows.erase(it);++writes;return true;
    }
    std::wstring message() const override {return L"写入失败";}
};
struct Menu {
    Store store;
    Flyout flyout{store};
    TrayDetailRow find(int parent,std::wstring_view label) {
        std::vector<TrayDetailRow> rows;
        check(flyout.children(parent,rows),"missing submenu");
        auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.label==label;});
        if(it==rows.end())throw std::runtime_error("missing field");
        return *it;
    }
    TrayDetailRow field(std::wstring_view label){return find(kScheduleRow,label);}
};
void roundTrip() {
    Menu m;std::wstring error;
    auto time=m.field(L"执行时间"),frequency=m.field(L"重复");
    check(time.kind==TrayRowKind::text && time.value==L"09:00" && m.store.writes==0,"opening must not create a plan");
    check(!m.flyout.commit(time.id,L"24:00",error) && m.store.writes==0,"invalid time");
    check(m.flyout.commit(time.id,L"7:05",error) && m.field(L"执行时间").value==L"07:05","inline time edit");
    m.flyout.activate(m.find(frequency.id,L"自定义间隔").id);
    check(m.flyout.commit(m.field(L"间隔小时").id,L"2",error) && m.store.writes==0,"draft changed the scheduler");
    m.flyout.activate(m.field(L"创建计划").id);
    check(m.store.rows.size()==1 && m.store.rows[0].timing.hour==7 && m.store.rows[0].timing.hours==2,"create current draft");
    m.store.reject=true;
    check(!m.flyout.commit(time.id,L"08:45",error) && m.store.rows[0].timing.hour==7 && !error.empty(),"failed write lost time");
    m.store.reject=false;
    check(m.flyout.commit(time.id,L"08:45",error) && m.store.rows[0].timing.minute==45,"edit saved plan");
    m.flyout.activate(m.field(L"启用计划").id);
    check(!m.store.rows[0].enabled,"toggle plan");
    const auto more=m.field(L"更多操作");
    const auto remove=m.find(more.id,L"删除计划");
    const int confirm=m.find(remove.id,L"确认删除").id;
    m.flyout.activate(m.find(remove.id,L"取消").id);
    check(!m.flyout.activate(confirm) && m.store.rows.size()==1,"stale confirmation after cancel");
    m.flyout.activate(m.find(remove.id,L"确认删除").id);
    check(m.store.rows.empty() && m.field(L"执行时间").value==L"09:00","delete and return to new-plan fields");
}
void readOnly() {
    Menu m;Entry outside;outside.group=L"ok-other";outside.key=L"foreign";outside.name=L"已有计划";
    outside.editable=false;outside.nextRun=L"tomorrow";m.store.rows.push_back(outside);
    const auto time=m.field(L"执行时间");
    std::wstring error;
    check(time.disabled && !m.flyout.commit(time.id,L"12:05",error) && m.store.writes==0,"foreign plan changed");
    const auto more=m.field(L"更多操作");
    check(m.find(more.id,L"下次运行").value==L"tomorrow" && m.find(more.id,L"删除计划").disabled,"read-only details");
}
void switchPlans() {
    Menu m;
    for(int i=0;i<13;++i) {
        Entry e;e.key=e.name=L"日常 "+std::to_wstring(i);e.group=L"ok-ap-lite";m.store.rows.push_back(e);
    }
    const int plan=m.field(L"计划").id;
    const int remove=m.find(m.field(L"更多操作").id,L"删除计划").id;
    const int confirm=m.find(remove,L"确认删除").id;
    check(m.flyout.activate(m.find(plan,L"下一页").id),"next plan page");
    check(m.flyout.activate(m.find(plan,L"日常 12").id),"select plan on next page");
    check(!m.flyout.activate(confirm) && m.store.rows.size()==13,"stale confirmation erased a different plan");
    check(m.flyout.activate(m.find(plan,L"上一页").id) && m.find(plan,L"日常 0").id>0,"previous plan page");
}
}
int main(){
    try {roundTrip();readOnly();switchPlans();std::puts("Compact schedule menu: inline time, drafts, paging, edit, read-only plans and confirmation passed.");}
    catch(const std::exception& e){std::fprintf(stderr,"Compact schedule: %s\n",e.what());return 1;}
    return 0;
}
