#include "ocr_fix.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <cwctype>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace lite::ocrfix {
namespace {
#include "ocr_fix.inc"
using Pairs=std::map<std::wstring,std::wstring>;
using Table=std::map<char32_t,std::vector<char32_t>>;
using W=std::wstring_view;
namespace fs=std::filesystem;

std::wstring fromUtf8(std::string_view bytes) {
    if(bytes.size()>=3 && bytes.substr(0,3)=="\xef\xbb\xbf")bytes.remove_prefix(3);
    if(bytes.empty() || bytes.size()>INT_MAX)return {};
    const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),static_cast<int>(bytes.size()),nullptr,0);
    if(!n)return {};
    std::wstring result(n,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),static_cast<int>(bytes.size()),result.data(),n);
    return result;
}
W strip(W s) {
    while(!s.empty() && (std::iswspace(s.front()) || s.front()==0xfeff))s.remove_prefix(1);
    while(!s.empty() && (std::iswspace(s.back()) || s.back()==0xfeff))s.remove_suffix(1);
    return s;
}

// Only object string values are corrections. Arrays and other JSON5 scalar
// values are parsed but ignored, exactly like the upstream recursive merge.
class FixObject {
public:
    explicit FixObject(W source):s(source) {}
    bool read(Pairs& out) {return object(&out,0) && white() && i==s.size();}
private:
    W s;std::size_t i{};
    bool white() {
        for(;;) {
            while(i<s.size() && (std::iswspace(s[i]) || s[i]==0xfeff))++i;
            if(i+1>=s.size() || s[i]!=L'/')return true;
            if(s[i+1]==L'/') {
                i+=2;while(i<s.size() && s[i]!=L'\n' && s[i]!=L'\r' && s[i]!=0x2028 && s[i]!=0x2029)++i;
            } else if(s[i+1]==L'*') {
                const auto end=s.find(L"*/",i+2);if(end==W::npos)return false;i=end+2;
            } else return true;
        }
    }
    bool take(wchar_t c) {if(!white() || i==s.size() || s[i]!=c)return false;++i;return true;}
    bool hex(unsigned n,wchar_t& result) {
        if(i+n>s.size())return false;
        unsigned code=0;
        for(unsigned count=0;count<n;++count) {
            const auto c=s[i++];
            if(c>=L'0' && c<=L'9')code=code*16+c-L'0';
            else if(c>=L'a' && c<=L'f')code=code*16+c-L'a'+10;
            else if(c>=L'A' && c<=L'F')code=code*16+c-L'A'+10;
            else return false;
        }
        result=static_cast<wchar_t>(code);return true;
    }
    bool string(std::wstring& out) {
        if(!white() || i==s.size() || (s[i]!=L'\'' && s[i]!=L'"'))return false;
        const wchar_t quote=s[i++];
        while(i<s.size()) {
            wchar_t c=s[i++];
            if(c==quote)return true;
            if(c==L'\n' || c==L'\r')return false;
            if(c!=L'\\'){out+=c;continue;}
            if(i==s.size())return false;
            c=s[i++];
            switch(c) {
            case L'u':if(!hex(4,c))return false;break;
            case L'x':if(!hex(2,c))return false;break;
            case L'b':c=L'\b';break;case L'f':c=L'\f';break;case L'n':c=L'\n';break;
            case L'r':c=L'\r';break;case L't':c=L'\t';break;case L'v':c=L'\v';break;
            case L'0':if(i<s.size() && iswdigit(s[i]))return false;c=0;break;
            case L'\r':if(i<s.size() && s[i]==L'\n')++i;continue;
            case L'\n':case 0x2028:case 0x2029:continue;
            default:if(c>=L'1' && c<=L'9')return false;break;
            }
            out+=c;
        }
        return false;
    }
    bool key(std::wstring& out) {
        if(!white() || i==s.size())return false;
        if(s[i]==L'\'' || s[i]==L'"')return string(out);
        while(i<s.size()) {
            wchar_t c=s[i];
            if(c==L'\\' && i+1<s.size() && s[i+1]==L'u') {
                i+=2;if(!hex(4,c))return false;out+=c;continue;
            }
            if(!(std::iswalnum(c)||c==L'_'||c==L'$'||c>=128) || std::iswspace(c))break;
            if(out.empty() && c>=L'0' && c<=L'9')return false;
            out+=c;++i;
        }
        return !out.empty();
    }
    bool value(Pairs* out,const std::wstring& k,unsigned depth) {
        if(depth>256 || !white() || i==s.size())return false;
        if(s[i]==L'{')return object(out,depth);
        if(s[i]==L'[') {
            ++i;if(take(L']'))return true;
            for(;;) {
                if(!value(nullptr,L"",depth+1))return false;
                if(take(L']'))return true;
                if(!take(L','))return false;
                if(take(L']'))return true;
            }
        }
        if(s[i]==L'\'' || s[i]==L'"') {
            std::wstring v;if(!string(v))return false;
            if(out && !strip(k).empty() && !strip(v).empty())(*out)[std::wstring(strip(k))]=std::wstring(strip(v));
            return true;
        }
        auto start=i;
        while(i<s.size() && !std::iswspace(s[i]) && W(L",]}/").find(s[i])==W::npos)++i;
        if(i==start)return false;
        std::wstring token(s.substr(start,i-start));
        if(token==L"null"||token==L"true"||token==L"false"||token==L"NaN"||token==L"Infinity"||
           token==L"+Infinity"||token==L"-Infinity")return true;
        wchar_t* end{};std::wcstod(token.c_str(),&end);return end!=token.c_str() && !*end;
    }
    bool object(Pairs* out,unsigned depth) {
        if(depth>256 || !take(L'{'))return false;
        if(take(L'}'))return true;
        for(;;) {
            std::wstring k;
            if(!key(k)||!take(L':')||!value(out,k,depth+1))return false;
            if(take(L'}'))return true;
            if(!take(L','))return false;
            if(take(L'}'))return true;
        }
    }
};

