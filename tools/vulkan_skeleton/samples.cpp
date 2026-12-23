#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <string_view>

namespace skeleton {

namespace {

constexpr float cornerRadius = 4.F;
constexpr float noBorder     = 0.F;
constexpr float fullAlpha    = 1.F;

const ShaderModule* find(const std::vector<ShaderModule>& shaders,
                         std::string_view                 name) {
    for (const ShaderModule& shader : shaders) {
        if (shader.name == name) {
            return &shader;
        }
    }
    return nullptr;
}

bool findStages(const std::vector<ShaderModule>& shaders,
                std::string_view vertexName, std::string_view fragmentName,
                Draw& draw) {
    draw.vertex   = find(shaders, vertexName);
    draw.fragment = find(shaders, fragmentName);
    if (draw.vertex == nullptr || draw.fragment == nullptr) {
        spdlog::warn("{} or {} is not in the pack", vertexName, fragmentName);
        return false;
    }
    return true;
}

}  // namespace

std::optional<Draw> quadDraw(const std::vector<ShaderModule>& shaders,
                             VkExtent2D                       extent,
                             const std::array<float, 4>& color, float depth) {
    Draw draw;
    if (!findStages(shaders, "quad.vert", "quad.frag", draw)) {
        return std::nullopt;
    }
    draw.block      = "quadParams";
    draw.writeBlock = [extent, color, depth](const ReflectedBinding& block,
                                             std::byte*              data) {
        const auto matrix =
            orthographic(static_cast<float>(extent.width),
                         static_cast<float>(extent.height), depth);
        const std::array<float, 4> corners = { rectLeft, rectBottom, rectRight,
                                               rectTop };
        bool                       ok      = true;
        ok &=
            setMember(block, data, "projection", matrix.data(), sizeof(matrix));
        ok &=
            setMember(block, data, "corners", corners.data(), sizeof(corners));
        ok &= setMember(block, data, "cornerRadius", &cornerRadius,
                        sizeof(cornerRadius));
        ok &= setMember(block, data, "color", color.data(), sizeof(color));
        ok &=
            setMember(block, data, "borderWidth", &noBorder, sizeof(noBorder));
        return ok;
    };
    draw.vertices    = { rectLeft,  rectBottom, rectRight, rectBottom,
                         rectRight, rectTop,    rectLeft,  rectBottom,
                         rectRight, rectTop,    rectLeft,  rectTop };
    draw.vertexCount = 6;
    return draw;
}

namespace {

std::optional<Draw> spriteLikeDraw(const std::vector<ShaderModule>& shaders,
                                   std::string_view fragmentName,
                                   VkExtent2D extent, const Image& texture,
                                   VkSampler sampler) {
    Draw draw;
    if (!findStages(shaders, "sprite.vert", fragmentName, draw)) {
        return std::nullopt;
    }
    draw.block      = "spriteParams";
    draw.writeBlock = [extent](const ReflectedBinding& block, std::byte* data) {
        const auto matrix = orthographic(static_cast<float>(extent.width),
                                         static_cast<float>(extent.height));
        bool       ok     = true;
        ok &=
            setMember(block, data, "projection", matrix.data(), sizeof(matrix));
        ok &= setMember(block, data, "alpha", &fullAlpha, sizeof(fullAlpha));
        return ok;
    };
    // x, y, u, v. v is 0 at the bottom edge.
    draw.vertices = {
        rectLeft,  rectBottom, 0.F, 0.F, rectRight, rectBottom, 1.F, 0.F,
        rectRight, rectTop,    1.F, 1.F, rectLeft,  rectBottom, 0.F, 0.F,
        rectRight, rectTop,    1.F, 1.F, rectLeft,  rectTop,    0.F, 1.F,
    };
    draw.vertexCount       = 6;
    draw.textures["image"] = { &texture, sampler };
    return draw;
}

template <typename T>
bool set(const ReflectedBinding& block, std::byte* data, std::string_view name,
         const T& value) {
    return setMember(block, data, name, &value, sizeof(value));
}

constexpr std::array<float, 16> identity = { 1, 0, 0, 0, 0, 1, 0, 0,
                                             0, 0, 1, 0, 0, 0, 0, 1 };

}  // namespace

std::optional<Draw> spriteDraw(const std::vector<ShaderModule>& shaders,
                               VkExtent2D extent, const Image& texture,
                               VkSampler sampler) {
    return spriteLikeDraw(shaders, "sprite.frag", extent, texture, sampler);
}

std::optional<Draw> textDraw(const std::vector<ShaderModule>& shaders,
                             VkExtent2D extent, const Image& coverage,
                             VkSampler sampler) {
    auto draw = spriteLikeDraw(shaders, "text.frag", extent, coverage, sampler);
    if (!draw) {
        return std::nullopt;
    }
    draw->state.blend      = BlendMode::DualSourceText;
    const auto writeSprite = draw->writeBlock;
    draw->writeBlock       = [writeSprite](const ReflectedBinding& block,
                                           std::byte*              data) {
        constexpr std::array<float, 3> white = { 1.F, 1.F, 1.F };
        return writeSprite(block, data) &&
               setMember(block, data, "textColor", white.data(), sizeof(white));
    };
    return draw;
}

std::optional<Draw> pbrDraw(const std::vector<ShaderModule>&      shaders,
                            VkExtent2D                            extent,
                            std::map<std::string, TextureBinding> textures,
                            std::map<std::string, const Buffer*>  buffers,
                            const PbrShadow*                      shadow,
                            const PbrPointLight*                  point) {
    Draw draw;
    if (!findStages(shaders, "pbr.vert", "pbr.frag", draw)) {
        return std::nullopt;
    }
    draw.block                     = "params";
    const PbrShadow     shadowCopy = shadow != nullptr ? *shadow : PbrShadow{};
    const bool          hasPoint   = point != nullptr;
    const PbrPointLight pointCopy  = hasPoint ? *point : PbrPointLight{};
    draw.writeBlock = [extent, shadowCopy, hasPoint, pointCopy](
                          const ReflectedBinding& block, std::byte* data) {
        constexpr float                pi             = 3.14159265F;
        constexpr float                roughness      = 0.5F;
        constexpr float                ambient        = 0.1F;
        constexpr float                nearPlane      = 0.1F;
        constexpr float                farPlane       = 100.F;
        constexpr uint32_t             on             = 1;
        constexpr std::array<float, 4> red            = { 1.F, 0.F, 0.F, 1.F };
        constexpr std::array<float, 4> noTransform    = { 0.F, 0.F, 1.F, 1.F };
        constexpr std::array<float, 3> lightColor     = { pi, pi, pi };
        constexpr std::array<float, 3> towardsSurface = { 0.F, 0.F, -1.F };
        const auto matrix = orthographic(static_cast<float>(extent.width),
                                         static_cast<float>(extent.height));
        const std::array<float, 3> eye    = { 64.F, 25.F, farPlane };
        const std::array<float, 2> screen = {
            static_cast<float>(extent.width), static_cast<float>(extent.height)
        };
        bool ok = true;
        ok &= set(block, data, "mvp", matrix);
        ok &= set(block, data, "model", identity);
        ok &= set(block, data, "normalMatrix", identity);
        ok &= set(block, data, "roughnessFactor", roughness);
        ok &= set(block, data, "clearcoatRoughnessFactor", roughness);
        ok &= set(block, data, "baseColorFactor", red);
        ok &= set(block, data, "ao", 1.F);
        ok &= set(block, data, "ambientStrength", ambient);
        ok &= set(block, data, "hasNoTexture", on);
        for (const char* name :
             { "albedoUVTransform", "normalUVTransform", "occlusionUVTransform",
               "emissiveUVTransform", "metallicRoughnessUVTransform",
               "diffuseTransmissionUVTransform" }) {
            ok &= set(block, data, name, noTransform);
        }
        ok &= set(block, data, "viewPos", eye);
        ok &= set(block, data, "enabled", hasPoint ? uint32_t{ 0 } : on);
        if (hasPoint) {
            constexpr std::array<float, 3> towardsMinusZ = { 0.F, 0.F, -1.F };
            ok &= set(block, data, "numLights", 1);
            ok &= set(block, data, "pointShadowCount", pointCopy.shadowSlots);
            ok &= set(block, data, "attenuationIndex", pointAttenuationIndex);
            ok &= set(block, data, "viewForward", towardsMinusZ);
        }
        ok &= set(block, data, "color", lightColor);
        ok &= set(block, data, "direction", towardsSurface);
        ok &= set(block, data, "clusterNear", nearPlane);
        ok &= set(block, data, "farPlane", farPlane);
        ok &= set(block, data, "screenSize", screen);
        ok &= set(block, data, "giStrength", 1.F);
        if (shadowCopy.cascades > 0) {
            constexpr float bleedThreshold = 0.1F;
            // lightSpaceMatrices is an array member that reflection names
            // `data`.
            std::array<float, 16 * 4> matrices{};
            for (int i = 0; i < shadowCopy.cascades; i++) {
                std::copy(shadowCopy.lightSpace.begin(),
                          shadowCopy.lightSpace.end(),
                          matrices.begin() + static_cast<ptrdiff_t>(i) * 16);
            }
            ok &= set(block, data, "data", matrices);
            ok &= set(block, data, "castShadow", on);
            ok &= set(block, data, "cascadeCount", shadowCopy.cascades);
            ok &= set(block, data, "evsmBleedThreshold", bleedThreshold);
        }
        return ok;
    };

    // x, y, z, u, v, nx, ny, nz, tx, ty, tz, tw
    // The surface faces the light when the light is under it.
    const float normalZ = hasPoint && pointCopy.position[2] < 0.F ? -1.F : 1.F;
    const auto  vertex  = [normalZ](float x, float y, float u, float v) {
        return std::array<float, pbrFloatsPerVertex>{ x,   y,   0.F, u,
                                                      v,   0.F, 0.F, normalZ,
                                                      1.F, 0.F, 0.F, 1.F };
    };
    const std::array<std::array<float, pbrFloatsPerVertex>, 6> corners = {
        vertex(rectLeft, rectBottom, 0.F, 0.F),
        vertex(rectRight, rectBottom, 1.F, 0.F),
        vertex(rectRight, rectTop, 1.F, 1.F),
        vertex(rectLeft, rectBottom, 0.F, 0.F),
        vertex(rectRight, rectTop, 1.F, 1.F),
        vertex(rectLeft, rectTop, 0.F, 1.F),
    };
    for (const auto& corner : corners) {
        draw.vertices.insert(draw.vertices.end(), corner.begin(), corner.end());
    }
    draw.vertexCount = 6;
    draw.textures    = std::move(textures);
    draw.buffers     = std::move(buffers);
    return draw;
}

std::array<float, 16> shadowLightSpace(VkExtent2D extent) {
    constexpr float lightDistance = 20.F;  // z of the near plane
    constexpr float depthRange    = 2.F * lightDistance;
    auto matrix = orthographic(static_cast<float>(extent.width),
                               static_cast<float>(extent.height), 0.5F);
    matrix[10]  = -1.F / depthRange;
    return matrix;
}

std::optional<Draw> shadowCasterDraw(const std::vector<ShaderModule>& shaders,
                                     VkExtent2D extent, float left,
                                     float bottom, float right, float top) {
    Draw draw;
    if (!findStages(shaders, "shadowmap.vert", "shadowmap_evsm.frag", draw)) {
        return std::nullopt;
    }
    draw.block      = "globalParams";
    draw.writeBlock = [extent](const ReflectedBinding& block, std::byte* data) {
        const auto matrix = shadowLightSpace(extent);
        return set(block, data, "lightSpaceMatrix", matrix) &&
               set(block, data, "model", identity);
    };
    // x, y, z, u, v
    const auto vertex = [](float x, float y) {
        return std::array<float, 5>{ x, y, casterZ, 0.F, 0.F };
    };
    const std::array<std::array<float, 5>, 6> corners = {
        vertex(left, bottom), vertex(right, bottom), vertex(right, top),
        vertex(left, bottom), vertex(right, top),    vertex(left, top),
    };
    for (const auto& corner : corners) {
        draw.vertices.insert(draw.vertices.end(), corner.begin(), corner.end());
    }
    draw.vertexCount = 6;
    draw.state.depth = DepthMode::LessAndWrite;
    draw.state.blend = BlendMode::Off;
    return draw;
}

std::array<float, 24> cubeInstanceData() {
    constexpr float row = 25.F;
    return { 32.F,
             row,
             0.F,
             0.F,
             32.F,
             row,
             0.F,
             0.F,
             1.F,
             1.F,
             1.F,
             1.F,
             96.F,
             row,
             0.F,
             0.F,
             96.F + prepassShift,
             row,
             0.F,
             0.F,
             1.F,
             1.F,
             1.F,
             1.F };
}

std::optional<Draw> prepassDraw(const std::vector<ShaderModule>& shaders,
                                VkExtent2D extent, PrepassVariant variant,
                                std::map<std::string, TextureBinding> textures,
                                std::map<std::string, const Buffer*>  buffers) {
    Draw       draw;
    const bool cube = variant == PrepassVariant::Cube;
    if (!findStages(
            shaders, cube ? "depthprepass_cube.vert" : "depthprepass.vert",
            variant == PrepassVariant::Masked ? "depthprepass_masked.frag" :
                                                "depthprepass.frag",
            draw)) {
        return std::nullopt;
    }
    draw.block      = "globalParams";
    draw.writeBlock = [extent](const ReflectedBinding& block, std::byte* data) {
        constexpr float                alphaCutoff = 0.5F;
        constexpr std::array<float, 4> noTransform = { 0.F, 0.F, 1.F, 1.F };
        const auto matrix   = orthographic(static_cast<float>(extent.width),
                                           static_cast<float>(extent.height));
        auto       previous = matrix;
        previous[12] += prepassShift * 2.F / static_cast<float>(extent.width);
        bool ok = true;
        ok &= set(block, data, "mvp", matrix);
        ok &= set(block, data, "mvpNoJitter", matrix);
        ok &= set(block, data, "prevMvpNoJitter", previous);
        ok &= set(block, data, "normalMatrix", identity);
        ok &= set(block, data, "reflectivity", prepassReflectivity);
        ok &= set(block, data, "alphaCutoff", alphaCutoff);
        ok &= set(block, data, "baseColorAlpha", 1.F);
        ok &= set(block, data, "hasNoTexture", uint32_t{ 0 });
        ok &= set(block, data, "albedoUVTransform", noTransform);
        ok &= set(block, data, "cubeScale", 1.F);
        return ok;
    };
    if (cube) {
        // The cube instances carry their own previous position, so the
        // previous matrix is the current one.
        draw.writeBlock = [inner = draw.writeBlock, extent](
                              const ReflectedBinding& block, std::byte* data) {
            const auto matrix = orthographic(static_cast<float>(extent.width),
                                             static_cast<float>(extent.height));
            return inner(block, data) &&
                   set(block, data, "prevMvpNoJitter", matrix);
        };
        constexpr float                           half    = 8.F;
        const std::array<std::array<float, 3>, 6> corners = { {
            { -half, -half, 0.F },
            { half, -half, 0.F },
            { half, half, 0.F },
            { -half, -half, 0.F },
            { half, half, 0.F },
            { -half, half, 0.F },
        } };
        for (const auto& corner : corners) {
            draw.vertices.insert(draw.vertices.end(), corner.begin(),
                                 corner.end());
        }
        draw.instanceCount = 2;
    } else {
        // x, y, z, u, v, nx, ny, nz, tx, ty, tz, tw
        const auto vertex = [](float x, float y, float u, float v) {
            return std::array<float, pbrFloatsPerVertex>{ x,   y,   0.F, u,
                                                          v,   0.F, 0.F, 1.F,
                                                          1.F, 0.F, 0.F, 1.F };
        };
        const std::array<std::array<float, pbrFloatsPerVertex>, 6> corners = {
            vertex(rectLeft, rectBottom, 0.F, 0.F),
            vertex(rectRight, rectBottom, 1.F, 0.F),
            vertex(rectRight, rectTop, 1.F, 1.F),
            vertex(rectLeft, rectBottom, 0.F, 0.F),
            vertex(rectRight, rectTop, 1.F, 1.F),
            vertex(rectLeft, rectTop, 0.F, 1.F),
        };
        for (const auto& corner : corners) {
            draw.vertices.insert(draw.vertices.end(), corner.begin(),
                                 corner.end());
        }
        // The mesh buffer holds the tangent, the prepass does not read it.
        draw.state.vertexStride = pbrFloatsPerVertex * sizeof(float);
    }
    draw.vertexCount       = 6;
    draw.textures          = std::move(textures);
    draw.buffers           = std::move(buffers);
    draw.state.depth       = DepthMode::LessAndWrite;
    draw.state.blend       = BlendMode::Off;
    draw.state.extraColors = { normalFormat };
    return draw;
}

namespace {

// Two triangles over the whole target. Texture coordinate (0, 0) is at the
// bottom left of the picture, as in the prepass.
void fullscreenQuad(Draw& draw) {
    // x, y, u, v
    constexpr std::array<float, 24> corners = {
        -1.F, -1.F, 0.F, 0.F, 1.F, -1.F, 1.F, 0.F, 1.F,  1.F, 1.F, 1.F,
        -1.F, -1.F, 0.F, 0.F, 1.F, 1.F,  1.F, 1.F, -1.F, 1.F, 0.F, 1.F,
    };
    draw.vertices.assign(corners.begin(), corners.end());
    draw.vertexCount = 6;
    draw.state.blend = BlendMode::Off;
}

}  // namespace

std::optional<Draw>
    taaResolveDraw(const std::vector<ShaderModule>& shaders, VkExtent2D extent,
                   std::map<std::string, TextureBinding> textures) {
    Draw draw;
    if (!findStages(shaders, "screenquad.vert", "taa_resolve.frag", draw)) {
        return std::nullopt;
    }
    draw.block      = "globalParams";
    draw.writeBlock = [extent](const ReflectedBinding& block, std::byte* data) {
        const std::array<float, 2> texel = {
            1.F / static_cast<float>(extent.width),
            1.F / static_cast<float>(extent.height)
        };
        // The camera of the last frame saw the scene taaCameraShift pixels
        // to the right.
        auto previous = identity;
        previous[12]  = taaCameraShift * 2.F / static_cast<float>(extent.width);
        bool ok       = true;
        ok &= set(block, data, "rcpFrame", texel);
        ok &= set(block, data, "historyBlend", taaBlend);
        ok &= set(block, data, "invViewProj", identity);
        ok &= set(block, data, "prevViewProj", previous);
        return ok;
    };
    fullscreenQuad(draw);
    draw.textures = std::move(textures);
    return draw;
}

std::optional<Draw>
    taaPresentDraw(const std::vector<ShaderModule>&      shaders,
                   std::map<std::string, TextureBinding> textures) {
    Draw draw;
    if (!findStages(shaders, "screenquad.vert", "taa_present.frag", draw)) {
        return std::nullopt;
    }
    fullscreenQuad(draw);
    draw.textures = std::move(textures);
    return draw;
}

namespace {

using Vec3 = std::array<float, 3>;

Vec3 cross(const Vec3& a, const Vec3& b) {
    return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
             a[0] * b[1] - a[1] * b[0] };
}

float dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

}  // namespace

