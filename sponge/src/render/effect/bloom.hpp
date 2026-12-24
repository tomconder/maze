#pragma once

#include "gpu/shader.hpp"
#include "gpu/storagetexture.hpp"
#include "gpu/texturehandle.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace sponge::render {

class Bloom {
public:
    Bloom(uint32_t width, uint32_t height);
    ~Bloom();

    Bloom(const Bloom&)            = delete;
    Bloom& operator=(const Bloom&) = delete;

    // Extracts and blurs from `sceneTexId`, which must be linear HDR — the
    // threshold is a radiance value, so feeding it a tone-mapped image makes
    // the setting meaningless.
    void process(gpu::TextureHandle sceneTexId, float threshold) const;

    gpu::TextureHandle getBloomTexture() const {
        return upTextures[0].handle();
    }

    void resize(uint32_t newWidth, uint32_t newHeight);

private:
    static constexpr std::string_view extractShaderName = "bloom_extract";
    static constexpr std::string_view downShaderName    = "bloom_down";
    static constexpr std::string_view upShaderName      = "bloom_up";
    static constexpr int              numLevels         = 5;

    std::shared_ptr<gpu::Shader> extractShader;
    std::shared_ptr<gpu::Shader> downShader;
    std::shared_ptr<gpu::Shader> upShader;

    // RGBA16F: image stores cannot write RGB16F. Level i is
    // (width >> (i+1)) x (height >> (i+1)).
    std::vector<gpu::StorageTexture> downTextures;
    std::vector<gpu::StorageTexture> upTextures;

    uint32_t width  = 0;
    uint32_t height = 0;

    void createTextures();
    void destroyTextures();
};

}  // namespace sponge::render
