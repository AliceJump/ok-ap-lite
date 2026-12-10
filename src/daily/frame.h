#pragma once

#include "runtime.h"
#include "collection/ocr.h"
#include "jenga/vision_module.h"

namespace lite::daily {
class NativeFrame final : public Frame, private Reader {
public:
    NativeFrame(VisionModule& module, GameOcr& ocr, CollectionLanguage language, Image image,Reader* source=nullptr)
        : module_(module), ocr_(ocr), language_(language), image_(image), source_(source) {}
    std::optional<Rect> find(const char* feature, Rect area = {}, Filter filter = Filter::color,
                             double threshold = .8) override;
    std::vector<TextHit> ocr(Rect area) override;
    std::vector<TextHit> ocrExact(Rect area) override;
    std::vector<TextHit> ocrEnlarged(Rect area) override;
    Reader& pixels() override { return *this; }
    bool maskSnapshotLogin(const Image& image) override;
    bool loading() override;
    std::optional<Rect> geometry(const char* feature) override;
private:
    std::vector<TextHit> readText(Rect area,bool exact);
    Image read(Rect area) override;
    bool snapshotPhysical(const Snapshot& save) override {
        return source_ ? source_->snapshotPhysical(save) : Reader::snapshotPhysical(save);
    }
    VisionModule& module_;
    GameOcr& ocr_;
    CollectionLanguage language_;
    Image image_;
    Reader* source_{};
};
} // namespace lite::daily
