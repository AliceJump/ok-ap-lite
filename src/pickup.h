#pragma once

#include "vision.h"
#include "collection/ocr.h"

namespace lite {

// Image-only probe for the ordinary pickup icon. The task uses canPickUp so
// that a matched icon cannot bypass the selected label and blacklist.
bool hasPickupPrompt(Reader& reader);
bool canPickUp(Reader& reader, const CollectionOptions& options, CollectionRecognizer& ocr,
               CollectionLanguage language);

} // namespace lite
