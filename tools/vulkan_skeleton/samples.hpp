#pragma once

#include "drawscene.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace skeleton {

// The sample rectangle in pixels, y up from the bottom of the picture.
inline constexpr float rectLeft   = 16.F;
inline constexpr float rectRight  = 112.F;
inline constexpr float rectBottom = 10.F;
inline constexpr float rectTop    = 40.F;

inline constexpr std::array<float, 4> redColor    = { 1.F, 0.F, 0.F, 1.F };
inline constexpr float                middleDepth = 0.5F;

// A rounded rectangle with the quad shaders. The projection covers `extent`.
// Empty when the pack has no quad stages.
std::optional<Draw> quadDraw(const std::vector<ShaderModule>& shaders,
                             VkExtent2D                       extent,
                             const std::array<float, 4>&      color = redColor,
                             float depth = middleDepth);

// The same rectangle with the sprite shaders. The texture row 0 is at the
// bottom edge of the rectangle, as in GL.
std::optional<Draw> spriteDraw(const std::vector<ShaderModule>& shaders,
                               VkExtent2D extent, const Image& texture,
                               VkSampler sampler);

// The same rectangle with `text.frag` and dual source blending. The texture
// holds per channel coverage and the text colour is white.
std::optional<Draw> textDraw(const std::vector<ShaderModule>& shaders,
                             VkExtent2D extent, const Image& coverage,
                             VkSampler sampler);

// Shadow data for pbrDraw. The matrices take a world position to light space.
struct PbrShadow {
    int                   cascades = 0;
    std::array<float, 16> lightSpace{};  // the same matrix for every cascade
};

// The light space matrix of the sample: looks along -z over the sample area,
// depth 0 at z = +20 and 1 at z = -20. The pbr sample surface (z = 0) is at
// depth 0.5.
std::array<float, 16> shadowLightSpace(VkExtent2D extent);

inline constexpr int   pointAttenuationIndex = 7;
inline constexpr float pointLightRange       = 78.F;  // attenuationRadius[7]
inline constexpr std::array<float, 3> pointLightPosition = { 64.F, 25.F, 30.F };
inline constexpr float                pointFaceNear      = 0.1F;

// One point light for pbrDraw. With it the directional light is off. The
// light is index `slot` in the light buffer, and the lights below `shadowSlots`
// have a cube map. A light below the surface (z < 0) lights its other side.
struct PbrPointLight {
    int                  slot        = 0;
    int                  shadowSlots = 0;
    std::array<float, 3> position    = pointLightPosition;
};

// The faces of a cube map, in layer order.
enum class CubeFace : uint32_t {
    PositiveX,
    NegativeX,
    PositiveY,
    NegativeY,
    PositiveZ,
    NegativeZ,
};

// The view and projection of one cube face seen from `light`: 90 degrees,
// the GL cube convention for the up vectors, depth 0 to 1.
std::array<float, 16> pointFaceViewProj(CubeFace                    face,
                                        const std::array<float, 3>& light);

// A rectangle at z with the point shadow stages, drawn with depth test and no
// blending, into `face` of the cube of a light at `light`. The vertices are
// position and texture coordinate.
std::optional<Draw>
    pointShadowCasterDraw(const std::vector<ShaderModule>& shaders,
                          CubeFace face, const std::array<float, 3>& light,
                          float left, float bottom, float right, float top,
                          float z);

// The light buffer entry, the cluster grid and the index list for pbrDraw
// with one light in slot `slot`. Every cluster holds that one light.
std::vector<float> pointLightBufferData(int                         slot,
                                        const std::array<float, 3>& position);
std::vector<uint32_t> pointLightGridData();
std::vector<uint32_t> pointLightIndexData(int slot);

// The same rectangle lit by one directional light with the `pbr` shaders: a red
// dielectric surface facing +z, light from +z, no point lights, no shadows, no
// textures. It draws the vertices counter clockwise in the picture, so it is
// a front face. The caller gives one texture for every sampler and one buffer
// for every storage buffer the shader declares.
std::optional<Draw> pbrDraw(const std::vector<ShaderModule>&      shaders,
                            VkExtent2D                            extent,
                            std::map<std::string, TextureBinding> textures,
                            std::map<std::string, const Buffer*>  buffers,
                            const PbrShadow*     shadow = nullptr,
                            const PbrPointLight* point  = nullptr);

// z of the shadow caster and its depth in light space.
inline constexpr float casterZ     = 10.F;
inline constexpr float casterDepth = 0.25F;

// A rectangle at z = casterZ with the shadow stages (`shadowmap.vert` and
// `shadowmap_evsm.frag`), drawn with depth test and no blending. x and y are in
// the sample's pixel units. The vertices are position and texture coordinate.
std::optional<Draw> shadowCasterDraw(const std::vector<ShaderModule>& shaders,
                                     VkExtent2D extent, float left,
                                     float bottom, float right, float top);

// Formats of the prepass targets: velocity in the first, the view space normal
// and the reflection strength in the second.
inline constexpr VkFormat velocityFormat = VK_FORMAT_R16G16_SFLOAT;
inline constexpr VkFormat normalFormat   = VK_FORMAT_R16G16B16A16_SFLOAT;

// The three prepass shader variants.
enum class PrepassVariant {
    Opaque,  // vertMain and fragMain
    Masked,  // vertMain and fragMainMasked, with an `albedoMap`
    Cube,    // vertCubeMain and fragMain, instanced from `cubeInstances`
};

// Pixels the previous frame matrix moves the prepass rectangle, so the
// velocity is -prepassShift / width.
inline constexpr float prepassShift        = 4.F;
inline constexpr float prepassReflectivity = 0.5F;

// The depth prepass of a mesh quad (the rectangle of the other samples, a
// normal along +z) or of two instanced cubes. The Cube variant needs the
// `cubeInstances` buffer from cubeInstanceData().
std::optional<Draw> prepassDraw(const std::vector<ShaderModule>& shaders,
                                VkExtent2D extent, PrepassVariant variant,
                                std::map<std::string, TextureBinding> textures,
                                std::map<std::string, const Buffer*>  buffers);

// Instance 0 sits at (32, 25) and stays. Instance 1 sits at (96, 25) and was
// prepassShift pixels to the right in the last frame. Three float4 each.
std::array<float, 24> cubeInstanceData();

// The temporal resolve: history weight of the new frame, and how far the
// camera moved, in pixels, for pixels the prepass did not draw.
inline constexpr float taaBlend       = 0.1F;
inline constexpr float taaCameraShift = 16.F;

// `taa_resolve.frag` on a full screen quad. The caller gives `currentTex`,
// `historyTex`, `depthTex` and `velocityTex`.
std::optional<Draw>
    taaResolveDraw(const std::vector<ShaderModule>& shaders, VkExtent2D extent,
                   std::map<std::string, TextureBinding> textures);

// `taa_present.frag` on a full screen quad. The caller gives `historyTex`.
std::optional<Draw>
    taaPresentDraw(const std::vector<ShaderModule>&      shaders,
                   std::map<std::string, TextureBinding> textures);

// The depth only proxy of `occlusionbox`: a rectangle at `depth`, drawn with a
// depth test that does not write, and no colour writes.
std::optional<Draw> occlusionProxyDraw(const std::vector<ShaderModule>& shaders,
                                       VkExtent2D extent, float left,
                                       float bottom, float right, float top,
                                       float depth);

// floats per vertex of the pbr vertex buffer.
inline constexpr size_t pbrFloatsPerVertex = 12;

}  // namespace skeleton
