#pragma once
#include "abi.h"
#include "../tray_details.h"

namespace lite::management {
class Bridge {
public:
    using Source=void (*)(void*,Snapshot&);
    using Feedback=void (*)(void*,const std::wstring&);
    void bind(void* owner,Source source,Feedback feedback);
    void shutdown();
    bool capturing() const;
    void poll(HWND owner);
private:
    void* owner_{};
    Source source_{};
    Feedback feedback_{};
    const Api* api_{};
    void* model_{};
    bool prepare(Snapshot& state);
    bool children(int id,std::vector<TrayDetailRow>& rows);
    bool activate(int id);
    bool commit(int id,const std::wstring& value,std::wstring& error);
    const std::uint32_t* image(int id,int& width,int& height) const;
    void closed();
};
} // namespace lite::management
