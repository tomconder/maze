#include "render/visibility/hizculler.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"

#include <algorithm>

namespace sponge::render {
using gpu::AssetManager;

namespace {

constexpr uint32_t groupSide         = 8;
constexpr uint32_t objectsPerGroup   = 64;
constexpr uint32_t firstTextureUnit  = 0;
constexpr uint32_t writeImageUnit    = 8;
constexpr uint32_t boundsBinding     = 9;
constexpr uint32_t visibilityBinding = 10;
// The nearest depth of a box may pass this far behind the pyramid.
constexpr float depthBias = 1e-5F;

// std430: a float4 per corner. Must match Bounds in hiz.slang.
struct BoundsGpu {
    glm::vec4 minimum;
    glm::vec4 maximum;
};

glm::vec2 levelSize(const uint32_t width, const uint32_t height,
                    const uint32_t level) {
    return { static_cast<float>(std::max((width / 2) >> level, 1U)),
             static_cast<float>(std::max((height / 2) >> level, 1U)) };
}

}  // namespace

HiZCuller::HiZCuller(const uint32_t width, const uint32_t height,
                     const size_t objectCount) :
    width(width),
    height(height),
    boundsBuffer(std::max<size_t>(objectCount, 1) * sizeof(BoundsGpu)),
    visible(objectCount, 1),
    readback(objectCount) {
    reduceShader = AssetManager::createShader({
        .name          = "hiz_reduce",
        .computeShader = "hiz_reduce.comp",
    });
    cullShader   = AssetManager::createShader({
        .name          = "hiz_cull",
        .computeShader = "hiz_cull.comp",
    });
    for (auto& slot : results) {
        slot = std::make_unique<gpu::SSBO>(std::max<size_t>(objectCount, 1) *
                                               sizeof(uint32_t),
                                           gpu::SSBO::Access::HostRead);
    }
    createPyramid();
}

void HiZCuller::createPyramid() {
    pyramid.clear();
    pyramid.reserve(levelCount);
    for (uint32_t level = 0; level < levelCount; level++) {
        const auto size = levelSize(width, height, level);
        pyramid.emplace_back(static_cast<uint32_t>(size.x),
                             static_cast<uint32_t>(size.y),
                             gpu::ColorFormat::R32F);
    }
}

void HiZCuller::resize(const uint32_t newWidth, const uint32_t newHeight) {
    width  = newWidth;
    height = newHeight;
    createPyramid();
}

void HiZCuller::buildPyramid(const gpu::TextureHandle depth) const {
    for (uint32_t level = 0; level < levelCount; level++) {
        const auto source = level == 0 ? glm::vec2(static_cast<float>(width),
                                                   static_cast<float>(height)) :
                                         levelSize(width, height, level - 1);
        const auto target = levelSize(width, height, level);
        reduceShader->setFloat2("sourceSize", source);
        reduceShader->setFloat2("targetSize", target);

        gpu::bindTexture(firstTextureUnit,
                         level == 0 ? depth : pyramid[level - 1].handle());
        gpu::bindWriteImage(writeImageUnit, pyramid[level].handle(),
                            gpu::ColorFormat::R32F);
        reduceShader->dispatch(
            gpu::Barrier::SampledTexture,
            (static_cast<uint32_t>(target.x) + groupSide - 1) / groupSide,
            (static_cast<uint32_t>(target.y) + groupSide - 1) / groupSide);
        gpu::barrier(gpu::Barrier::SampledTexture);
    }
}

void HiZCuller::cull(const gpu::TextureHandle               depth,
                     const std::vector<sponge::math::AABB>& worldBounds,
                     const glm::mat4& viewProj, const glm::vec3& eyePos) {
    if (visible.empty()) {
        return;
    }

    buildPyramid(depth);

    std::vector<BoundsGpu> bounds(worldBounds.size());
    for (size_t i = 0; i < worldBounds.size(); i++) {
        bounds[i] = { glm::vec4(worldBounds[i].min, 0.F),
                      glm::vec4(worldBounds[i].max, 0.F) };
    }
    boundsBuffer.update(bounds.data(), bounds.size() * sizeof(BoundsGpu));

    for (uint32_t level = 0; level < levelCount; level++) {
        gpu::bindTexture(firstTextureUnit + level, pyramid[level].handle());
    }
    boundsBuffer.bindBase(boundsBinding);
    results[culls % resultSlots]->bindBase(visibilityBinding);
    slotFrame[culls % resultSlots] = gpu::currentFrame();

    cullShader->setMat4("viewProj", viewProj);
    cullShader->setFloat3("eyePos", eyePos);
    cullShader->setInteger("objectCount", static_cast<int>(visible.size()));
    cullShader->setInteger("levelCount", static_cast<int>(levelCount));
    cullShader->setFloat2("baseSize", levelSize(width, height, 0));
    cullShader->setFloat("depthBias", depthBias);
    cullShader->dispatch(
        gpu::Barrier::StorageBuffer,
        static_cast<uint32_t>((visible.size() + objectsPerGroup - 1) /
                              objectsPerGroup));
    gpu::barrier(gpu::Barrier::StorageBuffer);

    culls++;
}

void HiZCuller::pollResults() {
    // The newest cull first. Its frame may still run, and then the cull before
    // it, a frame older, has finished.
    for (uint64_t age = 1; age <= resultSlots && age <= culls; age++) {
        const size_t slot = (culls - age) % resultSlots;
        if (!gpu::frameFinished(slotFrame[slot])) {
            continue;
        }

        results[slot]->read(readback.data(),
                            readback.size() * sizeof(uint32_t));
        for (size_t i = 0; i < visible.size(); i++) {
            visible[i] = readback[i] != 0 ? 1 : 0;
        }
        return;
    }
}

}  // namespace sponge::render