void merge(std::string_view input,Pairs& pairs) {
    Pairs file;
    auto unicode=fromUtf8(input);
    if(!FixObject(unicode).read(file))return; // ignore an invalid file as a unit
    for(auto& pair:file)pairs.insert_or_assign(pair.first,std::move(pair.second));
}
std::u32string points(W s) {
    std::u32string result;
    for(std::size_t i=0;i<s.size();++i) {
        char32_t ch=s[i];
        if(ch>=0xd800 && ch<=0xdbff && i+1<s.size() && s[i+1]>=0xdc00 && s[i+1]<=0xdfff)
            ch=0x10000+((ch-0xd800)<<10)+(s[++i]-0xdc00);
        result+=ch;
    }
    return result;
}
void append(std::wstring& out,char32_t cp) {
    if(cp>0xffff) {
        cp-=0x10000;out+=static_cast<wchar_t>(0xd800+(cp>>10));out+=static_cast<wchar_t>(0xdc00+(cp&1023));
    } else out+=static_cast<wchar_t>(cp);
}
fs::path executableFolder() {
    std::vector<wchar_t> name(512);
    for(;;) {
        const auto n=GetModuleFileNameW(nullptr,name.data(),static_cast<DWORD>(name.size()));
        if(!n)return {};
        if(n<name.size())return fs::path(name.begin(),name.begin()+n).parent_path();
        name.resize(name.size()*2);
    }
}
std::shared_ptr<const Table> load(fs::path dir) {
    std::error_code error;
    bool sidecar=!dir.empty();
    if(!sidecar) {
        auto sibling=executableFolder()/L"assets"/L"ocr_fix";
        auto cwd=fs::current_path(error)/L"assets"/L"ocr_fix";error.clear();
        if(fs::is_directory(sibling,error)){dir=std::move(sibling);sidecar=true;}
        else if(fs::is_directory(cwd,error)){dir=std::move(cwd);sidecar=true;}
    }
    Pairs pairs;
    if(sidecar) {
        std::vector<fs::path> files;
        for(fs::directory_iterator it(dir,error),end;!error && it!=end;it.increment(error)) {
            const auto name=it->path();auto ext=name.extension().wstring();
            for(auto& c:ext)c=std::towlower(c);
            if((ext==L".json" || ext==L".json5") && it->is_regular_file(error))files.push_back(name);
        }
        std::sort(files.begin(),files.end());
        for(const auto& file:files) {
            std::ifstream f(file,std::ios::binary);
            if(f)merge(std::string(std::istreambuf_iterator<char>(f),{}),pairs);
        }
    } else for(auto source:bundledFixes)merge(source,pairs);
    auto table=std::make_shared<Table>();
    for(const auto& pair:pairs) {
        const auto wrong=points(pair.first),correct=points(pair.second);
        if(wrong.size()!=correct.size())continue;
        for(std::size_t i=0;i<wrong.size();++i)if(wrong[i]!=correct[i])(*table)[correct[i]].push_back(wrong[i]);
    }
    for(auto& entry:*table) {
        auto& a=entry.second;std::sort(a.begin(),a.end());a.erase(std::unique(a.begin(),a.end()),a.end());
    }
    return table;
}
std::shared_ptr<const Table>& global() {static auto rules=load({});return rules;}
bool meta(char32_t c) {return std::u32string_view(U".^$*+?{}()[]\\|").find(c)!=std::u32string_view::npos;}
} // namespace

