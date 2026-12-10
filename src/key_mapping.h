#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lite {

struct KeyBinding {
    std::string source;
    std::string target;
};

// Normalize user/config key names to canonical lowercase keys (matching upstream ok-ap).
std::string normalizeKeyName(std::string_view raw);
bool isSupportedKeyName(std::string_view canonical);
WORD vkForKeyName(std::string_view canonical, bool sideSpecific = true);
std::wstring displayKeyName(std::string_view canonical);
std::optional<std::string> captureKeyFromMessage(WPARAM vk, LPARAM lParam);

// Flash defense key helper: accepts keyboard keys plus mouse_left / mouse_right / mouse_middle.
std::optional<WORD> flashKeyToVk(std::wstring_view raw);
std::wstring canonicalFlashKey(std::wstring_view raw, const wchar_t* fallback);

// Hardware scancode + extended flag lookup for SendInput.
WORD scanCodeForVk(WORD vk, HKL layout, bool& extended);

std::filesystem::path defaultKeyMappingPath();

class KeyMapping {
  public:
    explicit KeyMapping(std::filesystem::path path = {});
    bool load();
    bool save(const std::vector<KeyBinding>& bindings);
    std::vector<KeyBinding> bindings() const;
    std::string resolveName(std::string_view logicalKey) const;
    // Lock-free O(1) virtual-key resolution safe from UI, hook, and worker threads.
    WORD resolveVk(WORD logicalVk) const;
    // For route recording: unmapped Ctrl keeps generic VK_CONTROL; explicitly bound modifiers use side VKs.
    WORD recordingVk(std::string_view logicalKey) const;
    bool empty() const;

  private:
    void rebuildTableLocked();

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::vector<KeyBinding> bindings_;
    std::array<std::atomic<WORD>, 256> vkTable_{};
};

KeyMapping& globalKeyMapping();

} // namespace lite
