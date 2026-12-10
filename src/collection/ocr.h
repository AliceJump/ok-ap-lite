#pragma once

#include "../vision.h"
#include "collection_options.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace lite {

struct OcrLine {
    std::wstring text;
    double confidence;
    Rect box;
};
enum class OcrStatus { pending, ready, unavailable };
struct OcrResult {
    OcrStatus status{OcrStatus::unavailable};
    std::vector<OcrLine> lines;
    std::wstring reason{};
};

class CollectionRecognizer {
public:
    virtual ~CollectionRecognizer() = default;
    // crop.rect provides absolute source coordinates. The upstream target
    // height 2160 preserves original pixels on a normalized 1080p canvas.
    virtual OcrResult read(Image crop, CollectionLanguage language, double scale = 1.) = 0;
};

class GameOcr final : public CollectionRecognizer {
public:
    GameOcr();
    ~GameOcr();
    GameOcr(const GameOcr&) = delete;
    GameOcr& operator=(const GameOcr&) = delete;
    OcrResult read(Image crop, CollectionLanguage language, double scale = 1.) override;
    // Transaction screens need current glyphs and a second independent reading on a moving background.
    OcrResult readExact(Image crop, CollectionLanguage language, double scale = 1.);
    // Cancel output across a focus/task/profile change, including in-flight inference.
    void cancel();
    // Stop and join the worker before DLL_PROCESS_DETACH to avoid loader-lock deadlocks.
    void shutdown();

private:
    OcrResult readSource(Image crop, CollectionLanguage language, double scale, bool exact);
    struct Impl;
    std::mutex initMutex_;
    std::unique_ptr<Impl> impl_;
};

} // namespace lite
