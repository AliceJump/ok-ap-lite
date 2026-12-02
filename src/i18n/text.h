#pragma once
#include <cwchar>
#include <initializer_list>
#include <string>
#include <string_view>

namespace lite::i18n {
// Presenters remain usable without a catalog, including isolated native UI tests.
using Lookup = const wchar_t* (*)(const wchar_t*);
inline Lookup lookup{};
inline unsigned generation{};
using Compose = std::wstring (*)(std::wstring_view);
inline Compose compose{};
inline const wchar_t* tr(const wchar_t* source) {
    return source && lookup ? lookup(source) : source;
}
// Fixed labels use the catalog's stable pointer. Construct a string only for a composed status.
inline std::wstring display(std::wstring_view source) {
    return compose ? compose(source) : std::wstring(source);
}
inline std::wstring format(const wchar_t* source,std::initializer_list<std::wstring_view> arguments) {
    const std::wstring_view pattern=tr(source);
    std::wstring result;
    for(std::size_t i=0;i<pattern.size();++i) {
        if(i+2<pattern.size() && pattern[i]==L'{' && pattern[i+1]>=L'0' && pattern[i+1]<=L'9' && pattern[i+2]==L'}') {
            const auto index=static_cast<std::size_t>(pattern[i+1]-L'0');
            if(index<arguments.size()){result+=arguments.begin()[index];i+=2;continue;}
        }
        result+=pattern[i];
    }
    return result;
}
class Label {
public:
    explicit Label(const wchar_t* source,bool literal=false) : direct_(literal?source:tr(source)) {
        if(!literal && source && direct_==source && compose &&
           (std::wcschr(source,L'\n') || std::wcschr(source,L'：') || std::wcsstr(source,L" · ")))
            combined_=compose(source);
    }
    const wchar_t* get() const {return combined_.empty()?direct_:combined_.c_str();}
private:
    const wchar_t* direct_;
    std::wstring combined_;
};
// 0 Simplified Chinese, 1 Windows UI language, 2 Traditional Chinese, 3 English,
// 4 Japanese, 5 Korean, 6 Spanish. Select on the UI thread before creating the controls.
bool selectLanguage(int preference);
void reloadLanguage(int preference);
} // namespace lite::i18n
