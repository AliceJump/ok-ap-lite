#include "character_flyout.h"
#include "party_snapshot.h"
#include "../i18n/text.h"
#include "../local_files.h"
#include "../realtime/wake.h"
#include "../tray_panel.h"
#include <algorithm>
#include <cmath>

namespace lite::combat {
namespace {
constexpr int takeRow=20000,historyRow=20001,firstSlot=20010,nextPage=20020,previousPage=20021,
              eraseRow=20022,confirmErase=20023,previewRow=20024,reloadRow=20025,firstChoice=20100,
              firstHistorical=21000,maxHistorical=29999;
constexpr std::size_t pageSize=8;
constexpr UINT dataChanged=WM_APP+0x163,captureChanged=WM_APP+0x164;
std::wstring tr(const wchar_t* text){return i18n::tr(text);}
std::wstring name(const BindingInfo& record) {
    const auto c=characterByName(record.binding);
    return c==Character::base && record.binding!="BaseChar" ? files::fromUtf8(record.binding)
                                                          : tr(characters[static_cast<std::size_t>(c)].display);
}
std::uint32_t stableHash(const std::string& s) {
    std::uint32_t h=2166136261u;
    for(unsigned char c:s){h^=c;h*=16777619u;}
    return h;
}
TrayDetailRow row(int id,TrayRowKind kind,std::wstring label,std::wstring value={},std::wstring help={},
                  bool checked=false,bool disabled=false,bool image=false) {
    return {id,kind,std::move(label),std::move(value),std::move(help),checked,disabled,image};
}
bool accepts(HWND w,const std::wstring& path) {
    return isGameWindow(w) && (path.empty() || !_wcsicmp(device::processPath(w).c_str(),path.c_str()));
}
device::GameWindow selected(HWND w) {
    RECT r{};DWORD pid{};
    const auto thread=GetWindowThreadProcessId(w,&pid);
    if(!thread || !pid || !GetClientRect(w,&r))return {};
    return {w,pid,thread,r.right-r.left,r.bottom-r.top,IsIconic(w)!=FALSE};
}
struct Candidates {const std::wstring& path; HWND last{};int count{};};
BOOL CALLBACK enumerate(HWND w,LPARAM param) {
    auto& c=*reinterpret_cast<Candidates*>(param);
    if(accepts(w,c.path)){c.last=w;++c.count;}
    return c.count<=1;
}
class WindowsCapture final:public CharacterCapturePort {
public:
    std::uint64_t now() const override{return realtime::nowMs();}
    PartyTarget select(HWND preferred,const std::wstring& path) override {
        if(accepts(preferred,path))return {selected(preferred)};
        if(auto current=GetForegroundWindow();accepts(current,path))return {selected(current)};
        Candidates c{path};
        EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),enumerate,reinterpret_cast<LPARAM>(&c));
        return {c.count==1?selected(c.last):device::GameWindow{},c.count>1};
    }
    bool valid(device::GameWindow game) const override {
        DWORD pid{};
        return game && GetWindowThreadProcessId(game.hwnd,&pid)==game.thread && pid==game.pid && isGameWindow(game.hwnd);
    }
    HWND foreground() const override{return GetForegroundWindow();}
    void focus(device::GameWindow game) override{device::requestGameForeground(game);}
    PartyRead sample(device::GameWindow game,device::CaptureMode mode,std::uint64_t after,PartySnapshot& out) override {
        if(!valid(game) || foreground()!=game.hwnd)return PartyRead::changed;
        screen_.setCaptureMode(mode);
        const auto bound=screen_.bindForScreenshot(game.hwnd);
        if(bound==BindResult::capturePending)return PartyRead::waiting;
        if(bound==BindResult::wrongAspectRatio)return PartyRead::wrongAspect;
        if(bound!=BindResult::ready)return PartyRead::changed;
        if(const auto stamp=screen_.captureTimeSeconds();stamp && *stamp*1000.0+1<static_cast<double>(after))return PartyRead::waiting;
        if(!PartySnapshot::uncovered(game.hwnd,screen_))return PartyRead::obscured;
        return out.take(screen_) && valid(game) && foreground()==game.hwnd ? PartyRead::ready : PartyRead::changed;
    }
    void release() override{screen_.release();}
private:
    ScreenReader screen_;
};
}
CharacterFlyout::CharacterFlyout(CharacterLibrary& library):library_(library){}
CharacterFlyout::CharacterFlyout(CharacterLibrary& library,CharacterCapturePort& capture):library_(library),capture_(&capture){}
CharacterFlyout::~CharacterFlyout(){
    if(owner_ && capturing())KillTimer(owner_,characterFlyoutCaptureTimer);
    if(capture_)capture_->release();
}
void CharacterFlyout::rememberTeam(){
    adoptedRecent_=library_.recentBindings(slots_,confidence_);
}
bool CharacterFlyout::index() {
    if(indexed_)return true;
    if(!adoptedRecent_)rememberTeam();
    if(!library_.listBindings(items_)) {
        note_=tr(L"头像库读取失败，请检查后重试。");
        return false;
    }
    indexed_=true;
    for(auto& id:slots_)if(!id.empty() && !binding(id))id.clear();
    if(!selected_.empty() && !binding(selected_)){selected_.clear();armedDelete_.clear();}
    return true;
}
const BindingInfo* CharacterFlyout::binding(const std::string& id) const {
    if(id.empty())return nullptr;
    auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& e){return e.id==id;});
    return it==items_.end()?nullptr:&*it;
}
std::string CharacterFlyout::rowKey(int id) const {
    if(id>=firstSlot && id<firstSlot+3)return slots_[static_cast<std::size_t>(id-firstSlot)];
    if(id==previewRow)return selected_;
    for(const auto& shown:shown_)if(shown.first==id)return shown.second;
    return {};
}
void CharacterFlyout::history(std::vector<TrayDetailRow>& out) {
    if(items_.empty())return;
    const auto pages=(items_.size()+pageSize-1)/pageSize;
    page_=std::min(page_,pages-1);
    const auto begin=page_*pageSize,end=std::min(begin+pageSize,items_.size());
    std::vector<std::pair<int,std::string>> next;
    for(std::size_t i=begin;i<end;++i) {
        auto old=std::find_if(shown_.begin(),shown_.end(),[&](const auto& pair){return pair.second==items_[i].id;});
        if(old!=shown_.end())next.push_back(*old);
    }
    if(page_)out.push_back(row(previousPage,TrayRowKind::action,tr(L"上一页")));
    for(std::size_t i=begin;i<end;++i) {
        const auto& item=items_[i];
        auto old=std::find_if(next.begin(),next.end(),[&](const auto& pair){return pair.second==item.id;});
        int code{};
        if(old!=next.end())code=old->first;
        else{
            code=firstHistorical+static_cast<int>(stableHash(item.id)%(maxHistorical-firstHistorical+1));
            while(std::any_of(next.begin(),next.end(),[&](const auto& pair){return pair.first==code;}))
                code=code==maxHistorical?firstHistorical:code+1;
            next.emplace_back(code,item.id);
        }
        out.push_back(row(code,TrayRowKind::branch,name(item),files::fromUtf8(item.id.substr(0,8)),
                          files::fromUtf8(item.id)+L".png",false,capturing(),item.hasPng));
    }
    if(page_+1<pages)out.push_back(row(nextPage,TrayRowKind::action,tr(L"下一页")));
    shown_=std::move(next);
}
void CharacterFlyout::roles(bool historical,std::vector<TrayDetailRow>& out) {
    const auto* record=binding(selected_);
    if(!record)return;
    out.push_back(row(previewRow,TrayRowKind::action,tr(L"当前绑定"),name(*record),files::fromUtf8(record->id)+L".png",
                      false,true,record->hasPng));
    for(std::size_t i=0;i<characters.size();++i) {
        const auto& c=characters[i];
        out.push_back(row(firstChoice+static_cast<int>(i),TrayRowKind::choice,tr(c.display),{},tr(L"为这个头像选择角色策略。"),
                          c.name==record->binding,capturing()));
    }
    if(historical){
        const bool confirm=!armedDelete_.empty() && armedDelete_==selected_;
        out.push_back(row(eraseRow,TrayRowKind::action,tr(confirm?L"取消删除":L"删除头像"),{},files::fromUtf8(record->id),false,capturing()));
        if(confirm)out.push_back(row(confirmErase,TrayRowKind::action,tr(L"确认删除此头像"),{},files::fromUtf8(record->id),false,capturing()));
    }
}
bool CharacterFlyout::children(int parent,std::vector<TrayDetailRow>& out) {
    if(parent!=kCharactersRow && parent!=historyRow && !(parent>=firstSlot && parent<firstSlot+3) &&
       !(parent>=firstHistorical && parent<=maxHistorical))return false;
    if(!index()){
        out.push_back(row(reloadRow,TrayRowKind::action,tr(L"重新读取头像库"),{},note_));
        return true;
    }
    if(parent==kCharactersRow) {
        out.push_back(row(takeRow,TrayRowKind::action,tr(capturing()?L"取消截取":L"截取队伍头像"),{},
                          note_.empty()?tr(L"将选定游戏置前，并截取当前三个队伍头像。"):note_));
        for(std::size_t i=0;i<slots_.size();++i){
            const auto* record=binding(slots_[i]);
            auto help=record?files::fromUtf8(record->id)+L".png":tr(L"请在游戏中显示队伍头像后再截图。");
            if(record && confidence_[i]>0)help+=L" · "+tr(L"置信度")+L" "+std::to_wstring(std::lround(confidence_[i]*100))+L"%";
            out.push_back(row(firstSlot+static_cast<int>(i),TrayRowKind::branch,tr(L"槽位 ")+std::to_wstring(i+1),
                              record?name(*record):tr(L"待截取"),std::move(help),false,!record || capturing(),record && record->hasPng));
        }
        out.push_back(row(historyRow,TrayRowKind::branch,tr(L"历史头像"),std::to_wstring(items_.size()),
                          tr(L"查看、重新绑定或删除已保存的头像。"),false,items_.empty() || capturing()));
        return true;
    }
    if(parent==historyRow){history(out);return true;}
    const auto id=rowKey(parent);
    if(id!=selected_)armedDelete_.clear();
    selected_=id;roles(parent>=firstHistorical,out);return true;
}
const Portrait* CharacterFlyout::thumbnail(int id) {
    const auto key=rowKey(id);const auto* record=binding(key);
    if(!record || !record->hasPng)return nullptr;
    if(auto hit=previews_.find(key);hit!=previews_.end())return hit->second.get();
    if(previews_.size()>=pageSize+4)previews_.clear();
    auto sample=std::make_unique<Portrait>();
    if(!library_.readStoredPortrait(key,*sample))sample.reset();
    return previews_.emplace(key,std::move(sample)).first->second.get();
}
bool CharacterFlyout::activate(int id,HWND owner,HWND preferred,const std::wstring& executable) {
    if(id<characterFirstRow || id>characterLastRow)return false;
    if(id==reloadRow){indexed_=false;note_.clear();return index();}
    if(!index())return false;
    if(id==takeRow){if(capturing()){cancel(owner);return true;}return begin(owner,preferred,executable);}
    if(capturing())return false;
    if(id==nextPage || id==previousPage) {
        if(id==nextPage){if((page_+1)*pageSize>=items_.size())return false;++page_;}
        else{if(!page_)return false;--page_;}
        previews_.clear();armedDelete_.clear();return true;
    }
    const auto* record=binding(selected_);if(!record)return false;
    if(id>=firstChoice && id<firstChoice+static_cast<int>(characters.size())) {
        const auto chosen=characters[static_cast<std::size_t>(id-firstChoice)].character;
        if(!library_.bind(selected_,chosen,false)){note_=tr(L"保存绑定失败，请检查头像库后重试。");return false;}
        note_=tr(L"角色绑定已保存。");
    }else if(id==eraseRow) {
        if(armedDelete_==selected_)armedDelete_.clear();else armedDelete_=selected_;
        return true;
    }else if(id==confirmErase && armedDelete_==selected_) {
        const auto key=selected_;
        if(!library_.erase(key,false)){note_=tr(L"删除模板失败，请检查头像库后重试。");return false;}
        for(auto& slot:slots_)if(slot==key)slot.clear();
        armedDelete_.clear();selected_.clear();previews_.erase(key);note_=tr(L"头像模板已删除。");
    }else return false;
    indexed_=false;
    if(owner && IsWindow(owner))PostMessageW(owner,dataChanged,2,0);
    return index();
}
bool CharacterFlyout::commit(int,const std::wstring&,std::wstring& error) {
    error.clear();return false;
}
bool CharacterFlyout::begin(HWND owner,HWND preferred,const std::wstring& path) {
    if(!owner || !IsWindow(owner) || capturing())return false;
    if(!capture_){native_=std::make_unique<WindowsCapture>();capture_=native_.get();}
    auto choice=capture_->select(preferred,path);
    if(!choice.game) {
        note_=tr(choice.ambiguous?L"请先切到要截图的游戏，再重新打开角色管理。":L"请先打开游戏并显示队伍头像。");
        return false;
    }
    owner_=owner;target_=choice.game;started_=capture_->now();foregroundSince_=0;requestMode_=mode_;
    previousForeground_=capture_->foreground();sawGame_=false;
    DWORD previousPid{};
    returnToMenu_=previousForeground_ && GetWindowThreadProcessId(previousForeground_,&previousPid) && previousPid==GetCurrentProcessId();
    if(!SetTimer(owner_,characterFlyoutCaptureTimer,60,nullptr)){finish(L"无法启动截图。",false);return false;}
    note_=tr(L"正在截取队伍头像…");
    SendMessageW(owner_,captureChanged,0,0);
    capture_->focus(target_);return true;
}
void CharacterFlyout::poll(HWND owner) {
    if(owner!=owner_ || !capturing())return;
    const auto now=capture_->now();
    const HWND active=capture_->foreground();
    if(!capture_->valid(target_) || now<started_ || now-started_>3500 || (active!=target_.hwnd &&
       (sawGame_ || (active && active!=previousForeground_)))) {
        finish(L"截图已取消，请在游戏显示队伍头像时重试。",false);return;
    }
    if(active!=target_.hwnd)return;
    if(!sawGame_){sawGame_=true;foregroundSince_=now;return;}
    if(now-foregroundSince_<120)return;
    PartySnapshot owned;
    switch(capture_->sample(target_,requestMode_,foregroundSince_,owned)){
        case PartyRead::waiting:return;
        case PartyRead::wrongAspect:finish(L"请将游戏设置为 16:9 后重试。",false);return;
        case PartyRead::obscured:finish(L"队伍头像被其他窗口遮挡，请移开后重试。",false);return;
        case PartyRead::changed:finish(L"游戏画面已切换，请重试。",false);return;
        case PartyRead::ready:break;
    }
    if(capture_->foreground()!=target_.hwnd || !capture_->valid(target_)){finish(L"游戏画面已切换，请重试。",false);return;}
    capture_->release();
    Team team{};
    const bool saved = library_.capture(owned, team);
    if (saved) rememberTeam();
    library_.unload();
    if (!saved) { finish(L"保存队伍头像失败，请检查头像库后重试。", false); return; }
    const bool any=std::any_of(slots_.begin(),slots_.end(),[](const auto& key){return !key.empty();});
    indexed_=false;previews_.clear();
    finish(any?L"队伍头像已更新。":L"请在游戏中显示队伍头像后再截图。",any);
}
void CharacterFlyout::finish(const wchar_t* reason,bool changed) {
    const auto owner=owner_,target=target_.hwnd;
    const bool reopen=returnToMenu_ && capture_ && target && capture_->foreground()==target;
    if(owner && IsWindow(owner))KillTimer(owner,characterFlyoutCaptureTimer);
    if(capture_)capture_->release();
    owner_=nullptr;target_={};previousForeground_=nullptr;returnToMenu_=sawGame_=false;note_=tr(reason);
    if(owner && IsWindow(owner)){
        SendMessageW(owner,captureChanged,0,0);
        if(changed)PostMessageW(owner,dataChanged,2,0);
        if(reopen)PostMessageW(owner,kManageSettings,kCharactersRow,0);
    }
}
void CharacterFlyout::cancel(HWND owner) {
    if(capturing() && (!owner || owner_==owner)){
        returnToMenu_=false;finish(L"截图已取消，请在游戏显示队伍头像时重试。",false);
    }
}
void CharacterFlyout::dismiss() {
    previews_.clear();std::vector<BindingInfo>().swap(items_);shown_.clear();indexed_=false;
    armedDelete_.clear();
    adoptedRecent_=false;
}
}
