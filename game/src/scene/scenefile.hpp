#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace game::scene {

// What a clip does when it reaches its end: start again, or hold the last pose.
enum class AnimationMode { Loop, Once };

// The clip of the object's model that plays from the start of the scene.
struct SceneAnimation {
    std::string   clip;
    AnimationMode mode{ AnimationMode::Loop };
};

// loadScene expands the `grid` key into copies, so the rest of the game sees
// only plain objects.
struct SceneObject {
    std::string name;
    std::string path;
    glm::vec3   scale{ 1.F };
    struct {
        // Radians. The file states degrees; loadScene() converts.
        float     angle{ 0.F };
        glm::vec3 axis{ 0.F, 1.F, 0.F };
    } rotation{};
    glm::vec3 translation{ 0.F };
    glm::vec3 emissive{ 0.F };
    // Mirror strength: 0 is off, 1 is a full mirror. With SSR, only what is
    // on screen can be reflected. A planar mirror reflects the whole scene.
    float reflective{ 0.F };
    // Reflect with a mirrored scene render instead of SSR. The plane is the
    // object's top face (local y = 1). Needs reflective > 0.
    bool planar{ false };
    // Not empty: the object is drawn once per matrix as one instanced group.
    // Each matrix holds the whole placement of its copy, so the scale,
    // rotation and translation above stay at their defaults.
    std::vector<glm::mat4> instances;
    // Plays a clip of the model. The object has a model of its own, so two
    // objects that name one path do not share a pose. Not for an instanced
    // object.
    std::optional<SceneAnimation> animation;
};

inline constexpr glm::vec3 defaultCameraPosition{ -16.F, 4.F, 0.F };

struct SceneCamera {
    // Unset: the camera starts at the first spawn point of the scene's
    // models, or at defaultCameraPosition when there is none.
    std::optional<glm::vec3> position;
    float                    fov{ 60.F };
    // Degrees, like the camera itself. Yaw 0 looks down +X; pitch clamps to
    // the poles.
    float yaw{ 0.F };
    float pitch{ 0.F };
};

struct SceneAmbient {
    float strength{ .25F };
    // Scales the probe's irradiance term only, on top of strength. The flat
    // term, which is the fallback, ignores it.
    float giStrength{ 1.F };
    // 1 = no extra attenuation. SSAO supplies real per-pixel occlusion; this
    // is a flat multiplier on top of it, for an artist to darken ambient
    // further without touching SSAO's radius/bias.
    float ambientOcclusion{ .25F };
};

struct SceneDirectionalLight {
    bool      enabled{ true };
    bool      castShadow{ true };
    glm::vec3 color{ 1.F };
    glm::vec3 direction{ 0.F, -20.F, 1.333F };
};

// Point lights are placed by a seeded spiral rather than authored one by one,
// so the light count stays adjustable at run time without the file and the
// count disagreeing about positions.
struct ScenePointLights {
    int32_t   count{ 0 };
    float     radiusMin{ 1.5F };
    float     radiusSpan{ 13.5F };
    float     height{ 10.F };
    float     jitterAngle{ .4F };
    float     jitterRadius{ .5F };
    glm::vec3 color{ 1.F };
    // Candela, the unit KHR_lights_punctual uses.
    float intensity{ 1000.F };
    // World units. A light does not reach past it.
    float range{ 23.F };
    float debugCubeScale{ .1F };
};

struct SceneLighting {
    SceneAmbient          ambient;
    SceneDirectionalLight directional;
    ScenePointLights      point;
};

// Both act on LINEAR radiance before tone mapping, so they are tuned to this
// scene's lighting. The debug sliders change them for the current run only.
struct SceneBloom {
    float threshold{ .8F };
    float intensity{ .08F };
};

// A reflection probe: the scene captured once into a cubemap at position,
// and box-projected against [boxMin, boxMax] when surfaces sample it. The box
// is the room the probe stands in. The environment is a baked equirect image
// (the manifest's environments section) that the capture shows through an
// opening in the scene. Empty is a flat grey background.
struct SceneProbe {
    glm::vec3   position{ 0.F };
    glm::vec3   boxMin{ 0.F };
    glm::vec3   boxMax{ 0.F };
    std::string environment;
};

struct Scene {
    SceneCamera   camera;
    SceneLighting lighting;
    SceneBloom    bloom;
    // Empty when the file has no valid probe block: ambient stays flat.
    std::optional<SceneProbe> probe;
    std::vector<SceneObject>  objects;
};

// Reads a YAML scene description, with path taken relative to the resource
// directory. Every key is optional and falls back to the value above, so a
// partial file still yields a complete scene. A missing or malformed file
// logs and yields the defaults with no objects.
Scene loadScene(const std::string& path);

}  // namespace game::scene
