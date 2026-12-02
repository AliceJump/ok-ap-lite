#include "diagnostics/manual_analysis.h"
#include "game_screenshot.h"
#include "local_files.h"
#include "native_png.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace {
namespace fs=std::filesystem;
using namespace lite;
using namespace lite::diagnostics;
using namespace std::chrono_literals;
void expect(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
std::string contents(const fs::path& path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
struct Profile {
    fs::path root;
    Profile(){
        const auto id=files::uniqueId();expect(!id.empty(),"temporary profile id");
        root=fs::temp_directory_path()/("OkApManualAnalysis-"+id);
        expect(fs::create_directory(root),"private profile");
    }
    ~Profile(){
        std::error_code ec;
        const auto temp=fs::weakly_canonical(fs::temp_directory_path(ec),ec);
        const auto actual=fs::weakly_canonical(root,ec);
        if(!ec && actual.parent_path()==temp && actual.filename().wstring().find(L"OkApManualAnalysis-")==0)
            fs::remove_all(actual,ec);
    }
};
struct Capture {
    static constexpr int w=1200,h=700,stride=w+7;
    std::vector<std::uint32_t> pixels=std::vector<std::uint32_t>(stride*h,0xff233640);
    std::atomic<bool> current{true},stall{},loseAfter{};
    std::atomic<int> captures{};
    bool login=true;
    void paste(const fs::path& name,int sw,int sh,Rect crop,int x,int y) {
        NativePng png;
        std::vector<std::uint32_t> src(sw*sh);
        expect(png.read(name,src.data(),sw,sh),"decode physical-frame crop");
        for(int j=0;j<crop.h;++j)
            std::copy_n(src.data()+(crop.y+j)*sw+crop.x,crop.w,pixels.data()+(y+j)*stride+x);
    }
    AnalysisSource port() {
        return {
            [this](const std::atomic<bool>& stop,const Reader::Snapshot& save){
                ++captures;
                while(stall && !stop)std::this_thread::sleep_for(1ms);
                if(stop)return device::FreshResult::cancelled;
                if(!current)return device::FreshResult::focusLost;
                const bool ok=save({pixels.data(),stride,{0,0,w,h}});
                if(loseAfter)current=false;
                return ok ? device::FreshResult::complete:device::FreshResult::rejected;
            },
            [this]{return current.load();},
            [this](const Image& im){expect(im.rect.w==w && im.rect.h==h,"physical snapshot dimensions"); return login;}
        };
    }
};
AnalysisResult wait(ManualAnalysis& action) {
    auto until=std::chrono::steady_clock::now()+30s;
    while(action.pending() && std::chrono::steady_clock::now()<until)std::this_thread::sleep_for(8ms);
    expect(!action.pending(),"manual operation timed out");
    return action.result();
}
std::size_t pngs(const fs::path& folder) {
    if(!fs::exists(folder))return 0;
    std::size_t n=0;
    for(const auto& f:fs::directory_iterator(folder)) n+=f.is_regular_file() && f.path().extension()==L".png";
    return n;
}
void checkPixels(const fs::path& path,const Capture& cap) {
    NativePng png;std::vector<std::uint32_t> pixels(Capture::w*Capture::h);
    expect(png.read(path,pixels.data(),Capture::w,Capture::h),"physical PNG was resized or corrupt");
    expect((pixels[33*Capture::w+850]&0xffffff)==(cap.pixels[33*Capture::stride+850]&0xffffff),"ordinary pixels changed");
    for(auto r:screenshotPrivacyMasks(Capture::w,Capture::h,true)) {
        for(int y=r.y;y<r.y+r.h;++y)for(int x=r.x;x<r.x+r.w;++x)
            expect((pixels[y*Capture::w+x]&0xffffff)==0,"sensitive pixels escaped redaction");
    }
}
void exercise(const fs::path& fixtures) {
    Profile profile;
    Capture cap;
    cap.paste(fixtures/"two_dust_ore.png",256,105,{133,9,123,40},820,25);
    cap.paste(fixtures/"label-en.png",285,40,{0,0,230,40},350,280); // visible only inside protected account area
    ManualAnalysis job; const auto lang=CollectionLanguage::zhCN;
    expect(!job.begin(ManualAction::fullOcr,cap.port(),lang,true,false,profile.root) && cap.captures==0 &&
           !job.begin(ManualAction::fullOcr,cap.port(),lang,false,true,profile.root) && cap.captures==0,
           "busy or paused OCR reached the capture backend");
    auto templates=profile.root/L"ok_templates";
    fs::create_directory(templates);
    expect(files::write(templates/L"0.JPG","existing") && files::write(templates/L"2.WEBP","existing") &&
           files::write(templates/L"coco_annotations.json",R"({"images":[{"id":8,"file_name":"nested/1.bmp"}]})"),
           "stage source-number reservations");
    expect(job.begin(ManualAction::templateShot,cap.port(),lang,false,true,profile.root),"template while paused");
    auto saved=wait(job);
    expect(saved.state==AnalysisState::done && saved.image==templates/L"3.png" && cap.captures==1,"template index / location");
    checkPixels(saved.image,cap);
    expect(contents(templates/L"0.JPG")=="existing","existing annotation image changed");
    expect(job.begin(ManualAction::templateShot,cap.port(),lang,false,false,profile.root),"next template");
    expect(wait(job).image==templates/L"4.png","repeated template overwrote its predecessor");
    cap.loseAfter=true;cap.current=true;
    expect(job.begin(ManualAction::templateShot,cap.port(),lang,false,false,profile.root),"schedule focus-loss attempt");
    expect(wait(job).state==AnalysisState::failed && pngs(templates)==2,"focus-loss capture published a PNG");
    cap.loseAfter=false;cap.current=true;
    expect(job.begin(ManualAction::fullOcr,cap.port(),lang,false,false,profile.root),"OCR start");
    auto result=wait(job);
    expect(result.state==AnalysisState::done && result.recognized>0 && result.report.filename()==L"ocr_result.txt" &&
           result.image.filename().wstring().find(L"_ocr_original.png")!=std::wstring::npos,"fresh full-frame outputs");
    checkPixels(result.image,cap);
    auto report=contents(result.report);
    expect(report.find(files::utf8(L"尘石"))!=report.npos && report.find("width=")!=report.npos &&
           report.find("confidence=")!=report.npos && report.find("Shop")==report.npos,"OCR text/geometry/privacy mismatch");
    const auto begin=report.find("), ");
    expect(begin!=report.npos,"missing raw confidence");
    const auto end=report.find('\n',begin+3);
    const auto confidence=report.substr(begin+3,end-(begin+3));
    expect(confidence=="1" || confidence=="0" ||
            (confidence.rfind("0.",0)==0 && confidence.find_first_not_of("0123456789.",0)==confidence.npos),
           "OCR confidence was not a readable invariant probability");
    auto sidecar=result.image.filename().wstring();
    sidecar.resize(sidecar.size()-std::wstring(L"_original.png").size());sidecar+=L"_boxes.json";
    expect(fs::exists(result.folder/sidecar) && contents(result.folder/sidecar).find("Town")==std::string::npos,
           "missing or sensitive box sidecar");
    cap.stall=true;
    expect(job.begin(ManualAction::fullOcr,cap.port(),lang,false,false,profile.root) &&
           !job.begin(ManualAction::templateShot,cap.port(),lang,false,false,profile.root),"overlapping manual jobs");
    job.cancel();cap.stall=false;
    expect(wait(job).state==AnalysisState::cancelled && contents(result.report)==report,"cancel modified the last result");
    ManualAnalysis failed;
    auto bad=profile.root/L"failure";
    fs::create_directories(bad/L"screenshots"/L"ocr_result.txt");
    expect(failed.begin(ManualAction::fullOcr,cap.port(),lang,false,false,bad),"stage output failure");
    expect(wait(failed).state==AnalysisState::failed && pngs(bad/L"screenshots")==0,"partial OCR publish retained an orphan");
}
} // namespace
int main(int argc,char** argv) {
    try {
        expect(std::setlocale(LC_NUMERIC,"de-DE") && std::string(std::localeconv()->decimal_point)==",",
               "test needs a comma-decimal numeric locale");
        auto fixtures=argc>1?fs::path(argv[1]):fs::path(__FILE__).parent_path().parent_path()/L"collection"/L"fixtures";
        exercise(fixtures); std::puts("Fresh physical template and full-frame OCR diagnostics passed.");return 0;
    } catch(const std::exception& e){std::fprintf(stderr,"Manual diagnostic: %s\n",e.what());return 1;}
}
