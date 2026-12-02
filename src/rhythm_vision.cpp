#include "rhythm_vision.h"
#include "rhythm_match.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace lite::rhythm {
namespace {
using Pixel = std::uint32_t;
using Mask = std::vector<unsigned char>;
constexpr int roiX = 515, roiY = 475, width = 1385, height = 125;
constexpr int legendY[]{678,726,774};
constexpr Color colors[]{Color::blue, Color::red, Color::purple};
struct Hsv { unsigned char h, s, v; };
struct Vec { double x, y; };
struct Circle { double x, y, r; };
int rounded(double n) { return static_cast<int>(std::nearbyint(n)); }

Hsv hsv(Pixel p) {
    const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
    const int v = std::max({r,g,b}), d = v - std::min({r,g,b});
    if (!d) return {0,0,static_cast<unsigned char>(v)};
    // Integer conversion and ranges used by OpenCV's 8-bit BGR2HSV.
    struct Tables {
        int sat[256]{}, hue[256]{};
        Tables() {
            for (int i = 1; i < 256; ++i) { sat[i] = rounded(255.*4096/i); hue[i] = rounded(180.*4096/(6*i)); }
        }
    };
    static const Tables t;
    const int numerator = v == r ? g-b : (v == g ? b-r+2*d : r-g+4*d);
    int h = (numerator*t.hue[d]+2048)>>12;
    if (h < 0) h += 180;
    return {static_cast<unsigned char>(h),static_cast<unsigned char>((d*t.sat[v]+2048)>>12),static_cast<unsigned char>(v)};
}

bool colored(Hsv p, unsigned color, int minSat = 45, int minValue = 150) {
    constexpr int lo[]{85,155,113}, hi[]{112,179,145};
    return p.h >= lo[color] && p.h <= hi[color] && p.s >= minSat && p.s <= 220 && p.v >= minValue;
}
bool white(Hsv p, int maxSat, int minValue) { return p.s <= maxSat && p.v >= minValue; }

Pixel get(Image image, int x, int y) {
    const auto r = image.rect;
    if (x < r.x || x >= r.x+r.w || y < r.y || y >= r.y+r.h) return 0;
    return image.at(x,y) & 0xffffff;
}

Pixel sample(Image image, double x, double y) {
    const int ix = rounded(x * 32), iy = rounded(y * 32);
    const int x0 = ix >> 5, y0 = iy >> 5, fx = ix & 31, fy = iy & 31;
    const Pixel a = get(image,x0,y0);
    if (!fx && !fy) return a;
    const Pixel b = get(image,x0+1,y0), c = get(image,x0,y0+1), d = get(image,x0+1,y0+1);
    Pixel out = 0;
    for (int shift : {0,8,16}) {
        const unsigned top = ((a>>shift)&255)*(32-fx) + ((b>>shift)&255)*fx;
        const unsigned bottom = ((c>>shift)&255)*(32-fx) + ((d>>shift)&255)*fx;
        out |= ((top*(32-fy) + bottom*fy + 512)>>10)<<shift;
    }
    return out;
}

Rect clampRect(int x1,int y1,int x2,int y2,int w,int h) {
    x1 = std::clamp(x1,0,w); x2 = std::clamp(x2,x1,w);
    y1 = std::clamp(y1,0,h); y2 = std::clamp(y2,y1,h);
    return {x1,y1,x2-x1,y2-y1};
}

Layout nominal(int w, int h) {
    const double s = std::min(w/1920.,h/1080.);
    return {w,h,s,(w-1920*s)/2,(h-1080*s)/2,w-60*s};
}

bool legends(Reader& reader, const Layout& l) {
    const int radius = std::max(2,rounded(14*l.scale)), x = rounded(l.legendX);
    int center[3];
    for (int i = 0; i < 3; ++i) center[i] = rounded(l.offsetY + legendY[i]*l.scale);
    if (x < radius || x >= l.width-radius || center[0]<radius || center[2]>=l.height-radius) return false;
    const Image img = reader.read({x-radius,center[0]-radius,radius*2,center[2]-center[0]+2*radius});
    if (!img) return false;
    for (unsigned i = 0; i < 3; ++i) {
        int count = 0, whites = 0;
        for (int oy = 0; oy < 28; ++oy) for (int ox = 0; ox < 28; ++ox) {
            const Hsv v = hsv(sample(img,x-radius+(ox+.5)*radius/14.-.5,
                                         center[i]-radius+(oy+.5)*radius/14.-.5));
            count += colored(v,i); whites += white(v,45,225);
        }
        if (count < .3*784 || whites < .025*784) return false;
    }
    return true;
}

template<bool dilate>
void morph(const Mask& input, Mask& out, Mask& work, int w, int h, int r) {
    auto combine = [](int a, int b) { return dilate ? (a|b) : (a&b); };
    for (int y = 0; y < h; ++y) {
        const auto* src = input.data()+y*w;
        auto* dst = work.data()+y*w;
        for (int x = 0; x < w; ++x) {
            if (x >= r && x+r < w) {
                int v = combine(combine(src[x-1],src[x]),src[x+1]);
                if (r == 2) v = combine(combine(v,src[x-2]),src[x+2]);
                dst[x] = static_cast<unsigned char>(v);
            } else {
                int v = src[x];
                for (int k = std::max(0,x-r); k <= std::min(w-1,x+r); ++k) v = combine(v,src[k]);
                dst[x] = static_cast<unsigned char>(v);
            }
        }
    }
    for (int y = 0; y < h; ++y) {
        auto* dst = out.data()+y*w;
        std::copy_n(work.data()+y*w,w,dst);
        for (int sy = std::max(0,y-r); sy <= std::min(h-1,y+r); ++sy) if (sy != y) {
            const auto* src = work.data()+sy*w;
            for (int x = 0; x < w; ++x) dst[x] = static_cast<unsigned char>(combine(dst[x],src[x]));
        }
    }
}

Mask closed(const std::vector<Hsv>& values, int w, int h, unsigned col, int minSat, int minValue, int r) {
    Mask mask(values.size()), temp(mask.size()), work(mask.size());
    for (std::size_t i = 0; i < values.size(); ++i) mask[i] = colored(values[i],col,minSat,minValue);
    morph<true>(mask,temp,work,w,h,r);
    morph<false>(temp,mask,work,w,h,r);
    return mask;
}

struct Blob {
    int x{}, y{}, w{}, h{}, area{};
    double centerX() const { return x+w*.5; }
    double centerY() const { return y+h*.5; }
};

// Label horizontal runs. Diagonal contact joins two runs, as in an 8-way
// connected component. Keep runs to measure head overlap without a dense
// 32-bit label image.
class Blobs {
    struct Run { int x, end, y, label; };
    std::vector<Run> runs_;
    std::vector<int> roots_;
    int root(int id) {
        while (roots_[id] != id) { roots_[id] = roots_[roots_[id]]; id = roots_[id]; }
        return id;
    }
public:
    std::vector<Blob> items;
    Blobs(const Mask& mask, int stride, Rect roi) {
        int prevBegin = 0, prevEnd = 0;
        for (int y = roi.y; y < roi.y+roi.h; ++y) {
            const int begin = static_cast<int>(runs_.size());
            int previous = prevBegin, x = roi.x;
            while (x < roi.x+roi.w) {
                if (!mask[y*stride+x]) { ++x; continue; }
                const int first = x;
                while (++x < roi.x+roi.w && mask[y*stride+x]) {}
                const int id = static_cast<int>(roots_.size());
                roots_.push_back(id);
                while (previous < prevEnd && runs_[previous].end < first) ++previous;
                for (int j = previous; j < prevEnd && runs_[j].x <= x; ++j) roots_[root(id)] = root(runs_[j].label);
                runs_.push_back({first,x,y,id});
            }
            prevBegin = begin; prevEnd = static_cast<int>(runs_.size());
        }
        std::vector<int> labels(roots_.size(),-1);
        for (auto& run : runs_) {
            int& label = labels[root(run.label)];
            if (label < 0) { label = static_cast<int>(items.size()); items.push_back({run.x,run.y,0,0,0}); }
            run.label = label;
            auto& b = items[label];
            const int xmax = std::max(b.x+b.w,run.end);
            b.x = std::min(b.x,run.x); b.w = xmax-b.x;
            b.h = run.y-b.y+1; b.area += run.end-run.x;
        }
    }
    const Blob* largestInside(Blob box) const {
        if (items.empty()) return nullptr;
        std::vector<int> counts(items.size());
        for (auto r : runs_) if (r.y >= box.y && r.y < box.y+box.h)
            counts[r.label] += std::max(0,std::min(r.end,box.x+box.w)-std::max(r.x,box.x));
        const auto it = std::max_element(counts.begin(),counts.end());
        return *it ? &items[static_cast<std::size_t>(it-counts.begin())] : nullptr;
    }
    std::vector<Vec> boundary(int label) const {
        std::vector<Vec> pts;
        for (auto r : runs_) if (r.label == label) {
            pts.push_back({double(r.x),double(r.y)}); pts.push_back({double(r.end-1),double(r.y)});
        }
        return pts;
    }
};

double distance(Vec a, Vec b) { return std::hypot(a.x-b.x,a.y-b.y); }
bool contains(Circle c, Vec p) { return distance({c.x,c.y},p) <= c.r+1.e-6; }
Circle diameter(Vec a, Vec b) { return {(a.x+b.x)/2,(a.y+b.y)/2,distance(a,b)/2}; }
Circle through(Vec a,Vec b,Vec c) {
    const double bx=b.x-a.x, by=b.y-a.y, cx=c.x-a.x, cy=c.y-a.y;
    const double d=2*(bx*cy-by*cx);
    if (std::abs(d)<1.e-10) {
        auto p=diameter(a,b),q=diameter(a,c),s=diameter(b,c);
        return p.r>=q.r && p.r>=s.r ? p : (q.r>=s.r ? q : s);
    }
    const double ub=bx*bx+by*by, uc=cx*cx+cy*cy;
    const double dx=(cy*ub-by*uc)/d, dy=(bx*uc-cx*ub)/d;
    return {a.x+dx,a.y+dy,std::hypot(dx,dy)};
}
Circle enclosing(const std::vector<Vec>& points) {
    Circle c{0,0,-1};
    for (std::size_t i=0;i<points.size();++i) if (!contains(c,points[i])) {
        c = {points[i].x,points[i].y,0};
        for (std::size_t j=0;j<i;++j) if (!contains(c,points[j])) {
            c=diameter(points[i],points[j]);
            for (std::size_t k=0;k<j;++k) if (!contains(c,points[k])) c=through(points[i],points[j],points[k]);
        }
    }
    return c;
}

std::optional<Layout> findLayout(Reader& reader, int w, int h) {
    const auto base = nominal(w,h);
    if (legends(reader,base)) return base;
    const int x0 = rounded(w*.65), y0 = rounded(h*.35), y1 = rounded(h*.88);
    const double ratio = std::min(1.,1080./h);
    const int sw = rounded((w-x0)*ratio), sh = rounded((y1-y0)*ratio);
    const auto strip = reader.read({x0,y0,w-x0,y1-y0});
    if (!strip || sw < 5 || sh < 5) return {};
    std::vector<Hsv> pixels(sw*sh);
    for (int y=0;y<sh;++y) for (int x=0;x<sw;++x)
        pixels[y*sw+x]=hsv(sample(strip,x0+(x+.5)/ratio-.5,y0+(y+.5)/ratio-.5));
    std::array<std::vector<Circle>,3> choices;
    for (unsigned col=0;col<3;++col) {
        auto mask=closed(pixels,sw,sh,col,45,150,1);
        Blobs blobs(mask,sw,{0,0,sw,sh});
        for (std::size_t i=0;i<blobs.items.size();++i) {
            const auto b=blobs.items[i];
            if (b.w<5 || b.w>48 || b.h<5 || b.h>48 || b.w<.65*b.h || b.w>1.5*b.h || b.area<.35*b.w*b.h) continue;
            int whiteCount=0;
            for (int y=b.y;y<b.y+b.h;++y) for (int x=b.x;x<b.x+b.w;++x) whiteCount+=white(pixels[y*sw+x],45,225);
            if (whiteCount>=.025*b.w*b.h) choices[col].push_back(enclosing(blobs.boundary(static_cast<int>(i))));
        }
    }
    std::optional<Layout> best;
    double bestError=std::numeric_limits<double>::infinity();
    for (unsigned i=0;i<3;++i) for (unsigned j=i+1;j<3;++j)
        for (auto a:choices[i]) for (auto b:choices[j]) {
            const double r=(a.r+b.r)/2, gap=(b.y-a.y)/(j-i);
            if (gap<=2*r || gap>=3.8*r || std::abs(a.x-b.x)>.4*r || std::abs(a.r-b.r)>.3*r) continue;
            const double error=(std::abs(a.x-b.x)+std::abs(a.r-b.r))/r, scale=gap/ratio/48;
            if (error>=bestError) continue;
            Layout l{w,h,scale,(w-1920*scale)/2,a.y/ratio+y0-legendY[i]*scale,(a.x+b.x)/2/ratio+x0};
            if (legends(reader,l)) { best=l; bestError=error; }
        }
    return best;
}

} // namespace

