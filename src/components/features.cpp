#include "features.h"
#include "../job_numbers.h"
#include "../i18n/locale.h"
#include "../i18n/text.h"
#include "../collection/requirements.h"
namespace lite::components {
namespace {
constexpr Mask runtime() { return bit(PackId::runtime); }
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
    for(auto id:{PackId::runtime,PackId::vision,PackId::ocrCore,PackId::ocrMain,PackId::ocrKo,PackId::ocrRegex,PackId::uiLocales,PackId::maps})
        if(mask&bit(id))out.push_back(id);
    return out;
}
Mask forTask(int id,const TaskOptions& o,CollectionLanguage language) {
    if(id==kCombatId) return runtime();
    if(id==kPickupId && collection::nameProtectionRequested(o.collection))return runtime()|ocr(language,true);
    if(id!=kMinigameId)return 0;
    const auto& m=o.minigames;
    return runtime() | (m.jenga ? bit(PackId::vision) : 0u);
}
Mask forJob(int job,const TaskOptions& o,CollectionLanguage lang,std::optional<bool> plannedCommission) {
    if(!jobs::valid(job))return 0;
    Mask mask=runtime();
    // Frame navigation and the daily/shop indicators live in the vision pack.
    if(job<=jobs::runRoute || job==jobs::navigation || job==jobs::teleport)mask|=bit(PackId::vision);
    if(job==jobs::runRoute || job==jobs::teleport)mask|=bit(PackId::maps);
    if(job==jobs::daily) {
        const bool commission=o.daily.multi && o.daily.independent ? plannedCommission.value_or(true) : o.daily.commission;
        // Account login compares normalized names and masked digits without PCRE.
        if(o.daily.multi || commission)mask|=ocr(lang,commission);
    }else if(job==jobs::commission || job==jobs::runRoute || job==jobs::teleport)mask|=ocr(lang,true);
    else if(job==jobs::homeOrders || (job==jobs::interaction &&
            o.debug.method!=diagnostics::Method::post && o.debug.method!=diagnostics::Method::foregroundPost))
        mask|=ocr(lang,false);
    return mask;
}
Mask forExecution(int job,const TaskSwitches& triggers,const TaskOptions& o,CollectionLanguage lang,
                  std::optional<bool> plannedCommission) {
    // The controller exclusively owns execution while a one-time job is running.
    // Configured triggers resume after it finishes.
    if(job)return forJob(job,o,lang,plannedCommission);
    Mask mask=0;
    for(const auto& task:trayTasks)if(triggers.*task.enabled)mask|=forTask(task.id,o,lang);
    return mask;
}
Mask forField(OptionId id,int value,const TaskOptions& o,CollectionLanguage lang) {
    const auto* spec=optionSpec(id);
    if(!spec)return 0;
    // A saved opt-in may outlive an installed component. Always allow the
    // user to turn the option off and return to the built-in behavior.
    if(spec->isToggle() && !value)return 0;
    switch(id) {
        case OptionId::UiLanguage: return i18n::needsCatalog(value) ? bit(PackId::uiLocales) : 0;
        case OptionId::CollectNameFilter:return runtime()|ocr(lang,true);
        case OptionId::CollectMining:return value && !o.collection.miningBlacklist.empty()?runtime()|ocr(lang,true):0;
        case OptionId::CollectLogging:return value && !o.collection.loggingBlacklist.empty()?runtime()|ocr(lang,true):0;
        case OptionId::CollectPickup:return value && (o.collection.filterNames || !o.collection.pickupBlacklist.empty())?runtime()|ocr(lang,true):0;
        case OptionId::MiningRules:case OptionId::LoggingRules:case OptionId::PickupRules:return value?runtime()|ocr(lang,true):0;
        case OptionId::Jenga:case OptionId::JengaLead:case OptionId::JengaFall:case OptionId::JengaDrift:
        case OptionId::UidBlur:case OptionId::UidAlgorithm:case OptionId::UidInterval:return runtime()|bit(PackId::vision);
        case OptionId::Rhythm:case OptionId::Treasure:return runtime();
        case OptionId::CharacterLibrary:case OptionId::AccountList:case OptionId::AccountOverrides:case OptionId::RouteManager:return runtime();
        case OptionId::Language:
            // Automatic detection selects CN or JP; both use the common model.
            if(collection::nameProtectionRequested(o.collection))
                return runtime()|ocr(value>0 && value<=6?static_cast<CollectionLanguage>(value-1):CollectionLanguage::zhCN,true);
            return 0;
        case OptionId::DailyMulti:return runtime()|bit(PackId::vision)|ocr(lang,o.daily.commission || o.daily.independent);
        case OptionId::DailyCommission:return runtime()|bit(PackId::vision)|ocr(lang,true);
        case OptionId::DebugMethod:
            return value==static_cast<int>(diagnostics::Method::post) || value==static_cast<int>(diagnostics::Method::foregroundPost)
                ? runtime() : runtime()|ocr(lang,false);
        default:break;
    }
    switch(optionGroup(id)) {
        case TaskGroup::minigame:case TaskGroup::combat:case TaskGroup::debugScreenshot:case TaskGroup::debugBands:
            return runtime();
        case TaskGroup::daily:case TaskGroup::claim:case TaskGroup::debugNavigation:return runtime()|bit(PackId::vision);
        case TaskGroup::commission:return forJob(jobs::commission,o,lang);
        case TaskGroup::homeOrders:return forJob(jobs::homeOrders,o,lang);
        case TaskGroup::runRoute:return forJob(jobs::runRoute,o,lang);
        case TaskGroup::debugTeleport:return forJob(jobs::teleport,o,lang);
        default:return 0;
    }
}
Mask forManagement(int id,CollectionLanguage language) {
    switch(id) {
        case kCharactersRow:case kAccountsRow:case kScheduleRow:case kRoutesRow:case kImportRow:case kTemplateShotRow:case kTemplateEditorRow:
            return runtime();
        case kFullOcrRow:return runtime()|ocr(language,false);
        default:return 0;
    }
}
Mask missingRow(int id,const TaskOptions& options,const PanelCommands& commands) {
    Mask required=0;
    if(id>=firstDailyId && id<firstDailyId+jobs::teleport) {
        const int job=id-firstDailyId+1;
        if(job==commands.runningOneTime)return 0;
        required=forJob(job,options,commands.componentLanguage);
    } else {
        required=forTask(id,options,commands.componentLanguage)|forManagement(id,commands.componentLanguage);
    }
    return required & ~commands.installedComponents;
}
Mask missingField(OptionId id,int proposed,const TaskOptions& options,const PanelCommands& commands) {
    return forField(id,proposed,options,commands.componentLanguage) & ~commands.installedComponents;
}
std::wstring missingReason(Mask missing) {
    if(!missing)return {};
    std::wstring names;
    for(auto id:asList(missing)) {
        if(!names.empty())names+=L"、";
        const auto* p=package(id);
        if(p)names+=i18n::tr(p->name.c_str());else names+=idName(id);
    }
    return i18n::format(L"请先在功能组件中安装{0}。",{names});
}
} // namespace lite::components
