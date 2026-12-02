#include "rhythm.h"
#include "rhythm_player.h"
#include "rhythm_vision.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#include <windows.h>
#include <gdiplus.h>
#undef max
#undef min

namespace {
using namespace lite;
using namespace lite::rhythm;
namespace fs=std::filesystem;

void require(bool ok,const std::string& why) { if (!ok) throw std::runtime_error(why); }
struct Gdi {
    ULONG_PTR token{};
    Gdi() { Gdiplus::GdiplusStartupInput input; require(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok,"GDI+ initialization"); }
    ~Gdi() { Gdiplus::GdiplusShutdown(token); }
};
class Frame : public Reader {
public:
    int w,h;
    std::vector<std::uint32_t> pixels;
    Frame(int width,int height) : w(width),h(height),pixels(w*h) {}
    explicit Frame(const fs::path& path) : w(0),h(0) {
        Gdiplus::Bitmap bitmap(path.c_str());
        require(bitmap.GetLastStatus()==Gdiplus::Ok,"Could not load "+path.string());
        w=static_cast<int>(bitmap.GetWidth()); h=static_cast<int>(bitmap.GetHeight());
        pixels.resize(w*h);
        Gdiplus::Rect rect(0,0,w,h); Gdiplus::BitmapData data{};
        require(bitmap.LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)==Gdiplus::Ok,"Could not lock fixture");
        for (int y=0;y<h;++y) {
            const auto* row=static_cast<const unsigned char*>(data.Scan0)+y*data.Stride;
            std::copy_n(reinterpret_cast<const std::uint32_t*>(row),w,pixels.data()+y*w);
        }
        bitmap.UnlockBits(&data);
    }
    Image read(Rect r) override {
        if (r.x<0 || r.y<0 || r.x+r.w>w || r.y+r.h>h) return {};
        return {pixels.data()+r.y*w+r.x,w,r};
    }
};

struct Expected { Color color; double head,tail; bool held,clipped; };
using C=Color;
struct Scene { const char* name; bool visible; std::vector<Expected> notes; };
void fixtureTests(const fs::path& dir) {
    const Scene scenes[]{
        {"blue_red",true,{{C::red,642.5,642.5,false,false},{C::red,822.5,822.5,false,false},{C::red,1002.5,1002.5,false,false},{C::blue,1182.5,1182.5,false,false},{C::blue,1362.5,1362.5,false,false}}},
        {"hit_effect",true,{{C::red,794.5,794.5,false,false},{C::red,974.5,974.5,false,false},{C::blue,1155,1155,false,false},{C::blue,1334.5,1334.5,false,false}}},
        {"long_blue",true,{{C::blue,558.5,1250.5,true,false},{C::blue,1476.5,1476.5,false,false}}},
        {"long_red",true,{{C::red,542.5,542.5,false,false},{C::red,717,717,false,false},{C::red,897.5,1257.5,true,true},{C::red,1437.5,1437.5,false,false}}},
        {"purple",true,{{C::purple,628,628,false,false},{C::purple,718.5,718.5,false,false},{C::purple,808,808,false,false},{C::purple,898,898,false,false}}},
        {"world",false,{}},
        {"touching_red",false,{{C::red,664.5,1066,true,false},{C::red,1112.5,1112.5,false,false},{C::red,1203.5,1203.5,false,false}}},
        {"other_pc_hold",true,{{C::red,936,1625.5,true,true}}},
        {"other_pc_effect_body",true,{{C::red,548.5,1453.5,true,false},{C::blue,554.5,554.5,false,false}}},
        {"other_pc_notes",true,{{C::red,588,588,false,false},{C::blue,975,975,false,false},{C::red,1089,1089,false,false},{C::blue,1203.5,1203.5,false,false},{C::red,1319,1319,false,false},{C::red,1434,1434,false,false}}},
        {"other_pc_purple",true,{{C::purple,643,643,false,false},{C::purple,989.5,989.5,false,false}}},
        {"local_pc_blue_hold",true,{{C::blue,1046.5,1567.5,true,true}}},
        {"local_pc_purple_hold",true,{{C::red,819,819,false,false},{C::purple,1052,1740,true,false}}}
    };
    for (const auto& s:scenes) {
        Frame frame(dir/(std::string(s.name)+".png")); Detector detector;
        require(detector.active(frame,frame.w,frame.h)==s.visible,std::string(s.name)+" legend gate");
        std::vector<std::uint32_t> band;
        const auto notes=detector.detect(frame,band,frame.w,frame.h);
        require(band.size()==247u*32u,"stall sample dimensions");
        bool good=notes.size()==s.notes.size();
        for (std::size_t i=0;i<std::min(notes.size(),s.notes.size());++i) {
            auto n=notes[i]; auto e=s.notes[i];
            good &= n.color==e.color && n.longNote==e.held && n.clipped==e.clipped &&
                    std::abs(n.head-e.head)<=3 && std::abs(n.tail-e.tail)<=3;
        }
        if (!good) {
            std::fprintf(stderr,"%s:",s.name);
            for (auto n:notes) std::fprintf(stderr," [%u %.1f %.1f %s%s]",n.keys(),n.head,n.tail,n.longNote?"hold":"tap",n.clipped?" clipped":"");
            std::fputc('\n',stderr);
            throw std::runtime_error(std::string(s.name)+" differs from upstream");
        }
    }
}

