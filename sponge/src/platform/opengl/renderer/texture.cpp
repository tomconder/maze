#include "platform/opengl/renderer/texture.hpp"

#include "core/assetfiles.hpp"
#include "logging/log.hpp"
#include "platform/opengl/renderer/gl.hpp"
#include "scene/format/ktx2.hpp"

#include <cassert>
#include <cstdint>
#include <span>
#include <string>

namespace {
// KTX2 vkFormat to the GL internal format and, for uncompressed formats, the
// upload format. compressed is false when the level data is plain pixels.
struct GlFormat {
    uint32_t internalFormat{ 0 };
    uint32_t format{ 0 };
    bool     compressed{ false };
    uint32_t type{ GL_UNSIGNED_BYTE };
};

GlFormat glFormatOf(const sponge::scene::ktx2::Format format) {
    namespace ktx2 = sponge::scene::ktx2;
    switch (format) {
        case ktx2::formatR8G8B8Unorm:
            return { GL_RGB8, GL_RGB, false };
        case ktx2::formatR8G8B8A8Unorm:
            return { GL_RGBA8, GL_RGBA, false };
        case ktx2::formatR16G16B16A16Sfloat:
            return { GL_RGBA16F, GL_RGBA, false, GL_HALF_FLOAT };
        case ktx2::formatBc5Unorm:
            return { GL_COMPRESSED_RG_RGTC2, 0, true };
        case ktx2::formatBc7Unorm:
            return { GL_COMPRESSED_RGBA_BPTC_UNORM, 0, true };
        default:
            return {};
    }
}
}  // namespace

namespace sponge::platform::opengl::renderer {
Texture::Texture(const TextureCreateInfo& createInfo) {
    glCreateTextures(GL_TEXTURE_2D, 1, &id);
    labelObject(GL_TEXTURE, id, createInfo.name);

    if (!createInfo.ktx2.empty()) {
        SPONGE_GL_INFO("Loading baked texture: [{}]", createInfo.name);
        loadFromKtx2(createInfo.ktx2, createInfo.loadFlag);
    } else if (!createInfo.path.empty()) {
        SPONGE_GL_INFO("Loading texture file: [{}, {}]", createInfo.name,
                       createInfo.path);

        loadFromFile(createInfo.path, createInfo.loadFlag);
    } else {
        SPONGE_GL_ERROR("Unable to create texture");
    }
}

Texture::~Texture() {
    glDeleteTextures(1, &id);
}

void Texture::loadFromFile(const std::string& assetName, const uint8_t flag) {
    assert(!assetName.empty());

    std::string error;
    const auto  bytes = sponge::core::assets::read(assetName, error);
    if (!error.empty()) {
        SPONGE_GL_ERROR("Unable to read texture: {}", error);
        return;
    }

    loadFromKtx2(bytes, flag);
}

void Texture::loadFromKtx2(const std::span<const uint8_t> bytes,
                           const uint8_t                  flag) {
    std::string error;
    const auto  image = sponge::scene::ktx2::read(bytes, error);
    if (image.levels.empty()) {
        SPONGE_GL_ERROR("{}", error);
        return;
    }

    const auto glFormat = glFormatOf(image.format);
    if (glFormat.internalFormat == 0) {
        SPONGE_GL_ERROR("Unsupported KTX2 format {}",
                        static_cast<uint32_t>(image.format));
        return;
    }

    width  = image.width;
    height = image.height;

    glTextureStorage2D(id, static_cast<GLsizei>(image.levels.size()),
                       glFormat.internalFormat, static_cast<GLsizei>(width),
                       static_cast<GLsizei>(height));
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    for (uint32_t level = 0; level < image.levels.size(); level++) {
        const auto& source = image.levels[level];
        if (glFormat.compressed) {
            glCompressedTextureSubImage2D(
                id, static_cast<GLint>(level), 0, 0,
                static_cast<GLsizei>(source.width),
                static_cast<GLsizei>(source.height), glFormat.internalFormat,
                static_cast<GLsizei>(source.bytes.size()), source.bytes.data());
        } else {
            glTextureSubImage2D(id, static_cast<GLint>(level), 0, 0,
                                static_cast<GLsizei>(source.width),
                                static_cast<GLsizei>(source.height),
                                glFormat.format, glFormat.type,
                                source.bytes.data());
        }
    }

    const auto pixelated = (flag & Pixelated) == Pixelated;
    if (pixelated) {
        glTextureParameteri(id, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTextureParameteri(id, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(id, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        // The file decides the mip chain; the driver is never asked to
        // invent one. A sprite atlas bakes its own short chain, with cells
        // aligned so that no level blends neighbouring sprites.
        glTextureParameteri(id, GL_TEXTURE_MIN_FILTER,
                            image.levels.size() == 1 ? GL_LINEAR :
                                                       GL_LINEAR_MIPMAP_LINEAR);
        glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
}

void Texture::bind(const uint8_t unit) const {
    glBindTextureUnit(unit, id);
}

}  // namespace sponge::platform::opengl::renderer
