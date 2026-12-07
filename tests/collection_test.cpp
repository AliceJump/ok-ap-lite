#include "pickup.h"
#include "collection/rules.h"
#include "collection/ocr_fix.h"
#include "collection/requirements.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <thread>
#include <windows.h>
#include <gdiplus.h>
#undef min
#undef max

namespace {
using namespace lite;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
void require(bool condition, const char* why) {
    if (!condition)
        throw std::runtime_error(why);
}

struct ImageFile {
    int w{}, h{};
    std::vector<std::uint32_t> pixels;
    explicit ImageFile(const fs::path& path) {
        Gdiplus::Bitmap b(path.c_str());
        require(b.GetLastStatus() == Gdiplus::Ok, "image fixture not found");
        w = static_cast<int>(b.GetWidth());
        h = static_cast<int>(b.GetHeight());
        Gdiplus::BitmapData bits{};
        Gdiplus::Rect area(0, 0, w, h);
        require(b.LockBits(&area, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bits) == Gdiplus::Ok,
                "decode fixture");
        pixels.resize(std::size_t(w) * h);
        for (int y = 0; y < h; ++y) {
            auto* row = static_cast<const unsigned char*>(bits.Scan0) + y * bits.Stride;
            std::copy_n(reinterpret_cast<const std::uint32_t*>(row), w, pixels.data() + y * w);
        }
        b.UnlockBits(&bits);
    }
};
class Frame : public Reader {
public:
    Frame() : pixels(1920 * 1080) {}
    void paste(const ImageFile& shot, int atX = 1064, int atY = 541, int fromY = 0, int hh = -1) {
        if (hh < 0)
            hh = shot.h;
        for (int y = 0; y < hh; ++y)
            std::copy_n(shot.pixels.data() + (fromY + y) * shot.w, shot.w,
                        pixels.data() + (atY + y) * 1920 + atX);
    }
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {pixels.data() + r.y * 1920 + r.x, 1920, r};
    }
    void clear(Rect r) {
        for (int y = r.y; y < r.y + r.h; ++y)
            std::fill_n(pixels.begin() + y * 1920 + r.x, r.w, 0);
    }
    std::vector<std::uint32_t> pixels;
};
struct Mock : CollectionRecognizer {
    int calls = 0;
    OcrResult result{OcrStatus::ready, {{L"名称", .90, {}}}};
    OcrResult read(Image img, CollectionLanguage, double) override {
        require(img.rect.w == 285 && img.rect.h == 40, "name ROI size");
        ++calls;
        return result;
    }
};

