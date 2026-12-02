#pragma once
#include "../capture.h"
#include <algorithm>
#include <vector>

namespace lite::combat {
// Only the party badges and portraits are needed. The owned copy outlives the display DC.
struct PartySnapshot final : Reader {
    // The third 56px portrait ends at y=441; its badge ends at y=421.
    static constexpr Rect area{1768,215,111,226};
    std::vector<std::uint32_t> pixels;
    Image read(Rect r) override {
        if(pixels.empty() || r.w<=0 || r.h<=0 || r.x<area.x || r.y<area.y ||
           r.x+r.w>area.x+area.w || r.y+r.h>area.y+area.h)return {};
        return {pixels.data()+(r.y-area.y)*area.w+r.x-area.x,area.w,r};
    }
    static bool uncovered(HWND target,const ScreenReader& screen) {
        const auto bounds=screen.screenRect(area);
        for(int row=0;row<3;++row)for(int column=0;column<3;++column) {
            const POINT p{bounds.left+(bounds.right-bounds.left-1)*column/2,
                          bounds.top+(bounds.bottom-bounds.top-1)*row/2};
            if(GetAncestor(WindowFromPoint(p),GA_ROOT)!=target)return false;
        }
        return true;
    }
    bool take(ScreenReader& source) {
        const auto image=source.read(area);
        if(!image || !source.stillCurrent())return false;
        pixels.resize(area.w*area.h);
        for(int y=0;y<area.h;++y)
            std::copy_n(image.pixels+y*image.stride,area.w,pixels.data()+y*area.w);
        return source.stillCurrent();
    }
};
}
