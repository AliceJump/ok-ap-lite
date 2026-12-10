#include "key_mapping.h"
#include "local_files.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>

namespace lite {
namespace {

struct KeyEntry {
    const char* name;
    const wchar_t* label;
    WORD genericVk;
    WORD sideVk; // 0 if same as genericVk
};

const std::vector<KeyEntry>& allKeys() {
    static const std::vector<KeyEntry> table = [] {
        std::vector<KeyEntry> k{
            {"esc", L"Escape", VK_ESCAPE, 0},
            {"enter", L"Enter", VK_RETURN, 0},
            {"space", L"Space", VK_SPACE, 0},
            {"tab", L"Tab", VK_TAB, 0},
            {"up", L"Up", VK_UP, 0},
            {"down", L"Down", VK_DOWN, 0},
            {"left", L"Left", VK_LEFT, 0},
            {"right", L"Right", VK_RIGHT, 0},
            {"backspace", L"Backspace", VK_BACK, 0},
            {"delete", L"Delete", VK_DELETE, 0},
            {"home", L"Home", VK_HOME, 0},
            {"end", L"End", VK_END, 0},
            {"pageup", L"PageUp", VK_PRIOR, 0},
            {"pagedown", L"PageDown", VK_NEXT, 0},
            {"insert", L"Insert", VK_INSERT, 0},
            {"capslock", L"CapsLock", VK_CAPITAL, 0},
            {"numlock", L"NumLock", VK_NUMLOCK, 0},
            {"scrolllock", L"ScrollLock", VK_SCROLL, 0},
            {"pause", L"Pause", VK_PAUSE, 0},
            {"printscreen", L"PrintScreen", VK_SNAPSHOT, 0},
            {"/", L"/", VK_OEM_2, 0},
            {"`", L"`", VK_OEM_3, 0},
            {",", L",", VK_OEM_COMMA, 0},
            {".", L".", VK_OEM_PERIOD, 0},
            {"-", L"-", VK_OEM_MINUS, 0},
            {"=", L"=", VK_OEM_PLUS, 0},
            {"[", L"[", VK_OEM_4, 0},
            {"]", L"]", VK_OEM_6, 0},
            {"\\", L"\\", VK_OEM_5, 0},
            {";", L";", VK_OEM_1, 0},
            {"'", L"'", VK_OEM_7, 0},
            {"num*", L"NumpadMultiply", VK_MULTIPLY, 0},
            {"num+", L"NumpadAdd", VK_ADD, 0},
            {"num-", L"NumpadSubtract", VK_SUBTRACT, 0},
            {"num.", L"NumpadDecimal", VK_DECIMAL, 0},
            {"num/", L"NumpadDivide", VK_DIVIDE, 0},
            {"shift", L"L Shift", VK_SHIFT, VK_LSHIFT},
            {"rshift", L"R Shift", VK_SHIFT, VK_RSHIFT},
            {"ctrl", L"L Ctrl", VK_CONTROL, VK_LCONTROL},
            {"rctrl", L"R Ctrl", VK_CONTROL, VK_RCONTROL},
            {"alt", L"L Alt", VK_MENU, VK_LMENU},
            {"ralt", L"R Alt", VK_MENU, VK_RMENU},
        };
        static const char* letters[26]{
            "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
            "n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z",
        };
        static const wchar_t* wLetters[26]{
            L"A", L"B", L"C", L"D", L"E", L"F", L"G", L"H", L"I", L"J", L"K", L"L", L"M",
            L"N", L"O", L"P", L"Q", L"R", L"S", L"T", L"U", L"V", L"W", L"X", L"Y", L"Z",
        };
        for (int i = 0; i < 26; ++i)
            k.push_back({letters[i], wLetters[i], static_cast<WORD>('A' + i), 0});
        static const char* digits[10]{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
        static const wchar_t* wDigits[10]{L"0", L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9"};
        static const char* numNames[10]{"num0", "num1", "num2", "num3", "num4", "num5", "num6", "num7", "num8", "num9"};
        static const wchar_t* numLabels[10]{L"Numpad0", L"Numpad1", L"Numpad2", L"Numpad3", L"Numpad4",
                                            L"Numpad5", L"Numpad6", L"Numpad7", L"Numpad8", L"Numpad9"};
        for (int i = 0; i < 10; ++i) {
            k.push_back({digits[i], wDigits[i], static_cast<WORD>('0' + i), 0});
            k.push_back({numNames[i], numLabels[i], static_cast<WORD>(VK_NUMPAD0 + i), 0});
        }
        static const char* fNames[24]{
            "f1",  "f2",  "f3",  "f4",  "f5",  "f6",  "f7",  "f8",  "f9",  "f10", "f11", "f12",
            "f13", "f14", "f15", "f16", "f17", "f18", "f19", "f20", "f21", "f22", "f23", "f24",
        };
        static const wchar_t* fLabels[24]{
            L"F1",  L"F2",  L"F3",  L"F4",  L"F5",  L"F6",  L"F7",  L"F8",  L"F9",  L"F10", L"F11", L"F12",
            L"F13", L"F14", L"F15", L"F16", L"F17", L"F18", L"F19", L"F20", L"F21", L"F22", L"F23", L"F24",
        };
        for (int i = 0; i < 24; ++i)
            k.push_back({fNames[i], fLabels[i], static_cast<WORD>(VK_F1 + i), 0});
        return k;
    }();
    return table;
}

const KeyEntry* findEntry(std::string_view canonical) {
    for (const auto& entry : allKeys())
        if (canonical == entry.name)
            return &entry;
    return nullptr;
}

std::string toLowerAscii(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return out;
}

std::string wideToUtf8Ascii(std::wstring_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (ch < 128)
            out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::string trimAscii(std::string s) {
    auto isSpace = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.front())))
        s.erase(s.begin());
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    return s;
}

std::string jsonQuote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 32) {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(c));
            out += hex;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

struct JsonMapReader {
    const std::string& buf;
    std::size_t at = 0;
    void space() {
        while (at < buf.size() && (buf[at] == ' ' || buf[at] == '\t' || buf[at] == '\r' || buf[at] == '\n'))
            ++at;
    }
    bool take(char ch) {
        space();
        if (at >= buf.size() || buf[at] != ch)
            return false;
        ++at;
        return true;
    }
    bool string(std::string& out) {
        out.clear();
        if (!take('"'))
            return false;
        while (at < buf.size()) {
            const auto ch = static_cast<unsigned char>(buf[at++]);
            if (ch == '"')
                return true;
            if (ch < 32)
                return false;
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (at >= buf.size())
                return false;
            const char esc = buf[at++];
            if (esc == '"' || esc == '\\' || esc == '/') {
                out.push_back(esc);
            } else if (esc == 'n')
                out.push_back('\n');
            else if (esc == 'r')
                out.push_back('\r');
            else if (esc == 't')
                out.push_back('\t');
            else
                return false;
        }
        return false;
    }
    bool parse(std::vector<KeyBinding>& out) {
        out.clear();
        if (!take('{'))
            return false;
        if (!take('}')) {
            for (;;) {
                std::string k, v;
                if (!string(k) || !take(':') || !string(v))
                    return false;
                k = normalizeKeyName(k);
                v = normalizeKeyName(v);
                if (isSupportedKeyName(k) && isSupportedKeyName(v) && k != v) {
                    auto it = std::find_if(out.begin(), out.end(), [&](const KeyBinding& b) { return b.source == k; });
                    if (it == out.end())
                        out.push_back({std::move(k), std::move(v)});
                    else
                        it->target = std::move(v);
                }
                if (take('}'))
                    break;
                if (!take(','))
                    return false;
            }
        }
        space();
        return at == buf.size();
    }
};

} // namespace