struct Detector::Glyphs { GlyphSet set; };
Detector::Detector() = default;
Detector::~Detector() = default;

bool Detector::active(Reader& reader, int w, int h) {
    if (std::min(w,h)<120) { layout_.reset(); return false; }
    if (layout_ && layout_->width==w && layout_->height==h && legends(reader,*layout_)) return true;
    layout_=findLayout(reader,w,h);
    return layout_.has_value();
}

namespace {
struct TrackImage {
    std::vector<Hsv> hsvs;
    std::vector<unsigned char> gray;
    bool capture(Reader& reader, const Layout& l, std::vector<Pixel>& band) {
        auto sourceRect=clampRect(static_cast<int>(std::floor(l.offsetX+roiX*l.scale)),
                                 static_cast<int>(std::floor(l.offsetY+roiY*l.scale)),
                                 static_cast<int>(std::ceil(l.offsetX+(roiX+width)*l.scale))+1,
                                 static_cast<int>(std::ceil(l.offsetY+(roiY+height)*l.scale))+1,l.width,l.height);
        if (sourceRect.w<=0 || sourceRect.h<=0) return false;
        auto source=reader.read(sourceRect);
        if (!source) return false;
        hsvs.resize(width*height); gray.resize(width*height);
        band.reserve(((985+3)/4)*((height+3)/4));
        const bool identity=l.scale==1 && l.offsetX==rounded(l.offsetX) && l.offsetY==rounded(l.offsetY);
        for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
            const auto px=identity ? get(source,roiX+x+static_cast<int>(l.offsetX),roiY+y+static_cast<int>(l.offsetY))
                                   : sample(source,l.offsetX+(roiX+x)*l.scale,l.offsetY+(roiY+y)*l.scale);
            hsvs[y*width+x]=hsv(px);
            const unsigned r=(px>>16)&255,g=(px>>8)&255,b=px&255;
            gray[y*width+x]=static_cast<unsigned char>((4899*r+9617*g+1868*b+8192)>>14);
            if (x<985 && x%4==0 && y%4==0) band.push_back(px);
        }
        return true;
    }
    template<class P> int count(Rect region, P predicate) const {
        const auto r=clampRect(region.x,region.y,region.x+region.w,region.y+region.h,width,height);
        int n=0;
        for (int y=r.y;y<r.y+r.h;++y) for (int x=r.x;x<r.x+r.w;++x) n+=predicate(hsvs[y*width+x]);
        return n;
    }
    int whites(int x,int y,int w,int h,int sat,int value) const {
        return count({x,y,w,h},[sat,value](Hsv v){return white(v,sat,value);});
    }
    bool opaque(unsigned c, double cx, double cy) const {
        const Rect r=clampRect(rounded(cx)-30,rounded(cy)-30,rounded(cx)+31,rounded(cy)+31,width,height);
        std::array<int,256> histogram{};
        int nWhite=0,nColor=0;
        for (int y=r.y;y<r.y+r.h;++y) for (int x=r.x;x<r.x+r.w;++x) {
            const auto v=hsvs[y*width+x];
            nWhite+=white(v,30,245);
            if (colored(v,c,45,200)) { ++nColor; ++histogram[v.s]; }
        }
        if (nWhite<120 || nColor<300) return false;
        const double target=(nColor-1)*.9;
        const int lower=static_cast<int>(target);
        int sum=0, v0=0;
        constexpr int minSat[]{125,95,105};
        for (int s=0;s<256;++s) {
            const int next=sum+histogram[s];
            if (sum<=lower && lower<next) v0=s;
            if (next>std::ceil(target)) return v0+(s-v0)*(target-lower)>=minSat[c];
            sum=next;
        }
        return false;
    }
};