void reload(const fs::path& dir) {std::atomic_store(&global(),load(dir));}

bool literal(W expected,W recognized) {
    if(expected==recognized)return true;
    auto rules=std::atomic_load(&global());
    if(rules->empty())return false;
    const auto target=points(expected),seen=points(recognized);
    if(target.size()!=seen.size())return false;
    // Original spelling first, followed by sorted alternatives. Compute the
    // index in itertools.product directly: upstream keeps its first 32 items.
    std::size_t rank=0;
    for(std::size_t i=0;i<target.size();++i) {
        auto it=rules->find(target[i]);
        if(it==rules->end()){if(target[i]!=seen[i])return false;continue;}
        const auto& choices=it->second;
        if(rank>31/(choices.size()+1))return false;
        rank*=choices.size()+1;
        if(target[i]!=seen[i]) {
            auto alt=std::lower_bound(choices.begin(),choices.end(),seen[i]);
            if(alt==choices.end() || *alt!=seen[i])return false;
            rank+=1+static_cast<std::size_t>(alt-choices.begin());
            if(rank>=32)return false;
        }
    }
    return true;
}
std::wstring regex(W pattern) {
    auto rules=std::atomic_load(&global());auto raw=points(pattern);std::wstring out;
    for(std::size_t i=0;i<raw.size();) {
        const auto c=raw[i++];
        if(c==U'\\' && i<raw.size()){append(out,c);append(out,raw[i++]);continue;}
        if(c==U'[') {
            std::size_t end=i;
            while(end<raw.size() && raw[end]!=U']') {
                if(raw[end]==U'\\' && end+1<raw.size())++end;
                ++end;
            }
            append(out,c);
            if(end==raw.size())continue;
            while(i<end) {
                auto ch=raw[i++];append(out,ch);
                if(ch==U'\\' && i<end){append(out,raw[i++]);continue;}
                auto a=rules->find(ch);
                if(a!=rules->end())for(auto alt:a->second)if(!meta(alt)&&alt!=U'-')append(out,alt);
            }
            append(out,raw[i++]);continue;
        }
        auto a=rules->find(c);
        if(meta(c) || a==rules->end()){append(out,c);continue;}
        std::wstring alternatives;
        for(auto alt:a->second)if(!meta(alt)&&alt!=U'-')append(alternatives,alt);
        if(alternatives.empty())append(out,c);
        else{out+=L'[';out+=alternatives;append(out,c);out+=L']';}
    }
    return out;
}
} // namespace lite::ocrfix