void ruleTests() {
    require(!collectionRuleError(L"^尘.{1,2}$、[木,石]，foo\\,bar、(甲,(乙，丙))、(?#注,释)^商店$"),
            "regex syntax punctuation got split");
    require(!collectionRuleError(L"(?P<name>石)(?P=name)"), "Python named group");
    auto error = collectionRuleError(L"正常，(");
    require(error && error->find(L"2") != std::wstring::npos && error->find(L"(") != std::wstring::npos,
            "invalid expression lacks rule details");
    struct Case {
        CollectionLanguage lang;
        const wchar_t* name;
    };
    const Case languages[]{{CollectionLanguage::zhCN, L"城镇商 店"}, {CollectionLanguage::zhTW, L"城鎮商店"},
                           {CollectionLanguage::enUS, L"Town Shop"}, {CollectionLanguage::jaJP, L"採掘場"},
                           {CollectionLanguage::koKR, L"채석장"},    {CollectionLanguage::esES, L"CANtera"}};
    for (const auto& c : languages) {
        require(!collection::acceptsName(c.name, L"", c.lang, true), "localized built-in rule missing");
        require(collection::acceptsName(c.name, L"", c.lang, false), "pickup rules applied to mining/logging");
    }
    const wchar_t* const blockedInteractions[]{
        L"互动", L"前往", L"层", L"触摸花瓣", L"推动", L"按压", L"开启玩法", L"采矿场", L"对话", L"投食点",
        L"开始", L"看书", L"深藏器中·乌咪", L"藏在这里", L"堆叠抱枕", L"商店", L"继续前进", L"下一阶段",
        L"结束教程", L"退出副本", L"第3層", L"營地商店", L"深藏器中烏咪", L"調查"};
    for (auto lang : {CollectionLanguage::zhCN, CollectionLanguage::zhTW, CollectionLanguage::enUS,
                      CollectionLanguage::jaJP, CollectionLanguage::koKR, CollectionLanguage::esES}) {
        for (const wchar_t* label : blockedInteractions) {
            require(!collection::acceptsName(label, L"", lang, true), "expanded pickup blacklist missed interaction");
            require(collection::acceptsName(label, L"", lang, false), "pickup blacklist leaked into mining/logging");
        }
    }
    require(!collection::acceptsName(L" ＡＢ　１２ ", L"^AB12$", CollectionLanguage::enUS, false),
            "NFKC or whitespace normalization");
    require(!collection::acceptsName(L"foo,bar", L"foo\\,bar，^木$", CollectionLanguage::enUS, false),
            "escaped comma");
    require(!collection::acceptsName(L"尘石", L"^\\u5c18\\u77f3$", CollectionLanguage::zhCN, false),
            "Python Unicode literal escapes");
    require(collectionRuleError(L"\\R").has_value(), "invalid Python regex accepted a PCRE-only escape");
    require(
        !collectionRuleError(L"^\\N{LATIN CAPITAL LETTER A}$") &&
            !collection::acceptsName(L"A", L"^\\N{LATIN CAPITAL LETTER A}$", CollectionLanguage::enUS, false) &&
            collection::acceptsName(L"B", L"^\\N{LATIN CAPITAL LETTER A}$", CollectionLanguage::enUS, false) &&
            !collectionRuleError(L"(?#escaped \\R in comment)A"),
        "Python named Unicode or comment syntax");
    collection::releaseRules();
    require(!GetModuleHandleW(L"libpcre2-16-0.dll"), "regex library stayed resident after releasing rules");
}
void confusionTests(const fs::path& dir) {
    using ocrfix::literal;
    require(literal(L"干員養成",L"干员养成") && literal(L"干員養成",L"干員养成") &&
            !literal(L"干员养成",L"干員養成"),"directional bundled target confusion");
    require(ocrfix::regex(L"^(員)[養x]\\員?$")==L"^([员員])[養养x]\\員?$","regex tokens / class expansion");
    require(ocrfix::search(L"(?i)^A[養]$",L"a养") && !ocrfix::search(L"^[^養]$",L"养"),"regex flags or exclusions");
    require(collection::acceptsName(L"干员养成",L"^干員養成$",CollectionLanguage::zhCN,false),
            "a raw collection blacklist received target-only corrections");
    ocrfix::reload(dir/"ocr_fix");
    require(literal(L"银光闪闪",L"銀光閃閃") && literal(L"🟣",L"🔵"),"external Unicode JSON5 corrections");
    require(literal(L"Y",L"B") && !literal(L"Z",L"B") && !literal(L"應",L"不") && !literal(L"真",L"漏"),
            "file ordering, invalid file, or array override");
    require(literal(L"AAAAAA",L"Axxxxx") && !literal(L"AAAAAA",L"xAAAAA"),"32-variant limit");
    require(ocrfix::search(L"^[a-z]$",L"b"),"invalid transformed character range lost original regex");
    ocrfix::reload();
}
void selectionTests(const fs::path& dir) {
    ImageFile ore(dir / "two_dust_ore.png"), tree(dir / "red_fruit.png"), pickup(dir / "ordinary-pickup.png"),
        sequence(dir / "dust_ore_transition.png");
    Mock ocr;
    constexpr auto lang = CollectionLanguage::zhCN;
    for (int part = 0; part < 3; ++part) {
        Frame frame;
        frame.paste(sequence, 1064, 541, 105 * part, 105);
        CollectionOptions opts;
        opts.pickup = false;
        opts.mining = true;
        require(canPickUp(frame, opts, ocr, lang), "single/double/single recorded ore transition");
        opts.mining = false;
        opts.logging = true;
        require(!canPickUp(frame, opts, ocr, lang), "wrong tool category");
    }
    require(!ocr.calls, "mining without rules ran OCR");
    Frame world;
    world.paste(pickup);
    CollectionOptions opts;
    const int baseCalls=ocr.calls;
    require(canPickUp(world,opts,ocr,lang) && ocr.calls==baseCalls,"starter pickup unexpectedly required OCR");
    opts.filterNames=true;
    ocr.result = {OcrStatus::ready, {{L"低木", .8, {}}}};
    require(canPickUp(world, opts, ocr, lang), "exact threshold .80 must count");
    ocr.result.lines[0].confidence = .79999;
    require(!canPickUp(world, opts, ocr, lang), "uncertain OCR allowed");
    ocr.result = {OcrStatus::ready, {{L"低木", .95, {}}, {L"石", .90, {}}}};
    require(!canPickUp(world, opts, ocr, lang), "ambiguous OCR lines allowed");
    ocr.result = {OcrStatus::pending, {}};
    require(!canPickUp(world, opts, ocr, lang), "pending recognition allowed");
    ocr.result = {OcrStatus::ready, {{L"城镇商店", .98, {}}}};
    require(!canPickUp(world, opts, ocr, lang), "built-in store exclusion ignored");
    ocr.result = {OcrStatus::ready, {{L"低木", .99, {}}}};
    opts.pickupBlacklist = L"^低.{1,2}$";
    require(!canPickUp(world, opts, ocr, lang), "user pickup exclusion ignored");
    opts.pickupBlacklist = L"(";
    const int before = ocr.calls;
    require(!canPickUp(world, opts, ocr, lang) && before == ocr.calls, "invalid rule did not fail closed");
    Frame mixed;
    mixed.paste(ore);
    mixed.paste(tree, 1064, 595, 0, 54);
    opts = {};
    opts.pickup = false;
    opts.mining = opts.logging = true;
    require(!canPickUp(mixed, opts, ocr, lang), "two F prompts accepted");
    mixed.clear({1064, 541, 56, 54});
    opts.mining = false;
    opts.logging = true;
    require(canPickUp(mixed, opts, ocr, lang), "lower tree not selected");
    opts.logging = false;
    opts.mining = true;
    require(!canPickUp(mixed, opts, ocr, lang), "unselected ore accepted");
    Frame noF;
    noF.paste(tree);
    noF.clear({1075, 545, 35, 335});
    require(!canPickUp(noF, opts, ocr, lang), "missing F accepted");
}