std::string normalizeKeyName(std::string_view raw) {
    if (raw == " ")
        return "space";
    std::string s = toLowerAscii(trimAscii(std::string(raw)));
    static const std::unordered_map<std::string, std::string> aliases{
        {"escape", "esc"},      {"return", "enter"},    {" ", "space"},         {"control", "ctrl"},
        {"lcontrol", "ctrl"},   {"rcontrol", "rctrl"},  {"lctrl", "ctrl"},      {"ctrl_l", "ctrl"},
        {"ctrl_r", "rctrl"},    {"lshift", "shift"},    {"shift_l", "shift"},   {"shift_r", "rshift"},
        {"lalt", "alt"},        {"alt_l", "alt"},       {"alt_r", "ralt"},      {"alt_gr", "ralt"},
        {"page_up", "pageup"},  {"page_down", "pagedown"}, {"caps_lock", "capslock"},
        {"num_lock", "numlock"}, {"scroll_lock", "scrolllock"}, {"print_screen", "printscreen"},
    };
    if (auto it = aliases.find(s); it != aliases.end())
        return it->second;
    return s;
}

bool isSupportedKeyName(std::string_view canonical) { return findEntry(canonical) != nullptr; }

WORD vkForKeyName(std::string_view canonical, bool sideSpecific) {
    const auto* entry = findEntry(canonical);
    if (!entry)
        return 0;
    return (sideSpecific && entry->sideVk) ? entry->sideVk : entry->genericVk;
}