std::array<float, 16> pointFaceViewProj(CubeFace                    face,
                                        const std::array<float, 3>& light) {
    // The forward and up vectors of the GL cube convention.
    struct Axes {
        Vec3 forward;
        Vec3 up;
    };
    constexpr std::array<Axes, 6> axes   = { {
        { { 1, 0, 0 }, { 0, -1, 0 } },
        { { -1, 0, 0 }, { 0, -1, 0 } },
        { { 0, 1, 0 }, { 0, 0, 1 } },
        { { 0, -1, 0 }, { 0, 0, -1 } },
        { { 0, 0, 1 }, { 0, -1, 0 } },
        { { 0, 0, -1 }, { 0, -1, 0 } },
    } };
    const Axes&                   axis   = axes[static_cast<size_t>(face)];
    const Vec3                    right  = cross(axis.forward, axis.up);
    const Vec3                    trueUp = cross(right, axis.forward);
    // With d the distance along forward, the clip position is
    // (right . p, up . p, a * d + b, d), relative to the light.
    constexpr float far         = pointLightRange;
    constexpr float depthScale  = far / (far - pointFaceNear);
    constexpr float depthOffset = -far * pointFaceNear / (far - pointFaceNear);
    std::array<float, 16> m{};
    for (size_t column = 0; column < 3; column++) {
        m[column * 4 + 0] = right[column];
        m[column * 4 + 1] = trueUp[column];
        m[column * 4 + 2] = depthScale * axis.forward[column];
        m[column * 4 + 3] = axis.forward[column];
    }
    m[12] = -dot(right, light);
    m[13] = -dot(trueUp, light);
    m[14] = -depthScale * dot(axis.forward, light) + depthOffset;
    m[15] = -dot(axis.forward, light);
    return m;
}

