#pragma once
#include "../vision.h"
#include "../vision_color.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace lite::combat::image {

struct Tile {
    Image src;
    explicit operator bool() const { return static_cast<bool>(src); }
    unsigned operator()(int x, int y) const { return src.pixels[y * src.stride + x]; }
};
inline Tile crop(Reader& reader, Rect r) {
    Image img = reader.read(r);
    if (!img || img.rect.x != r.x || img.rect.y != r.y || img.rect.w != r.w || img.rect.h != r.h)
        return {};
    return {img};
}
using namespace lite::color;

// Label horizontal runs using eight-neighbour connectivity. A full-frame
// BGR image and a full-frame array of integer component labels are unnecessary.
struct Component {
    int left, top, right, bottom, area;
    long long sumX, sumY;
    int width() const { return right - left; }
    int height() const { return bottom - top; }
};
class Components {
    struct Run {
        int left, right, tag;
    };
    struct Node {
        int parent;
        Component stats;
    };
    std::vector<Run> prev_, curr_;
    std::vector<Node> nodes_;
    int candidate_{};
    int root(int i) {
        while (nodes_[i].parent != i) {
            nodes_[i].parent = nodes_[nodes_[i].parent].parent;
            i = nodes_[i].parent;
        }
        return i;
    }
    static void add(Component& a, const Component& b) {
        a.left = std::min(a.left, b.left);
        a.top = std::min(a.top, b.top);
        a.right = std::max(a.right, b.right);
        a.bottom = std::max(a.bottom, b.bottom);
        a.area += b.area;
        a.sumX += b.sumX;
        a.sumY += b.sumY;
    }

  public:
    void run(int y, int left, int right) {
        const Component value{
            left, y, right, y + 1, right - left, static_cast<long long>(left + right - 1) * (right - left) / 2,
            static_cast<long long>(y) * (right - left)};
        while (candidate_ < static_cast<int>(prev_.size()) && prev_[candidate_].right < left)
            ++candidate_;
        int id = -1;
        for (int i = candidate_; i < static_cast<int>(prev_.size()) && prev_[i].left <= right; ++i) {
            const int p = root(prev_[i].tag);
            if (id < 0)
                id = p;
            else if (p != id) {
                add(nodes_[id].stats, nodes_[p].stats);
                nodes_[p].parent = id;
            }
        }
        if (id < 0) {
            id = static_cast<int>(nodes_.size());
            nodes_.push_back({id, value});
        } else
            add(nodes_[id].stats, value);
        curr_.push_back({left, right, id});
    }
    void nextRow() {
        prev_.swap(curr_);
        curr_.clear();
        candidate_ = 0;
    }
    template <class F> void each(F visit) const {
        for (int i = 0; i < static_cast<int>(nodes_.size()); ++i)
            if (nodes_[i].parent == i)
                visit(nodes_[i].stats);
    }
};
template <class Pixel, class F> void components(int width, int height, Pixel foreground, F visit) {
    Components out;
    for (int y = 0; y < height; ++y) {
        int start = -1;
        for (int x = 0; x <= width; ++x) {
            if (x < width && foreground(x, y)) {
                if (start < 0)
                    start = x;
            } else if (start >= 0) {
                out.run(y, start, x);
                start = -1;
            }
        }
        out.nextRow();
    }
    out.each(visit);
}
} // namespace lite::combat::image
