#pragma once

#include "platform/opengl/renderer/readback.hpp"

namespace game::capture {

// Writes a 0..1 float image as 8-bit RGB PNG. Values outside 0..1 clip, so
// use writePfm for radiance. Built only with ENABLE_CAPTURE.
bool writePng(const sponge::platform::opengl::renderer::Image& image,
              const char*                                      path);

}  // namespace game::capture
