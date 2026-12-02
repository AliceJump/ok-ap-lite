#include "features.h"
#include "../i18n/locale.h"
#include "../collection/requirements.h"
namespace lite::components {
namespace {
Mask runtime() { return package(PackId::runtime) ? bit(PackId::runtime) : 0u; }
Mask ocr(CollectionLanguage lang,bool regex) {
    return bit(PackId::ocrCore) | bit(lang==CollectionLanguage::koKR ? PackId::ocrKo : PackId::ocrMain) |
           (regex ? bit(PackId::ocrRegex) : 0);
}
}
Mask installedMask() {
    Mask result=0;
    for(const auto& p:catalog()) if(installed(p.id)) result|=bit(p.id);
    return result;
}
std::vector<PackId> asList(Mask mask) {
    std::vector<PackId> out;
    for(auto id:{PackId::runtime,PackId::vision,PackId::ocrCore,PackId::ocrMain,PackId::ocrKo,PackId::ocrRegex,PackId::uiLocales})
        if(mask&bit(id))out.push_back(id);
    return out;
}
Mask forTask(int id,const TaskOptions& o,CollectionLanguage language) {
    if(id==kCombatId) return runtime();
    if(id==kPickupId && collection::nameProtectionRequested(o.collection))return runtime()|ocr(language,true);
    if(id!=kMinigameId)return 0;
    const auto& m=o.minigames;
    return (m.jenga || m.rhythm || m.treasure ? runtime() : 0) | (m.jenga ? bit(PackId::vision) : 0);
}
Mask forJob(int job,const TaskOptions& o,CollectionLanguage lang) {
    Mask mask=runtime();
    // Frame navigation and the daily/shop indicators live in the vision pack.
    if(job<=4 || job==8)mask|=bit(PackId::vision);
    if(job==3 || (job==1 && (o.daily.multi || o.daily.commission)) ||
       (job==6 && o.debug.method!=diagnostics::Method::post && o.debug.method!=diagnostics::Method::foregroundPost))
        mask|=ocr(lang,true);
    return mask;
}
Mask forField(OptionId id,int value,const TaskOptions& o,CollectionLanguage lang) {
    if(!value)return 0;
    switch(id) {
        case OptionId::UiLanguage: return i18n::needsCatalog(value) ? bit(PackId::uiLocales) : 0;
        case OptionId::CollectNameFilter:return runtime()|ocr(lang,true);
        case OptionId::MiningRules:case OptionId::LoggingRules:case OptionId::PickupRules:return runtime()|ocr(lang,true);
        case OptionId::Jenga:case OptionId::UidBlur:return runtime()|bit(PackId::vision);
        case OptionId::Rhythm:case OptionId::Treasure:return runtime();
        case OptionId::Language:
            if(collection::nameProtectionRequested(o.collection))return runtime()|ocr(lang,true);
            return 0;
        default:return 0;
    }
}
} // namespace lite::components