Frame canvas(Frame& source,Frame& legend,int w,int h,int top=0,int bottom=0) {
    Frame out(w,h);
    const double scale=std::min(w/1920.,(h-top-bottom)/1080.);
    const double x0=(w-1920*scale)*.5, y0=top+(h-top-bottom-1080*scale)*.5;
    auto place=[&](Frame& in,Rect src,double anchor) {
        const int width=static_cast<int>(std::nearbyint(src.w*scale)),height=static_cast<int>(std::nearbyint(src.h*scale));
        const int ox=static_cast<int>(std::nearbyint(anchor+src.x*scale)),oy=static_cast<int>(std::nearbyint(y0+src.y*scale));
        for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
            const double px=std::clamp((x+.5)*src.w/width-.5,0.,double(src.w-1));
            const double py=std::clamp((y+.5)*src.h/height-.5,0.,double(src.h-1));
            const int ix=static_cast<int>(px),iy=static_cast<int>(py);
            const double fx=px-ix,fy=py-iy;
            unsigned pixel=0;
            for (int channel:{0,8,16}) {
                auto at=[&](int x,int y){return (in.pixels[(src.y+y)*in.w+src.x+x]>>channel)&255;};
                const auto nx=std::min(src.w-1,ix+1),ny=std::min(src.h-1,iy+1);
                const double value=(at(ix,iy)*(1-fx)+at(nx,iy)*fx)*(1-fy)+(at(ix,ny)*(1-fx)+at(nx,ny)*fx)*fy;
                pixel|=static_cast<unsigned>(std::nearbyint(value))<<channel;
            }
            out.pixels[(oy+y)*w+ox+x]=pixel;
        }
    };
    place(source,{450,450,1090,180},x0);
    place(legend,{1835,650,50,150},w-1920*scale);
    return out;
}

