#include "combat/character_flyout.h"
#include "combat/party_snapshot.h"
#include "local_files.h"
#include "native_png.h"
#include "tray_panel.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::combat;
namespace fs=std::filesystem;
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
const TrayDetailRow* at(const std::vector<TrayDetailRow>& rows,int id){
    auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.id==id;});
    return it==rows.end()?nullptr:&*it;
}
struct Source final:CharacterCapturePort {
    HWND game{},active{};bool missing{},ambiguous{},same{true};unsigned requests{},reads{},releases{};
    std::uint64_t clock=1000;PartyRead result=PartyRead::ready;
    device::CaptureMode expectedMode=device::CaptureMode::foreground;
    std::vector<std::uint32_t> original;
    std::uint64_t now() const override{return clock;}
    PartyTarget select(HWND hint,const std::wstring&) override{
        ++requests;check(!hint || hint==game,"wrong capture hint");
        return {missing||ambiguous?device::GameWindow{}:device::GameWindow{game,42,7,1920,1080,false},ambiguous};
    }
    bool valid(device::GameWindow chosen) const override{return same && chosen.hwnd==game && chosen.pid==42 && chosen.thread==7;}
    HWND foreground() const override{return active;}
    void focus(device::GameWindow chosen) override{check(valid(chosen),"requested another target");}
    PartyRead sample(device::GameWindow chosen,device::CaptureMode mode,std::uint64_t foregroundSince,PartySnapshot& frame) override{
        ++reads;
        check(valid(chosen) && active==game && clock>=foregroundSince+120 && mode==expectedMode,"capture before settled foreground");
        if(result!=PartyRead::ready)return result;
        copyFrame(frame);
        return result;
    }
    void copyFrame(PartySnapshot& frame) const {
        const auto a=PartySnapshot::area;frame.pixels.resize(a.w*a.h);
        for(int y=0;y<a.h;++y)std::copy_n(original.data()+112*y,a.w,frame.pixels.data()+a.w*y);
    }
    void release() override{++releases;}
};
struct Signals {unsigned captures{},changes{},returns{};};
LRESULT CALLBACK ownerProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_NCCREATE){auto s=reinterpret_cast<CREATESTRUCTW*>(lp);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s->lpCreateParams));}
    auto* state=reinterpret_cast<Signals*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(state){
        if(msg==WM_APP+0x164){++state->captures;return 1;}
        if(msg==WM_APP+0x163 && wp==2){++state->changes;return 1;}
        if(msg==kManageSettings && wp==kCharactersRow){++state->returns;return 1;}
    }
    return DefWindowProcW(w,msg,wp,lp);
}
void pump(){MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}}
std::vector<TrayDetailRow> children(CharacterFlyout& fly,int row){
    std::vector<TrayDetailRow> out;check(fly.children(row,out),"role provider did not own row");return out;
}
struct Test {HDESK desktop;fs::path fixtures,root;};
void failedSaveReleasesLibrary(const fs::path& dir, HWND owner, HWND game, const Source& recorded) {
    fs::create_directories(dir);
    std::string bindings = "{";
    constexpr int count = 64;
    for (int i = 0; i < count; ++i) {
        char id[48]{};
        std::snprintf(id, sizeof(id), "00000000-0000-4000-8000-%012x", i + 1);
        if (i) bindings += ',';
        bindings += "\"" + std::string(id) + "\":\"BaseChar\"";
    }
    const auto index = dir / "bindings.json";
    check(files::write(index, bindings + "}"), "stage capture-failure history");
    struct ReadableIndex {
        HANDLE handle;
        ~ReadableIndex() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } lock{CreateFileW(index.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    check(lock.handle != INVALID_HANDLE_VALUE, "hold the readable index against replacement");
    CharacterLibrary library(dir);
    Source source;
    source.game = game;
    source.active = owner;
    source.original = recorded.original;
    CharacterFlyout fly(library, source);
    check(fly.activate(20000, owner, game, {}), "begin capture of the recorded team");
    source.active = game;
    fly.poll(owner);
    source.clock += 150;
    fly.poll(owner);
    pump();
    check(!fly.capturing() && source.reads == 1 && fly.error().find(L"保存队伍头像失败") != std::wstring::npos,
          "index replacement did not reach the expected save failure");
    check(library.entries().empty() && library.entries().capacity() == 0,
          "a failed capture kept the decoded portrait history resident");
    std::vector<BindingInfo> rows;
    check(library.listBindings(rows) && rows.size() == count, "failed capture changed saved bindings");
}
void pageHistory(const fs::path& root,HWND owner){
    const auto dir=root/"many";fs::create_directories(dir);
    std::string json="{";
    for(unsigned i=1;i<=11;++i){
        char val[48]{};std::snprintf(val,sizeof(val),"00000000-0000-4000-8000-%012x",i);
        json+="\""+std::string(val)+"\":\"BaseChar\"";if(i<11)json+=",";
    }
    check(files::write(dir/"bindings.json",json+"}"),"stage only metadata");
    CharacterLibrary library(dir);CharacterFlyout fly(library);
    auto first=children(fly,20001);
    check(first.size()==9 && at(first,20020) && !at(first,20021),"first page uses eight entries and a next action");
    std::vector<int> original;
    for(auto& row:first)if(row.id>=21000){check(!row.hasImage && !fly.thumbnail(row.id),"absent PNG triggered a preview");original.push_back(row.id);}
    check(fly.activate(20020,owner,nullptr,{}) && children(fly,20001).size()==4 && fly.activate(20021,owner,nullptr,{}),"paged history");
    const auto again=children(fly,20001);
    for(auto id:original)check(at(again,id)!=nullptr,"UUID control identity changed after paging");
    check(library.entries().empty(),"metadata preview loaded decoded history");
}
DWORD WINAPI run(void* raw) {
    auto& t=*static_cast<Test*>(raw);
    try{
        check(SetThreadDesktop(t.desktop)!=FALSE,"attach only private desktop");
        Signals signals;
        WNDCLASSW cls{};cls.lpszClassName=L"OkApCharacterFlyoutFixture";cls.lpfnWndProc=ownerProc;cls.hInstance=GetModuleHandleW(nullptr);
        check(RegisterClassW(&cls)!=0,"private owner class");
        HWND owner=CreateWindowW(cls.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,&signals);
        HWND game=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,nullptr);
        HWND other=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,nullptr);
        check(owner && game && other,"private message owners");
        const auto dir=t.root/"char";CharacterLibrary lib(dir);Source source;source.game=game;source.active=owner;
        source.original.resize(112*226);NativePng f;
        // The first 206 rows are the prior fixture. The bottom 20 also belong to party slot three.
        check(f.read(t.fixtures/"team-cn.png",source.original.data(),112,226),"load source three-slot capture");
        CharacterFlyout fly(lib,source);
        auto list=children(fly,kCharactersRow);
        check(list.size()==5 && at(list,20010)->disabled && at(list,20012)->disabled && !source.requests && !fs::exists(dir),
              "viewing the menu must not capture or create a library");
        source.ambiguous=true;check(!fly.activate(20000,owner,nullptr,{}) && !fly.capturing(),"ambiguous targets must not capture");
        source.ambiguous=false;source.missing=true;check(!fly.activate(20000,owner,nullptr,{}) && !fly.capturing(),"missing target");
        source.missing=false;source.expectedMode=device::CaptureMode::renderFull;
        fly.setCaptureMode(source.expectedMode);
        check(fly.activate(20000,owner,game,{}) && fly.capturing() && signals.captures==1,"explicit capture begins");
        fly.poll(owner);check(!source.reads,"samples before the chosen game has foreground");
        source.active=game;fly.poll(owner);source.clock+=119;fly.poll(owner);check(!source.reads,"settle interval");
        source.result=PartyRead::waiting;source.clock+=2;fly.poll(owner);check(source.reads==1 && !fs::exists(dir),"stale/compositor-pending frame was saved");
        source.result=PartyRead::ready;source.clock+=70;fly.poll(owner);pump();
        check(!fly.capturing() && signals.captures==2 && signals.changes==1 && signals.returns==1,"capture receipt");
        std::vector<BindingInfo> saved;check(lib.listBindings(saved) && saved.size()==3 && lib.entries().empty(),"three saved identities and decoded images released");
        {
            PartySnapshot frame;source.copyFrame(frame);
            CharacterLibrary gameLibrary(dir);
            gameLibrary.observe(frame);
            gameLibrary.unload();
            CharacterLibrary menuLibrary(dir);
            CharacterFlyout reopened(menuLibrary,source);
            const auto current=children(reopened,kCharactersRow);
            for(auto id:{20010,20011,20012})check(at(current,id) && at(current,id)->hasImage,"recent game party lost on focus change");
            CharacterLibrary otherLibrary(dir/L"other-profile");
            CharacterFlyout otherMenu(otherLibrary,source);
            const auto otherParty=children(otherMenu,kCharactersRow);
            for(auto id:{20010,20011,20012})check(at(otherParty,id) && at(otherParty,id)->disabled,"party selection escaped its profile");
        }
        list=children(fly,kCharactersRow);
        for(auto id:{20010,20011,20012})check(at(list,id) && !at(list,id)->disabled && at(list,id)->hasImage,"all slots bound and previewable");
        auto* third=fly.thumbnail(20012);check(third!=nullptr,"third preview");
        for(int y=36;y<56;++y)for(int x=0;x<56;++x)check((third->pixels[y*56+x]&0xffffff)==(source.original[(170+y)*112+x]&0xffffff),
                                                            "third portrait lost its bottom twenty pixels");
        fly.dismiss();check(!fly.thumbnail(20012),"closed menu retained an accessible preview");
        children(fly,kCharactersRow);auto roles=children(fly,20011);
        check(roles.size()==characters.size()+1 && at(roles,20024)->hasImage,"slot shows every registered strategy and a single preview");
        const auto forSlot=at(roles,20024)->help;const std::string key=files::utf8(forSlot.substr(0,36));
        check(fly.activate(20100+static_cast<int>(Character::mitty),owner,nullptr,{}),"choose role");
        pump();check(signals.changes==2 && lib.listBindings(saved) && lib.entries().empty(),"binding must not decode unrelated images");
        auto one=std::find_if(saved.begin(),saved.end(),[&](const auto& x){return x.id==key;});
        check(one!=saved.end() && one->binding=="Mitty","exact UUID persisted");
        auto history=children(fly,20001);
        auto item=std::find_if(history.begin(),history.end(),[&](const auto& x){return x.help==forSlot;});
        check(item!=history.end(),"history can reopen the exact bound UUID");
        const auto rowId=item->id;children(fly,rowId);
        check(!fly.activate(20023,owner,nullptr,{}) && fly.activate(20022,owner,nullptr,{}) && at(children(fly,rowId),20023),
              "removal requires a separate confirmation row");
        auto png=dir/(key+".png");const DWORD attrs=GetFileAttributesW(png.c_str());
        check(SetFileAttributesW(png.c_str(),attrs|FILE_ATTRIBUTE_READONLY)!=FALSE,"stage protected PNG");
        check(!fly.activate(20023,owner,nullptr,{}) && lib.listBindings(saved) && saved.size()==3 && fs::exists(png),"failed deletion lost index");
        check(SetFileAttributesW(png.c_str(),attrs)!=FALSE && fly.activate(20023,owner,nullptr,{}),"confirmed deletion");
        pump();check(signals.changes==3 && lib.listBindings(saved) && saved.size()==2 && !fs::exists(png) &&
                      at(children(fly,kCharactersRow),20011)->disabled,"invalidate removed UUID in its slot");
        const auto writes=signals.changes;
        source.active=owner;check(fly.activate(20000,owner,game,{}),"begin focus-loss check");
        source.active=game;fly.poll(owner);source.active=other;source.clock+=150;fly.poll(owner);pump();
        check(!fly.capturing() && signals.changes==writes && signals.returns==1 && source.reads==2,"focus loss saved or stole focus");
        source.active=owner;check(fly.activate(20000,owner,game,{}),"begin cancel check");
        fly.cancel(owner);source.active=game;source.clock+=250;fly.poll(owner);
        check(!fly.capturing() && source.reads==2,"cancel created a later capture");
        source.active=owner;check(fly.activate(20000,owner,game,{}),"begin target identity check");
        source.same=false;fly.poll(owner);check(!fly.capturing() && source.reads==2,"recreated target accepted");
        source.same=true;source.active=owner;check(fly.activate(20000,owner,game,{}),"begin occlusion check");
        source.active=game;fly.poll(owner);source.clock+=130;source.result=PartyRead::obscured;fly.poll(owner);pump();
        check(!fly.capturing() && signals.changes==writes && lib.listBindings(saved) && saved.size()==2,"occluded frame altered library");
        pageHistory(t.root,owner);
        failedSaveReleasesLibrary(t.root / "locked-index", owner, game, source);
        DestroyWindow(other);DestroyWindow(game);DestroyWindow(owner);
        std::puts("Compact party capture, exact UUID bindings, third-slot pixels, metadata-only paging, protected removal, freshness and focus cancellation passed.");
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"Character flyout: %s\n",e.what());return 1;}
}
}
int main(int argc,char** argv) {
    const auto suffix=std::to_wstring(GetCurrentProcessId());
    auto desk=CreateDesktopW((L"OkApCompactParty-"+suffix).c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if(!desk)return 1;
    const auto token=files::uniqueId();if(token.empty()){CloseDesktop(desk);return 1;}
    Test test{desk,argc>1?fs::path(argv[1]):fs::path("tests/combat/fixtures"),fs::temp_directory_path()/("OkApCompactParty-"+token)};
    std::error_code error;fs::create_directories(test.root,error);
    HANDLE thread=error?nullptr:CreateThread(nullptr,0,run,&test,0,nullptr);DWORD result=1;
    if(thread){WaitForSingleObject(thread,INFINITE);GetExitCodeThread(thread,&result);CloseHandle(thread);}
    CloseDesktop(desk);fs::remove_all(test.root,error);return static_cast<int>(result);
}
