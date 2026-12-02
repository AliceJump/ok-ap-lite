#pragma once

#include "ocr.h"
#include <atomic>
#include <cstdint>

namespace lite::collection {
// Only the OCR worker owns this object. cancel() can be called by the UI even
// during an ONNX inference. All DLLs and model sessions go away on destruction.
class OcrModel {
public:
    explicit OcrModel(CollectionLanguage language);
    bool supports(CollectionLanguage language) const;
    ~OcrModel();
    OcrModel(const OcrModel&) = delete;
    OcrResult recognize(Image source, double scale, const std::atomic<std::uint64_t>& generation,
                        std::uint64_t job);
    void cancel();

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace lite::collection