struct ColorFrame {
    Mask mask, bright, bodyMask;
    std::vector<Blob> stats, circles;
    void identify(const TrackImage& frame,unsigned c) {
        mask=closed(frame.hsvs,width,height,c,45,150,2);
        bright=closed(frame.hsvs,width,height,c,45,240,2);
        stats=Blobs(mask,width,{0,0,width,height}).items;
        auto brightBlobs=Blobs(bright,width,{0,0,width,height});
        for (const auto& b:brightBlobs.items)
            if (b.w>=50 && b.w<=80 && b.h>=45 && b.h<=85 && b.w>=.8*b.h && b.w<=1.25*b.h &&
                b.area>=1200 && frame.opaque(c,b.centerX(),b.centerY())) circles.push_back(b);
    }
};

using Scores=std::array<std::vector<float>,3>;
constexpr int scoreW=width-glyphSize+1, scoreH=height-glyphSize+1;
// Search in the same x interval that matchTemplate sees for this crop. After
// returning a peak it masks a 51 x 41 neighbourhood before looking again.
template<class Accept>
void peaks(const std::vector<float>& scores,int left,int right,int limit,float threshold,Accept accept) {
    if (scores.empty()) return;
    std::vector<Point> excluded;
    for (int i=0;i<limit;++i) {
        float best=-1.f; Point peak{};
        for (int y=0;y<scoreH;++y) {
            int x=left;
            while (x<right) {
                int next=right;
                for (auto p:excluded) if (std::abs(y-p.y)<=20 && p.x+25>=x) {
                    if (p.x-25<=x) { x=p.x+26; next=x; break; }
                    next=std::min(next,p.x-25);
                }
                for (;x<next;++x) {
                    const float value=scores[y*scoreW+x];
                    if (value>best) { best=value; peak={x,y}; }
                }
            }
        }
        if (best<threshold || accept(peak.x+24,peak.y+24)) return;
        excluded.push_back(peak);
    }
}

