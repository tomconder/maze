#include "render/visibility/depthprepass.hpp"

#include "gpu/commands.hpp"
#include "gpu/pass.hpp"

#include <array>

namespace sponge::render {

DepthPrepass::DepthPrepass(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    createFramebuffer();
}

DepthPrepass::~DepthPrepass() = default;

void DepthPrepass::createFramebuffer() {
    // Velocity, RG16F, holds a UV delta, not an absolute UV: at 1920 wide a
    // one-pixel motion is ~5e-4, which a half float carries accurately as a
    // delta and would quantise to worse than a pixel as an absolute
    // coordinate. Normal, RGBA16F: RGB carries signed unit components
    // directly, no [0,1] encode/decode needed; alpha carries the SSR
    // reflection strength.
    target.emplace(gpu::MultiTargetInfo{
        .name   = "Depth prepass",
        .width  = width,
        .height = height,
        .colors = { gpu::ColorFormat::Rg16F, gpu::ColorFormat::Rgba16F } });
}

void DepthPrepass::begin(const VelocityWrite clearVelocity) const {
    // Blending is on by default. Without turning it off, the shader's writes
    // blend against the clear colour instead of landing untouched — wrong for
    // motion vectors and for normals alike.
    gpu::beginPass({ .target     = target->framebuffer(),
                     .clearDepth = 1.F,
                     .state      = gpu::PipelineState{
                         .depthFunc = gpu::DepthFunc::Less, .blend = false } });
    // Indexed mask: attachment 0 (velocity) starts off, attachment 1 (normal)
    // is always live — SSAO and SSR both read it every frame regardless of AA
    // mode. endPass() applies the state again, which opens every mask.
    setVelocityWrite(VelocityWrite::Off);
    gpu::setAttachmentColorMask(1, true, true, true, true);
    if (clearVelocity == VelocityWrite::On) {
        // Explicit value rather than a clear call, which would use the global
        // grey clear colour and read back as ~22 pixels of bogus motion.
        constexpr std::array noMotion = { noObjectMotion, noObjectMotion, 0.F,
                                          0.F };
        target->clearColor(velocityAttachment, noMotion);
    }
    // Zero normal reads as "no surface here" (see ssao.slang), which is
    // exactly right for pixels the prepass never draws to.
    constexpr std::array noNormal = { 0.F, 0.F, 0.F, 0.F };
    target->clearColor(normalAttachment, noNormal);
}

void DepthPrepass::setVelocityWrite(const VelocityWrite write) const {
    const auto on = write == VelocityWrite::On;
    gpu::setAttachmentColorMask(velocityAttachment, on, on, false, false);
}

void DepthPrepass::end() const {
    gpu::endPass();
}

void DepthPrepass::bind() const {
    gpu::beginPass({ .target = target->framebuffer() });
}

void DepthPrepass::unbind() const {
    gpu::endPass();
}

void DepthPrepass::blitDepthToBound() const {
    target->blitDepthToBound();
}

void DepthPrepass::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    target.reset();
    createFramebuffer();
}

}  // namespace sponge::render
