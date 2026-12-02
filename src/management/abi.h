#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

namespace lite::management {
// Strings and pixels are borrowed for this synchronous call. Each module owns its CRT storage.
struct Snapshot {
    std::uint32_t bytes=sizeof(Snapshot);
    HWND owner{}, game{};
    std::uint32_t installed{}, runningGroups{};
    int language{}, runningJob{}, captureMode{}, uiLanguage{};
    BOOL paused{}, editing{}, home{}, commission{}, claim{}, multiAccount{}, gameAuto{}, deleteMail{};
    const wchar_t* stage{};
    const wchar_t* executable{};
    const wchar_t* (*lookup)(const wchar_t*){};
};
enum RowFlag : unsigned { checked=1, disabled=2, hasImage=4, multiline=8 };
using Emit=void (*)(void*,int,unsigned,const wchar_t*,const wchar_t*,const wchar_t*,unsigned);
using Error=void (*)(void*,const wchar_t*);
struct Api {
    std::uint32_t bytes,version;
    void* (*create)();
    void (*destroy)(void*);
    bool (*children)(void*,const Snapshot*,int,Emit,void*);
    bool (*activate)(void*,const Snapshot*,int,Error,void*);
    bool (*commit)(void*,const Snapshot*,int,const wchar_t*,Error,void*);
    const std::uint32_t* (*thumbnail)(void*,int,int*,int*);
    void (*closed)(void*,HWND);
    bool (*capturing)(void*);
    void (*poll)(void*,HWND);
};
using Entry=const Api*(WINAPI*)();
inline constexpr char entry[]="okap_management_v1";
inline constexpr UINT dataChanged=WM_APP+0x163;
inline constexpr UINT captureChanged=WM_APP+0x164;
inline constexpr UINT_PTR captureTimer=0x4a70;
inline constexpr unsigned accountsChanged=1, charactersChanged=2;
const Api* nativeApi();
} // namespace lite::management
