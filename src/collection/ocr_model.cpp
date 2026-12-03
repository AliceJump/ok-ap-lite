#include "ocr_model.h"
#include "engine/okap_ocr.h"
#include "ocr_boxes.h"
#include "resources.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace lite::collection {
namespace {
using Pixel = std::uint32_t;
std::wstring wide(const std::string& utf8) {
    if (utf8.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                                nullptr, 0);
    if (!n)
        throw std::runtime_error("Invalid UTF-8 in OCR dictionary");
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}
Pixel interpolate(Image im, double x, double y) {
    x = std::clamp(x, 0., double(im.rect.w - 1));
    y = std::clamp(y, 0., double(im.rect.h - 1));
    const int ix = static_cast<int>(x), iy = static_cast<int>(y);
    const int nx = std::min(ix + 1, im.rect.w - 1), ny = std::min(iy + 1, im.rect.h - 1);
    const double fx = x - ix, fy = y - iy;
    const Pixel a = im.pixels[iy * im.stride + ix], b = im.pixels[iy * im.stride + nx],
                c = im.pixels[ny * im.stride + ix], d = im.pixels[ny * im.stride + nx];
    Pixel result = 0;
    for (int s : {0, 8, 16}) {
        const double top = ((a >> s) & 255) * (1 - fx) + ((b >> s) & 255) * fx;
        const double bottom = ((c >> s) & 255) * (1 - fx) + ((d >> s) & 255) * fx;
        result |= static_cast<unsigned>(std::nearbyint(top * (1 - fy) + bottom * fy)) << s;
    }
    return result;
}
struct Request {
    const std::atomic<std::uint64_t>& generation;
    std::uint64_t id;
    const std::atomic<bool>& terminate;
    bool stopped() const {
        return terminate.load(std::memory_order_acquire) || generation.load(std::memory_order_acquire) != id;
    }
};
struct ResultView {
    const float* data{};
    std::int64_t dims[8]{};
    int rank{};
};
} // namespace

struct OcrModel::State {
    bool korean;
    Library runtime;
    explicit State(bool useKorean) : korean(useKorean), runtime(L"okap-ocr.dll", useKorean) {}
    decltype(&okap_ocr_free) freeFn{};
    decltype(&okap_ocr_run) runFn{};
    OkapOcrModel* detection{};
    OkapOcrModel* recognition{};
    std::mutex controlLock;
    std::atomic<bool> terminate{};
    std::wstring dictChars;
    std::vector<std::uint32_t> dictOffsets;

    std::size_t dictClasses() const { return dictOffsets.empty() ? 0 : dictOffsets.size() - 1; }
    void appendGlyph(const std::wstring& s) {
        dictChars.append(s);
        dictOffsets.push_back(static_cast<std::uint32_t>(dictChars.size()));
    }

