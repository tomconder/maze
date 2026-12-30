#pragma once
#include "asset/format/modeldata.hpp"
#include "render/light/clusteredlights.hpp"

#include <glm/glm.hpp>

#include <cstdint>

namespace game::scene {

struct DirectionalLight {
    bool      enabled;
    bool      castShadow;
    glm::vec3 color;
    glm::vec3 direction;
    uint32_t  shadowMapRes;
};

class Light {
public:
    Light() = delete;

    static float getAttenuationDistance(int32_t index);

    // The light of a glTF file, placed by the matrix of the object that holds
    // the model. Intensity, which the file gives in candela, becomes the
    // engine's light color through a single scale, so a light is as bright
    // as the file says relative to the others.
    static sponge::render::ClusteredLights::LightSource
        fromModel(const sponge::asset::ModelLight& light,
                  const glm::mat4&                 object);
};

}  // namespace game::scene
