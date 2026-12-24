#include "gpu/storagetexture.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

#include <utility>

namespace sponge::gpu {

StorageTexture::StorageTexture(const uint32_t width, const uint32_t height,
                               const ColorFormat format) :
    id(createRenderTarget(width, height, internalFormat(format), GL_LINEAR)) {}

StorageTexture::~StorageTexture() {
    destroyLater(ObjectKind::Texture, id);
}

StorageTexture::StorageTexture(StorageTexture&& other) noexcept :
    id(std::exchange(other.id, 0)) {}

TilingTexture::TilingTexture(const uint32_t width, const uint32_t height,
                             const ColorFormat format, const float* data) {
    glCreateTextures(GL_TEXTURE_2D, 1, &id);
    glTextureStorage2D(id, 1, internalFormat(format),
                       static_cast<GLsizei>(width),
                       static_cast<GLsizei>(height));
    glTextureSubImage2D(id, 0, 0, 0, static_cast<GLsizei>(width),
                        static_cast<GLsizei>(height), pixelFormat(format),
                        GL_FLOAT, data);
    glTextureParameteri(id, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTextureParameteri(id, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTextureParameteri(id, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

TilingTexture::~TilingTexture() {
    destroyLater(ObjectKind::Texture, id);
}

}  // namespace sponge::gpu
