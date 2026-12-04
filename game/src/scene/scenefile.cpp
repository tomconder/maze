#include "scene/scenefile.hpp"

#include "core/assetfiles.hpp"
#include "logging/log.hpp"

#include <fkYAML/node.hpp>
#include <glm/common.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace {
using fkyaml::node;

// Every reader keeps the fallback unless the key exists and holds a type it
// can convert, so a typo degrades to the default instead of to an exception.
const node* find(const node& map, const char* key) {
    if (!map.is_mapping() || !map.contains(key)) {
        return nullptr;
    }
    return &map[key];
}

float toFloat(const node& value, const float fallback) {
    // YAML tells 10 and 10.0 apart; fkYAML converts either to float, so a
    // scene author does not have to. The guard is what keeps a wrong type a
    // fallback instead of an exception that abandons the rest of the parse.
    return value.is_float_number() || value.is_integer() ?
               value.get_value<float>() :
               fallback;
}

float readFloat(const node& map, const char* key, const float fallback) {
    const auto* value = find(map, key);
    return value == nullptr ? fallback : toFloat(*value, fallback);
}

template <typename T>
T readInt(const node& map, const char* key, const T fallback) {
    const auto* value = find(map, key);
    return value == nullptr || !value->is_integer() ? fallback :
                                                      value->get_value<T>();
}

bool readBool(const node& map, const char* key, const bool fallback) {
    const auto* value = find(map, key);
    return value == nullptr || !value->is_boolean() ? fallback :
                                                      value->get_value<bool>();
}

std::string readString(const node& map, const char* key) {
    const auto* value = find(map, key);
    return value == nullptr || !value->is_string() ?
               std::string{} :
               value->get_value<std::string>();
}

glm::vec3 readVec3(const node& map, const char* key, const glm::vec3 fallback) {
    const auto* value = find(map, key);
    if (value == nullptr || !value->is_sequence() || value->size() != 3) {
        return fallback;
    }
    return { toFloat((*value)[0], fallback.x), toFloat((*value)[1], fallback.y),
             toFloat((*value)[2], fallback.z) };
}

void readCamera(const node& root, game::scene::SceneCamera& camera) {
    const auto* map = find(root, "camera");
    if (map == nullptr) {
        return;
    }
    camera.position = readVec3(*map, "position", camera.position);
    camera.fov      = readFloat(*map, "fov", camera.fov);
    camera.yaw      = readFloat(*map, "yaw", camera.yaw);
    camera.pitch    = readFloat(*map, "pitch", camera.pitch);
}

// `lights: [{ position: [x, y, z], color: [r, g, b] }, ...]`. An entry with
// no position is dropped, because a light at the origin is never what a typo
// meant. Radiance is linear and feeds bloom, so a negative colour is clamped.
void readPointLightList(const node& point, game::scene::ScenePointLights& dst) {
    const auto* sequence = find(point, "lights");
    if (sequence == nullptr || !sequence->is_sequence()) {
        return;
    }
    for (const auto& entry : *sequence) {
        if (find(entry, "position") == nullptr) {
            SPONGE_WARN("Skipping scene point light without a position");
            continue;
        }
        game::scene::ScenePointLight light;
        light.position = readVec3(entry, "position", light.position);
        light.color    = readVec3(entry, "color", dst.color);
        if (glm::any(glm::lessThan(light.color, glm::vec3(0.F)))) {
            SPONGE_WARN("Scene point light color clamped to 0");
            light.color = glm::max(light.color, glm::vec3(0.F));
        }
        dst.lights.push_back(light);
    }
    // MazeLayer clamps the count to the engine's light limit.
    if (!dst.lights.empty() && find(point, "count") == nullptr) {
        dst.count = static_cast<int32_t>(dst.lights.size());
    }
}

