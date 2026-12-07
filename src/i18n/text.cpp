#include "text.h"
#include "locale.h"
#include "../components/catalog_internal.h"
#include "../components/verified_file.h"
#include "../local_files.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace lite::i18n {
namespace {
using Table = std::map<std::wstring,std::wstring,std::less<>>;
std::array<std::unique_ptr<Table>,7> loaded;
const Table* active{};
const wchar_t* find(const wchar_t* source) {
    const auto hit=active->find(source);
    return hit==active->end() ? source : hit->second.c_str();
}
struct Change {
    const Table* previous;
    const Table* next;
    std::wstring label(std::wstring_view current) const {
        auto key=current;
        if(previous) {
            const auto found=std::find_if(previous->begin(),previous->end(),
                                          [&](const auto& item){return item.second==current;});
            if(found!=previous->end()) key=found->first;
        }
        if(next)if(const auto hit=next->find(key);hit!=next->end())return hit->second;
        return std::wstring(key);
    }
};
void reword(HWND w,const Change& change) {
    const int size=GetWindowTextLengthW(w);
    if(size<=0 || size>8192)return;
    std::wstring before(static_cast<std::size_t>(size)+1,L'\0');
    const auto n=GetWindowTextW(w,before.data(),size+1);
    if(!n)return;
    before.resize(n);
    const auto split=before.find(L" · ");
    const auto after=split==before.npos ? change.label(before) :
        change.label(std::wstring_view(before).substr(0,split))+L" · "+change.label(std::wstring_view(before).substr(split+3));
    if(after!=before)SetWindowTextW(w,after.c_str());
}
void rewordChoices(HWND w,const Change& change) {
    const auto count=SendMessageW(w,CB_GETCOUNT,0,0);
    if(count<=0 || count>256)return;
    std::vector<std::wstring> choices;
    std::vector<LRESULT> data;
    bool changed=false;
    for(LRESULT i=0;i<count;++i) {
        const auto n=SendMessageW(w,CB_GETLBTEXTLEN,i,0);
        if(n<0 || n>4096)return;
        std::wstring current(static_cast<std::size_t>(n)+1,L'\0');
        if(SendMessageW(w,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(current.data()))==CB_ERR)return;
        current.resize(n);
        choices.push_back(change.label(current));
        data.push_back(SendMessageW(w,CB_GETITEMDATA,i,0));
        changed|=choices.back()!=current;
    }
    if(!changed)return;
    const auto selected=SendMessageW(w,CB_GETCURSEL,0,0);
    SendMessageW(w,WM_SETREDRAW,FALSE,0);
    SendMessageW(w,CB_RESETCONTENT,0,0);
    for(std::size_t i=0;i<choices.size();++i) {
        const auto j=SendMessageW(w,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(choices[i].c_str()));
        if(j>=0)SendMessageW(w,CB_SETITEMDATA,j,data[i]);
    }
    SendMessageW(w,CB_SETCURSEL,selected,0);
    SendMessageW(w,WM_SETREDRAW,TRUE,0);
    InvalidateRect(w,nullptr,TRUE);
}
BOOL CALLBACK translateForm(HWND w,LPARAM param) {
    wchar_t type[64]{};
    GetClassNameW(w,type,64);
    const bool accounts=!wcscmp(type,L"OkApAccountManager");
    const bool templates=!wcscmp(type,L"OkApTemplateEditor");
    const bool routes=!wcscmp(type,L"OkApRouteManager");
    if(!accounts && !templates && !routes && wcscmp(type,L"OkApCharacterLibrary") && wcscmp(type,L"OkApScheduleManager") &&
       wcscmp(type,L"OkApComponents"))return TRUE;
    const auto& change=*reinterpret_cast<const Change*>(param);
    reword(w,change);
    for(HWND child=GetWindow(w,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
        GetClassNameW(child,type,64);
        if(!_wcsicmp(type,L"STATIC") || !_wcsicmp(type,L"BUTTON")) reword(child,change);
        // The template picker contains filenames and the account/route pickers contain user data.
        // Static type selectors in OkApRouteManager (IDs 2011 and 2022) still translate cleanly.
        else if(!templates && !_wcsicmp(type,L"COMBOBOX") && (!accounts || GetDlgCtrlID(child)!=905) &&
                (!routes || GetDlgCtrlID(child)==2011 || GetDlgCtrlID(child)==2022))
            rewordChoices(child,change);
    }
    SendMessageW(w,WM_SIZE,0,0);
    RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    return TRUE;
}
bool read(int lang,Table& table) {
    constexpr const wchar_t* names[]{L"",L"",L"zh-TW.bin",L"en.bin",L"ja.bin",L"ko.bin",L"es.bin"};
    const std::filesystem::path relative=names[lang];
    const auto id=components::PackId::uiLocales;
    components::Lease lease;
    if(!lease.acquire(id))return false;
    const auto* description=components::description(id);
    if(!description)return false;
    const auto member=std::find_if(description->members.begin(),description->members.end(),
                                   [&](const auto& item){return item.path==relative;});
    if(member==description->members.end() || member->bytes<12 || member->bytes>2*1024*1024)return false;
    const auto path=components::installedFile(id,relative);
    if(path.empty())return false;
    HANDLE file=components::openVerifiedFile(path,member->bytes,member->sha256);
    if(file==INVALID_HANDLE_VALUE)return false;
    std::vector<unsigned char> bytes(static_cast<std::size_t>(member->bytes));
    DWORD count{};
    const bool ok=ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr)!=FALSE;
    CloseHandle(file);
    if(!ok || count!=bytes.size() || std::memcmp(bytes.data(),"OKLNG1\0",8))return false;
    std::uint32_t entries{};
    std::memcpy(&entries,bytes.data()+8,sizeof(entries));
    if(!entries || entries>8192)return false;
    std::size_t pos=12;
    auto field=[&](std::wstring& out){
        if(bytes.size()-pos<2)return false;
        const std::size_t n=bytes[pos]|(unsigned(bytes[pos+1])<<8);
        pos+=2;
        if(!n || n>bytes.size()-pos)return false;
        out=files::fromUtf8({reinterpret_cast<const char*>(bytes.data()+pos),n});
        pos+=n;
        return !out.empty() && out.find(L'\0')==out.npos;
    };
    for(std::uint32_t i=0;i<entries;++i) {
        std::wstring key,value;
        if(!field(key) || !field(value) || !table.emplace(std::move(key),std::move(value)).second)return false;
    }
    return pos==bytes.size();
}
}
static std::wstring composedText(std::wstring_view source);
bool selectLanguage(int preference) {
    const auto lang=resolvedLanguage(preference);
    const auto* previous=active;
    auto select=[&](const Table* next){
        active=next;lookup=next?find:nullptr;compose=next?composedText:nullptr;
        if(previous!=next) {
            ++generation;
            const Change change{previous,next};
            EnumThreadWindows(GetCurrentThreadId(),translateForm,reinterpret_cast<LPARAM>(&change));
        }
    };
    if(!lang || !components::installed(components::PackId::uiLocales)){
        select(nullptr);return !lang;
    }
    if(!loaded[lang]){
        auto next=std::make_unique<Table>();
        if(!read(lang,*next)) { select(nullptr);return false; }
        loaded[lang]=std::move(next);
    }
    select(loaded[lang].get());
    return true;
}
void reloadLanguage(int preference) {
    selectLanguage(0);
    for(auto& table:loaded)table.reset();
    selectLanguage(preference);
}
static std::wstring composedText(std::wstring_view source) {
    if(!active || source.empty())return std::wstring(source);
    if(const auto it=active->find(source);it!=active->end())return it->second;
    // Status text and tooltips concatenate independent UI phrases. Account names,
    // paths and other unrecognized data must survive verbatim.
    std::wstring result;
    std::size_t pos=0;
    while(pos<source.size()) {
        const auto end=source.find(L'\n',pos);
        const auto line=source.substr(pos,end==source.npos?source.size()-pos:end-pos);
        auto part=[&](std::wstring_view value){
            if(const auto it=active->find(value);it!=active->end())result+=it->second;
            else result+=value;
        };
        std::size_t start=0;
        while(start<line.size()) {
            const auto dot=line.find(L" · ",start), colon=line.find(L'：',start);
            const auto split=std::min(dot,colon);
            if(split==line.npos){part(line.substr(start));break;}
            part(line.substr(start,split-start));
            result+=L" · ";
            start=split+(split==dot?3:1);
        }
        if(end==source.npos)break;
        result+=L'\n';pos=end+1;
    }
    return result;
}
} // namespace lite::i18n
