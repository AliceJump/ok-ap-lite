#include "device/runtime_settings.h"
#include "device/game_audio.h"
#include "task_options.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::device;
void check(bool ok,const char* failure) { if(!ok)throw std::runtime_error(failure); }
struct FakeSession : AudioSession {
    DWORD pid=23;
    std::wstring id=L"game";
    bool silent{},fail{};
    int writes{};
    DWORD process() const override{return pid;}
    const std::wstring& identity() const override{return id;}
    std::optional<bool> muted() const override{return silent;}
    bool mute(bool v) override{++writes;if(fail)return false;silent=v;return true;}
};
struct Mixer : SessionMixer {
    std::vector<std::shared_ptr<AudioSession>> inventory;
    std::vector<std::shared_ptr<AudioSession>> sessions(DWORD) override{return inventory;}
};
void audio() {
    Mixer fake;
    auto game=std::make_shared<FakeSession>(),muted=std::make_shared<FakeSession>(),
         other=std::make_shared<FakeSession>(),failed=std::make_shared<FakeSession>();
    muted->id=L"already-muted";muted->silent=true;other->pid=77;other->id=L"music";
    failed->id=L"disconnected";failed->fail=true;
    fake.inventory={other,game,muted,failed};
    BackgroundAudio control(fake);
    control.background(23);
    check(game->silent && muted->writes==0 && other->writes==0 && failed->writes==1,
          "only verified game sessions should be changed");
    auto next=std::make_shared<FakeSession>();
    next->id=L"second-render-endpoint";fake.inventory.push_back(next);
    control.background(23);
    check(game->writes==1 && next->silent,"new session did not acquire background mute");
    control.restore();
    check(!game->silent && !next->silent && muted->silent && other->writes==0 && failed->writes==2,
          "restore overwrote a previous mute or failed change");
    control.background(23);
    game->silent=false;
    const int before=game->writes;
    control.background(77);
    check(game->writes==before && other->silent && !next->silent,"switching target did not restore old game");
    control.restore();
    check(!other->silent,"new target was left muted");
}
struct Environment : SettingsSystem {
    HWND window=reinterpret_cast<HWND>(static_cast<UINT_PTR>(123));
    GameWindow offered{};
    std::vector<UINT> keys;
    std::vector<DWORD> muted;
    int timers{},restores{},searches{},releases{};
    bool rejectKey{},rejectTimer{},rejectWatch{},dead{},front{};
    std::wstring searched;
    DWORD watched{};
    bool hotkey(HWND,UINT vk) override {keys.push_back(vk);return !rejectKey;}
    bool timer(HWND,bool enabled) override {timers+=enabled?1:-1;return !rejectTimer;}
    GameWindow find(const std::wstring& path) override{++searches;searched=path;return offered;}
    bool watch(GameWindow game) override {
        if(!game){++releases;watched=0;return false;}
        if(dead||rejectWatch)return false;
        watched=game.pid;return true;
    }
    bool exited() const override{return dead;}
    bool foreground(DWORD pid) const override{return front && pid==watched;}
    void background(DWORD pid) override{muted.push_back(pid);}
    void restoreAudio() override{++restores;}
};
void preferences() {
    Environment env;
    RuntimeSettings controls(env);
    TaskOptions opts;
    check(controls.apply(env.window,opts,false) && controls.hotkeyReady() && env.keys.back()==VK_F9 &&
          !controls.monitorsGame() && !controls.poll(false,0) && !env.searches && !env.timers,"light default");
    opts.startStopKey=4;env.rejectKey=true;
    check(!controls.apply(env.window,opts,false) && !controls.hotkeyReady(),"hotkey conflict accepted");
    env.rejectKey=false;
    check(controls.apply(env.window,opts,false) && env.keys.back()==VK_F12,"rebind F12");
    opts.startStopKey=0;
    check(controls.apply(env.window,opts,false) && !controls.hotkeyReady() && !env.keys.back(),"disable configurable hotkey");
    opts.startStopKey=2;opts.gameExecutable=L"D:\\fixture\\AzurPromiliaJP.exe";opts.exitWhenGameExits=true;opts.muteWhenBackground=true;
    controls.apply(env.window,opts,true);
    check(!controls.hotkeyReady() && controls.monitorsGame() && env.timers==1,"headless monitor and no hotkey");
    check(!controls.poll(false,0) && !controls.poll(false,500) && env.searches==1,"prelaunch absence or busy discovery");
    env.offered={env.window,81,7,1920,1080,false};env.front=true;
    check(!controls.poll(false,1000) && env.watched==81 && env.searched==opts.gameExecutable,"selected target not tracked");
    env.front=false;
    controls.poll(false,1050);
    controls.poll(false,1200);
    check(env.muted==std::vector<DWORD>{81},"background transition was not coalesced");
    env.offered={};
    check(!controls.poll(false,3200) && env.muted.size()==2,"window recreation mistaken for process exit");
    env.front=true;controls.poll(false,3300);
    check(env.restores==1,"foreground restoration");
    env.front=false;controls.poll(false,3400);
    opts.muteWhenBackground=false;controls.apply(env.window,opts,true);
    check(env.restores==2 && env.timers==1,"live mute setting did not restore sound");
    env.dead=true;
    check(!controls.poll(true,4000) && !env.watched,"paused helper exited on game close");
    env.dead=false;env.offered={env.window,82,8,1920,1080,true};
    check(!controls.poll(false,5000) && env.watched==82,"new game was not observed");
    env.dead=true;
    check(controls.poll(false,6000) && !env.watched,"verified exit did not request helper shutdown");
    controls.reset();
    check(env.timers==0 && !controls.monitorsGame(),"monitor survived shutdown");
}
}
int main() {
    try {
        using namespace lite::device;
        audio(); preferences();
        check(autoLaunchOnStart(true,false,false) && !autoLaunchOnStart(true,true,false) &&
              !autoLaunchOnStart(true,false,true) && !autoLaunchOnStart(false,false,false),"one startup request");
        check(startStopAction(true,false,true)==StartStopAction::cancelLaunch &&
              startStopAction(false,false,true)==StartStopAction::pause &&
              startStopAction(false,true,false)==StartStopAction::resume &&
              startStopAction(false,true,true)==StartStopAction::launchAndResume,"start/stop dispatch");
        check(triggerCycleDelay(75,350,false)==425 && triggerCycleDelay(4,350,true)==4 &&
              triggerCycleDelay(0,350,false)==0 && triggerCycleDelay(50,0,false)==50 &&
              triggerCycleDelay(250,0x7fffffff,false)==USER_TIMER_MAXIMUM,"idle-only trigger interval");
        std::puts("Isolated hotkeys, start/exit settings, idle trigger cadence and owned-session mute restoration passed.");
        return 0;
    } catch(const std::exception& e){std::fprintf(stderr,"runtime settings: %s\n",e.what());return 1;}
}
