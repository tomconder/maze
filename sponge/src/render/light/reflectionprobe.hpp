#pragma once

#include "platform/opengl/renderer/shader.hpp"
#include "platform/opengl/renderer/texture.hpp"
#include "render/draw/screenquad.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace sponge::render {

// The scene seen from one point, as a cubemap. The caller draws each face
// between beginFace() and end(), then prefilter() convolves the capture with
// GGX for every roughness level. Surfaces sample getTexture() at mip
// roughness * (mipLevels - 1). It also convolves the capture with a cosine
// lobe into a small cubemap, getIrradiance(), which a diffuse surface samples
// along its normal for the indirect light.
class ReflectionProbe {
public:
    static constexpr uint32_t faceSize  = 256;
    static constexpr int      mipLevels = 6;
    // Irradiance is smooth, so a few texels per face are enough.
    static constexpr uint32_t irradianceSize = 32;

    // environment is a baked half-float equirect image (see the manifest's
    // environments section). Empty, or a file that does not load, leaves the
    // capture's background a flat grey.
    explicit ReflectionProbe(const std::string& environment);
    ~ReflectionProbe();

    ReflectionProbe(const ReflectionProbe&)            = delete;
    ReflectionProbe& operator=(const ReflectionProbe&) = delete;

    // Binds face (0..5, GL order +X -X +Y -Y +Z -Z) of the capture cubemap,
    // fills it with the environment image (linear radiance, what shows
    // through openings in the scene), and saves the caller's viewport. end()
    // binds framebuffer 0 and restores the viewport.
    void beginFace(int face) const;
    void end() const;

    // Fills every mip level of the result cubemap and the irradiance cubemap
    // from the capture. Call after all six faces are drawn.
    void prefilter() const;

    uint32_t getTexture() const {
        return resultCube;
    }

    uint32_t getIrradiance() const {
        return irradianceCube;
    }

    // View matrix for a GL cube face at position, with the up vectors the
    // GL cube map layout expects. Use with a 90 degree, aspect 1 projection.
    static glm::mat4 faceView(const glm::vec3& position, int face);

private:
    uint32_t                                            fbo            = 0;
    uint32_t                                            depthRbo       = 0;
    uint32_t                                            captureCube    = 0;
    uint32_t                                            resultCube     = 0;
    uint32_t                                            irradianceCube = 0;
    std::shared_ptr<platform::opengl::renderer::Shader> shader;
    std::shared_ptr<platform::opengl::renderer::Shader> irradianceShader;
    std::shared_ptr<platform::opengl::renderer::Shader> skyShader;
    // Null when there is no usable environment image.
    std::shared_ptr<platform::opengl::renderer::Texture> environment;
    ScreenQuad                                           quad;
    mutable std::array<int32_t, 4>                       savedViewport{};
};

}  // namespace sponge::render
