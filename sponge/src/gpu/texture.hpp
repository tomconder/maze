#pragma once

#include "core/base.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace sponge::gpu {

enum LoadFlag : uint8_t {
    None = 0,
    // Sample exactly: nearest, clamped, no mip chain. For atlases and UI
    // sheets, where a filtered or wrapped sample crosses into a neighbouring
    // glyph.
    Pixelated = BIT(0),
};

// How a sample outside 0 to 1 reads. A pixelated texture always clamps.
enum class TextureWrap : uint8_t { Repeat, MirroredRepeat, ClampToEdge };

struct TextureCreateInfo {
    std::string name;
    // An asset name, relative to the asset root.
    std::string path;
    // A whole KTX2 file. Takes precedence over path.
    std::span<const uint8_t> ktx2{};
    const LoadFlag           loadFlag = None;
    const TextureWrap        wrapS    = TextureWrap::Repeat;
    const TextureWrap        wrapT    = TextureWrap::Repeat;
};

class Texture final {
public:
    explicit Texture(const TextureCreateInfo& createInfo);
    ~Texture();

    uint32_t getWidth() const {
        return width;
    }
    uint32_t getHeight() const {
        return height;
    }
    TextureHandle handle() const {
        return TextureHandle{ id };
    }

    void bind(uint8_t unit) const;

    // The id the ImGui backend draws this texture with.
    uint64_t imguiTextureId() const {
        return id;
    }

private:
    uint32_t id     = 0;
    uint32_t width  = 0;
    uint32_t height = 0;

    void loadFromFile(const std::string& assetName, uint8_t flag);
    void loadFromKtx2(std::span<const uint8_t> bytes, uint8_t flag,
                      TextureWrap wrapS, TextureWrap wrapT);
};

}  // namespace sponge::gpu
