#pragma once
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
};

}  // namespace game::scene