std::wstring displayKeyName(std::string_view canonical) {
    if (const auto* entry = findEntry(canonical))
        return entry->label;
    std::wstring out;
    for (char ch : canonical)
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    return out;
}

std::optional<std::string> captureKeyFromMessage(WPARAM vk, LPARAM lParam) {
    const UINT scan = (static_cast<UINT>(lParam) >> 16) & 0xffu;
    const bool extended = ((static_cast<UINT>(lParam) >> 24) & 1u) != 0;
    if (vk == VK_SHIFT)
        return (scan == 0x36) ? std::optional<std::string>{"rshift"} : std::optional<std::string>{"shift"};
    if (vk == VK_CONTROL)
        return extended ? std::optional<std::string>{"rctrl"} : std::optional<std::string>{"ctrl"};
    if (vk == VK_MENU)
        return extended ? std::optional<std::string>{"ralt"} : std::optional<std::string>{"alt"};
    for (const auto& entry : allKeys()) {
        const WORD matchVk = entry.sideVk ? entry.sideVk : entry.genericVk;
        if (matchVk == vk)
            return std::string(entry.name);
    }
    return std::nullopt;
}

std::optional<WORD> flashKeyToVk(std::wstring_view raw) {
    const std::string lower = toLowerAscii(trimAscii(wideToUtf8Ascii(raw)));
    if (lower == "mouse_left")
        return VK_LBUTTON;
    if (lower == "mouse_right")
        return VK_RBUTTON;
    if (lower == "mouse_middle")
        return VK_MBUTTON;
    if (lower == "mouse4" || lower == "mouse5" || lower == "xbutton1" || lower == "xbutton2")
        return std::nullopt;
    const std::string canonical = normalizeKeyName(lower);
    const WORD vk = vkForKeyName(canonical, true);
    return vk ? std::optional<WORD>{vk} : std::nullopt;
}

std::wstring canonicalFlashKey(std::wstring_view raw, const wchar_t* fallback) {
    const std::string lower = toLowerAscii(trimAscii(wideToUtf8Ascii(raw)));
    if (lower == "mouse_left")
        return L"mouse_left";
    if (lower == "mouse_right")
        return L"mouse_right";
    if (lower == "mouse_middle")
        return L"mouse_middle";
    const std::string canonical = normalizeKeyName(lower);
    if (isSupportedKeyName(canonical))
        return std::wstring(canonical.begin(), canonical.end());
    return fallback ? std::wstring(fallback) : std::wstring{};
}

WORD scanCodeForVk(WORD vk, HKL layout, bool& extended) {
    extended = false;
    switch (vk) {
    case VK_LSHIFT:
        return 0x2a;
    case VK_RSHIFT:
        return 0x36;
    case VK_LCONTROL:
        return 0x1d;
    case VK_RCONTROL:
        extended = true;
        return 0x1d;
    case VK_LMENU:
        return 0x38;
    case VK_RMENU:
        extended = true;
        return 0x38;
    case VK_UP:
    case VK_DOWN:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_DIVIDE:
    case VK_NUMLOCK:
    case VK_SNAPSHOT:
        extended = true;
        return static_cast<WORD>(MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout) & 0xffu);
    default: {
        const UINT code = MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC_EX, layout);
        if ((code & 0xff00u) == 0xe000u || (code & 0xff00u) == 0xe100u)
            extended = true;
        const WORD scan = static_cast<WORD>(code & 0xffu);
        return scan ? scan : static_cast<WORD>(MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout) & 0xffu);
    }
    }
}

