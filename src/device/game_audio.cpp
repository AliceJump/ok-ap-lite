#include "game_audio.h"
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <algorithm>
#include <cstring>

namespace lite::device {
namespace {
template<class T> class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if(p_)p_->Release(); }
    T* operator->() const {return p_;}
    T* get() const {return p_;}
    T** out() {return &p_;}
    T* release() {auto* p=p_;p_=nullptr;return p;}
private:
    T* p_{};
};
template<class Fn> Fn function(HMODULE module,const char* name) {
    const auto raw=module?GetProcAddress(module,name):nullptr;
    Fn result{};
    static_assert(sizeof(raw)==sizeof(result));
    std::memcpy(&result,&raw,sizeof(result));
    return result;
}
class WindowsSession final : public AudioSession {
public:
    WindowsSession(DWORD pid,std::wstring id,ISimpleAudioVolume* volume)
        : pid_(pid),id_(std::move(id)),volume_(volume) {}
    ~WindowsSession() override {volume_->Release();}
    DWORD process() const override {return pid_;}
    const std::wstring& identity() const override {return id_;}
    std::optional<bool> muted() const override {
        BOOL value{};
        if(FAILED(volume_->GetMute(&value)))return {};
        return value!=FALSE;
    }
    bool mute(bool value) override {return SUCCEEDED(volume_->SetMute(value,nullptr));}
private:
    DWORD pid_;
    std::wstring id_;
    ISimpleAudioVolume* volume_;
};
class WindowsMixer final : public SessionMixer {
public:
    WindowsMixer() {
        library_=LoadLibraryExW(L"ole32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto init=function<decltype(&CoInitializeEx)>(library_,"CoInitializeEx");
        uninitialize_=function<decltype(&CoUninitialize)>(library_,"CoUninitialize");
        create_=function<decltype(&CoCreateInstance)>(library_,"CoCreateInstance");
        free_=function<decltype(&CoTaskMemFree)>(library_,"CoTaskMemFree");
        if(!init || !uninitialize_ || !create_ || !free_)return;
        const auto hr=init(nullptr,COINIT_MULTITHREADED);
        initialized_=SUCCEEDED(hr);
        ready_=initialized_ || hr==RPC_E_CHANGED_MODE;
    }
    ~WindowsMixer() override {
        if(initialized_)uninitialize_();
        if(library_)FreeLibrary(library_);
    }
    std::vector<std::shared_ptr<AudioSession>> sessions(DWORD pid) override {
        std::vector<std::shared_ptr<AudioSession>> result;
        Com<IMMDeviceEnumerator> devices;
        if(!pid || !ready_ || FAILED(create_(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                __uuidof(IMMDeviceEnumerator),reinterpret_cast<void**>(devices.out()))))return result;
        Com<IMMDeviceCollection> endpoints;
        if(FAILED(devices->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,endpoints.out())))return result;
        UINT count{};
        if(FAILED(endpoints->GetCount(&count)))return result;
        for(UINT i=0;i<count;++i) {
            Com<IMMDevice> endpoint;
            if(SUCCEEDED(endpoints->Item(i,endpoint.out())))append(endpoint.get(),pid,result);
        }
        return result;
    }
private:
    HMODULE library_{};
    decltype(&CoUninitialize) uninitialize_{};
    decltype(&CoCreateInstance) create_{};
    decltype(&CoTaskMemFree) free_{};
    bool initialized_{},ready_{};
    void append(IMMDevice* endpoint,DWORD pid,std::vector<std::shared_ptr<AudioSession>>& dest) const {
        Com<IAudioSessionManager2> manager;
        if(FAILED(endpoint->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,
                                     reinterpret_cast<void**>(manager.out()))))return;
        Com<IAudioSessionEnumerator> enumerator;
        if(FAILED(manager->GetSessionEnumerator(enumerator.out())))return;
        int count{};
        if(FAILED(enumerator->GetCount(&count)))return;
        for(int i=0;i<count;++i) {
            Com<IAudioSessionControl> session;
            Com<IAudioSessionControl2> details;
            if(FAILED(enumerator->GetSession(i,session.out())) ||
               FAILED(session->QueryInterface(__uuidof(IAudioSessionControl2),reinterpret_cast<void**>(details.out()))))continue;
            DWORD owner{};
            // AUDCLNT_S_NO_SINGLE_PROCESS is also a success HRESULT, but denotes a shared session.
            if(details->GetProcessId(&owner)!=S_OK || owner!=pid || details->IsSystemSoundsSession()!=S_FALSE)continue;
            Com<ISimpleAudioVolume> volume;
            if(FAILED(session->QueryInterface(__uuidof(ISimpleAudioVolume),reinterpret_cast<void**>(volume.out()))))continue;
            LPWSTR name{};
            if(FAILED(details->GetSessionInstanceIdentifier(&name)) || !name)continue;
            const std::unique_ptr<wchar_t,decltype(free_)> nameMemory(name,free_);
            std::wstring id(nameMemory.get());
            if(id.empty())continue;
            auto added=std::make_shared<WindowsSession>(owner,std::move(id),volume.get());
            volume.release();
            dest.push_back(std::move(added));
        }
    }
};
}
BackgroundAudio::~BackgroundAudio() {restore();}
void BackgroundAudio::background(DWORD process) {
    if(process_!=process)restore();
    if(!process)return;
    process_=process;
    if(!mixer_) {
        ownedMixer_=std::make_unique<WindowsMixer>();
        mixer_=ownedMixer_.get();
    }
    for(auto& session:mixer_->sessions(process)) {
        if(!session || session->process()!=process || session->identity().empty())continue;
        const auto muted=session->muted();
        if(!muted || *muted)continue;
        const auto known=std::find_if(changed_.begin(),changed_.end(),[&](const auto& entry){
            return entry->identity()==session->identity();
        });
        if(known==changed_.end()) {
            // Reserve ownership before sending a mutating COM call.
            changed_.push_back(session);
            if(!session->mute(true))changed_.pop_back();
        } else if(session->mute(true))*known=session;
    }
}
void BackgroundAudio::restore() {
    for(auto& session:changed_)
        if(const auto muted=session->muted();muted && *muted)session->mute(false);
    changed_.clear();
    process_=0;
    if(ownedMixer_){mixer_=nullptr;ownedMixer_.reset();}
}
} // namespace lite::device
