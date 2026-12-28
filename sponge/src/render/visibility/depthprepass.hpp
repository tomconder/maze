#pragma once

#include "gpu/multitarget.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>
#include <optional>

namespace sponge::render {

// Whether the prepass writes screen-space motion for the draws that follow.
enum class VelocityWrite : uint8_t { Off, On };

// The depth prepass target: depth, screen-space motion and view-space normal
// in one FBO. The prepass writes all three; SSAO, SSR and TAA read them.
class DepthPrepass {
public:
    DepthPrepass(uint32_t width, uint32_t height);
    ~DepthPrepass();

    DepthPrepass(const DepthPrepass&)            = delete;
    DepthPrepass& operator=(const DepthPrepass&) = delete;

    // Binds the FBO and clears it for the prepass draw: depth writes on
    // (Less), blending off, velocity writes off, normal cleared to zero. With
    // `clearVelocity` On the velocity is cleared to noObjectMotion, so a pixel
    // no moving object drew reads as camera motion only. end() restores
    // blending and the colour mask and binds the default framebuffer.
    void begin(VelocityWrite clearVelocity) const;
    void end() const;

    // Turns the velocity writes on or off for the draws that follow. A later
    // draw that is not writing velocity leaves the velocity of the draw it
    // covers behind, so draw the moving objects last.
    void setVelocityWrite(VelocityWrite write) const;

    // The velocity of a pixel no moving object drew. Matches taa.slang. Real
    // velocities are UV deltas, well under 1.
    static constexpr float noObjectMotion = 1000.F;

    // Binds the FBO without touching any other state, for depth-test-only
    // passes (occlusion queries) against the depth just rasterized.
    void bind() const;
    void unbind() const;

    // Copies the prepass depth into the bound draw framebuffer. The target
    // must use the prepass depth format and be the same size.
    void blitDepthToBound() const;

    void resize(uint32_t newWidth, uint32_t newHeight);

    gpu::TextureHandle getDepthTexture() const {
        return target->depth();
    }

    // Screen-space motion (RG16F, current UV minus previous UV), consumed by
    // TAA.
    gpu::TextureHandle getVelocityTexture() const {
        return target->color(velocityAttachment);
    }

    // View-space normal in xyz and reflection strength in w (RGBA16F). SSAO
    // reads xyz and SSR reads w.
    gpu::TextureHandle getNormalTexture() const {
        return target->color(normalAttachment);
    }

private:
    static constexpr uint32_t velocityAttachment = 0;
    static constexpr uint32_t normalAttachment   = 1;

    std::optional<gpu::MultiTarget> target;

    uint32_t width  = 0;
    uint32_t height = 0;

    void createFramebuffer();
};

}  // namespace sponge::render
