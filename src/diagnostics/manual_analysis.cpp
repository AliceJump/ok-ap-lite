#include "manual_analysis.h"
#include "../device/login_image.h"
#include "../game_screenshot.h"
#include "../local_files.h"
#include "../collection/requirements.h"
#include "../daily/json.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <set>

namespace lite::diagnostics {
namespace fs=std::filesystem;
namespace {
bool active(AnalysisState s) {
    return s==AnalysisState::capturing || s==AnalysisState::recognizing || s==AnalysisState::saving;
}
bool overlaps(Rect a,Rect b) {
    return a.w>0 && a.h>0 && b.w>0 && b.h>0 &&
           a.x<b.x+b.w && b.x<a.x+a.w && a.y<b.y+b.h && b.y<a.y+a.h;
}
struct Captured {
    int width{},height{};
    std::vector<std::uint32_t> pixels;
    bool copy(Image image) {
        if(!image || image.rect.x || image.rect.y || image.rect.w<=0 || image.rect.h<=0 || image.stride<image.rect.w)return false;
        width=image.rect.w;height=image.rect.h;
        if(static_cast<std::size_t>(width)>pixels.max_size()/height)return false;
        pixels.resize(std::size_t(width)*height);
        for(int y=0;y<height;++y)std::copy_n(image.pixels+y*image.stride,width,pixels.data()+std::size_t(y)*width);
        return true;
    }
    Image image()const{return {pixels.data(),width,{0,0,width,height}};}
    void mask(Rect r) {
        for(int y=r.y;y<r.y+r.h;++y)std::fill_n(pixels.data()+std::size_t(y)*width+r.x,r.w,0xff000000u);
    }
};
void rememberNumber(std::set<unsigned>& used,const fs::path& path) {
    auto name=path.stem().wstring();
    if(name.empty())return;
    unsigned value=0;
    for(wchar_t c:name) {
        if(c<L'0'||c>L'9'||value>(UINT_MAX-(c-L'0'))/10u)return;
        value=value*10u+(c-L'0');
    }
    used.insert(value);
}
fs::path templateName(const fs::path& folder) {
    std::set<unsigned> used;
    std::error_code ec;
    for(fs::directory_iterator it(folder,ec),end;it!=end && !ec;it.increment(ec)) {
        const auto file=it->path();auto ext=file.extension().wstring();
        std::transform(ext.begin(),ext.end(),ext.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});
        if(ext==L".png"||ext==L".jpg"||ext==L".jpeg"||ext==L".bmp"||ext==L".webp")rememberNumber(used,file);
    }
    if(ec)return {};
    std::ifstream json(folder/L"coco_annotations.json",std::ios::binary);
    if(json) {
        auto data=files::fromUtf8(std::string(std::istreambuf_iterator<char>(json),{}));
        if(!data.empty() && data[0]==0xfeff)data.erase(0,1);
        daily::json::Value value;
        if(daily::json::parse(data,value))if(const auto* images=value.at(L"images")) {
            for(const auto& item:images->values)if(const auto* file=item.at(L"file_name"))
                if(file->type==daily::json::Value::Type::string)rememberNumber(used,file->scalar);
        }
    }
    unsigned n=0;while(used.count(n)) {if(n==UINT_MAX)return {};++n;}
    return folder/(std::to_wstring(n)+L".png");
}
std::wstring screenshotStem() {
    SYSTEMTIME t{};GetLocalTime(&t);wchar_t b[80]{};
    std::swprintf(b,std::size(b),L"%04u-%02u-%02u_%02u-%02u-%02u-%03u_ocr",t.wYear,t.wMonth,t.wDay,
                  t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
    return b;
}
struct Staging {
    fs::path directory;
    ~Staging() {
        if(directory.empty())return;
        std::error_code ec;
        // Only remove the files produced in this single newly created job directory.
        for(fs::directory_iterator it(directory,ec),end;!ec && it!=end;it.increment(ec))
            if(it->is_regular_file(ec))fs::remove(it->path(),ec);
        fs::remove(directory,ec);
    }
    bool create(const fs::path& folder) {
        std::error_code ec;fs::create_directories(folder,ec);
        auto id=files::uniqueId();if(ec || id.empty())return false;
        auto path=folder/(".pending-"+id);
        if(!fs::create_directory(path,ec) || ec)return false;
        directory=std::move(path);return true;
    }
};
std::wstring oneLine(std::wstring name) {
    for(auto& c:name)if(c<L' ' || c==0x2028 || c==0x2029)c=L' ';
    return name;
}
std::string textReport(const std::vector<OcrLine>& lines) {
    std::wstring report;
    for(const auto& line:lines) {
        const auto name=oneLine(line.text);const auto r=line.box;
        const int percent=static_cast<int>(std::nearbyint(line.confidence*100));
        char real[48]{};auto formatted=std::to_chars(real,real+sizeof(real),line.confidence);
        if(formatted.ec!=std::errc{})continue;
        report+=name+L", Box(name='"+name+L"', x="+std::to_wstring(r.x)+L", y="+std::to_wstring(r.y)+
                L", width="+std::to_wstring(r.w)+L", height="+std::to_wstring(r.h)+
                L", confidence="+std::to_wstring(percent)+L"), "+std::wstring(real,formatted.ptr)+L"\n";
    }
    return files::utf8(report);
}
bool disclosedIdentifier(std::wstring_view text) {
    // Extra account fields can appear outside the normal login-panel geometry.
    // Narrow this check to explicit identifiers rather than general numeric game stats.
    std::wstring compact;
    for(wchar_t c:text)if(!std::iswspace(c))compact+=static_cast<wchar_t>(std::towlower(c));
    const auto at=compact.find(L'@');
    if(at!=compact.npos && at>0 && compact.find(L'.',at+2)!=compact.npos)return true;
    const auto uid=compact.find(L"uid");
    return uid!=compact.npos && std::count_if(compact.begin()+static_cast<std::ptrdiff_t>(uid+3),compact.end(),
        [](wchar_t c){return c>=L'0' && c<=L'9';})>=4;
}
const wchar_t* failure(device::FreshResult status) {
    switch(status) {
    case device::FreshResult::cancelled:return L"已取消";
    case device::FreshResult::missingTarget:return L"未找到已选游戏窗口";
    case device::FreshResult::focusLost:return L"游戏失去焦点，已取消此次操作";
    case device::FreshResult::noFrame:return L"当前未取得新的完整游戏画面";
    default:return L"无法读取游戏窗口画面";
    }
}
} // namespace

struct ManualAnalysis::Job {
    ManualAction action{};
    CollectionLanguage language{};
    AnalysisSource source;
    fs::path root;
    std::atomic<bool> stop{};
    std::atomic<bool> finished{};
    mutable std::mutex mutex;
    AnalysisResult result;
    void update(AnalysisState state,const wchar_t* text) {
        std::lock_guard<std::mutex> guard(mutex);
        if(!stop) {result.state=state;result.message=text;}
    }
    void run() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        try {
            Captured frame;
            const auto read=source.capture(stop,[&](const Image& snapshot){return frame.copy(snapshot);});
            if(read!=device::FreshResult::complete || !frame.width) {
                update(read==device::FreshResult::cancelled?AnalysisState::cancelled:AnalysisState::failed,failure(read));return;
            }
            if(stop || !source.foreground()){update(AnalysisState::failed,failure(device::FreshResult::focusLost));return;}
            const auto masks=screenshotPrivacyMasks(frame.width,frame.height,source.maskLogin(frame.image()));
            for(auto r:masks)frame.mask(r);
            std::vector<OcrLine> lines;
            std::vector<ScreenshotBox> boxes;
            if(action==ManualAction::fullOcr) {
                update(AnalysisState::recognizing,L"正在识别游戏画面");
                GameOcr engine;
                for(;;) {
                    if(stop || !source.foreground()){engine.cancel();update(AnalysisState::failed,failure(device::FreshResult::focusLost));return;}
                    auto seen=engine.read(frame.image(),language,1.);
                    if(seen.status==OcrStatus::unavailable){update(AnalysisState::failed,L"无法加载本地 OCR 或完成识别");return;}
                    if(seen.status==OcrStatus::pending){std::this_thread::sleep_for(std::chrono::milliseconds(15));continue;}
                    for(auto& line:seen.lines) {
                        const auto r=line.box;
                        if(r.x<0||r.y<0||r.w<=0||r.h<=0||r.x>frame.width-r.w||r.y>frame.height-r.h||
                           !std::isfinite(line.confidence) || line.text.empty())continue;
                        if(std::any_of(masks.begin(),masks.end(),[r](Rect m){return overlaps(m,r);})) {frame.mask(r);continue;}
                        if(disclosedIdentifier(line.text)){frame.mask(r);continue;}
                        boxes.push_back({r,"ocr",line.confidence});
                        lines.push_back(std::move(line));
                    }
                    break;
                }
            }
            if(stop || !source.foreground()){update(AnalysisState::failed,failure(device::FreshResult::focusLost));return;}
            update(AnalysisState::saving,L"正在保存");
            const auto folder=root/(action==ManualAction::templateShot?L"ok_templates":L"screenshots");
            Staging stage;
            if(!stage.create(folder)){update(AnalysisState::failed,L"无法创建本地输出目录");return;}
            std::wstring stem=screenshotStem();
            if(action==ManualAction::fullOcr) {
                std::error_code ec;auto original=stem;
                for(unsigned n=2;fs::exists(folder/(stem+L"_original.png"),ec) || fs::exists(folder/(stem+L"_boxes.json"),ec);++n)stem=original+L"_"+std::to_wstring(n);
            }
            const auto imageName=action==ManualAction::templateShot?fs::path(L"frame.png"):fs::path(stem+L"_original.png");
            const auto png=stage.directory/imageName;
            if(!saveGamePng(png,frame.image(),false,boxes)){update(AnalysisState::failed,L"无法写入截图");return;}
            if(action==ManualAction::fullOcr && !files::write(stage.directory/L"ocr_result.txt",textReport(lines),false)) {
                update(AnalysisState::failed,L"无法写入 OCR 文本");return;
            }
            std::lock_guard<std::mutex> guard(mutex);
            if(stop)return;
            if(!source.foreground()){result.state=AnalysisState::failed;result.message=failure(device::FreshResult::focusLost);return;}
            fs::path installed;
            if(action==ManualAction::templateShot) {
                for(;;) {
                    auto candidate=templateName(folder);
                    if(candidate.empty())break;
                    if(MoveFileExW(png.c_str(),candidate.c_str(),MOVEFILE_WRITE_THROUGH)){installed=candidate;break;}
                    const auto err=GetLastError();if(err!=ERROR_ALREADY_EXISTS && err!=ERROR_FILE_EXISTS)break;
                }
            } else {
                auto candidate=folder/imageName;
                if(MoveFileExW(png.c_str(),candidate.c_str(),MOVEFILE_WRITE_THROUGH))installed=candidate;
            }
            if(installed.empty()){result.state=AnalysisState::failed;result.message=L"无法发布截图文件";return;}
            if(action==ManualAction::fullOcr) {
                auto metaName=stem+L"_boxes.json";
                bool movedMeta=!boxes.empty() && MoveFileExW((stage.directory/metaName).c_str(),(folder/metaName).c_str(),MOVEFILE_WRITE_THROUGH);
                if((!boxes.empty() && !movedMeta) || !MoveFileExW((stage.directory/L"ocr_result.txt").c_str(),(folder/L"ocr_result.txt").c_str(),
                                                                  MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
                    DeleteFileW(installed.c_str());
                    if(movedMeta)DeleteFileW((folder/metaName).c_str());
                    result.state=AnalysisState::failed;result.message=L"无法发布 OCR 结果";return;
                }
                result.report=folder/L"ocr_result.txt";
            }
            result.state=AnalysisState::done;result.image=installed;result.folder=folder;result.recognized=lines.size();
            result.message=action==ManualAction::templateShot ? L"模板截图已保存" :
                L"全帧 OCR 与截图已保存，共 "+std::to_wstring(lines.size())+L" 段文字";
        } catch(const std::exception&) {update(AnalysisState::failed,L"无法完成诊断操作");}
    }
};

ManualAnalysis::ManualAnalysis()=default;
ManualAnalysis::~ManualAnalysis() {cancel();if(worker_.joinable())worker_.join();}
AnalysisResult ManualAnalysis::result()const {
    if(!job_)return {};
    std::lock_guard<std::mutex> guard(job_->mutex);return job_->result;
}
bool ManualAnalysis::pending()const {return active(result().state);}
void ManualAnalysis::cancel() {
    if(!job_)return;
    std::lock_guard<std::mutex> guard(job_->mutex);
    if(active(job_->result.state)){job_->stop=true;job_->result.state=AnalysisState::cancelled;job_->result.message=L"已取消";}
}
bool ManualAnalysis::allowed(ManualAction action,bool busy,bool paused,CollectionLanguage language) {
    if(pending())return false;
    if(worker_.joinable() && !job_->finished && result().state==AnalysisState::cancelled)return false;
    if(worker_.joinable())worker_.join();
    job_=std::make_shared<Job>();
    if(action==ManualAction::fullOcr && (busy || paused)) {
        job_->update(AnalysisState::failed,busy?L"已有任务控制程序，暂时无法运行全帧 OCR":L"请先继续程序，再运行全帧 OCR");return false;
    }
    if(action==ManualAction::fullOcr && !collection::missingTextPacks(language,false).empty()) {
        job_->update(AnalysisState::failed,L"请先安装文字检测引擎和当前语言的识别模型。");return false;
    }
    return true;
}
bool ManualAnalysis::start(ManualAction action,AnalysisSource source,CollectionLanguage language,fs::path root) {
    if(!source.capture || !source.foreground || !source.maskLogin){job_->update(AnalysisState::failed,L"无有效的截图来源");return false;}
    if(root.empty())root=files::dataRoot();
    if(root.empty()){job_->update(AnalysisState::failed,L"无法定位本地数据目录");return false;}
    job_->root=std::move(root);job_->source=std::move(source);job_->language=language;job_->action=action;
    job_->update(AnalysisState::capturing,L"正在取得新的游戏画面");
    try {worker_=std::thread([job=job_]{job->run();job->finished=true;});}
    catch(const std::exception&){job_->update(AnalysisState::failed,L"无法启动截图作业");return false;}
    return true;
}
bool ManualAnalysis::begin(ManualAction action,AnalysisSource source,CollectionLanguage language,bool busy,bool paused,fs::path root) {
    return allowed(action,busy,paused,language) && start(action,std::move(source),language,std::move(root));
}
bool ManualAnalysis::begin(ManualAction action,HWND preferred,const std::wstring& gamePath,device::CaptureMode mode,
                           CollectionLanguage language,bool busy,bool paused,fs::path root) {
    if(!allowed(action,busy,paused,language))return false;
    auto selected=device::selectCapture(preferred,gamePath,mode);
    if(!selected){job_->update(AnalysisState::failed,L"请先连接游戏窗口");return false;}
    AnalysisSource source;
    source.capture=[selected](const auto& stop,const auto& callback){return device::captureFresh(selected,stop,callback);};
    source.foreground=[selected]{return device::stillForeground(selected);};
    source.maskLogin=[](const Image& image){return device::maskLoginPanel(image);};
    return start(action,std::move(source),language,std::move(root));
}
bool openAnalysisFolder(HWND owner,const AnalysisResult& r) {
    if(r.state!=AnalysisState::done || r.folder.empty())return false;
    std::error_code ec;if(!fs::is_directory(r.folder,ec))return false;
    HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!shell)return false;
    using Open=HINSTANCE(WINAPI*)(HWND,LPCWSTR,LPCWSTR,LPCWSTR,LPCWSTR,int);
    auto run=reinterpret_cast<Open>(reinterpret_cast<void*>(GetProcAddress(shell,"ShellExecuteW")));
    const bool ok=run && reinterpret_cast<INT_PTR>(run(owner,L"open",r.folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
    FreeLibrary(shell);return ok;
}
} // namespace lite::diagnostics