    void open() {
        auto abi = runtime.function<decltype(&okap_ocr_abi)>("okap_ocr_abi");
        auto load = runtime.function<decltype(&okap_ocr_load)>("okap_ocr_load");
        freeFn = runtime.function<decltype(&okap_ocr_free)>("okap_ocr_free");
        runFn = runtime.function<decltype(&okap_ocr_run)>("okap_ocr_run");
        if (!abi || !load || !freeFn || !runFn || abi() != 1)
            throw std::runtime_error("Native OCR runtime unavailable");
        char err[256]{};
        const auto& folder = runtime.modelDirectory();
        detection = load((runtime.directory() / L"det.oknn").c_str(), err, static_cast<unsigned>(sizeof(err)));
        if (!detection)
            throw std::runtime_error(err[0] ? err : "Failed to load det.oknn");
        recognition = load((folder / (korean ? L"rec-ko.oknn" : L"rec.oknn")).c_str(), err,
                           static_cast<unsigned>(sizeof(err)));
        if (!recognition)
            throw std::runtime_error(err[0] ? err : "Failed to load recognition model");

        std::ifstream chars(folder / (korean ? L"ko-dict.txt" : L"ppocrv6_dict.txt"), std::ios::binary);
        if (!chars)
            throw std::runtime_error("OCR dictionary missing");
        dictOffsets.push_back(0);
        appendGlyph({});
        std::string row;
        while (std::getline(chars, row)) {
            if (!row.empty() && row.back() == '\r')
                row.pop_back();
            appendGlyph(wide(row));
        }
        appendGlyph(L" ");
        if (dictClasses() < 3)
            throw std::runtime_error("Empty OCR dictionary");
    }
    ~State() {
        if (freeFn) {
            if (recognition)
                freeFn(recognition);
            if (detection)
                freeFn(detection);
        }
    }
    bool run(OkapOcrModel* model, const std::vector<float>& input, int w, int h, const Request& request,
             ResultView& out) {
        if (request.stopped())
            return false;
        char err[256]{};
        const int rc = runFn(model, input.data(), 1, 3, h, w, &terminate, &out.data, out.dims, &out.rank, err,
                             static_cast<unsigned>(sizeof(err)));
        if (rc == 0 || request.stopped())
            return false;
        if (rc < 0)
            throw std::runtime_error(err[0] ? err : "Native OCR execution error");
        return true;
    }
    std::vector<TextBox> boxes(Image source, const Request& request) {
        const int sw = source.rect.w, sh = source.rect.h;
        const double scale = std::min(1., 960. / std::max(sw, sh));
        const int w = std::max(32, static_cast<int>(std::nearbyint(static_cast<int>(sw * scale) / 32.)) * 32);
        const int h = std::max(32, static_cast<int>(std::nearbyint(static_cast<int>(sh * scale) / 32.)) * 32);
        std::vector<float> image(3 * w * h);
        constexpr double means[]{.485, .456, .406}, deviations[]{.229, .224, .225};
        for (int y = 0; y < h; ++y) {
            if (request.stopped())
                return {};
            for (int x = 0; x < w; ++x) {
                auto pixel = interpolate(source, (x + .5) * sw / w - .5, (y + .5) * sh / h - .5);
                for (int c = 0; c < 3; ++c)
                    image[(c * h + y) * w + x] =
                        static_cast<float>((((pixel >> (8 * c)) & 255) / 255. - means[c]) / deviations[c]);
            }
        }
        ResultView out;
        if (!run(detection, image, w, h, request, out))
            return {};
        if (out.rank != 4 || out.dims[0] != 1 || out.dims[1] != 1 || out.dims[2] < 1 || out.dims[3] < 1 ||
            out.dims[2] > 4096 || out.dims[3] > 4096)
            throw std::runtime_error("Unexpected OCR detector output shape");
        return textBoxes(out.data, static_cast<int>(out.dims[3]), static_cast<int>(out.dims[2]), sw, sh);
    }
    OcrLine readLine(Image source, const TextBox& box, const Request& request) {
        const auto& p = box.corners;
        auto length = [](OcrPoint a, OcrPoint b) { return std::hypot(a.x - b.x, a.y - b.y); };
        const int cropW = std::max(1, static_cast<int>(std::max(length(p[0], p[1]), length(p[2], p[3]))));
        const int cropH = std::max(1, static_cast<int>(std::max(length(p[0], p[3]), length(p[1], p[2]))));
        const bool vertical = cropH >= 1.5 * cropW;
        const int h = 48, actualW = static_cast<int>(
                              std::ceil(h * (vertical ? double(cropH) / cropW : double(cropW) / cropH)));
        const int w = std::max(320, actualW);
        if (w > 16384)
            return {};
        std::vector<float> image(3 * w * h);
        for (int y = 0; y < h; ++y) {
            if (request.stopped())
                return {};
            for (int x = 0; x < actualW; ++x) {
                const double u = vertical ? 1. - (y + .5) / h : (x + .5) / actualW;
                const double v = vertical ? (x + .5) / actualW : (y + .5) / h;
                auto blend = [&](double a, double b, double c, double d) {
                    return (a * (1 - u) + b * u) * (1 - v) + (d * (1 - u) + c * u) * v;
                };
                auto px = interpolate(source, blend(p[0].x, p[1].x, p[2].x, p[3].x),
                                      blend(p[0].y, p[1].y, p[2].y, p[3].y));
                for (int c = 0; c < 3; ++c)
                    image[(c * h + y) * w + x] = static_cast<float>(((px >> (c * 8)) & 255) / 127.5 - 1);
            }
        }
        ResultView out;
        if (!run(recognition, image, w, h, request, out))
            return {};
        const auto classes = dictClasses();
        if (out.rank != 3 || out.dims[0] != 1 || out.dims[1] <= 0 ||
            out.dims[2] != static_cast<int64_t>(classes))
            throw std::runtime_error("OCR dictionary/model mismatch");
        OcrLine line{L"", 0, box.bounds};
        std::size_t previous = 0, characters = 0;
        for (int64_t t = 0; t < out.dims[1]; ++t) {
            const auto* begin = out.data + t * classes;
            const auto* best = std::max_element(begin, begin + classes);
            const auto id = static_cast<std::size_t>(best - begin);
            if (id && id != previous) {
                const auto off = dictOffsets[id], end = dictOffsets[id + 1];
                line.text.append(dictChars.data() + off, end - off);
                line.confidence += *best;
                ++characters;
            }
            previous = id;
        }
        if (characters)
            line.confidence /= characters;
        return line;
    }
};