std::optional<Vec> tailCap(const TrackImage& frame,const std::vector<float>& scores,unsigned c,
                           double left,double right) {
    const int start=std::max(0,rounded(left-roiX-24)), stop=std::min(width,rounded(right-roiX+25));
    if (stop-start<glyphSize) return {};
    std::optional<Vec> result;
    peaks(scores,start,stop-glyphSize+1,8,.54f,[&](int cx,int cy) {
        const Rect beam=clampRect(std::max(0,cx-100),cy-15,std::max(0,cx-38),cy+16,width,height);
        if (beam.w>0 && frame.whites(cx-30,cy-27,61,55,30,245)<160 &&
            frame.count(beam,[c](Hsv v){return colored(v,c,20,140);})>.5*beam.w*beam.h) {
            result=Vec{double(roiX+cx),double(roiY+cy)}; return true;
        }
        return false;
    });
    return result;
}

std::optional<double> touchingTail(const ColorFrame& masks,int left) {
    if (left<80) return {};
    auto top=[](const Mask& mask,int x) {
        int y=0; while (y<height && !mask[y*width+x]) ++y;
        return y;
    };
    std::array<int,35> baseline;
    for (int i=0;i<35;++i) baseline[i]=top(masks.mask,left-80+i);
    std::sort(baseline.begin(),baseline.end());
    const double base=baseline[17];
    std::vector<int> observed,bright;
    int start=left-45,end=std::min(width,left+13);
    for (int x=start;x<end;++x) { observed.push_back(top(masks.mask,x)); bright.push_back(top(masks.bright,x)); }
    double bestError=std::numeric_limits<double>::infinity(),bestTail=0;
    for (double tail=left-45;tail<left+15;tail+=.5) {
        double err=0;
        for (int x=start;x<end;++x) {
            const double dx=std::max(0.,x-tail);
            const double edge=dx>33.5 ? height : base+33.5-std::sqrt(std::max(0.,33.5*33.5-dx*dx));
            err+=std::min(8.,std::abs(std::min(edge,double(bright[x-start]))-observed[x-start]));
        }
        err/=end-start;
        if (err<bestError) { bestError=err; bestTail=tail; }
    }
    if (bestError<2.5) return roiX+bestTail;
    return {};
}

