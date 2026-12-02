#include "abi.h"
#include "../daily/account_flyout.h"
#include "../combat/character_flyout.h"
#include "../schedule/flyout.h"
#include "../i18n/text.h"
#include "../tray_panel.h"
#include <memory>
#include <new>

namespace lite::management {
namespace {
enum class Page { none, accounts, schedules, characters };
Page pageFor(int id) {
    if(id==kAccountsRow || (id>=4000 && id<10000))return Page::accounts;
    if(id==kScheduleRow || (id>=10000 && id<20000))return Page::schedules;
    if(id==kCharactersRow || id>=20000)return Page::characters;
    return Page::none;
}
struct Language {
    i18n::Lookup old=i18n::lookup;
    explicit Language(i18n::Lookup lookup) { if(old!=lookup)i18n::lookup=lookup; }
    ~Language() { if(i18n::lookup!=old)i18n::lookup=old; }
};
struct Model {
    HWND owner{};
    ~Model() { if(characters && characters->capturing())characters->cancel(owner); }
    std::unique_ptr<daily::AccountStore> store;
    std::unique_ptr<daily::AccountFlyout> accounts;
    std::unique_ptr<schedule::Backend> backend;
    std::unique_ptr<schedule::Flyout> schedules;
    std::unique_ptr<combat::CharacterLibrary> library;
    std::unique_ptr<combat::CharacterFlyout> characters;

    bool prepare(Page page,const Snapshot& s) {
        owner=s.owner;
        if(page==Page::accounts) {
            if(!store)store=std::make_unique<daily::AccountStore>();
            if(!accounts) {
                if(!store->load())return false;
                accounts=std::make_unique<daily::AccountFlyout>(*store);
            }
            PanelCommands cmd;
            cmd.installedComponents=s.installed;cmd.componentLanguage=static_cast<CollectionLanguage>(s.language);
            cmd.runningOneTime=s.runningJob;cmd.runningGroups=s.runningGroups;
            cmd.paused=s.paused!=FALSE;cmd.overlayEditing=s.editing!=FALSE;
            TaskOptions opts;
            opts.daily.home=s.home!=FALSE;opts.daily.commission=s.commission!=FALSE;opts.daily.claim=s.claim!=FALSE;
            opts.daily.multi=s.multiAccount!=FALSE;opts.commission.gameAuto=s.gameAuto!=FALSE;
            opts.claim.deleteReadMail=s.deleteMail!=FALSE;
            if(s.stage)opts.commission.stage=s.stage;
            accounts->update(opts,cmd);
            return true;
        }
        if(page==Page::schedules) {
            if(!backend)backend=schedule::windowsBackend();
            if(backend && !schedules)schedules=std::make_unique<schedule::Flyout>(*backend);
            return schedules!=nullptr;
        }
        if(page==Page::characters) {
            if(!library)library=std::make_unique<combat::CharacterLibrary>();
            if(!characters)characters=std::make_unique<combat::CharacterFlyout>(*library);
            characters->setCaptureMode(static_cast<device::CaptureMode>(s.captureMode));
            return true;
        }
        return false;
    }
};
void* create() { try {return new Model;} catch(...){return nullptr;} }
void destroy(void* context) { delete static_cast<Model*>(context); }
template<class Run> bool call(void* ctx,const Snapshot* s,int row,Run run) {
    if(!ctx || !s || s->bytes<sizeof(Snapshot) || !s->owner)return false;
    try {
        Language language(s->lookup);
        auto& m=*static_cast<Model*>(ctx);
        const auto p=pageFor(row);
        return m.prepare(p,*s) && run(m,p);
    } catch(...) { return false; }
}
bool children(void* ctx,const Snapshot* s,int row,Emit emit,void* sink) {
    if(!emit)return false;
    return call(ctx,s,row,[&](Model& m,Page p){
        std::vector<TrayDetailRow> items;
        const bool handled=p==Page::accounts ? m.accounts->children(row,items) :
                           p==Page::schedules ? m.schedules->children(row,items) : m.characters->children(row,items);
        for(const auto& item:items) {
            const unsigned flags=(item.checked?checked:0u)|(item.disabled?disabled:0u)|
                                 (item.hasImage?hasImage:0u)|(item.multiline?multiline:0u);
            emit(sink,item.id,static_cast<unsigned>(item.kind),item.label.c_str(),item.value.c_str(),item.help.c_str(),flags);
        }
        return handled;
    });
}
void changed(Model& m,Page p,HWND owner) {
    if(p==Page::accounts && m.accounts->takeChanged())PostMessageW(owner,dataChanged,accountsChanged,0);
}
bool activate(void* ctx,const Snapshot* s,int row,Error error,void* sink) {
    return call(ctx,s,row,[&](Model& m,Page p){
        const bool ok=p==Page::accounts ? m.accounts->activate(row) :
                      p==Page::schedules ? m.schedules->activate(row) :
                      m.characters->activate(row,s->owner,s->game,s->executable?s->executable:L"");
        if(ok)changed(m,p,s->owner);
        else if(p==Page::accounts && error && !m.accounts->error().empty())error(sink,m.accounts->error().c_str());
        return ok;
    });
}
bool commit(void* ctx,const Snapshot* s,int row,const wchar_t* value,Error error,void* sink) {
    if(!value)return false;
    return call(ctx,s,row,[&](Model& m,Page p){
        std::wstring message;
        const bool ok=p==Page::accounts ? m.accounts->commit(row,value,message) :
                      p==Page::schedules ? m.schedules->commit(row,value,message) : m.characters->commit(row,value,message);
        if(ok)changed(m,p,s->owner);
        else if(error && !message.empty())error(sink,message.c_str());
        return ok;
    });
}
const std::uint32_t* thumbnail(void* ctx,int row,int* width,int* height) {
    if(!ctx || !width || !height || pageFor(row)!=Page::characters)return nullptr;
    const auto& model=*static_cast<Model*>(ctx);
    if(!model.characters)return nullptr;
    const auto* image=model.characters->thumbnail(row);
    if(!image)return nullptr;
    *width=*height=56;return image->pixels.data();
}
void closed(void* ctx,HWND) {
    if(!ctx)return;
    auto& m=*static_cast<Model*>(ctx);
    m.accounts.reset();m.store.reset();
    m.schedules.reset();m.backend.reset();
    if(m.characters)m.characters->dismiss();
}
bool capturing(void* ctx) {
    const auto* m=static_cast<Model*>(ctx);return m && m->characters && m->characters->capturing();
}
void poll(void* ctx,HWND owner) {
    auto* m=static_cast<Model*>(ctx);if(m && m->characters)m->characters->poll(owner);
}
const Api implementation{sizeof(Api),1,create,destroy,children,activate,commit,thumbnail,closed,capturing,poll};
}
const Api* nativeApi() {return &implementation;}
}

#if defined(OKAP_RUNTIME_LIBRARY)
extern "C" __declspec(dllexport) const lite::management::Api* WINAPI okap_management_v1() {
    return lite::management::nativeApi();
}
#endif
