#include "dialog.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
using namespace lite;

constexpr Rect story{1083, 770, 430, 56};
constexpr Rect tutorial{791, 836, 333, 53};

class Frame final : public Reader {
public:
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(1920 * 1080);
    const char* marker = "";
    bool confirm = false;
    bool unavailable = false;
    int reads = 0;

    Image read(Rect region) override {
        ++reads;
        if (unavailable || region.w <= 0 || region.h <= 0 || region.x < 0 || region.y < 0 ||
            region.x + region.w > 1920 || region.y + region.h > 1080) return {};
        return {pixels.data() + region.y * 1920 + region.x, 1920, region};
    }

    void drawButton(Rect box, std::uint32_t color, int textWidth) {
        // Thin, separated glyph strokes occupy a central band, as on the game buttons.
        const int left = (box.w - textWidth) / 2;
        for (int y = 0; y < box.h; ++y) {
            for (int x = 0; x < box.w; ++x) {
                const bool ink = x >= left && x < left + textWidth && y >= 18 && y < 35 &&
                                 ((x - left) % 15 < 3 || ((x - left) % 15 < 10 && y % 8 < 2));
                pixels[(box.y + y) * 1920 + box.x + x] = ink ? 0xf5f5f5 : color;
            }
        }
    }
};

void require(bool success, const char* description) {
    if (!success) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

void expect(std::optional<Point> click, Point expected, const char* description) {
    require(click && click->x == expected.x && click->y == expected.y, description);
}

void beginDialog(Frame& frame, DialogState& state) {
    frame.marker = "skip_dialog";
    expect(dialogStep(frame, state, 0), {1799, 45}, "Skip did not open a dialog session");
    frame.marker = "";
}
} // namespace

namespace lite {
// The matcher has separate atlas tests. Here template presence changes between frames
// while both text buttons are recognized from actual pixels by the native detector.
std::optional<Point> findTemplate(Reader& reader, const char* name, Rect search) {
    auto& frame = static_cast<Frame&>(reader);
    if (frame.unavailable) return {};
    if (std::strcmp(frame.marker, name) == 0) {
        if (!std::strcmp(name, "skip_dialog")) return Point{1799, 45};
        if (!std::strcmp(name, "tutorial_arrow_right")) return Point{1543, 486};
        if (!std::strncmp(name, "dialog_remember_", 16) &&
            ((search.x == 691 && search.y == 537 && search.w == 231 && search.h == 35) ||
             (search.x == 835 && search.y == 521 && search.w == 115 && search.h == 68)))
            return Point{889, 555};
    }
    if (frame.confirm && !std::strcmp(name, "confirm_button_2") &&
        ((search.x == 1105 && search.y == 641 && search.w == 43 && search.h == 45) ||
         (search.x == 422 && search.y == 559 && search.w == 1075 && search.h == 143)))
        return Point{1126, 663};
    return {};
}
} // namespace lite