OcrResult await(GameOcr& ocr, Image im, CollectionLanguage language = CollectionLanguage::zhCN) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(25);
    do {
        auto result = ocr.read(im, language);
        if (result.status != OcrStatus::pending)
            return result;
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < end);
    throw std::runtime_error("timed out waiting for offline OCR");
}
fs::path executableFolder() {
    std::vector<wchar_t> name(512);
    for(;;){auto n=GetModuleFileNameW(nullptr,name.data(),static_cast<DWORD>(name.size()));
        if(!n)throw std::runtime_error("test executable path");
        if(n<name.size())return fs::path(name.begin(),name.begin()+n).parent_path();
        name.resize(name.size()*2);
    }
}
struct PrivateComponents {
    fs::path root;
    std::wstring previous;
    bool existed{};
    PrivateComponents() {
        const wchar_t* key=L"OKAP_COMPONENT_HOME";const auto n=GetEnvironmentVariableW(key,nullptr,0);
        if(n){previous.resize(n);previous.resize(GetEnvironmentVariableW(key,previous.data(),n));existed=true;}
        root=fs::temp_directory_path()/(L"OkApTextPacks-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        require(fs::create_directory(root) && SetEnvironmentVariableW(key,root.c_str()),"isolate optional packages");
    }
    ~PrivateComponents(){
        collection::releaseRules();SetEnvironmentVariableW(L"OKAP_COMPONENT_HOME",existed?previous.c_str():nullptr);
        std::error_code ec;auto real=fs::weakly_canonical(root,ec);auto temp=fs::weakly_canonical(fs::temp_directory_path(ec),ec);
        if(!ec && real.parent_path()==temp && real.filename().wstring().find(L"OkApTextPacks-")==0)fs::remove_all(real,ec);
    }
};
void installModes(const fs::path& dir,const fs::path& sources){
    using components::PackId;PrivateComponents store;GameOcr ocr;
    auto install=[&](PackId id){
        const auto* pack=components::package(id);require(pack!=nullptr,"compiled optional component catalog");
        std::wstring error;require(components::installLocal(id,sources/pack->asset,&error),"explicit verified offline package install");
    };
    Frame frame;frame.paste(ImageFile(dir/"ordinary-pickup.png"));
    CollectionIssue issue{};CollectionOptions settings;
    require(canPickUp(frame,settings,ocr,CollectionLanguage::zhCN,&issue) && issue==CollectionIssue::none &&
            !GetModuleHandleW(L"okap-ocr.dll"),"uninstalled starter image pickup");
    settings.filterNames=true;
    require(!canPickUp(frame,settings,ocr,CollectionLanguage::zhCN,&issue) && issue==CollectionIssue::missingRegex,
            "missing advanced-name package quietly fell back to icon pickup");
    settings.filterNames=false;settings.pickupBlacklist=L"商店";
    require(!canPickUp(frame,settings,ocr,CollectionLanguage::zhCN,&issue) && issue==CollectionIssue::missingRegex,
            "persisted rule quietly fell back to icon pickup");
    for(auto id:collection::textPacks(CollectionLanguage::zhCN,true))require(!components::installed(id),"OCR installed implicitly");
    install(PackId::ocrRegex);
    require(!canPickUp(frame,settings,ocr,CollectionLanguage::zhCN,&issue) && issue==CollectionIssue::unavailableOcr,
            "regex without recognition produced a positive name gate");
    install(PackId::ocrCore);install(PackId::ocrMain);
    const auto end=std::chrono::steady_clock::now()+30s;bool collected=false;
    while(!collected && std::chrono::steady_clock::now()<end){
        collected=canPickUp(frame,settings,ocr,CollectionLanguage::zhCN,&issue);
        if(!collected)std::this_thread::sleep_for(10ms);
    }
    require(collected,"installing OCR did not recover pending capture");
    {std::wstring reason;
        require(!components::removeLocal(PackId::ocrCore,&reason) && !reason.empty(),"active inference package lost its lease");
        require(!components::removeLocal(PackId::ocrMain,&reason),"active recognition model lost its lease");
        require(!components::removeLocal(PackId::ocrRegex,&reason),"active blacklist matcher lost its lease");
    }
    settings.pickupBlacklist=L"低木";
    require(!canPickUp(frame,settings,ocr,CollectionLanguage::zhCN,&issue),"installed rule not applied");
    auto ko=ImageFile(dir/"label-ko.png");Image image{ko.pixels.data(),ko.w,{0,0,ko.w,ko.h}};
    require(await(ocr,image,CollectionLanguage::koKR).status==OcrStatus::unavailable && !components::installed(PackId::ocrKo),
            "missing Korean pack was ignored");
    install(PackId::ocrKo);ocr.cancel();
    const auto found=await(ocr,image,CollectionLanguage::koKR);
    require(found.status==OcrStatus::ready && found.lines.size()==1 && found.lines[0].confidence>=.8 &&
            found.lines[0].text.find(L"상점")!=std::wstring::npos,"Korean pack did not become usable");
}

void modelTests(const fs::path& dir) {
    ImageFile ore(dir / "two_dust_ore.png"), tree(dir / "red_fruit.png"), ordinary(dir / "ordinary-pickup.png");
    Frame frame;
    constexpr Rect name{1197, 550, 285, 40};
    GameOcr service;
    require(!GetModuleHandleW(L"okap-ocr.dll"), "OCR DLL was already loaded at idle");
    auto begin = std::chrono::steady_clock::now();
    frame.paste(ore);
    auto pending = service.read(frame.read(name), CollectionLanguage::zhCN);
    require(pending.status == OcrStatus::pending && std::chrono::steady_clock::now() - begin < 0.5s,
            "first request blocked the caller");
    for (const auto& item : std::vector<std::pair<ImageFile*, const wchar_t*>>{
             {&ore, L"尘石"}, {&tree, L"红果"}, {&ordinary, L"低木"}}) {
        frame.paste(*item.first);
        auto detected = await(service, frame.read(name));
        if (detected.status != OcrStatus::ready || detected.lines.size() != 1 ||
            detected.lines[0].text != item.second || detected.lines[0].confidence < .8) {
            std::fwprintf(stderr, L"Expected %ls; got status %d (%ls)", item.second, int(detected.status),
                          detected.reason.c_str());
            for (const auto& l : detected.lines)
                std::fwprintf(stderr, L" [%ls %.4f]", l.text.c_str(), l.confidence);
            std::fputc('\n', stderr);
            throw std::runtime_error("native OCR real text/confidence");
        }
        const auto box = detected.lines[0].box;
        if(item.first==&ore) {
            ocrfix::reload(dir/"ocr_fix");
            require(ocrfix::literal(L"塵石",detected.lines[0].text) && detected.lines[0].text==L"尘石",
                    "independent recorded ore name did not match the configured OCR spelling");
            ocrfix::reload();
        }
        require(box.x >= name.x && box.y >= name.y && box.w > 25 && box.h > 16 &&
                    box.x + box.w <= name.x + name.w && box.y + box.h <= name.y + name.h,
                "OCR returned invalid absolute bounding box");
    }
    frame.paste(ordinary, 1064, 645);
    auto other = frame.read({1197, 654, 285, 40});
    require(service.read(other, CollectionLanguage::jaJP).status == OcrStatus::pending,
            "distinct crop or language cached as same request");
    service.cancel();
    frame.paste(ore);
    require(await(service, frame.read(name)).lines.at(0).text == L"尘石",
            "cancel published the previous region's result");
    struct Locale {
        const char* file;
        CollectionLanguage language;
        const wchar_t* text;
    };
    for (const auto& example : std::array<Locale, 5>{{{"zh-tw", CollectionLanguage::zhTW, L"伐木場"},
                                                      {"en", CollectionLanguage::enUS, L"townshop"},
                                                      {"ja", CollectionLanguage::jaJP, L"採掘場"},
                                                      {"ko", CollectionLanguage::koKR, L"마을상점"},
                                                      {"es", CollectionLanguage::esES, L"cantera"}}}) {
        ImageFile label(dir / (std::string("label-") + example.file + ".png"));
        auto found =
            await(service, {label.pixels.data(), label.w, {320, 180, label.w, label.h}}, example.language);
        if (found.status != OcrStatus::ready || found.lines.size() != 1)
            throw std::runtime_error(std::string("missing localized OCR ") + example.file);
        auto text = found.lines.front().text;
        text.erase(std::remove(text.begin(), text.end(), L' '), text.end());
        for (auto& c : text)
            if (c >= L'A' && c <= L'Z')
                c += L'a' - L'A';
        if (text != example.text || found.lines.front().confidence < .8)
            throw std::runtime_error(std::string("incorrect localized OCR ") + example.file);
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    ImageFile confusion(dir/"label-ocr-confusion.png");
    auto original=await(service,{confusion.pixels.data(),confusion.w,{1200,525,confusion.w,confusion.h}});
    require(original.status==OcrStatus::ready && original.lines.size()==1 &&
            original.lines.front().text==L"干员养成" && original.lines.front().confidence>=.8 &&
            ocrfix::literal(L"干員養成",original.lines.front().text),"recognition output was rewritten or target expansion failed");
    while (GetModuleHandleW(L"okap-ocr.dll") && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(30ms);
    require(!GetModuleHandleW(L"okap-ocr.dll"), "unused native model runtime remained mapped");
}
} // namespace

int main(int argc, char** argv) {
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR token{};
    if ((argc != 2 && argc!=3) || Gdiplus::GdiplusStartup(&token, &init, nullptr) != Gdiplus::Ok)
        return 1;
    int rc = 0;
    try {
        installModes(argv[1],argc>2?fs::path(argv[2]):executableFolder()/L"components");
        ruleTests();
        confusionTests(argv[1]);
        selectionTests(argv[1]);
        modelTests(argv[1]);
        std::puts("Collection grid, multilingual rules and offline PP-OCRv6 recognition passed.");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Collection regression: %s\n", ex.what());
        rc = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    return rc;
}