std::optional<Note> coveredBody(const ColorFrame& cf,unsigned col,const Blob& b) {
    if (b.x>100 || b.w<220) return {};
    const int start=b.x+std::min(360,b.w-110);
    auto bodies=Blobs(cf.mask,width,{start,0,b.x+b.w-start,height});
    for (auto body:bodies.items) {
        if (body.x>start+2 || body.w<110 || body.h<45 || body.h>105 || body.y<=0 || body.area<.5*body.w*body.h) continue;
        double tail=roiX+body.x+body.w-33.5;
        int following=width;
        for (auto f:cf.circles) if (f.x>start+30 && f.x+f.w<=b.x+b.w+2 && std::abs(f.y-body.y)<15)
            following=std::min(following,f.x);
        if (following!=width) tail=touchingTail(cf,following).value_or(roiX+following-10.5);
        return Note{colors[col],548.5,tail,roiY+body.centerY(),true,body.x+body.w>=width-2};
    }
    return {};
}

std::optional<Note> coloredHold(const TrackImage& frame,ColorFrame& cf,const std::vector<float>& scores,
                                unsigned col,const Blob& b) {
    const int center=b.y+b.h/2, start=b.x+b.w-5, stop=std::min(start+160,width);
    if (stop-start<120) return {};
    if (cf.bodyMask.empty()) cf.bodyMask=closed(frame.hsvs,width,height,col,25,180,2);
    const auto sup=clampRect(start,center-20,stop,center+20,width,height);
    int n=0;
    for (int y=sup.y;y<sup.y+sup.h;++y)
        n=std::accumulate(cf.bodyMask.begin()+y*width+start,cf.bodyMask.begin()+y*width+stop,n);
    if (n<.5*sup.w*sup.h) return {};
    auto bodies=Blobs(cf.bodyMask,width,clampRect(0,b.y-5,width,b.y+b.h+5,width,height));
    const auto* component=bodies.largestInside(b);
    if (!component || component->x>b.x || component->x+component->w<stop ||
        component->area<.5*component->w*component->h) return {};
    const double tail=roiX+component->x+component->w-33.5, head=roiX+b.centerX();
    auto cap=tailCap(frame,scores,col,std::max(head+85,tail-180),tail+180);
    if (!cap) for (auto f:cf.circles) {
        const double distance=f.centerX()-b.centerX();
        if (distance>25 && distance<230) return {};
    }
    return Note{colors[col],head,cap?cap->x:tail,double(roiY+center),true,!cap};
}