OcrModel::OcrModel(CollectionLanguage language)
    : state_(std::make_unique<State>(language == CollectionLanguage::koKR)) {
    state_->open();
}
OcrModel::~OcrModel() = default;
bool OcrModel::supports(CollectionLanguage language) const {
    return state_->korean == (language == CollectionLanguage::koKR);
}
void OcrModel::cancel() {
    auto& s = *state_;
    std::lock_guard<std::mutex> guard(s.controlLock);
    s.terminate.store(true, std::memory_order_release);
}
OcrResult OcrModel::recognize(Image source, double scale, const std::atomic<std::uint64_t>& generation,
                              std::uint64_t job) {
    auto& s = *state_;
    {
        std::lock_guard<std::mutex> guard(s.controlLock);
        if (generation.load(std::memory_order_acquire) != job)
            return {OcrStatus::pending, {}};
        s.terminate.store(false, std::memory_order_release);
    }
    const Request request{generation, job, s.terminate};
    if (!source || !std::isfinite(scale) || scale <= 0 || source.stride < source.rect.w ||
        source.rect.w < 1 || source.rect.h < 1 || scale * std::max(source.rect.w, source.rect.h) > 16384)
        return {};
    const auto original = source.rect;
    std::vector<Pixel> resized;
    source.rect.x = source.rect.y = 0;
    if (scale != 1) {
        const int w = std::max(1, static_cast<int>(std::nearbyint(original.w * scale)));
        const int h = std::max(1, static_cast<int>(std::nearbyint(original.h * scale)));
        resized.resize(static_cast<std::size_t>(w) * h);
        for (int y = 0; y < h; ++y) {
            if (request.stopped())
                return {OcrStatus::pending, {}};
            for (int x = 0; x < w; ++x)
                resized[y * w + x] =
                    interpolate(source, (x + .5) * original.w / w - .5, (y + .5) * original.h / h - .5);
        }
        source = {resized.data(), w, {0, 0, w, h}};
    }
    auto boxes = s.boxes(source, request);
    OcrResult result{OcrStatus::ready, {}};
    for (const auto& box : boxes) {
        if (request.stopped())
            return {OcrStatus::pending, {}};
        auto line = s.readLine(source, box, request);
        if (line.text.empty() || line.confidence < .5)
            continue;
        line.box = {original.x + static_cast<int>(std::nearbyint(line.box.x / scale)),
                    original.y + static_cast<int>(std::nearbyint(line.box.y / scale)),
                    static_cast<int>(std::nearbyint(line.box.w / scale)),
                    static_cast<int>(std::nearbyint(line.box.h / scale))};
        result.lines.push_back(std::move(line));
    }
    if (request.stopped())
        return {OcrStatus::pending, {}};
    return result;
}
} // namespace lite::collection