void readLighting(const node& root, game::scene::SceneLighting& lighting) {
    const auto* map = find(root, "lighting");
    if (map == nullptr) {
        return;
    }

    if (const auto* ambient = find(*map, "ambient"); ambient != nullptr) {
        auto& dst      = lighting.ambient;
        dst.strength   = readFloat(*ambient, "strength", dst.strength);
        dst.giStrength = readFloat(*ambient, "giStrength", dst.giStrength);
        dst.ambientOcclusion =
            readFloat(*ambient, "ambientOcclusion", dst.ambientOcclusion);
    }

    if (const auto* directional = find(*map, "directional");
        directional != nullptr) {
        auto& dst      = lighting.directional;
        dst.enabled    = readBool(*directional, "enabled", dst.enabled);
        dst.castShadow = readBool(*directional, "castShadow", dst.castShadow);
        dst.color      = readVec3(*directional, "color", dst.color);
        dst.direction  = readVec3(*directional, "direction", dst.direction);
    }

    if (const auto* point = find(*map, "point"); point != nullptr) {
        auto& dst        = lighting.point;
        dst.count        = readInt(*point, "count", dst.count);
        dst.radiusMin    = readFloat(*point, "radiusMin", dst.radiusMin);
        dst.radiusSpan   = readFloat(*point, "radiusSpan", dst.radiusSpan);
        dst.height       = readFloat(*point, "height", dst.height);
        dst.jitterAngle  = readFloat(*point, "jitterAngle", dst.jitterAngle);
        dst.jitterRadius = readFloat(*point, "jitterRadius", dst.jitterRadius);
        dst.color        = readVec3(*point, "color", dst.color);
        dst.attenuationIndex =
            readInt(*point, "attenuationIndex", dst.attenuationIndex);
        dst.debugCubeScale =
            readFloat(*point, "debugCubeScale", dst.debugCubeScale);
        readPointLightList(*point, dst);
    }
}

void readBloom(const node& root, game::scene::SceneBloom& bloom) {
    const auto* map = find(root, "bloom");
    if (map == nullptr) {
        return;
    }
    bloom.threshold = readFloat(*map, "threshold", bloom.threshold);
    bloom.intensity = readFloat(*map, "intensity", bloom.intensity);
}

void readProbe(const node&                             root,
               std::optional<game::scene::SceneProbe>& probe) {
    const auto* map = find(root, "probe");
    if (map == nullptr) {
        return;
    }
    game::scene::SceneProbe p;
    p.position    = readVec3(*map, "position", p.position);
    p.boxMin      = readVec3(*map, "boxMin", p.boxMin);
    p.boxMax      = readVec3(*map, "boxMax", p.boxMax);
    p.environment = readString(*map, "environment");
    if (!glm::all(glm::lessThan(p.boxMin, p.boxMax))) {
        SPONGE_WARN("Scene probe box needs boxMin below boxMax on every axis; "
                    "no probe");
        return;
    }
    if (glm::any(glm::lessThan(p.position, p.boxMin)) ||
        glm::any(glm::greaterThan(p.position, p.boxMax))) {
        SPONGE_WARN("Scene probe position is outside its box; no probe");
        return;
    }
    probe = p;
}

