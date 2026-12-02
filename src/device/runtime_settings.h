#pragma once
#include "launcher.h"
#include <memory>

namespace lite {struct TaskOptions;}
namespace lite::device {
inline constexpr UINT_PTR kSettingsTimer=0x4a50;
inline constexpr int kStartStopHotkey=0x4a51;
enum class StartStopAction {cancelLaunch,pause,resume,launchAndResume};
bool autoLaunchOnStart(bool enabled,bool hasTask,bool handoff);
StartStopAction startStopAction(bool launching,bool paused,bool canLaunch);
UINT triggerCycleDelay(UINT natural,int extraMs,bool insideTask);

class SettingsSystem {
public:
    virtual ~SettingsSystem() = default;
    virtual bool hotkey(HWND owner,UINT key)=0; // A zero key unregisters the old binding.
    virtual bool timer(HWND owner,bool enabled)=0;
    virtual GameWindow find(const std::wstring& path)=0;
    virtual bool watch(GameWindow window)=0; // An empty window releases the process handle.
    virtual bool exited() const=0;
    virtual bool foreground(DWORD pid) const=0;
    virtual void background(DWORD pid)=0;
    virtual void restoreAudio()=0;
};

class RuntimeSettings {
public:
    RuntimeSettings() = default;
    explicit RuntimeSettings(SettingsSystem& system) : system_(&system) {}
    ~RuntimeSettings();
    RuntimeSettings(const RuntimeSettings&)=delete;
    RuntimeSettings& operator=(const RuntimeSettings&)=delete;
    // False when the configured hotkey or optional monitor timer could not be registered.
    bool apply(HWND owner,const TaskOptions& options,bool headless);
    bool poll(bool paused,std::uint64_t now=GetTickCount64());
    void reset();
    bool hotkeyReady() const {return hotkeyReady_ && key_!=0;}
    bool monitorsGame() const {return owner_ && (exit_||mute_);}
private:
    SettingsSystem* system_{};
    std::unique_ptr<SettingsSystem> native_;
    HWND owner_{};
    DWORD pid_{};
    UINT key_{};
    bool exit_{},mute_{},watchTimer_{},hotkeyReady_{},inBackground_{};
    std::uint64_t nextAudio_{},nextSearch_{};
    std::wstring path_;
    void detach();
};
} // namespace lite::device
