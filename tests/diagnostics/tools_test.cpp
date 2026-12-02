#include "diagnostics/tools.h"
#include "local_files.h"
#include "native_png.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
using namespace lite;
using namespace lite::daily;
using namespace lite::diagnostics;
namespace fs = std::filesystem;
struct Fake : Frame, Reader {
    std::vector<unsigned> img = std::vector<unsigned>(1920 * 1080, 0x123456);
    bool target = false, ocrTarget = false, atMain = false;
    Reader& pixels() override { return *this; }
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        return {img.data() + 1920 * r.y + r.x, 1920, r};
    }
    std::optional<Rect> find(const char* n, Rect, Filter, double) override {
        std::string_view name(n);
        if (target && name == "account_switch")
            return Rect{1000, 500, 20, 12};
        if (atMain && name == "char_button")
            return Rect{10, 20, 20, 12};
        return {};
    }
    std::vector<TextHit> ocr(Rect) override {
        return ocrTarget ? std::vector<TextHit>{{L"account_switch", 1, {1020, 510, 30, 12}}}
                         : std::vector<TextHit>{};
    }
    bool loading() override { return false; }
    void fill(Rect r, unsigned p) {
        for (int i = 0; i < r.h; ++i)
            std::fill_n(img.begin() + (r.y + i) * 1920 + r.x, r.w, p);
    }
};
void require(bool v, const char* s) {
    if (!v)
        throw std::runtime_error(s);
}
void test(const fs::path& temp) {
    Run run(temp);
    Options o;
    Navigation nav;
    Fake frame;
    run.start(Tool::screenshot, o, 10);
    require(run.step(frame, nav, 300).status == Status::running && run.screenshotFile().empty(),
            "delay before capture");
    require(run.step(frame, nav, 510).status == Status::done && fs::exists(run.screenshotFile()),
            "complete screenshot");
    require(!dispatchClick(nullptr, {}, Method::post), "invalid targets never generate input");
    for (Method m : {Method::post, Method::foregroundPost, Method::pynput, Method::pydirect, Method::altClick}) {
        o.method = m;
        run.start(Tool::interaction, o, 1000);
        const bool imageMethod=m==Method::post || m==Method::foregroundPost;
        frame.target=!imageMethod;
        frame.ocrTarget=imageMethod;
        require(run.step(frame,nav,1500).action.kind==Action::Kind::none,
                "unrelated OCR/template result bypassed the selected diagnostic");
        frame.target = imageMethod;
        frame.ocrTarget = !imageMethod;
        auto a = run.step(frame, nav, 1700);
        require(a.action.kind == Action::Kind::click &&
                    a.action.position.x == (m == Method::post || m == Method::foregroundPost ? 1010 : 1035),
                "interaction target selection");
        run.acknowledge(false);
        require(run.step(frame, nav, 1900).action.kind == Action::Kind::click, "rejected input is retried");
        run.acknowledge(true);
        require(run.step(frame, nav, 2100).status == Status::done, "input acknowledged");
    }
    o.method = Method::post;
    run.start(Tool::interaction, o, 1000);
    frame.target = false;
    frame.ocrTarget = false;
    require(run.step(frame, nav, 12000).status == Status::failed, "interaction timeout");
    o.target = Page::main;
    run.start(Tool::navigation, o, 1000);
    frame.atMain = true;
    require(run.step(frame, nav, 1000).status == Status::done, "registered navigation target");
    o.bandDurationMs = 800;
    o.bandIntervalMs = 100;
    o.saveBands = true;
    frame.fill({1314, 380, 12, 49}, 0xdddddd);
    frame.fill({1320, 600, 5, 11}, 0xeeeeee);
    run.start(Tool::bands, o, 1000);
    auto b = run.step(frame, nav, 1000);
    require(b.status == Status::running && b.nextMs == 100, "band interval");
    auto has = [&](const char* feat) {
        const auto& boxes = run.boxes();
        return std::any_of(boxes.begin(), boxes.end(), [&](const auto& e) { return e.feature == feat; });
    };
    require(has("treasure_roi") && has("treasure_band") && has("rej_area"),
            "accepted and rejected bands published");
    require(fs::exists(run.screenshotFile()), "save first matching band");
    const auto first = run.screenshotFile();
    run.step(frame, nav, 1100);
    require(run.screenshotFile() == first, "screenshot saved only once");
    auto stem = first.stem().wstring();
    stem.resize(stem.size() - 9);
    const auto side = first.parent_path() / (stem + L"_boxes.json");
    std::ifstream f(side);
    std::string data{std::istreambuf_iterator<char>(f), {}};
    require(data.find("treasure_band") != data.npos && data.find("rej_area") != data.npos,
            "renderable box sidecar");
    require(run.step(frame, nav, 1800).status == Status::done, "finite diagnostic");
    o.showRejected = false;
    o.saveBands = false;
    run.start(Tool::bands, o, 2000);
    run.step(frame, nav, 2000);
    require(!has("rej_area") && has("treasure_band") && run.screenshotFile().empty(),
            "disable rejected overlays and screenshot");
}
} // namespace
int main() {
    const auto root =
        fs::temp_directory_path() / (L"ok-ap-diagnostics-test-" + files::fromUtf8(files::uniqueId()));
    if (!fs::create_directory(root))
        return 1;
    int rc = 0;
    try {
        test(root);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "debug tools: %s\n", e.what());
        rc = 1;
    }
    std::error_code ec;
    for (fs::directory_iterator i(root, ec), end; !ec && i != end; i.increment(ec))
        fs::remove(i->path(), ec);
    fs::remove(root, ec);
    return rc;
}
