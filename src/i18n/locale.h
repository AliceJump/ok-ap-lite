#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lite::i18n {
inline int resolvedLanguage(int preference) {
    if(preference!=1) return preference>=2 && preference<=6 ? preference : 0;
    const auto language=GetUserDefaultUILanguage();
    switch(PRIMARYLANGID(language)) {
        case LANG_CHINESE:
            return SUBLANGID(language)==SUBLANG_CHINESE_TRADITIONAL ||
                   SUBLANGID(language)==SUBLANG_CHINESE_HONGKONG ||
                   SUBLANGID(language)==SUBLANG_CHINESE_MACAU ? 2 : 0;
        case LANG_ENGLISH: return 3;
        case LANG_JAPANESE: return 4;
        case LANG_KOREAN: return 5;
        case LANG_SPANISH: return 6;
        default: return 0;
    }
}
inline bool needsCatalog(int preference) { return resolvedLanguage(preference)!=0; }
} // namespace lite::i18n
