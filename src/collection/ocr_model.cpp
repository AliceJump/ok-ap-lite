#include "ocr_model.h"
#include "ocr_boxes.h"
#include "resources.h"
#include "vendor/onnxruntime_c_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <mutex>
#include <stdexcept>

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
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(),
                        n);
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
struct Tensor {
    const OrtApi* api;
    OrtValue* value{};
    std::vector<int64_t> shape;
    float* data{};
    explicit Tensor(const OrtApi* api) : api(api) {}
    Tensor(const Tensor&) = delete;
    Tensor(Tensor&& other) noexcept
        : api(other.api), value(other.value), shape(std::move(other.shape)), data(other.data) {
        other.value = nullptr;
    }
    ~Tensor() {
        if (value)
            api->ReleaseValue(value);
    }
};
struct Request {
    const std::atomic<std::uint64_t>& generation;
    std::uint64_t id;
    bool stopped() const { return generation.load(std::memory_order_acquire) != id; }
};
} // namespace

struct OcrModel::State {
    bool korean;
    Library runtime;
    explicit State(bool useKorean) : korean(useKorean), runtime(L"onnxruntime.dll", useKorean) {}
    const OrtApi* api{};
    OrtEnv* env{};
    OrtSessionOptions* options{};
    OrtSession* detection{};
    OrtSession* recognition{};
    OrtMemoryInfo* memory{};
    OrtRunOptions* control{};
    std::array<std::string, 2> inputNames, outputNames;
    std::mutex controlLock;
    std::vector<std::wstring> dict;
    void check(OrtStatus* status) const {
        if (status) {
            std::string reason = api->GetErrorMessage(status);
            api->ReleaseStatus(status);
            throw std::runtime_error(reason);
        }
    }
    void open() {
        auto get = runtime.function<decltype(&OrtGetApiBase)>("OrtGetApiBase");
        if (!get || !(api = get()->GetApi(ORT_API_VERSION)))
            throw std::runtime_error("Native OCR runtime unavailable");
        check(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "ok-ap-lite", &env));
        check(api->DisableTelemetryEvents(env));
        check(api->CreateSessionOptions(&options));
        check(api->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_EXTENDED));
        check(api->SetIntraOpNumThreads(options, 2));
        check(api->SetInterOpNumThreads(options, 1));
        check(api->AddSessionConfigEntry(options, "session.intra_op.allow_spinning", "0"));
        check(api->DisableCpuMemArena(options));
        check(api->DisableMemPattern(options));
        const auto& folder = runtime.modelDirectory();
        check(api->CreateSession(env, (runtime.directory() / L"det.onnx").c_str(), options, &detection));
        check(api->CreateSession(env, (folder / (korean ? L"rec-ko.onnx" : L"rec.onnx")).c_str(), options,
                                 &recognition));
        OrtAllocator* allocator{};
        check(api->GetAllocatorWithDefaultOptions(&allocator));
        const std::array<OrtSession*, 2> sessions{detection, recognition};
        for (std::size_t i = 0; i < sessions.size(); ++i) {
            char* name{};
            check(api->SessionGetInputName(sessions[i], 0, allocator, &name));
            inputNames[i] = name;
            allocator->Free(allocator, name);
            check(api->SessionGetOutputName(sessions[i], 0, allocator, &name));
            outputNames[i] = name;
            allocator->Free(allocator, name);
        }
        check(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
        check(api->CreateRunOptions(&control));
        std::ifstream chars(folder / (korean ? L"ko-dict.txt" : L"ppocrv6_dict.txt"), std::ios::binary);
        if (!chars)
            throw std::runtime_error("OCR dictionary missing");
        dict.emplace_back();
        std::string row;
        while (std::getline(chars, row)) {
            if (!row.empty() && row.back() == '\r')
                row.pop_back();
            dict.push_back(wide(row));
        }
        dict.emplace_back(L" ");
        if (dict.size() < 3)
            throw std::runtime_error("Empty OCR dictionary");
    }
    ~State() {
        if (!api)
            return;
        if (control)
            api->ReleaseRunOptions(control);
        if (memory)
            api->ReleaseMemoryInfo(memory);
        if (recognition)
            api->ReleaseSession(recognition);
        if (detection)
            api->ReleaseSession(detection);
        if (options)
            api->ReleaseSessionOptions(options);
        if (env)
            api->ReleaseEnv(env);
    }
    Tensor run(OrtSession* session, std::vector<float>& input, int w, int h, const Request& request) {
        const int64_t dims[]{1, 3, h, w};
        Tensor source(api), out(api);
        if (request.stopped()) return out;
        check(api->CreateTensorWithDataAsOrtValue(memory, input.data(), input.size() * sizeof(float), dims, 4,
                                                  ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &source.value));
        const auto index = session == detection ? 0u : 1u;
        const char* inName = inputNames[index].c_str();
        const char* outName = outputNames[index].c_str();
        const OrtValue* in = source.value;
        auto* status = api->Run(session, control, &inName, &in, 1, &outName, 1, &out.value);
        if (request.stopped()) {
            if (status) api->ReleaseStatus(status);
            return Tensor(api);
        }
        check(status);
        OrtTensorTypeAndShapeInfo* infoRaw{};
        check(api->GetTensorTypeAndShape(out.value, &infoRaw));
        std::unique_ptr<OrtTensorTypeAndShapeInfo, decltype(api->ReleaseTensorTypeAndShapeInfo)> info(
            infoRaw, api->ReleaseTensorTypeAndShapeInfo);
        size_t count{};
        check(api->GetDimensionsCount(info.get(), &count));
        out.shape.resize(count);
        check(api->GetDimensions(info.get(), out.shape.data(), count));
        check(api->GetTensorMutableData(out.value, reinterpret_cast<void**>(&out.data)));
        return out;
    }
    std::vector<TextBox> boxes(Image source, const Request& request) {
        const int sw = source.rect.w, sh = source.rect.h;
        const double scale = std::min(1., 960. / std::max(sw, sh));
        const int w = std::max(32, static_cast<int>(std::nearbyint(static_cast<int>(sw * scale) / 32.)) * 32);
        const int h = std::max(32, static_cast<int>(std::nearbyint(static_cast<int>(sh * scale) / 32.)) * 32);
        std::vector<float> image(3 * w * h);
        constexpr double means[]{.485, .456, .406}, deviations[]{.229, .224, .225};
        for (int y = 0; y < h; ++y) {
            if (request.stopped()) return {};
            for (int x = 0; x < w; ++x) {
                auto pixel = interpolate(source, (x + .5) * sw / w - .5, (y + .5) * sh / h - .5);
                for (int c = 0; c < 3; ++c)
                    image[(c * h + y) * w + x] =
                        static_cast<float>((((pixel >> (8 * c)) & 255) / 255. - means[c]) / deviations[c]);
            }
        }
        auto out = run(detection, image, w, h, request);
        if (!out.value) return {};
        if (out.shape.size() != 4 || out.shape[0] != 1 || out.shape[1] != 1 || out.shape[2] < 1 ||
            out.shape[3] < 1 || out.shape[2] > 4096 || out.shape[3] > 4096)
            throw std::runtime_error("Unexpected OCR detector output shape");
        return textBoxes(out.data, static_cast<int>(out.shape[3]), static_cast<int>(out.shape[2]), sw, sh);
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
            if (request.stopped()) return {};
            for (int x = 0; x < actualW; ++x) {
                // Rectify the rotated DB rectangle before CTC recognition. A
                // vertical crop is rotated counter-clockwise, as in PaddleOCR.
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
        auto out = run(recognition, image, w, h, request);
        if (!out.value) return {};
        if (out.shape.size() != 3 || out.shape[0] != 1 || out.shape[1] <= 0 ||
            out.shape[2] != static_cast<int64_t>(dict.size()))
            throw std::runtime_error("OCR dictionary/model mismatch");
        const auto classes = static_cast<std::size_t>(out.shape[2]);
        OcrLine line{L"", 0, box.bounds};
        std::size_t previous = 0, characters = 0;
        for (int64_t t = 0; t < out.shape[1]; ++t) {
            const auto* begin = out.data + t * classes;
            const auto* best = std::max_element(begin, begin + classes);
            const auto id = static_cast<std::size_t>(best - begin);
            if (id && id != previous) {
                line.text += dict[id];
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
    if (s.control) {
        if (auto* status = s.api->RunOptionsSetTerminate(s.control))
            s.api->ReleaseStatus(status);
    }
}
OcrResult OcrModel::recognize(Image source, double scale, const std::atomic<std::uint64_t>& generation,
                              std::uint64_t job) {
    auto& s = *state_;
    const Request request{generation, job};
    {
        std::lock_guard<std::mutex> guard(s.controlLock);
        if (request.stopped()) return {OcrStatus::pending, {}};
        s.check(s.api->RunOptionsUnsetTerminate(s.control));
    }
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
            if (request.stopped()) return {OcrStatus::pending, {}};
            for (int x = 0; x < w; ++x)
                resized[y * w + x] =
                    interpolate(source, (x + .5) * original.w / w - .5, (y + .5) * original.h / h - .5);
        }
        source = {resized.data(), w, {0, 0, w, h}};
    }
    auto boxes = s.boxes(source, request);
    OcrResult result{OcrStatus::ready, {}};
    for (const auto& box : boxes) {
        if (request.stopped()) return {OcrStatus::pending, {}};
        auto line = s.readLine(source, box, request);
        if (line.text.empty() || line.confidence < .5)
            continue;
        line.box = {original.x + static_cast<int>(std::nearbyint(line.box.x / scale)),
                    original.y + static_cast<int>(std::nearbyint(line.box.y / scale)),
                    static_cast<int>(std::nearbyint(line.box.w / scale)),
                    static_cast<int>(std::nearbyint(line.box.h / scale))};
        result.lines.push_back(std::move(line));
    }
    if (request.stopped()) return {OcrStatus::pending, {}};
    return result;
}
} // namespace lite::collection
