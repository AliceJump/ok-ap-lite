#include "runtime_settings.h"
#include "game_audio.h"
#include "../task_options.h"
#include <algorithm>

namespace lite::device {
namespace {
class WindowsSettings final : public SettingsSystem {
public:
    ~WindowsSettings() override {if(process_)CloseHandle(process_);}
    bool hotkey(HWND owner,UINT vk) override {
        if(!owner)return false;
        UnregisterHotKey(owner,kStartStopHotkey);
        return !vk || RegisterHotKey(owner,kStartStopHotkey,MOD_NOREPEAT,vk)!=FALSE;
    }
    bool timer(HWND owner,bool enable) override {
        if(!enable){KillTimer(owner,kSettingsTimer);return true;}
        return SetTimer(owner,kSettingsTimer,1000,nullptr)!=0;
    }
    GameWindow find(const std::wstring& path) override {return findGameWindow(nullptr,path);}
    bool watch(GameWindow w) override {
        if(process_)CloseHandle(process_);
        process_=nullptr;
        if(!w)return false;
        DWORD pid{};
        if(GetWindowThreadProcessId(w.hwnd,&pid)!=w.thread || pid!=w.pid)return false;
        HANDLE handle=OpenProcess(SYNCHRONIZE,FALSE,pid);
        if(!handle)return false;
        if(GetWindowThreadProcessId(w.hwnd,&pid)!=w.thread || pid!=w.pid ||
           WaitForSingleObject(handle,0)!=WAIT_TIMEOUT) {
            CloseHandle(handle);
            return false;
        }
        process_=handle;
        return true;
    }
    bool exited() const override {return process_ && WaitForSingleObject(process_,0)==WAIT_OBJECT_0;}
    bool foreground(DWORD pid) const override {
        const HWND window=GetForegroundWindow();
        DWORD actual{};
        return window && !IsIconic(window) && GetWindowThreadProcessId(window,&actual) && actual==pid;
    }
    void background(DWORD pid) override {audio_.background(pid);}
    void restoreAudio() override {audio_.restore();}
private:
    HANDLE process_{};
    BackgroundAudio audio_;
};
}
bool autoLaunchOnStart(bool enabled,bool hasTask,bool handoff) {return enabled && !hasTask && !handoff;}
StartStopAction startStopAction(bool launching,bool paused,bool canLaunch) {
    if(launching)return StartStopAction::cancelLaunch;
    if(!paused)return StartStopAction::pause;
    return canLaunch ? StartStopAction::launchAndResume : StartStopAction::resume;
}
UINT triggerCycleDelay(UINT natural,int extraMs,bool insideTask) {
    if(!natural || insideTask || extraMs<=0)return natural;
    const auto sum=static_cast<std::uint64_t>(natural)+static_cast<unsigned>(extraMs);
    return static_cast<UINT>(std::min<std::uint64_t>(sum,USER_TIMER_MAXIMUM));
}
RuntimeSettings::~RuntimeSettings(){reset();}
void RuntimeSettings::detach() {
    if(inBackground_)system_->restoreAudio();
    if(pid_)system_->watch({});
    inBackground_=false;pid_=0;nextAudio_=nextSearch_=0;
}
void RuntimeSettings::reset() {
    if(owner_ && system_) {
        detach();
        if(hotkeyReady_ && key_)system_->hotkey(owner_,0);
        if(watchTimer_)system_->timer(owner_,false);
    }
    owner_=nullptr;key_=0;watchTimer_=hotkeyReady_=exit_=mute_=false;
    path_.clear();
}
bool RuntimeSettings::apply(HWND owner,const TaskOptions& opts,bool headless) {
    if(!owner){reset();return true;}
    if(!system_){native_=std::make_unique<WindowsSettings>();system_=native_.get();}
    if(owner_!=owner) {reset();owner_=owner;}
    const auto vk=(!headless && opts.startStopKey>=1 && opts.startStopKey<=4)
        ? static_cast<UINT>(VK_F9+opts.startStopKey-1):0u;
    if(vk!=key_ || (vk && !hotkeyReady_)) {
        key_=vk;
        hotkeyReady_=system_->hotkey(owner,vk);
    }
    if(path_!=opts.gameExecutable || (!opts.exitWhenGameExits && !opts.muteWhenBackground))detach();
    if(!opts.muteWhenBackground && inBackground_) {
        system_->restoreAudio();
        inBackground_=false;nextAudio_=0;
    }
    path_=opts.gameExecutable;
    exit_=opts.exitWhenGameExits;mute_=opts.muteWhenBackground;
    const bool monitor=exit_||mute_;
    if(monitor!=watchTimer_)watchTimer_=system_->timer(owner,monitor) && monitor;
    return (!key_ || hotkeyReady_) && (!monitor || watchTimer_);
}
bool RuntimeSettings::poll(bool paused,std::uint64_t now) {
    if(!monitorsGame())return false;
    if(pid_ && system_->exited()) {
        detach();
        if(exit_ && !paused)return true;
    }
    if(!pid_) {
        if(now<nextSearch_)return false;
        nextSearch_=now+1000;
        const auto game=system_->find(path_);
        if(!game || !system_->watch(game))return false;
        pid_=game.pid;
    }
    if(!mute_)return false;
    if(system_->foreground(pid_)) {
        if(inBackground_)system_->restoreAudio();
        inBackground_=false;
    } else if(!inBackground_ || now>=nextAudio_) {
        system_->background(pid_);
        inBackground_=true;
        nextAudio_=now+2000;
    }
    return false;
}
} // namespace lite::device
