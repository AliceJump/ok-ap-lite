#include "pickup.h"

namespace lite {
namespace {

// Key column and selectable rows from the game's 1920x1080 interaction list.
// Capture enough padding for the 32px collect icon even at either end.
constexpr Rect keyColumn{1075, 545, 35, 335};
constexpr Rect interactionList{1075, 527, 136, 371};

class PromptFrame final : public Reader {
public:
    explicit PromptFrame(Image image) : frame(image) {}
    Image read(Rect r) override {
        const int dx = r.x - frame.rect.x, dy = r.y - frame.rect.y;
        if (dx < 0 || dy < 0 || dx + r.w > frame.rect.w || dy + r.h > frame.rect.h) return {};
        return {frame.pixels + dy * frame.stride + dx, frame.stride, r};
    }
private:
    Image frame;
};

} // namespace

bool canPickUp(Reader& reader) {
    const Image image = reader.read(interactionList);
    if (!image || image.stride < image.rect.w) return false;
    // Anchor on the selected key first: the same menu can contain several
    // identical resource icons. Both comparisons must use the same capture.
    PromptFrame frame(image);
    const auto key = findTemplate(frame, "interact_collect_key", keyColumn);
    if (!key) return false;
    // Annotated icon center is (77,-2) from the key center. Allow small
    // variations within that row, well short of the 54px inter-row spacing.
    const Rect iconOnRow{key->x + 49, key->y - 24, 56, 44};
    return findTemplate(frame, "interact_collect", iconOnRow).has_value();
}

} // namespace lite