void readObjects(const node&                            root,
                 std::vector<game::scene::SceneObject>& objects) {
    const auto* sequence = find(root, "objects");
    if (sequence == nullptr || !sequence->is_sequence()) {
        return;
    }

    for (const auto& entry : *sequence) {
        game::scene::SceneObject object;
        object.name = readString(entry, "name");
        object.path = readString(entry, "path");

        // Paths used to be compile-time constants. Now a typo is possible, so
        // an unusable entry is dropped here rather than left to desynchronise
        // the model, matrix and emissive arrays the renderer indexes together.
        if (object.name.empty() || object.path.empty()) {
            SPONGE_ERROR("Skipping scene object without a name or path");
            continue;
        }

        object.scale       = readVec3(entry, "scale", object.scale);
        object.translation = readVec3(entry, "translation", object.translation);
        object.emissive    = readVec3(entry, "emissive", object.emissive);
        auto& glass        = object.refraction;
        glass.refractive   = readBool(entry, "refractive", glass.refractive);
        glass.ior          = readFloat(entry, "ior", glass.ior);
        glass.thickness    = readFloat(entry, "thickness", glass.thickness);
        glass.tint         = readVec3(entry, "tint", glass.tint);
        // Air is outside and front faces are the only ones drawn, so an ior
        // below 1 would invert the ray. Negative thickness steps backwards.
        // Negative tint would put negative radiance into bloom.
        if (glass.ior < 1.F) {
            SPONGE_WARN("Scene object '{}' ior {} clamped to 1", object.name,
                        glass.ior);
            glass.ior = 1.F;
        }
        if (glass.thickness < 0.F) {
            SPONGE_WARN("Scene object '{}' thickness {} clamped to 0",
                        object.name, glass.thickness);
            glass.thickness = 0.F;
        }
        if (glass.tint.x < 0.F || glass.tint.y < 0.F || glass.tint.z < 0.F) {
            SPONGE_WARN("Scene object '{}' tint clamped to 0", object.name);
            glass.tint = glm::max(glass.tint, glm::vec3(0.F));
        }

        // readFloat() falls back silently on a wrong type, and the sibling
        // key refractive is a boolean, so "reflective: true" is an easy slip.
        if (const auto* value = find(entry, "reflective");
            value != nullptr && !value->is_float_number() &&
            !value->is_integer()) {
            SPONGE_WARN("Scene object '{}' reflective is not a number, ignored",
                        object.name);
        }
        object.reflective = readFloat(entry, "reflective", object.reflective);
        if (object.reflective < 0.F || object.reflective > 1.F) {
            SPONGE_WARN("Scene object '{}' reflective {} clamped to [0, 1]",
                        object.name, object.reflective);
            object.reflective = glm::clamp(object.reflective, 0.F, 1.F);
        }
        // Glass is not drawn in the depth prepass, so its reflection mask
        // would never be written.
        if (glass.refractive && object.reflective > 0.F) {
            SPONGE_WARN("Scene object '{}' is refractive, reflective ignored",
                        object.name);
            object.reflective = 0.F;
        }

        if (const auto* value = find(entry, "planar");
            value != nullptr && !value->is_boolean()) {
            SPONGE_WARN("Scene object '{}' planar is not a boolean, ignored",
                        object.name);
        }
        object.planar = readBool(entry, "planar", object.planar);
        if (object.planar && object.reflective <= 0.F) {
            SPONGE_WARN("Scene object '{}' is planar but not reflective, "
                        "planar ignored",
                        object.name);
            object.planar = false;
        }

        if (const auto* rotation = find(entry, "rotation");
            rotation != nullptr) {
            object.rotation.angle =
                glm::radians(readFloat(*rotation, "angle", 0.F));
            object.rotation.axis =
                readVec3(*rotation, "axis", object.rotation.axis);
        }

        // grid: { x: 8, z: 8, spacing: 4.0 } places x by z copies on the XZ
        // plane, from translation. Each copy is its own scene object; they
        // share one model, because AssetManager dedupes models on the path.
        const auto* grid = find(entry, "grid");
        if (grid == nullptr) {
            objects.push_back(std::move(object));
            continue;
        }
        if (object.planar) {
            SPONGE_WARN("Scene object '{}' is planar, grid ignored",
                        object.name);
            objects.push_back(std::move(object));
            continue;
        }
        constexpr int maxGridSide = 64;
        const int   countX = std::clamp(readInt(*grid, "x", 1), 1, maxGridSide);
        const int   countZ = std::clamp(readInt(*grid, "z", 1), 1, maxGridSide);
        const float spacing = readFloat(*grid, "spacing", 1.F);
        for (int x = 0; x < countX; x++) {
            for (int z = 0; z < countZ; z++) {
                auto copy = object;
                copy.name = object.name + "_" + std::to_string(x) + "_" +
                            std::to_string(z);
                copy.translation +=
                    glm::vec3(static_cast<float>(x) * spacing, 0.F,
                              static_cast<float>(z) * spacing);
                objects.push_back(std::move(copy));
            }
        }
    }
}
}  // namespace

namespace game::scene {

Scene loadScene(const std::string& path) {
    Scene scene;

    std::string error;
    const auto  bytes = sponge::core::assets::read(path, error);
    if (!error.empty()) {
        SPONGE_ERROR("Unable to open scene file: {}", error);
        return scene;
    }
    std::string text(bytes.begin(), bytes.end());
    // The file can have Windows line endings.
    std::erase(text, '\r');

    SPONGE_INFO("Loading scene file: {}", path);

    try {
        const auto root = node::deserialize(text);
        readCamera(root, scene.camera);
        readLighting(root, scene.lighting);
        readBloom(root, scene.bloom);
        readProbe(root, scene.probe);
        readObjects(root, scene.objects);
    } catch (const std::exception& e) {
        // Keep whatever parsed before the fault plus the defaults: a bad file
        // must not take the game down on the way up.
        SPONGE_ERROR("Unable to parse scene file {}: {}", path, e.what());
    }

    return scene;
}

}  // namespace game::scene
