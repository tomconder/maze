#include "scene/light.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace game::scene {

// Must match attenuationRadius in lighting.slang.
constexpr std::array distance = {
    3.F, 6.F, 9.F, 16.F, 23.F, 31.F, 47.F, 78.F, 94.F, 155.F, 290.F,
};

// Engine color per candela. One candela at one world unit lights a surface
// facing it to this color.
constexpr float candelaToColor = 0.02F;

// Where a light without a range stops. Radiance below this is dark enough
// that the light is culled.
constexpr float derivedRangeCutoff = 0.02F;

// Longest range a light without one gets, which keeps a bright light from
// reaching every cluster.
constexpr float maxDerivedRange = 100.F;

// Keeps a cone with equal inner and outer angles from dividing by zero.
constexpr float minConeCosineGap = 0.001F;

float Light::getAttenuationDistance(const int32_t index) {
    const uint32_t value = std::clamp(index, 0, 10);
    return distance[value];
}

sponge::render::ClusteredLights::LightSource
    Light::fromModel(const sponge::asset::ModelLight& light,
                     const glm::mat4&                 object) {
    const auto world = object * light.world;

    // A scaled object stretches the distance a light reaches.
    const float scale = std::max({ glm::length(glm::vec3(object[0])),
                                   glm::length(glm::vec3(object[1])),
                                   glm::length(glm::vec3(object[2])) });

    sponge::render::ClusteredLights::LightSource result;
    result.color    = light.color * light.intensity * candelaToColor;
    result.position = glm::vec3(world[3]);
    result.falloff =
        sponge::render::ClusteredLights::LightFalloff::InverseSquare;
    if (light.kind == sponge::asset::LightKind::Spot) {
        // A spot light shines along its local -Z axis.
        result.direction = -glm::normalize(glm::vec3(world[2]));

        const float cosInner = std::cos(light.innerConeAngle);
        const float cosOuter = std::cos(light.outerConeAngle);
        result.spotScale =
            1.F / std::max(minConeCosineGap, cosInner - cosOuter);
        result.spotOffset = -cosOuter * result.spotScale;
    }

    if (light.range > 0.F) {
        result.range = light.range * scale;
        return result;
    }

    const float brightest =
        std::max({ result.color.r, result.color.g, result.color.b });
    result.range = std::min(std::sqrt(brightest / derivedRangeCutoff) * scale,
                            maxDerivedRange);
    return result;
}
}  // namespace game::scene
