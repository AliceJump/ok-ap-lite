#include "dialog.h"

#include "text_button.h"

namespace lite {
namespace {

// 1920x1080 versions of SkipDialogTask's boxes, including the wide Japanese text.
constexpr Rect storyBox{1083, 770, 430, 56};
constexpr Rect closeBox{791, 836, 333, 53};
// Include the full COCO unchecked crop (x=879, width=21) at the right edge.
constexpr Rect rememberBox{829, 543, 72, 25};
constexpr Rect confirmBox{1105, 641, 43, 45};

constexpr auto storyStyle = darkTextButton(.15,.85,.70);
constexpr TextButtonStyle closeStyle{{0,0,200,180,25,255},{84,40,34,96,68,52},.30,.70,.75,1.2};

} // namespace

std::optional<Point> dialogStep(Reader& reader, DialogState& state, std::uint64_t now) {
    if (now < state.nextCheck) return {};
    const bool sameSession=now<state.dialogUntil && now<state.sessionLimit;
    if(!sameSession) state.rememberChecked=false;
    if (auto skip = findTemplate(reader, "skip_dialog")) {
        if(!sameSession) state.sessionLimit=now+5000;
        state.dialogUntil = now + 1000;
        state.nextCheck = now + 150;
        return skip;
    }

    if (sameSession) {
        if (auto unchecked = findTemplate(reader, "dialog_remember_uncheck", rememberBox)) {
            state.dialogUntil = now + 1000;
            state.nextCheck = now + 500;
            return unchecked;
        }
        if(findTemplate(reader,"dialog_remember_check",rememberBox)) state.rememberChecked=true;
        auto confirm = findTextButton(reader, storyBox, storyStyle);
        if (!confirm && state.rememberChecked)
            confirm = findTemplate(reader, "confirm_button_2", confirmBox);
        if (confirm) {
            state.dialogUntil = now + 1000;
            state.nextCheck = now + 150;
        }
        return confirm;
    }

    auto tutorial = findTextButton(reader, closeBox, closeStyle);
    if (!tutorial) tutorial = findTemplate(reader, "tutorial_arrow_right");
    if (tutorial) state.nextCheck = now + 150;
    return tutorial;
}

} // namespace lite