std::filesystem::path defaultKeyMappingPath() {
    const auto base = files::dataRoot();
    return base.empty() ? std::filesystem::path{} : base / L"key_mapping.json";
}

KeyMapping::KeyMapping(std::filesystem::path path) : path_(std::move(path)) {
    for (std::size_t i = 0; i < vkTable_.size(); ++i)
        vkTable_[i].store(static_cast<WORD>(i), std::memory_order_relaxed);
    if (!path_.empty())
        load();
}

void KeyMapping::rebuildTableLocked() {
    std::array<WORD, 256> next{};
    for (std::size_t i = 0; i < next.size(); ++i)
        next[i] = static_cast<WORD>(i);
    for (const auto& binding : bindings_) {
        const auto* src = findEntry(binding.source);
        const auto* dst = findEntry(binding.target);
        if (!src || !dst)
            continue;
        const WORD targetVk = dst->sideVk ? dst->sideVk : dst->genericVk;
        if (src->sideVk) {
            next[src->sideVk] = targetVk;
            // Left modifier is the default logical alias for generic VK_SHIFT/CONTROL/MENU.
            if (binding.source == "shift" || binding.source == "ctrl" || binding.source == "alt")
                next[src->genericVk] = targetVk;
        } else if (src->genericVk < next.size()) {
            next[src->genericVk] = targetVk;
        }
    }
    for (std::size_t i = 0; i < next.size(); ++i)
        vkTable_[i].store(next[i], std::memory_order_relaxed);
}

bool KeyMapping::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (path_.empty())
        return false;
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) {
        bindings_.clear();
        rebuildTableLocked();
        return !ec;
    }
    std::ifstream in(path_, std::ios::binary);
    if (!in)
        return false;
    const std::string content{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::vector<KeyBinding> parsed;
    if (!JsonMapReader{content}.parse(parsed))
        return false;
    bindings_ = std::move(parsed);
    rebuildTableLocked();
    return true;
}

bool KeyMapping::save(const std::vector<KeyBinding>& bindings) {
    std::vector<KeyBinding> clean;
    clean.reserve(bindings.size());
    for (const auto& b : bindings) {
        const std::string src = normalizeKeyName(b.source);
        const std::string dst = normalizeKeyName(b.target);
        if (!isSupportedKeyName(src) || !isSupportedKeyName(dst) || src == dst)
            return false;
        if (std::any_of(clean.begin(), clean.end(), [&](const KeyBinding& e) { return e.source == src; }))
            return false;
        clean.push_back({src, dst});
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!path_.empty()) {
        std::string json = "{\n";
        for (std::size_t i = 0; i < clean.size(); ++i) {
            json += "  " + jsonQuote(clean[i].source) + ": " + jsonQuote(clean[i].target);
            json += (i + 1 == clean.size()) ? "\n" : ",\n";
        }
        json += "}\n";
        if (!files::write(path_, json))
            return false;
    }
    bindings_ = std::move(clean);
    rebuildTableLocked();
    return true;
}

std::vector<KeyBinding> KeyMapping::bindings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bindings_;
}

std::string KeyMapping::resolveName(std::string_view logicalKey) const {
    const std::string canonical = normalizeKeyName(logicalKey);
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& b : bindings_)
        if (b.source == canonical)
            return b.target;
    return canonical;
}

WORD KeyMapping::resolveVk(WORD logicalVk) const {
    if (logicalVk >= vkTable_.size())
        return logicalVk;
    return vkTable_[logicalVk].load(std::memory_order_relaxed);
}

WORD KeyMapping::recordingVk(std::string_view logicalKey) const {
    const std::string src = normalizeKeyName(logicalKey);
    const std::string dst = resolveName(src);
    // Unmapped modifiers keep generic side-agnostic detection; explicitly mapped ones distinguish L/R.
    return vkForKeyName(dst, dst != src);
}

bool KeyMapping::empty() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bindings_.empty();
}

KeyMapping& globalKeyMapping() {
    static KeyMapping instance(defaultKeyMappingPath());
    return instance;
}

} // namespace lite