void geometryTests(const fs::path& dir) {
    Frame legend(dir/"blue_red.png");
    constexpr Point sizes[]{{640,360},{800,600},{1280,720},{1920,1002},{1920,1200},{2560,1080},
                             {3440,1440},{3840,2160},{5120,1440},{1080,1920},{1920,1080}};
    for (const auto* name:{"blue_red","purple","long_red","touching_red"}) {
        Frame source(dir/(std::string(name)+".png"));
        Detector ref; std::vector<std::uint32_t> band;
        auto expected=ref.detect(source,band);
        for (auto size:sizes) {
            const bool decorated=size.x==1920 && size.y==1080;
            const int top=decorated ? 32 : 0,bottom=decorated ? 46 : 0;
            auto frame=canvas(source,legend,size.x,size.y,top,bottom);
            Detector det;
            const auto details=std::string(name)+" "+std::to_string(size.x)+"x"+std::to_string(size.y);
            require(det.active(frame,size.x,size.y),details+" missing legend");
            const double s=std::min(size.x/1920.,(size.y-top-bottom)/1080.);
            const double judge=(size.x-1920*s)*.5+judgeX*s;
            require(std::abs(det.layout()->offsetX+judgeX*det.layout()->scale-judge)<3,details+" judge projection");
            auto actual=det.detect(frame,band,size.x,size.y);
            require(actual.size()==expected.size(),details+" canvas note count");
            for (std::size_t i=0;i<actual.size();++i) {
                auto a=actual[i], e=expected[i];
                require(a.color==e.color && a.longNote==e.longNote && std::abs(a.head-e.head)<=5 &&
                    std::abs(a.tail-e.tail)<=5,details+" canvas note geometry");
            }
        }
    }
    Detector det;
    require(det.active(legend),"initial scene");
    for (int y=700;y<750;++y) std::fill_n(legend.pixels.begin()+y*legend.w+1835,50,0);
    require(!det.active(legend) && !det.layout(),"cached legend ignored a missing icon");
    Frame tiny(100,100);
    require(!det.active(tiny,100,100),"tiny or invalid capture");
}

void realPlayback(const fs::path& dir) {
    Frame original(dir/"touching_red.png"), frame(original.w,original.h);
    Detector detector; Player player;
    int count=0;
    bool released=false;
    std::vector<std::uint32_t> band;
    for (int i=0;i<80;++i) {
        const double now=i*.020;
        const int shift=static_cast<int>(-535.5+720*now);
        for (int y=465;y<610;++y) {
            auto first=frame.pixels.begin()+y*frame.w;
            std::fill_n(first,frame.w,0);
            const int from=std::max(0,shift),to=std::max(0,-shift),len=frame.w-std::abs(shift);
            std::copy_n(original.pixels.begin()+y*original.w+from,len,first+to);
        }
        auto notes=detector.detect(frame,band);
        const auto events=player.update(notes,now,.045,now);
        if (events.hit) {
            require(events.hit->longNote==(count==0),"wrong real playback duration");
            ++count;
        } else if (count==1 && !events.held) released=true;
    }
    require(count==3 && released,"real touching notes did not separate");
}

void lifecycleTests(const fs::path& dir) {
    Frame scene(dir/"long_red.png"),world(dir/"world.png");
    RhythmSession session;
    require(!session.step(world,1000).active,"world claimed by rhythm player");
    require(session.step(scene,1150).active,"music interface was not claimed");
    auto stale=session.step(scene,2050);
    require(!stale.keys && !stale.active,"missed-capture watchdog");
    require(!session.step(scene,2200).active,"frozen chart restarted");
    scene.pixels[475*scene.w+515]^=0xffffff;
    require(session.step(scene,3500).active,"changed chart stayed stalled");
    session.reset();
    require(!session.step(world,3600).keys,"reset retained keys");
    struct Timestamped final:Reader {
        explicit Timestamped(Frame& source):image(source){}
        Image read(Rect r)override {++reads;return image.read(r);}
        std::optional<double> captureTimeSeconds()const override{return time;}
        Frame& image;double time=5.0;int reads{};
    } stamped(scene);
    require(session.step(stamped,5050).active && session.lastFrameMs()==5000,"WGC frame timestamp ignored");
    const int reads=stamped.reads;
    for(std::uint64_t now=5055;now<5750;now+=5) {
        require(session.pendingFrame(now).active && session.lastFrameMs()==5000 && stamped.reads==reads,
                "no-frame callback captured an image or renewed the timestamp");
    }
    auto expired=session.pendingFrame(5750);
    require(!expired.active && !expired.keys && !session.lastFrameMs() && stamped.reads==reads,"pending frames failed to release a stalled session");
}

