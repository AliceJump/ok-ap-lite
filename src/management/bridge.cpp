#include "bridge.h"
#include "../base/runtime.h"
#include "../components/features.h"
#include "../i18n/text.h"
#include <cstring>

namespace lite::management {
namespace {
bool managed(int id) {
    return id==kAccountsRow || id==kCharactersRow || id==kScheduleRow || id>=4000;
}
void emit(void* data,int id,unsigned kind,const wchar_t* label,const wchar_t* value,
          const wchar_t* help,unsigned flags) {
    if(kind>static_cast<unsigned>(TrayRowKind::number))return;
    auto& rows=*static_cast<std::vector<TrayDetailRow>*>(data);
    rows.push_back({id,static_cast<TrayRowKind>(kind),label?label:L"",value?value:L"",help?help:L"",
                    (flags&checked)!=0,(flags&disabled)!=0,(flags&hasImage)!=0,(flags&multiline)!=0});
}
void copyError(void* data,const wchar_t* text) {
    if(data && text)*static_cast<std::wstring*>(data)=i18n::display(text);
}
}
void Bridge::bind(void* owner,Source source,Feedback feedback) {
    owner_=owner;source_=source;feedback_=feedback;
    setTrayMenuProvider({this,
        [](void* p,int id,std::vector<TrayDetailRow>& rows){return static_cast<Bridge*>(p)->children(id,rows);},
        [](void* p,int id){return static_cast<Bridge*>(p)->activate(id);},
        [](void* p,int id,const std::wstring& s,std::wstring& msg){return static_cast<Bridge*>(p)->commit(id,s,msg);},
        [](void* p,int id,int& w,int& h){return static_cast<Bridge*>(p)->image(id,w,h);},
        [](void* p){static_cast<Bridge*>(p)->closed();}});
}
bool Bridge::prepare(Snapshot& state) {
    if(!source_)return false;
    source_(owner_,state);
    if(!(state.installed&components::bit(components::PackId::runtime)))return false;
    if(!api_) {
#if defined(OKAP_STARTER)
        if(!base::runtime().load())return false;
        auto address=base::runtime().symbol(entry);
        Entry fetch{};static_assert(sizeof(fetch)==sizeof(address));std::memcpy(&fetch,&address,sizeof(fetch));
        if(!fetch)return false;
        const auto* candidate=fetch();
#else
        const auto* candidate=nativeApi();
#endif
        if(!candidate || candidate->version!=1 || candidate->bytes<sizeof(Api))return false;
        api_=candidate;
    }
    if(!model_)model_=api_->create();
    return model_!=nullptr;
}
bool Bridge::children(int id,std::vector<TrayDetailRow>& rows) {
    if(!managed(id))return false;
    Snapshot state;
    if(!prepare(state))return false;
    return api_->children(model_,&state,id,emit,&rows);
}
bool Bridge::activate(int id) {
    if(id<4000)return false;
    Snapshot state;
    std::wstring error;
    const bool ok=prepare(state) && api_->activate(model_,&state,id,copyError,&error);
    if(!ok && !error.empty() && feedback_)feedback_(owner_,error);
    return ok;
}
bool Bridge::commit(int id,const std::wstring& value,std::wstring& error) {
    if(id<4000)return false;
    Snapshot state;
    return prepare(state) && api_->commit(model_,&state,id,value.c_str(),copyError,&error);
}
const std::uint32_t* Bridge::image(int id,int& width,int& height) const {
    return model_ ? api_->thumbnail(model_,id,&width,&height) : nullptr;
}
void Bridge::closed() {
    if(!model_)return;
    Snapshot state;source_(owner_,state);
    api_->closed(model_,state.owner);
}
bool Bridge::capturing() const {return model_ && api_->capturing(model_);}
void Bridge::poll(HWND owner) {if(model_)api_->poll(model_,owner);}
void Bridge::shutdown() {
    setTrayMenuProvider({});
    if(model_)api_->destroy(model_);
    model_=nullptr;api_=nullptr;source_=nullptr;feedback_=nullptr;owner_=nullptr;
}
} // namespace lite::management
