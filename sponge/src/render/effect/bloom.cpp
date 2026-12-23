#include "render/effect/bloom.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "logging/log.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace sponge::render {
using gpu::AssetManager;

Bloom::Bloom(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    auto makeShader = [](std::string_view name, const char* comp) {
        return AssetManager::createShader(gpu::ShaderCreateInfo{
            .name          = std::string(name),
            .computeShader = comp,
        });
    };

    extractShader = makeShader(extractShaderName, "bloom_extract.comp");
    downShader    = makeShader(downShaderName, "bloom_down.comp");
    upShader      = makeShader(upShaderName, "bloom_up.comp");

    createTextures();
}

Bloom::~Bloom() {
    destroyTextures();
}

void Bloom::createTextures() {
    downTextures.reserve(numLevels);
    upTextures.reserve(numLevels);
    for (int i = 0; i < numLevels; i++) {
        const auto w = width >> (i + 1);
        const auto h = height >> (i + 1);

        downTextures.emplace_back(w, h, gpu::ColorFormat::Rgba16F);
        upTextures.emplace_back(w, h, gpu::ColorFormat::Rgba16F);
    }
}

void Bloom::destroyTextures() {
    downTextures.clear();
    upTextures.clear();
}

void Bloom::process(const gpu::TextureHandle sceneTexId,
                    const float              threshold) const {
    // Each pass samples what the one before it stored through an image.
    auto pass = [this](const gpu::Shader&       shader,
                       const gpu::TextureHandle target, const int level) {
        const auto w = std::max(width >> (level + 1), 1U);
        const auto h = std::max(height >> (level + 1), 1U);
        shader.setFloat2("targetSize", glm::vec2(static_cast<float>(w),
                                                 static_cast<float>(h)));
        gpu::bindWriteImage(2, target, gpu::ColorFormat::Rgba16F);
        shader.dispatch(gpu::Barrier::SampledTexture, (w + 7) / 8, (h + 7) / 8);
        gpu::barrier(gpu::Barrier::SampledTexture);
    };

    // Extract bright pixels → down[0] at (w/2, h/2)
    extractShader->setFloat("threshold", threshold);
    gpu::bindTexture(0, sceneTexId);
    pass(*extractShader, downTextures[0].handle(), 0);

    // Downsample: down[i-1] → down[i]
    downShader->setFloat("offset", 1.0F);
    for (int i = 1; i < numLevels; i++) {
        gpu::bindTexture(0, downTextures[i - 1].handle());
        pass(*downShader, downTextures[i].handle(), i);
    }

    // Upsample: from deepest down level back up to up[0], accumulating each
    // level's downsample so the coarsest mip's texel structure never shows.
    upShader->setFloat("offset", 1.0F);
    for (int i = numLevels - 1; i >= 0; i--) {
        upShader->setFloat("accumulate", i == numLevels - 1 ? 0.F : 1.F);
        gpu::bindTexture(1, downTextures[i].handle());
        const auto src = (i == numLevels - 1) ? downTextures[i].handle() :
                                                upTextures[i + 1].handle();
        gpu::bindTexture(0, src);
        pass(*upShader, upTextures[i].handle(), i);
    }
}

void Bloom::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    destroyTextures();
    createTextures();
}

}  // namespace sponge::render
