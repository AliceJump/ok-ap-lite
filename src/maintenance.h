#pragma once
#include "components/catalog.h"
#include "tray_panel.h"

namespace lite::maintenance {
struct Request {
    components::PackId pack{};
    PanelComponentAction action{};
    bool paused{}, debug{}, editing{};
};
enum class Startup { ordinary, ready, invalid };
// The successor owns the desktop singleton before the prior host closes.
bool handOver(HWND owner,const Request& request);
Startup receive(const wchar_t* tail,Request& request,HANDLE& singleton);
} // namespace lite::maintenance
