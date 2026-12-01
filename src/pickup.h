#pragma once

#include "vision.h"

namespace lite {

// True only when the currently selected F prompt is on a collectable row.
bool canPickUp(Reader& reader);

} // namespace lite