void detectColor(std::vector<Note>& notes,const TrackImage& frame,ColorFrame& cf,
                 const std::vector<float>& scores,unsigned col) {
    const Color color=colors[col];
    peaks(scores,0,scoreW,12,.58f,[&](int cx,int cy) {
        if (cx+roiX>807 && cx+roiX<1500 && cy>=33 && cy<height-33 &&
            frame.whites(cx-27,cy-27,55,55,30,245)>=160 &&
            frame.count({cx-27,cy-27,55,55},[col](Hsv v){return colored(v,col,45,180);})>.25*55*55 &&
            frame.opaque(col,cx,cy)) {
            const auto duplicate=std::any_of(cf.circles.begin(),cf.circles.end(),
                [cx](Blob b){return std::abs(cx+.5-b.centerX())<20;});
            if (!duplicate) cf.circles.push_back({cx-33,cy-33,67,67,0});
        }
        return false;
    });
    for (auto b:cf.stats) {
        const bool isLong=b.w>100;
        if (isLong && (b.y<=0 || b.h>105))
            if (auto body=coveredBody(cf,col,b)) notes.push_back(*body);
        if (b.h<45 || b.h>(isLong?105:85) || b.w<43 || b.area<1200 || b.y<=0) continue;
        if (b.y+b.h>=height) {
            if (!isLong || b.y>55 || b.area<.5*b.w*b.h) continue;
        } else if (b.area<.38*b.w*b.h) continue;
        const double radius=isLong?33.5:b.w*.5, head=roiX+b.x+radius;
        double tail=roiX+b.x+b.w-radius;
        if (isLong) {
            int first=width;
            for (auto f:cf.circles) if (f.x-b.x>30 && f.x+f.w<=b.x+b.w+2 && std::abs(f.y-b.y)<15) {
                const double cx=roiX+f.centerX();
                notes.push_back({color,cx,cx,roiY+f.centerY(),false});
                first=std::min(first,f.x);
            }
            if (first!=width) tail=touchingTail(cf,first).value_or(roiX+first-10.5);
        }
        if ((!isLong || head>=judgeX+220) && frame.whites(b.x,b.y,std::min(b.w,67),b.h,45,230)<80) continue;
        if (head>=judgeX+220) {
            if (!frame.opaque(col,head-roiX,b.centerY())) continue;
            if (std::any_of(cf.circles.begin(),cf.circles.end(),[head](Blob f){
                return std::abs(head-roiX-f.centerX())<50;
            })) continue;
        }
        bool clipped=b.x+b.w>=width-2;
        if (isLong) {
            if (auto cap=tailCap(frame,scores,col,std::max(head+85,tail-180),tail+180)) tail=cap->x;
            else if (tail>1600) clipped=true;
        }
        notes.push_back({color,head,tail,roiY+b.centerY(),isLong,clipped});
    }
    for (auto b:cf.circles) {
        const double head=roiX+b.centerX();
        const auto same=[=](Note n){return n.color==color && std::abs(n.head-head)<25;};
        const int whites=frame.whites(b.x,b.y,b.w,b.h,45,230);
        if (head>=judgeX+220 && whites>=80) {
            if (auto hold=coloredHold(frame,cf,scores,col,b)) {
                notes.erase(std::remove_if(notes.begin(),notes.end(),same),notes.end());
                notes.push_back(*hold);
            }
        }
        if (b.y>0 && b.y+b.h<height && whites>=80 && !std::any_of(notes.begin(),notes.end(),same))
            notes.push_back({color,head,head,roiY+b.centerY(),false});
    }
    if (auto cap=tailCap(frame,scores,col,650,1800)) {
        const bool known=std::any_of(notes.begin(),notes.end(),[&](Note n){
            return n.color==color && ((n.head>=807 && n.head<cap->x-75) || (n.longNote && std::abs(n.tail-cap->x)<45));
        });
        if (!known) notes.push_back({color,548.5,cap->x,cap->y,true});
    }
}
} // namespace

