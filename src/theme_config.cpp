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
    readInt(file, L"Header", L"AutoCenterMs", 0, 1200, cfg.ringAutoCenterMs);
    if (cfg.ringAutoCenterMs > 0 && cfg.ringAutoCenterMs < 80) cfg.ringAutoCenterMs = 80;
    readInt(file, L"Header", L"TransitionMs", 0, 1000, cfg.headerTransitionMs);

    readInt(file, L"Capsule", L"IdleFadeMs", 500, 60000, cfg.idleFadeMs);
    readInt(file, L"Capsule", L"IdleAlpha", 40, 255, cfg.idleAlpha);
    int blur = cfg.capsuleBlur ? 1 : 0;
    readInt(file, L"Capsule", L"BlurBehind", 0, 1, blur);
    cfg.capsuleBlur = blur != 0;
    const auto adaptiveRaw = iniString(file, L"Capsule", L"AdaptiveTint");
    const bool hasExplicitAdaptive = !adaptiveRaw.empty();
    int adaptive = cfg.adaptiveTint ? 1 : 0;
    readInt(file, L"Capsule", L"AdaptiveTint", 0, 1, adaptive);
    cfg.adaptiveTint = adaptive != 0;
    readInt(file, L"Capsule", L"TintAlpha", 0, 255, cfg.capsuleTintAlpha);
    readBorder(file, L"BorderRun", cfg.borderRun);
    readBorder(file, L"BorderJob", cfg.borderJob);
    readBorder(file, L"BorderError", cfg.borderError);
    readFloat(file, L"Capsule", L"MarqueeSpeed", 0.05f, 2.0f, cfg.marqueeSpeed);
    const COLORREF prevHead = cfg.marqueeHead;
    readColor(file, L"Capsule", L"MarqueeHead", cfg.marqueeHead);
    if (!hasExplicitAdaptive && cfg.marqueeHead != prevHead && cfg.marqueeHead != CLR_INVALID) {
        cfg.adaptiveTint = false;
    }
    readColor(file, L"Capsule", L"MarqueeTail", cfg.marqueeTail);
    readColor(file, L"Capsule", L"JobHead", cfg.jobHead);
    readColor(file, L"Capsule", L"JobTail", cfg.jobTail);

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

std::mutex cacheMu;
bool forceReload = false;

} // namespace

const Config& current() {
    static Config cached;
    static bool initialized = false;
    static fs::path cachedRoot, cachedMainIni, cachedPackIni, cachedImgPath;
    static FileStamp mainStamp{}, packStamp{}, imgStamp{};

    std::lock_guard lock(cacheMu);
    const fs::path root = files::dataRoot();
    const fs::path mainIni = root.empty() ? fs::path{} : (root / L"theme.ini");
    const FileStamp curMain = stampOf(mainIni);
    if (initialized && !forceReload && root == cachedRoot && mainIni == cachedMainIni && curMain == mainStamp) {
        const FileStamp fastPack = cachedPackIni.empty() ? FileStamp{} : stampOf(cachedPackIni);
        const FileStamp fastImg = cachedImgPath.empty() ? FileStamp{} : stampOf(cachedImgPath);
        if (fastPack == packStamp && fastImg == imgStamp) {
            return cached;
        }
    }

    std::wstring pack;
    fs::path packIni;
    if (curMain.exists) {
        auto candidate = iniString(mainIni, L"General", L"ThemePack");
        if (!eq(candidate, L"default") && safeRelativeName(candidate)) {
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

    if (!forceReload && root == cachedRoot && mainIni == cachedMainIni && packIni == cachedPackIni &&
        expectedImgPath == cachedImgPath && curMain == mainStamp && curPack == packStamp && curImg == imgStamp) {
        return cached;
    }
    forceReload = false;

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
    initialized = true;
    cachedRoot = root;
    cachedMainIni = mainIni;
    cachedPackIni = packIni;
    cachedImgPath = expectedImgPath;
    mainStamp = curMain;
    packStamp = curPack;
    imgStamp = curImg;
    return cached;
}

namespace {

bool writeIniIfMissing(const fs::path& file, std::wstring_view content) {
    if (file.empty() || stampOf(file).exists) return true;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return false;

    std::wstring text;
    text.reserve(content.size() + 64);
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (content[i] == L'\n' && (i == 0 || content[i - 1] != L'\r')) text.push_back(L'\r');
        text.push_back(content[i]);
    }

    const fs::path tmp = file.wstring() + L".tmp";
    HANDLE hf = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    const WORD bom = 0xFEFF;
    DWORD written{};
    bool ok = WriteFile(hf, &bom, sizeof(bom), &written, nullptr) != FALSE && written == sizeof(bom);
    if (ok && !text.empty()) {
        const DWORD bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t));
        ok = WriteFile(hf, text.data(), bytes, &written, nullptr) != FALSE && written == bytes;
    }
    if (ok) ok = FlushFileBuffers(hf) != FALSE;
    CloseHandle(hf);
    if (!ok || stampOf(file).exists) {
        DeleteFileW(tmp.c_str());
        return ok;
    }
    if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return stampOf(file).exists;
    }
    return true;
}

