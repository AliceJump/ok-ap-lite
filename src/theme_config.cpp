#include "theme_config.h"
#include "local_files.h"
#include "native_png.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <string_view>

namespace lite::theme {
namespace {

namespace fs = std::filesystem;

struct FileStamp {
    bool exists{};
    ULONGLONG writeTime{};
    ULONGLONG size{};

    bool operator==(const FileStamp& o) const {
        return exists == o.exists && writeTime == o.writeTime && size == o.size;
    }
    bool operator!=(const FileStamp& o) const { return !(*this == o); }
};

FileStamp stampOf(const fs::path& p) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (p.empty() || !GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return {};
    ULARGE_INTEGER ft{};
    ft.LowPart = data.ftLastWriteTime.dwLowDateTime;
    ft.HighPart = data.ftLastWriteTime.dwHighDateTime;
    ULARGE_INTEGER sz{};
    sz.LowPart = data.nFileSizeLow;
    sz.HighPart = data.nFileSizeHigh;
    return {true, ft.QuadPart, sz.QuadPart};
}

std::wstring iniString(const fs::path& file, const wchar_t* section, const wchar_t* key) {
    wchar_t buf[512]{};
    const DWORD n = GetPrivateProfileStringW(section, key, L"", buf, static_cast<DWORD>(std::size(buf)), file.c_str());
    if (!n) return {};
    std::wstring s(buf, n);
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    std::size_t first = 0;
    while (first < s.size() && std::iswspace(s[first])) ++first;
    return first ? s.substr(first) : s;
}

bool eq(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0;
}

void readInt(const fs::path& file, const wchar_t* section, const wchar_t* key, int minVal, int maxVal, int& target) {
    const auto raw = iniString(file, section, key);
    if (raw.empty()) return;
    wchar_t* end{};
    const long v = std::wcstol(raw.c_str(), &end, 10);
    if (end == raw.c_str() || *end != L'\0') return;
    target = std::clamp<int>(static_cast<int>(v), minVal, maxVal);
}

void readFloat(const fs::path& file, const wchar_t* section, const wchar_t* key, float minVal, float maxVal,
               float& target) {
    const auto raw = iniString(file, section, key);
    if (raw.empty()) return;
    wchar_t* end{};
    const double v = std::wcstod(raw.c_str(), &end);
    if (end == raw.c_str() || *end != L'\0' || !std::isfinite(v)) return;
    target = std::clamp<float>(static_cast<float>(v), minVal, maxVal);
}

void readColor(const fs::path& file, const wchar_t* section, const wchar_t* key, COLORREF& target) {
    auto raw = iniString(file, section, key);
    if (raw.empty()) return;
    if (raw[0] == L'#') raw.erase(0, 1);
    if (raw.size() != 6) return;
    wchar_t* end{};
    const unsigned long rgb = std::wcstoul(raw.c_str(), &end, 16);
    if (end != raw.c_str() + 6) return;
    target = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

void readMode(const fs::path& file, const wchar_t* key, ModeOverride& target) {
    const auto raw = iniString(file, L"General", key);
    if (raw.empty()) return;
    if (eq(raw, L"dark")) target = ModeOverride::dark;
    else if (eq(raw, L"light")) target = ModeOverride::light;
    else if (eq(raw, L"auto")) target = ModeOverride::autoMode;
}

void readBorder(const fs::path& file, const wchar_t* key, BorderStyle& target) {
    const auto raw = iniString(file, L"Capsule", key);
    if (raw.empty()) return;
    if (eq(raw, L"marquee")) target = BorderStyle::marquee;
    else if (eq(raw, L"dual_marquee")) target = BorderStyle::dualMarquee;
    else if (eq(raw, L"pulse")) target = BorderStyle::pulse;
    else if (eq(raw, L"solid")) target = BorderStyle::solid;
}

void readScene(const fs::path& file, const wchar_t* key, SceneKind& target) {
    const auto raw = iniString(file, L"CapsuleScene", key);
    if (raw.empty()) return;
    if (eq(raw, L"clouds")) target = SceneKind::clouds;
    else if (eq(raw, L"fireflies")) target = SceneKind::fireflies;
    else if (eq(raw, L"silk")) target = SceneKind::silk;
    else if (eq(raw, L"custom")) target = SceneKind::custom;
    else if (eq(raw, L"none")) target = SceneKind::none;
}

void readPalette(const fs::path& file, const wchar_t* section, PaletteOverrides& p) {
    readColor(file, section, L"Surface", p.surface);
    readColor(file, section, L"Ink", p.ink);
    readColor(file, section, L"Hover", p.hover);
    readColor(file, section, L"Edge", p.edge);
    readColor(file, section, L"Muted", p.muted);
    readColor(file, section, L"Accent", p.accent);
    readColor(file, section, L"Ok", p.ok);
    readColor(file, section, L"Warn", p.warn);
    readColor(file, section, L"Error", p.error);
    readColor(file, section, L"Idle", p.idle);
}

bool safeRelativeName(std::wstring_view name) {
    if (name.empty() || name == L"." || name == L"..") return false;
    return name.find(L'\\') == std::wstring_view::npos && name.find(L'/') == std::wstring_view::npos &&
           name.find(L':') == std::wstring_view::npos;
}

bool safeRelativePath(std::wstring_view rel) {
    if (rel.empty() || rel.front() == L'\\' || rel.front() == L'/' || rel.find(L':') != std::wstring_view::npos)
        return false;
    const fs::path p(rel);
    for (const auto& part : p) {
        if (part == L"..") return false;
    }
    return true;
}

void mergeIniFile(const fs::path& file, Config& cfg, std::wstring& imageFile) {
    if (file.empty() || !stampOf(file).exists) return;
    readMode(file, L"HudTheme", cfg.hudTheme);
    readMode(file, L"CapsuleTheme", cfg.capsuleTheme);

    readInt(file, L"Layout", L"MaxMenuWidth", 110, 360, cfg.maxMenuWidth);
    readInt(file, L"Layout", L"MinMenuWidth", 96, 240, cfg.minMenuWidth);
    if (cfg.minMenuWidth > cfg.maxMenuWidth) cfg.minMenuWidth = cfg.maxMenuWidth;
    int badge = cfg.showSqueezedBadge ? 1 : 0;
    readInt(file, L"Layout", L"ShowSqueezedBadge", 0, 1, badge);
    cfg.showSqueezedBadge = badge != 0;

    const auto hdrMode = iniString(file, L"Header", L"Mode");
    if (eq(hdrMode, L"step")) cfg.headerMode = HeaderMode::step;
    else if (eq(hdrMode, L"ring")) cfg.headerMode = HeaderMode::ring;
    readInt(file, L"Header", L"HoverDelayMs", 0, 600, cfg.ringHoverDelayMs);
    readInt(file, L"Header", L"AutoCenterMs", 80, 1200, cfg.ringAutoCenterMs);
    readInt(file, L"Header", L"TransitionMs", 0, 1000, cfg.headerTransitionMs);

    readInt(file, L"Capsule", L"IdleFadeMs", 500, 60000, cfg.idleFadeMs);
    readInt(file, L"Capsule", L"IdleAlpha", 40, 255, cfg.idleAlpha);
    readBorder(file, L"BorderRun", cfg.borderRun);
    readBorder(file, L"BorderJob", cfg.borderJob);
    readBorder(file, L"BorderError", cfg.borderError);
    readFloat(file, L"Capsule", L"MarqueeSpeed", 0.05f, 2.0f, cfg.marqueeSpeed);

    readScene(file, L"RunScene", cfg.runScene);
    readScene(file, L"JobScene", cfg.jobScene);
    readScene(file, L"IdleScene", cfg.idleScene);
    if (auto img = iniString(file, L"CapsuleScene", L"BackdropImage"); !img.empty()) imageFile = img;
    readInt(file, L"CapsuleScene", L"ParticleCount", 0, 16, cfg.particleCount);
    readColor(file, L"CapsuleScene", L"ParticleColor", cfg.particleColor);
    readFloat(file, L"CapsuleScene", L"ParticleSpeed", 0.1f, 3.0f, cfg.particleSpeed);

    readPalette(file, L"Palette.Dark", cfg.dark);
    readPalette(file, L"Palette.Light", cfg.light);
}

} // namespace

const Config& current() {
    static std::mutex mu;
    static Config cached;
    static fs::path cachedRoot, cachedMainIni, cachedPackIni, cachedImgPath;
    static FileStamp mainStamp{}, packStamp{}, imgStamp{};

    std::lock_guard lock(mu);
    const fs::path root = files::dataRoot();
    const fs::path mainIni = root.empty() ? fs::path{} : (root / L"theme.ini");
    const FileStamp curMain = stampOf(mainIni);

    std::wstring pack;
    fs::path packIni;
    if (curMain.exists) {
        auto candidate = iniString(mainIni, L"General", L"ThemePack");
        if (safeRelativeName(candidate)) {
            pack = candidate;
            packIni = root / L"themes" / pack / L"theme.ini";
        }
    }
    const FileStamp curPack = stampOf(packIni);

    fs::path expectedImgPath;
    if (curMain.exists) {
        auto img = iniString(mainIni, L"CapsuleScene", L"BackdropImage");
        if (img.empty() && curPack.exists) img = iniString(packIni, L"CapsuleScene", L"BackdropImage");
        if (safeRelativePath(img)) {
            const fs::path base = (!pack.empty() && stampOf(root / L"themes" / pack / img).exists)
                                      ? (root / L"themes" / pack)
                                      : root;
            expectedImgPath = base / img;
        }
    }
    const FileStamp curImg = stampOf(expectedImgPath);

    if (root == cachedRoot && mainIni == cachedMainIni && packIni == cachedPackIni &&
        expectedImgPath == cachedImgPath && curMain == mainStamp && curPack == packStamp && curImg == imgStamp) {
        return cached;
    }

    Config next;
    next.themePack = pack;
    std::wstring imageFile;
    if (curPack.exists) mergeIniFile(packIni, next, imageFile);
    if (curMain.exists) mergeIniFile(mainIni, next, imageFile);
    next.backdropImage = imageFile;

    if (!expectedImgPath.empty() && curImg.exists) {
        NativePng png;
        png.loadPremul(expectedImgPath, 1024, 256, next.backdropPixels, next.backdropW, next.backdropH);
    }

    cached = std::move(next);
    cachedRoot = root;
    cachedMainIni = mainIni;
    cachedPackIni = packIni;
    cachedImgPath = expectedImgPath;
    mainStamp = curMain;
    packStamp = curPack;
    imgStamp = curImg;
    return cached;
}

} // namespace lite::theme