std::optional<Draw>
    pointShadowCasterDraw(const std::vector<ShaderModule>& shaders,
                          CubeFace face, const std::array<float, 3>& light,
                          float left, float bottom, float right, float top,
                          float z) {
    Draw draw;
    if (!findStages(shaders, "pointshadow.vert", "pointshadow.frag", draw)) {
        return std::nullopt;
    }
    draw.block      = "globalParams";
    draw.writeBlock = [face, light](const ReflectedBinding& block,
                                    std::byte*              data) {
        bool ok = true;
        ok &= set(block, data, "viewProj", pointFaceViewProj(face, light));
        ok &= set(block, data, "model", identity);
        ok &= set(block, data, "lightPos", light);
        ok &= set(block, data, "lightRange", pointLightRange);
        return ok;
    };
    // x, y, z, u, v
    const auto vertex = [z](float x, float y) {
        return std::array<float, 5>{ x, y, z, 0.F, 0.F };
    };
    const std::array<std::array<float, 5>, 6> corners = {
        vertex(left, bottom), vertex(right, bottom), vertex(right, top),
        vertex(left, bottom), vertex(right, top),    vertex(left, top),
    };
    for (const auto& corner : corners) {
        draw.vertices.insert(draw.vertices.end(), corner.begin(), corner.end());
    }
    draw.vertexCount = 6;
    draw.state.depth = DepthMode::LessAndWrite;
    draw.state.blend = BlendMode::Off;
    return draw;
}

