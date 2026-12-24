#pragma once

#include <cstdint>
#include <span>

namespace sponge::gpu {

enum class ObjectKind : uint8_t {
    Texture,
    Buffer,
    Framebuffer,
    Renderbuffer,
    VertexArray,
    Query,
    Program,
};

// Frames an object waits before it is deleted. A frame in flight may still
// use it, and Vulkan has no implicit protection for that. The value is more
// than the frames in flight of any backend.
constexpr uint32_t deletionDelayFrames = 3;

// Deletes the objects once deletionDelayFrames frames have passed. Every
// destructor and resize calls this in place of a direct delete. Render thread
// only. Objects queued after destroyAllNow() are never deleted.
void destroyLater(ObjectKind kind, std::span<const uint32_t> ids);
void destroyLater(ObjectKind kind, uint32_t id);

// Counts one frame and deletes the objects that waited long enough. Call it
// once a frame, after the swap.
void endFrame();

// Deletes every queued object now. Call it with the context current, before
// the context is released.
void destroyAllNow();

}  // namespace sponge::gpu
