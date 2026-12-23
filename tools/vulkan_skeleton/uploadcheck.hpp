#pragma once

#include "gpumemory.hpp"

namespace skeleton {

// Uploads a buffer and an image, reads both back and compares the bytes.
// Returns false and logs on the first difference.
bool checkUploads(GpuMemory& memory);

}  // namespace skeleton