int main(int argc, char** argv) {
    Frame frame;
    DialogState state;
    beginDialog(frame, state);
    frame.marker = "dialog_remember_uncheck";
    frame.confirm = true;
    require(!dialogStep(frame, state, 100), "clicks repeated during initial debounce");
    expect(dialogStep(frame, state, 180), {889, 555}, "checkbox must precede confirmation");
    frame.marker = "dialog_remember_check";
    frame.confirm = false;
    require(!dialogStep(frame, state, 600), "checkbox settle interval ignored");
    require(!dialogStep(frame, state, 681), "checkbox alone was treated as a confirmation");
    frame.confirm = true;
    expect(dialogStep(frame, state, 850), {1126, 663}, "checked + confirm on same frame did not confirm");
    frame.marker = "";
    require(!dialogStep(frame, state, 1400), "reused previous checked flag when checkbox vanished");
    frame.marker = "dialog_remember_check";
    require(!dialogStep(frame, state, 2100), "expired session clicked another confirmation");
    frame.marker = "";
    require(!dialogStep(frame, state, 2150), "unrelated confirmation reused the old dialog");
    frame.confirm = false;

    // Generic Confirm Popup switch (off ignores, on checks remember box first then confirms).
    state = {};
    frame.marker = "dialog_remember_uncheck";
    frame.confirm = true;
    require(!dialogStep(frame, state, 200, nullptr, CollectionLanguage::zhCN, false),
            "generic confirm popup clicked while option disabled");
    expect(dialogStep(frame, state, 200, nullptr, CollectionLanguage::zhCN, true), {889, 555},
           "confirmPopup did not check unchecked remember checkbox first");
    frame.marker = "dialog_remember_check";
    expect(dialogStep(frame, state, 500, nullptr, CollectionLanguage::zhCN, true), {1126, 663},
           "confirmPopup did not click confirm button once checkbox checked");
    frame.marker = "";
    frame.confirm = false;

    // Open skip popup recovery outside a session requires OCR confirmation of skip_story_prompt.
    struct MockOcr final : CollectionRecognizer {
        OcrResult res{};
        OcrResult read(Image, CollectionLanguage, double) override { return res; }
    } mockOcr;
    state = {};
    frame.marker = "dialog_remember_uncheck";
    frame.confirm = true;
    mockOcr.res = {OcrStatus::ready, {{L"是否确认退出游戏？", 0.99, {}}}};
    require(!dialogStep(frame, state, 200, &mockOcr, CollectionLanguage::zhCN),
            "open skip popup clicked non-story confirmation");
    mockOcr.res = {OcrStatus::ready, {{L"是否确认跳过本段剧情？", 0.99, {}}}};
    expect(dialogStep(frame, state, 300, &mockOcr, CollectionLanguage::zhCN), {889, 555},
           "open skip popup did not click remember checkbox when story prompt matched");
    frame.marker = "dialog_remember_check";
    expect(dialogStep(frame, state, 900, &mockOcr, CollectionLanguage::zhCN), {1126, 663},
           "resumed open skip popup did not confirm once checked");
    frame.marker = "";
    frame.confirm = false;
    for (const wchar_t* sample : {L"是否跳过当前剧情？", L"是否跳過此段劇情？", L"Skip this story scene?",
                                  L"現在のストーリーをスキップしますか？", L"현재 스토리를 건너뛰시겠습니까?",
                                  L"¿Omitir la historia actual?"}) {
        require(matchesSkipStoryPrompt(sample), "skip_story_prompt matcher missed a localized prompt");
    }
    for (const wchar_t* negative : {L"是否确认退出游戏？", L"Skippy story", L"Omitir tutorial"}) {
        require(!matchesSkipStoryPrompt(negative), "skip_story_prompt matcher accepted an unrelated prompt");
    }

    for (int width : {95, 215, 297, 344}) {
        state = {};
        beginDialog(frame, state);
        frame.drawButton(story, 0x333336, width);
        expect(dialogStep(frame, state, 200), {1298, 798}, "CN/JP story text not recognized");
    }
    state = {};
    frame.marker = "";
    require(!dialogStep(frame, state, 200), "unrelated text button clicked outside story session");
    beginDialog(frame, state);
    frame.drawButton(story, 0xa5a5a5, 290);
    require(!dialogStep(frame, state, 200), "light backdrop accepted as dark story button");
    frame.drawButton(story, 0x333336, 0);
    require(!dialogStep(frame, state, 400), "empty story button accepted");

    state = {};
    frame.marker = "tutorial_arrow_right";
    expect(dialogStep(frame, state, 300), {1543, 486}, "tutorial arrow did not advance");
    frame.drawButton(tutorial, 0x242e2e, 82);
    expect(dialogStep(frame, state, 501), {957, 862}, "tutorial close must win over arrow");
    frame.marker = "";
    frame.drawButton(tutorial, 0x2e2424, 82);
    require(!dialogStep(frame, state, 701), "wrong-hue tutorial backdrop accepted");
    frame.unavailable = true;
    require(!dialogStep(frame, state, 901), "click produced without image");

    // Optional real screenshot check. Supply its 430x56 0x00RRGGBB uint32 story ROI.
    if (argc == 2) {
        Frame capture;
        std::ifstream input(argv[1], std::ios::binary);
        for (int y = story.y; y < story.y + story.h; ++y) {
            input.read(reinterpret_cast<char*>(capture.pixels.data() + y * 1920 + story.x),
                       story.w * sizeof(std::uint32_t));
        }
        require(bool(input), "unable to read screenshot story ROI");
        state = {};
        beginDialog(capture, state);
        expect(dialogStep(capture, state, 300), {1298, 798}, "real screenshot story button missing");
    }
    return 0;
}
