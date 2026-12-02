#include "daily/session.h"
#include "native_png.h"
#include "job_numbers.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace lite;
namespace fs = std::filesystem;
// A lost mutex during resume can block inside a single tick before the replay's clock advances.
class ReplayDeadline {
    std::promise<void> finished_;
    std::thread watcher_{[done=finished_.get_future()]() mutable {
        if(done.wait_for(std::chrono::seconds(120))==std::future_status::timeout) {
            std::fputs("Order session timed out during the release-object replay.\n",stderr);
            std::_Exit(124);
        }
    }};
public:
    ~ReplayDeadline(){finished_.set_value();watcher_.join();}
};
void check(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}
class RecordedBoard final : public Reader {
  public:
    explicit RecordedBoard(const fs::path& dir) {
        NativePng decoder;
        auto paste = [&](const wchar_t* name, Rect r) {
            std::vector<std::uint32_t> patch(static_cast<std::size_t>(r.w) * r.h);
            check(decoder.read(dir / name, patch.data(), r.w, r.h), "missing upstream order screenshot");
            for (int y = 0; y < r.h; ++y)
                std::copy_n(patch.data() + y * r.w, r.w, image_.data() + (r.y + y) * 1920 + r.x);
        };
        paste(L"ja_board.jpg", {615, 77, 1245, 536});
        paste(L"board-marker.png", {35, 897, 110, 109});
    }
    Image read(Rect r) override {
        if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || r.x + r.w > 1920 || r.y + r.h > 1080)
            return {};
        if (r.w == 1920 && r.h == 1080) {
            // The production reader captures a new frame on every Session tick.
            // Keep the recorded panel moving even while a request is in flight.
            ++tick_;
            image_[835 * 1920 + 1800] = tick_ * 0x010101u;
            image_[118 * 1920 + 1400] = tick_ * 0x010103u;
        }
        return {image_.data() + r.y * 1920 + r.x, 1920, r};
    }

  private:
    unsigned tick_{};
    std::vector<std::uint32_t> image_ = std::vector<std::uint32_t>(1920 * 1080);
};
} // namespace
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    ReplayDeadline deadline;
    try {
        using namespace lite;
        RecordedBoard board(argv[1]);
        daily::Session session(jobs::homeOrders);
        GameOcr ocr;
        daily::AccountStore unused(fs::temp_directory_path() / L"okap-order-session-unused.json");
        const auto deadline = GetTickCount64() + 90000;
        int scrolls = 0;
        while (GetTickCount64() < deadline) {
            const auto now = GetTickCount64();
            const auto t = session.advance(nullptr, board, ocr, CollectionLanguage::jaJP, {}, {}, {}, {},
                                           false, unused, now);
            if (t.status == daily::Status::failed) {
                std::fwprintf(stderr, L"Order session: %ls\n", t.detail);
                return 1;
            }
            if (t.status == daily::Status::done) {
                check(scrolls >= 2 && std::wstring_view(t.detail).find(L"已提交 0 单，剩余 4 单") !=
                                          std::wstring_view::npos,
                      "registered job did not finish the four Japanese orders");
                std::puts("Job 5 ran the verified vision and real OCR through Session, resumed its board "
                          "scan, and left four unready ordinary orders intact.");
                return 0;
            }
            if (t.action.kind != daily::Action::Kind::none) {
                check(t.action.kind == daily::Action::Kind::scroll && t.action.value == 60,
                      "ordinary unready cards must not receive any modifying actions");
                session.acknowledge(true);
                if (++scrolls == 1) {
                    session.suspend(now);
                    ocr.cancel();
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(t.nextMs, 1u, 35u)));
        }
        throw std::runtime_error("registered home-order session did not finish");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Order session: %s\n", e.what());
        return 1;
    }
}