std::vector<Note> Detector::detect(Reader& reader,std::vector<Pixel>& band,int w,int h) {
    band.clear();
    if (std::min(w,h)<120) return {};
    if (!layout_ || layout_->width!=w || layout_->height!=h) layout_=findLayout(reader,w,h);
    TrackImage image;
    if (!image.capture(reader,layout_.value_or(nominal(w,h)),band)) return {};
    auto high=highPass(image.gray,width,height);
    if (!glyphs_) glyphs_=std::make_unique<Glyphs>();
    std::array<ColorFrame,3> frames;
    for (unsigned col=0;col<3;++col) {
        frames[col].identify(image,col);
        auto& glyph=glyphs_->set[col];
        if (glyph.norm>0) continue;
        for (auto b:frames[col].circles) {
            const int cx=rounded(b.centerX()),cy=rounded(b.centerY());
            if (cx+roiX<=807 || cx+roiX>=1400 || cy<24 || cy+25>height) continue;
            if (image.whites(b.x,b.y,b.w,b.h,30,240)>=80) {
                learnGlyph(glyph,high,width,cx-24,cy-24); break;
            }
        }
    }
    const auto scores=matchGlyphs(glyphs_->set,high,width,height);
    std::vector<Note> notes;
    for (unsigned col=0;col<3;++col) detectColor(notes,image,frames[col],scores[col],col);
    notes.erase(std::remove_if(notes.begin(),notes.end(),[](Note n){return n.head>1500;}),notes.end());
    std::stable_sort(notes.begin(),notes.end(),[](Note a,Note b){return a.head<b.head;});
    return notes;
}

} // namespace lite::rhythm