std::vector<float> pointLightBufferData(int                         slot,
                                        const std::array<float, 3>& position) {
    // PointLightGPU: color, pad, position, pad. Slots below `slot` stay dark.
    constexpr float    brightness = 400.F;
    std::vector<float> data(static_cast<size_t>(slot + 1) * 8, 0.F);
    const auto         first = static_cast<size_t>(slot) * 8;
    data[first + 0]          = brightness;
    data[first + 1]          = brightness;
    data[first + 2]          = brightness;
    std::copy(position.begin(), position.end(),
              data.begin() + static_cast<ptrdiff_t>(first) + 4);
    return data;
}

std::vector<uint32_t> pointLightGridData() {
    constexpr size_t clusters = 16 * 9 * 24;  // TILES_X * TILES_Y * TILES_Z
    std::vector<uint32_t> grid(clusters * 2);
    for (size_t cluster = 0; cluster < clusters; cluster++) {
        grid[cluster * 2]     = 0;  // first index
        grid[cluster * 2 + 1] = 1;  // one light
    }
    return grid;
}

std::vector<uint32_t> pointLightIndexData(int slot) {
    return { static_cast<uint32_t>(slot) };
}

std::optional<Draw> occlusionProxyDraw(const std::vector<ShaderModule>& shaders,
                                       VkExtent2D extent, float left,
                                       float bottom, float right, float top,
                                       float depth) {
    Draw draw;
    if (!findStages(shaders, "occlusionbox.vert", "occlusionbox.frag", draw)) {
        return std::nullopt;
    }
    draw.block      = "globalParams";
    draw.writeBlock = [extent, depth](const ReflectedBinding& block,
                                      std::byte*              data) {
        const auto matrix =
            orthographic(static_cast<float>(extent.width),
                         static_cast<float>(extent.height), depth);
        return set(block, data, "mvp", matrix);
    };
    const std::array<float, 18> corners = {
        left, bottom, 0.F, right, bottom, 0.F, right, top, 0.F,
        left, bottom, 0.F, right, top,    0.F, left,  top, 0.F,
    };
    draw.vertices.assign(corners.begin(), corners.end());
    draw.vertexCount      = 6;
    draw.state.depth      = DepthMode::LessEqualTest;
    draw.state.colorWrite = ColorWrite::None;
    draw.state.blend      = BlendMode::Off;
    return draw;
}

}  // namespace skeleton
