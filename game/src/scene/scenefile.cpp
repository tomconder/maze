#include "scene/scenefile.hpp"

#include "asset/assetfiles.hpp"
#include "logging/log.hpp"

#include <fkYAML/node.hpp>
#include <glm/common.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <optional>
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
    if (find(*map, "position") != nullptr) {
        camera.position =
            readVec3(*map, "position", game::scene::defaultCameraPosition);
    }
    camera.fov   = readFloat(*map, "fov", camera.fov);
    camera.yaw   = readFloat(*map, "yaw", camera.yaw);
    camera.pitch = readFloat(*map, "pitch", camera.pitch);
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
        dst.intensity    = readFloat(*point, "intensity", dst.intensity);
        dst.range        = readFloat(*point, "range", dst.range);
        dst.debugCubeScale =
            readFloat(*point, "debugCubeScale", dst.debugCubeScale);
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

// animation: { clip: name, mode: loop | once }
std::optional<game::scene::SceneAnimation>
    readAnimation(const node& entry, const std::string& objectName) {
    const auto* map = find(entry, "animation");
    if (map == nullptr) {
        return std::nullopt;
    }
    game::scene::SceneAnimation animation;
    animation.clip = readString(*map, "clip");
    if (animation.clip.empty()) {
        SPONGE_WARN("Scene object '{}' has an animation with no clip; "
                    "ignored",
                    objectName);
        return std::nullopt;
    }
    const auto mode = readString(*map, "mode");
    if (mode == "once") {
        animation.mode = game::scene::AnimationMode::Once;
    } else if (!mode.empty() && mode != "loop") {
        SPONGE_WARN("Scene object '{}' has the animation mode '{}'; use loop "
                    "or once",
                    objectName, mode);
    }
    return animation;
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

        object.reflective = readFloat(entry, "reflective", object.reflective);
        if (object.reflective < 0.F || object.reflective > 1.F) {
            SPONGE_WARN("Scene object '{}' reflective {} clamped to [0, 1]",
                        object.name, object.reflective);
            object.reflective = glm::clamp(object.reflective, 0.F, 1.F);
        }
        object.planar = readBool(entry, "planar", object.planar);
        if (object.planar && object.reflective <= 0.F) {
            SPONGE_WARN("Scene object '{}' is planar but not reflective, "
                        "planar ignored",
                        object.name);
            object.planar = false;
        }

        object.animation = readAnimation(entry, object.name);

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
        // instanced: true makes the copies one object that is drawn as a
        // group, instead of one object each.
        const bool    instanced   = readBool(*grid, "instanced", false);
        constexpr int maxGridSide = 100;
        const int   countX = std::clamp(readInt(*grid, "x", 1), 1, maxGridSide);
        const int   countZ = std::clamp(readInt(*grid, "z", 1), 1, maxGridSide);
        const float spacing = readFloat(*grid, "spacing", 1.F);
        if (instanced) {
            if (object.animation) {
                SPONGE_WARN("Scene object '{}' is instanced, animation "
                            "ignored",
                            object.name);
                object.animation.reset();
            }
            const auto place = [&object](const glm::vec3& translation) {
                return glm::scale(
                    glm::rotate(glm::translate(glm::mat4(1.F), translation),
                                object.rotation.angle, object.rotation.axis),
                    object.scale);
            };
            for (int x = 0; x < countX; x++) {
                for (int z = 0; z < countZ; z++) {
                    object.instances.push_back(
                        place(object.translation +
                              glm::vec3(static_cast<float>(x) * spacing, 0.F,
                                        static_cast<float>(z) * spacing)));
                }
            }
            object.scale       = glm::vec3(1.F);
            object.rotation    = {};
            object.translation = glm::vec3(0.F);
            objects.push_back(std::move(object));
            continue;
        }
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
    const auto  bytes = sponge::asset::read(path, error);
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