constexpr wchar_t kDefaultThemeIni[] = LR"(; ok-ap-lite 主题与动效配置文件（保存后热加载，无需重启）
; 内置主题包位于 %LOCALAPPDATA%\ok-ap-lite\themes\<名称>\theme.ini：
;   default = 星原晴空（默认） | sakura = 樱落暮色 | neon = 极夜霓虹 | pearl = 珍珠浅色
; 下方带 ";" 前缀的行表示跟随主题包或内置默认值；去掉行首 ";" 即可单独覆盖对应参数。

[General]
ThemePack=default
; HudTheme=auto          ; auto | dark | light（编辑浮层深浅模式）
; CapsuleTheme=auto      ; auto | dark | light（游戏内胶囊深浅模式）

[Layout]
; MaxMenuWidth=220       ; 面板最大宽度 (110-360 px)
; MinMenuWidth=114       ; 面板最小宽度 (96-240 px)
; ShowSqueezedBadge=0    ; 标题被省略时在左侧显示感叹号提示 (0/1)

[Header]
; Mode=ring              ; ring（三态圆环转盘）| step（直接点击切换）
; HoverDelayMs=80        ; 顶栏悬停展开延迟 (0-600 ms)
; AutoCenterMs=0         ; 指向左右翼自动居中延迟 (0 表示仅点击/滚轮切换，80-1200 ms)
; TransitionMs=400       ; 转盘与页面过渡时长 (0-1000 ms)

[Capsule]
; IdleFadeMs=4000        ; 无变化自动淡化等待 (500-60000 ms)
; IdleAlpha=140          ; 淡化后整体不透明度 (40-255，140 ≈ 55%)
; BlurBehind=1           ; 直接模糊胶囊背后的实时游戏画面 (0/1)
; AdaptiveTint=1         ; 零额外开销采样游戏画面主色调，实时驱动流光变色龙折射 (0/1)
; TintAlpha=56           ; 毛玻璃底基薄雾浓度 (0-255，越小越通透)
; BorderRun=marquee      ; 常驻边框：marquee | dual_marquee | pulse | solid
; BorderJob=dual_marquee ; 日常边框：dual_marquee | marquee | pulse | solid
; BorderError=pulse      ; 异常边框：pulse | marquee | dual_marquee | solid
; MarqueeSpeed=0.34      ; 跑马灯速度 (0.05-2.00)
; MarqueeHead=#38D399    ; 常驻流光头部颜色 (#RRGGBB)
; MarqueeTail=#4DA3FF    ; 常驻流光尾部颜色 (#RRGGBB)
; JobHead=#4DA3FF        ; 日常双流星主色 (#RRGGBB)
; JobTail=#A78BFA        ; 日常双流星辅色 (#RRGGBB)

[CapsuleScene]
; RunScene=clouds        ; 常驻内景：clouds | fireflies | silk | custom | none
; JobScene=fireflies     ; 日常内景：fireflies | clouds | silk | custom | none
; IdleScene=silk         ; 待机内景：silk | clouds | fireflies | custom | none
; BackdropImage=         ; 相对路径 PNG 底图（支持 themes\<主题名>\ 下的相对路径）
; ParticleCount=4        ; 粒子/光点数量 (0-16)
; ParticleColor=#FFFFFF  ; 粒子着色 (#RRGGBB)
; ParticleSpeed=1.0      ; 动效速率倍率 (0.1-3.0)

[Palette.Dark]
; Surface=#181C24
; Ink=#F2F5FA
; Hover=#252C38
; Edge=#343E4F
; Muted=#8F9BB0
; Accent=#3FA9F5
; Ok=#38D399
; Warn=#FBBF24
; Error=#F87171
; Idle=#6B7280

[Palette.Light]
; Surface=#F7F9FC
; Ink=#1E2530
; Hover=#E9EFF7
; Edge=#D4DDE9
; Muted=#6B778C
; Accent=#258BE6
; Ok=#10B981
; Warn=#D97706
; Error=#DC2626
; Idle=#94A3B8
)";