Note note(double head,Color color=C::blue,double length=0) {
    return {color,head,head+length,535.,length>0};
}
void timingTests() {
    require(Player{}.update({note(587)},0,.05,0).held==0,"residue at judge cannot start a track");
    for (int fps:{10,15,20,30,60,144}) for (double speed:{360.,600.,720.,1200.}) for (double delay:{0.,.025,.09}) {
        Player player;
        std::vector<double> hits;
        double last=0;
        for (int i=0;i<static_cast<int>(std::round(2.3*fps));++i) {
            const double capture=double(i)/fps,now=capture+delay;
            for (int j=0;j<20;++j) {
                const double due=player.nextDeadline(.05);
                if (due>now) break;
                const double tick=std::max(due,last+.000001);
                if (player.update({},tick,.05,tick).hit) hits.push_back(tick);
                last=tick;
            }
            const double x=1100-speed*capture;
            if (player.update({note(x),note(x+180)},now,.05,capture).hit) hits.push_back(now);
            last=now;
        }
        require(hits.size()==2 && std::abs(hits[0]-((1100.-587)/speed-.05))<.008 &&
            std::abs(hits[1]-((1280.-587)/speed-.05))<.008,"capture latency / frame rate timing");
    }
    for (Color color:{C::blue,C::red,C::purple}) {
        Player player;
        int hits=0;
        for (int i=0;i<150;++i) {
            const double now=i*.01,head=1100-720*now,tail=head+360;
            std::vector<Note> notes;
            if (head>540) notes.push_back(note(head,color,360));
            else if (tail>640) notes.push_back({color,550,tail,535,true});
            const auto input=player.update(notes,now,12./player.speed(),now);
            if (input.hit) { ++hits; require(input.held==static_cast<unsigned>(color),"simultaneous keys"); }
            if (now>.78 && now<1.18) require(input.held==static_cast<unsigned>(color),"long note released early");
            if (i==149) require(input.held==0,"long note did not release");
        }
        require(hits==1,"long note hit count");
    }
    Player clipped;
    int hits=0;
    for (int i=0;i<420;++i) {
        const double now=i*.01,head=1250-600*now,tail=head+1500;
        std::vector<Note> notes;
        if (tail>590) notes.push_back({C::blue,std::max(head,550.),std::min(tail,1750.),535,true,tail>1750});
        auto input=clipped.update(notes,now,.05,now);
        hits+=input.hit.has_value();
        if (now>=1.1 && now<=3.4) require(input.held==1,"clipped hold released early");
        if (i==419) require(!input.held,"clipped hold never released");
    }
    require(hits==1,"clipped hold got re-triggered");
    Player close;
    std::vector<double> redHits;
    bool sawGap=false;
    for (int i=0;i<400;++i) {
        const double t=i*.005,head=1250-600*t;
        auto input=close.update({note(head,C::red,405),note(head+450,C::red),note(head+540,C::red)},t,.045,t);
        if (input.hit) redHits.push_back(t);
        if (redHits.size()==1 && input.held==0) sawGap=true;
    }
    require(sawGap && redHits.size()==3,"adjacent same-colour re-articulation");
    for (int i=0;i<3;++i) require(std::abs(redHits[i]-((1250.+(i==0?0:i==1?450:540)-587)/600-.045))<.006,"adjacent timing");
}

} // namespace
int main(int argc,char** argv) {
    try {
        Gdi gdi;
        require(argc==2,"Specify the rhythm fixture directory");
        fixtureTests(fs::path(argv[1]));
        geometryTests(fs::path(argv[1]));
        realPlayback(fs::path(argv[1]));
        lifecycleTests(fs::path(argv[1]));
        timingTests();
        std::puts("Rhythm image and timing regressions passed.");
        return 0;
    } catch (const std::exception& err) { std::fprintf(stderr,"Rhythm: %s\n",err.what()); return 1; }
}
