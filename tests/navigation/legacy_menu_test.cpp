#include "daily/frame.h"
#include "daily/navigation.h"
#include "native_png.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace {
using namespace lite;
using namespace lite::daily;
void check(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
}
int main(int argc,char** argv) {
    if(argc!=2)return 2;
    try {
        NativePng png;
        std::vector<std::uint32_t> strip(530*150), full(1920*1080);
        check(png.read(std::filesystem::path(argv[1])/"early-menu.png",strip.data(),530,150),"missing upstream screenshot crop");
        for(int y=0;y<150;++y)std::copy_n(strip.data()+y*530,530,full.data()+(y+920)*1920+150);
        VisionModule vision;
        check(vision.load(),"could not load verified vision package");
        GameOcr ocr;
        NativeFrame frame(vision,ocr,CollectionLanguage::zhCN,{full.data(),1920,{0,0,1920,1080}});
        check(Navigation::visible(frame,Page::menu),"actual early menu was not recognized");
        Navigation nav;
        auto tick=nav.go(frame,Page::home,0);
        check(tick.action.kind==Action::Kind::click && tick.action.position.x>=430 && tick.action.position.x<470 &&
              tick.action.position.y>=975 && tick.action.position.y<1013,"clicked the adjacent handbook on the archived layout");
        for(int y=975;y<1013;++y)std::fill_n(full.data()+y*1920+430,40,0);
        check(!Navigation::visible(frame,Page::menu),"isolated backpack elsewhere was treated as the old layout");
        auto box=frame.geometry("menu_backpack");check(bool(box),"backpack template has no dimensions");
        for(int y=0;y<box->h;++y)
            std::copy_n(full.data()+(box->y+y)*1920+box->x,box->w,full.data()+(990+y)*1920+1100);
        nav.reset();tick=nav.go(frame,Page::home,1000);
        const auto expected=center(relative(.2932,.8861,.3099,.9204));
        check(tick.action.kind==Action::Kind::click && tick.action.position.x==expected.x && tick.action.position.y==expected.y,
              "changed the documented contemporary layout");
        std::puts("Verified the old and current home menu routes using upstream icon pixels.");
    } catch(const std::exception& e){std::fprintf(stderr,"legacy navigation: %s\n",e.what());return 1;}
    return 0;
}
