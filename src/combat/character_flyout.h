#pragma once
#include "characters.h"
#include "../device/launcher.h"
#include "../device/capture_mode.h"
#include "../tray_details.h"
#include <map>

namespace lite { class ScreenReader; }
namespace lite::combat {
inline constexpr int characterFirstRow=20000,characterLastRow=29999;
inline constexpr UINT_PTR characterFlyoutCaptureTimer=0x4a70;
struct PartySnapshot;
struct PartyTarget {device::GameWindow game;bool ambiguous{};};
enum class PartyRead {ready,waiting,changed,obscured,wrongAspect};
class CharacterCapturePort {
public:
    virtual ~CharacterCapturePort()=default;
    virtual std::uint64_t now() const=0;
    virtual PartyTarget select(HWND preferred,const std::wstring& path)=0;
    virtual bool valid(device::GameWindow game) const=0;
    virtual HWND foreground() const=0;
    virtual void focus(device::GameWindow game)=0;
    virtual PartyRead sample(device::GameWindow game,device::CaptureMode mode,std::uint64_t foregroundSince,PartySnapshot& out)=0;
    virtual void release()=0;
};
class CharacterFlyout {
public:
    explicit CharacterFlyout(CharacterLibrary& library);
    CharacterFlyout(CharacterLibrary& library,CharacterCapturePort& capture);
    ~CharacterFlyout();
    CharacterFlyout(const CharacterFlyout&)=delete;
    CharacterFlyout& operator=(const CharacterFlyout&)=delete;

    bool children(int parent,std::vector<TrayDetailRow>& out);
    bool activate(int row,HWND owner,HWND preferredGame,const std::wstring& gameExecutable);
    bool commit(int row,const std::wstring& value,std::wstring& error);
    const Portrait* thumbnail(int row);
    bool capturing() const {return target_.hwnd!=nullptr;}
    void setCaptureMode(device::CaptureMode mode){mode_=mode;}
    void poll(HWND owner);
    void cancel(HWND owner);
    // The compact menu normally loses focus during an explicit capture. Free
    // list images here, while allowing that pending user action to finish.
    void dismiss();
    const std::wstring& error() const {return note_;}
private:
    CharacterLibrary& library_;
    std::vector<BindingInfo> items_;
    std::vector<std::pair<int,std::string>> shown_;
    std::array<std::string,3> slots_{};
    std::array<double,3> confidence_{};
    std::string selected_,armedDelete_;
    std::wstring note_;
    std::size_t page_{};
    bool indexed_{},adoptedRecent_{};
    std::map<std::string,std::unique_ptr<Portrait>> previews_;

    HWND owner_{},previousForeground_{};
    device::GameWindow target_{};
    device::CaptureMode mode_=device::CaptureMode::foreground,requestMode_=device::CaptureMode::foreground;
    std::unique_ptr<CharacterCapturePort> native_;
    CharacterCapturePort* capture_{};
    std::uint64_t started_{},foregroundSince_{};
    bool sawGame_{},returnToMenu_{};
    bool index();
    void rememberTeam();
    const BindingInfo* binding(const std::string& uuid) const;
    std::string rowKey(int row) const;
    void history(std::vector<TrayDetailRow>&);
    void roles(bool historical,std::vector<TrayDetailRow>&);
    bool begin(HWND owner,HWND preferredGame,const std::wstring& executable);
    void finish(const wchar_t* reason,bool changed);
};
}
