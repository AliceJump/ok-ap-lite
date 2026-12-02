#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <optional>
#include <string>

namespace lite::device {

struct GameWindow {
    HWND hwnd{};
    DWORD pid{}, thread{};
    int width{}, height{};
    bool minimized{};
    explicit operator bool() const { return hwnd && pid && thread; }
};

bool supportedExecutable(const std::wstring& path);
std::wstring processPath(HWND window);
std::optional<std::wstring> chooseGameExecutable(HWND owner, const std::wstring& current = {});
GameWindow findGameWindow(HWND preferred = nullptr, const std::wstring& executablePath = {});
bool requestGameForeground(GameWindow target);
using Execute = bool (*)(const std::wstring& executable, const wchar_t* arguments);
bool executeGame(const std::wstring& executable, const wchar_t* arguments);

enum class LaunchStage { idle, stabilizing, deviceReady, login, ready, failed, cancelled };

class LaunchController {
  public:
    // A pre-existing selected window skips the login gate. Only an explicit
    // start request may invoke the shell. Polling can never relaunch a process.
    bool begin(std::uint64_t now, GameWindow running, const std::wstring& executable, bool dx11 = false,
               Execute execute = executeGame);
    LaunchStage poll(std::uint64_t now, GameWindow window, bool captured, bool loginVisible);
    void cancel();
    bool pending() const;
    bool wantsFrame() const { return stage_ == LaunchStage::deviceReady || stage_ == LaunchStage::login; }
    LaunchStage stage() const { return stage_; }
    HWND selected() const { return selected_.hwnd; }
    const wchar_t* status() const;

  private:
    LaunchStage stage_{};
    GameWindow selected_{};
    std::uint64_t deadline_{};
    std::optional<std::uint64_t> stableSince_;
    bool launched_{}, noPath_{};
};

} // namespace lite::device