constexpr wchar_t kSakuraThemeIni[] = LR"(; 内置主题包：樱落暮色 (sakura)
[Capsule]
MarqueeHead=#FFAFCD
MarqueeTail=#F5C682
JobHead=#FF9EC4
JobTail=#B491FF
MarqueeSpeed=0.30

[CapsuleScene]
RunScene=clouds
JobScene=fireflies
IdleScene=silk
ParticleCount=6
ParticleColor=#FFD7E8
ParticleSpeed=0.90

[Palette.Dark]
Surface=#1C131B
Ink=#FDF2F7
Hover=#2C1F2B
Edge=#463044
Muted=#B89BAE
Accent=#F48FB1
Ok=#34D399
Warn=#FBBF24
Error=#FB7185
Idle=#7C6574

[Palette.Light]
Surface=#FFF5F8
Ink=#2E1B24
Hover=#FDE7EE
Edge=#F3CCD9
Muted=#8C6776
Accent=#D84B7E
Ok=#10B981
Warn=#D97706
Error=#E11D48
Idle=#B598A6
)";

constexpr wchar_t kNeonThemeIni[] = LR"(; 内置主题包：极夜霓虹 (neon)
[Capsule]
MarqueeHead=#38F8E2
MarqueeTail=#A855F7
JobHead=#38F8E2
JobTail=#F472B6
MarqueeSpeed=0.50

[CapsuleScene]
RunScene=silk
JobScene=fireflies
IdleScene=silk
ParticleCount=6
ParticleColor=#AFFFFF
ParticleSpeed=1.25

[Palette.Dark]
Surface=#0E0F1A
Ink=#EFF9FF
Hover=#182038
Edge=#283457
Muted=#86A2C4
Accent=#22D3EE
Ok=#34D399
Warn=#F59E0B
Error=#F43F5E
Idle=#64748B

[Palette.Light]
Surface=#F0F9FF
Ink=#0F172A
Hover=#E0F2FE
Edge=#BAE6FD
Muted=#475569
Accent=#0891B2
Ok=#059669
Warn=#D97706
Error=#E11D48
Idle=#94A3B8
)";

constexpr wchar_t kPearlThemeIni[] = LR"(; 内置主题包：珍珠浅色 (pearl)
[General]
HudTheme=light
CapsuleTheme=auto

[Capsule]
MarqueeHead=#10B981
MarqueeTail=#258BE6
JobHead=#258BE6
JobTail=#7C3AED
MarqueeSpeed=0.32

[CapsuleScene]
RunScene=clouds
JobScene=fireflies
IdleScene=silk
ParticleCount=4
ParticleColor=#93C5FD
ParticleSpeed=0.95

[Palette.Light]
Surface=#F8FAFD
Ink=#18202C
Hover=#EAF0F8
Edge=#CFD9E6
Muted=#64748B
Accent=#258BE6
Ok=#10B981
Warn=#D97706
Error=#DC2626
Idle=#94A3B8
)";

} // namespace

void ensureDefaults() {
    const fs::path root = files::dataRoot();
    if (root.empty()) return;
    writeIniIfMissing(root / L"theme.ini", kDefaultThemeIni);
    writeIniIfMissing(root / L"themes" / L"sakura" / L"theme.ini", kSakuraThemeIni);
    writeIniIfMissing(root / L"themes" / L"neon" / L"theme.ini", kNeonThemeIni);
    writeIniIfMissing(root / L"themes" / L"pearl" / L"theme.ini", kPearlThemeIni);
}

int activePackIndex() {
    const auto& pack = current().themePack;
    if (eq(pack, L"sakura")) return 1;
    if (eq(pack, L"neon")) return 2;
    if (eq(pack, L"pearl")) return 3;
    return 0;
}

bool selectThemePack(int index) {
    const wchar_t* value = nullptr;
    switch (index) {
        case 0: value = L"default"; break;
        case 1: value = L"sakura"; break;
        case 2: value = L"neon"; break;
        case 3: value = L"pearl"; break;
        default: return false;
    }
    const fs::path root = files::dataRoot();
    if (root.empty()) return false;
    ensureDefaults();
    const fs::path mainIni = root / L"theme.ini";
    if (!WritePrivateProfileStringW(L"General", L"ThemePack", value, mainIni.c_str())) return false;
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, mainIni.c_str());
    {
        std::lock_guard lock(cacheMu);
        forceReload = true;
    }
    (void)current();
    return true;
}

} // namespace lite::theme
