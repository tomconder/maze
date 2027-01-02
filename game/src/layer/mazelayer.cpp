#include "layer/mazelayer.hpp"

#include "app/application.hpp"
#include "core/settings.hpp"
#include "debug/profiler.hpp"
#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "input/gameaction.hpp"
#include "input/inputcontext.hpp"
#include "input/mousecode.hpp"
#include "logging/log.hpp"
#include "maze.hpp"
#include "render/mesh/mesh.hpp"
#include "scene/gamecamera.hpp"
#include "scene/light.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr std::string_view cameraName = "maze";

// The camera is a sphere of this radius for collision. It stays above the
// near plane, or a wall would clip.
constexpr float cameraRadius = 0.3F;

constexpr int32_t maxPointLights = sponge::render::ClusteredLights::maxLights;

// Largest on-screen error a cluster may have, in pixels.
constexpr float lodPixelError = 0.5F;

// Scales by the largest axis scale, so a non-uniform scale gives a sphere
// and an error that are too large, never too small.
sponge::asset::ClusterBounds toWorld(const sponge::asset::ClusterBounds& bounds,
                                     const glm::mat4&                    model,
                                     const float scale) {
    return { glm::vec3(model * glm::vec4(bounds.center, 1.F)),
             bounds.radius * scale, bounds.error * scale };
}

// The sphere around all the instances of an instanced mesh, and the largest
// scale of an instance.
struct GroupSphere {
    glm::vec3 center;
    float     radius;
    float     scale;
};

std::optional<GroupSphere> groupSphere(const sponge::render::Model& model,
                                       const size_t                 mesh) {
    if (!model.meshInstanced(mesh)) {
        return std::nullopt;
    }
    const auto& box = model.getMeshBounds(mesh);
    return GroupSphere{ (box.min + box.max) * 0.5F,
                        glm::length(box.max - box.min) * 0.5F,
                        model.meshInstanceScale(mesh) };
}

// One cluster sphere for the whole group: the group's center, grown by the
// largest instance of the cluster, so the cut errs toward LOD0 for the
// instance nearest the camera. A parent still holds its children, so the
// cut stays monotonic.
sponge::asset::ClusterBounds inGroup(const sponge::asset::ClusterBounds& bounds,
                                     const GroupSphere& group) {
    return { group.center, group.radius + (bounds.radius * group.scale),
             bounds.error * group.scale };
}

// The clusters of every mesh whose world error is at most texelSize while
// their parent's error is over it. It does not depend on the camera.
sponge::math::ClusterCut makeShadowCut(
    const std::span<const sponge::asset::MeshCluster>      worldClusters,
    const std::vector<std::vector<sponge::math::MeshCut>>& objectMeshClusters,
    const float                                            texelSize) {
    const auto passes =
        [texelSize](const sponge::asset::ClusterBounds& bounds) {
            return bounds.error <= texelSize;
        };
    sponge::math::ClusterCut cut;
    cut.meshes.resize(objectMeshClusters.size());
    for (size_t i = 0; i < objectMeshClusters.size(); i++) {
        for (const auto slice : objectMeshClusters[i]) {
            cut.meshes[i].push_back(sponge::math::appendCut(
                worldClusters.subspan(slice.first, slice.count), passes,
                cut.ranges));
        }
    }
    return cut;
}
}  // namespace

namespace game::layer {
using sponge::app::Application;
using sponge::event::Event;
using sponge::event::MouseButtonPressedEvent;
using sponge::event::MouseButtonReleasedEvent;
using sponge::event::MouseScrolledEvent;
using sponge::event::WindowFocusEvent;
using sponge::event::WindowResizeEvent;
using sponge::gpu::AssetManager;
using sponge::gpu::DepthFunc;
using sponge::gpu::SceneTarget;
using sponge::gpu::Shader;
using sponge::gpu::ToneMapper;
using sponge::gpu::debug::GpuTimer;
using sponge::input::GameAction;
using sponge::input::InputSnapshot;
using sponge::render::AlphaPass;
using sponge::render::ClusteredLights;
using sponge::render::Mesh;
using sponge::render::Model;
using sponge::render::ModelCreateInfo;
using sponge::render::PlanarReflection;
using sponge::render::PointShadowMap;
using sponge::render::ReflectionProbe;
using sponge::render::ShadowMap;
using sponge::render::TAA;
using thread::AntiAliasing;

namespace {
struct ShadowPreset {
    uint32_t resolution;
    uint32_t cascades;
};

// Indexed by ShadowQuality. ShadowMap::maxResolution caps a cascade at 2048.
constexpr std::array<ShadowPreset, 3> shadowPresets = { {
    { .resolution = 1024, .cascades = 1 },
    { .resolution = 1024, .cascades = 2 },
    { .resolution = 2048, .cascades = 4 },
} };
static_assert(shadowPresets.size() ==
              static_cast<size_t>(ShadowQuality::Count));
}  // namespace

MazeLayer::MazeLayer(const std::string_view scenePath) :
    Layer("maze"), sceneDesc(scene::loadScene(std::string(scenePath))) {
    ambientStrength     = sceneDesc.lighting.ambient.strength;
    ao                  = sceneDesc.lighting.ambient.ambientOcclusion;
    live.pointRange     = sceneDesc.lighting.point.range;
    live.numLights      = sceneDesc.lighting.point.count;
    live.bloomThreshold = sceneDesc.bloom.threshold;
    live.bloomIntensity = sceneDesc.bloom.intensity;

    // Saved from the options screen, which opens before the maze has loaded,
    // so the values must be right here and not only after finishLoading().
    // The scene file has no say in these.
    live.ssaoEnabled =
        sponge::core::Settings::getBool("video.ssaoEnabled", live.ssaoEnabled);
    translucencyEnabled = sponge::core::Settings::getBool(
        "video.translucencyEnabled", translucencyEnabled);
}

std::vector<ModelCreateInfo> MazeLayer::getModelLoadRequests() const {
    std::vector<ModelCreateInfo> requests;
    requests.reserve(sceneDesc.objects.size());
    for (const auto& object : sceneDesc.objects) {
        // name = path, not object.name: AssetManager dedupes models on this
        // field, so two objects sharing a path must share a key too.
        // An instanced or animated object is its own model: the name carries
        // the object.
        const auto name = object.instances.empty() && !object.animation ?
                              object.path :
                              object.path + "#" + object.name;
        requests.push_back({
            .name      = name,
            .path      = object.path,
            .instances = object.instances,
        });
    }
    return requests;
}

void MazeLayer::buildCollision() {
    std::vector<glm::vec3> positions;
    std::vector<uint32_t>  indices;
    for (size_t i = 0; i < objectModels.size(); i++) {
        const auto& world = objectModels[i]->getWorld();
        const auto  first = static_cast<uint32_t>(positions.size());
        for (const auto& position : world.collisionPositions) {
            positions.emplace_back(objectModelMatrices[i] *
                                   glm::vec4(position, 1.F));
        }
        for (const auto index : world.collisionIndices) {
            indices.push_back(first + index);
        }
    }
    if (indices.empty()) {
        return;
    }
    collision.emplace(positions, indices);
}

void MazeLayer::collectModelLights() {
    for (size_t i = 0; i < objectModels.size(); i++) {
        for (const auto& light : objectModels[i]->getWorld().lights) {
            if (std::cmp_equal(modelLights.size(), maxPointLights)) {
                SPONGE_WARN("The models have more than {} lights; the rest "
                            "are dropped",
                            maxPointLights);
                return;
            }
            modelLights.push_back(
                scene::Light::fromModel(light, objectModelMatrices[i]));
        }
    }
    if (!modelLights.empty()) {
        live.numLights = static_cast<int32_t>(modelLights.size());
    }
}

std::optional<glm::vec3> MazeLayer::findSpawnPoint() const {
    for (size_t i = 0; i < objectModels.size(); i++) {
        for (const auto& point : objectModels[i]->getWorld().points) {
            if (point.kind != sponge::asset::PointKind::Spawn) {
                continue;
            }
            return glm::vec3(objectModelMatrices[i] * point.world[3]);
        }
    }
    return std::nullopt;
}

void MazeLayer::computeWorldBounds() {
    objectMeshWorldBounds.reserve(objectModels.size());
    for (size_t i = 0; i < objectModels.size(); i++) {
        const auto& model       = objectModels[i];
        const auto& modelMatrix = objectModelMatrices[i];

        std::vector<sponge::math::AABB> meshBounds;
        meshBounds.reserve(model->getMeshCount());
        sponge::math::AABB objectBounds{
            glm::vec3(std::numeric_limits<float>::max()),
            glm::vec3(std::numeric_limits<float>::lowest())
        };
        for (size_t m = 0; m < model->getMeshCount(); m++) {
            const auto worldBounds =
                sponge::math::transform(model->getMeshBounds(m), modelMatrix);
            objectBounds.min = glm::min(objectBounds.min, worldBounds.min);
            objectBounds.max = glm::max(objectBounds.max, worldBounds.max);
            meshBounds.push_back(worldBounds);
        }
        objectMeshWorldBounds.push_back(std::move(meshBounds));
        objectWorldBounds.push_back(objectBounds);

        const float scale =
            std::max({ glm::length(glm::vec3(modelMatrix[0])),
                       glm::length(glm::vec3(modelMatrix[1])),
                       glm::length(glm::vec3(modelMatrix[2])) });
        std::vector<sponge::math::MeshCut> meshClusters;
        meshClusters.reserve(model->getMeshCount());
        for (size_t m = 0; m < model->getMeshCount(); m++) {
            const auto clusters = model->getMeshClusters(m);
            // A moving mesh keeps LOD0: its clusters are placed for the pose
            // at rest, so no cluster is added.
            if (model->meshAnimated(m)) {
                meshClusters.push_back(
                    { static_cast<uint32_t>(worldClusters.size()), 0 });
                continue;
            }
            meshClusters.push_back(
                { static_cast<uint32_t>(worldClusters.size()),
                  static_cast<uint32_t>(clusters.size()) });
            const auto group = groupSphere(*model, m);
            for (auto cluster : clusters) {
                if (group) {
                    cluster.self   = inGroup(cluster.self, *group);
                    cluster.parent = inGroup(cluster.parent, *group);
                }
                cluster.self   = toWorld(cluster.self, modelMatrix, scale);
                cluster.parent = toWorld(cluster.parent, modelMatrix, scale);
                worldClusters.push_back(cluster);
            }
        }
        objectMeshClusters.push_back(std::move(meshClusters));
    }

    sceneBounds = { glm::vec3(std::numeric_limits<float>::max()),
                    glm::vec3(std::numeric_limits<float>::lowest()) };
    for (const auto& box : objectWorldBounds) {
        sceneBounds.min = glm::min(sceneBounds.min, box.min);
        sceneBounds.max = glm::max(sceneBounds.max, box.max);
    }
}

void MazeLayer::resolveAnimations() {
    for (size_t i = 0; i < objectModels.size(); i++) {
        const auto& request = sceneDesc.objects[i].animation;
        if (!request) {
            continue;
        }
        const auto clip = objectModels[i]->findClip(request->clip);
        if (!clip) {
            SPONGE_WARN("Scene object '{}': the model has no clip '{}'",
                        sceneDesc.objects[i].name, request->clip);
            continue;
        }
        animations.push_back(
            { .object = i, .clip = *clip, .mode = request->mode });
    }
}

void MazeLayer::updateAnimations(const double seconds) {
    for (auto& animation : animations) {
        const auto& model    = objectModels[animation.object];
        const auto  duration = model->clipDuration(animation.clip);
        animation.time += static_cast<float>(seconds);
        if (animation.mode == scene::AnimationMode::Loop && duration > 0.F) {
            animation.time = std::fmod(animation.time, duration);
        } else {
            animation.time = std::min(animation.time, duration);
        }
        model->poseAt(animation.clip, animation.time);
    }
}

void MazeLayer::seedRenderFrame() {
    const auto sharedMeshBounds =
        std::make_shared<const std::vector<std::vector<sponge::math::AABB>>>(
            objectMeshWorldBounds);

    // Static after this: bake into the snapshot once, not per frame.
    // prevObjectModelMatrices is the same data because nothing animates; if a
    // model matrix ever becomes per-frame, captureRenderFrame() must write
    // BOTH arrays — current from this frame, previous from the last — or
    // TAA measures motion between a live matrix and a stale one.
    {
        auto& frame                   = renderFrame;
        frame.objectModelMatrices     = objectModelMatrices;
        frame.prevObjectModelMatrices = objectModelMatrices;
        frame.objectEmissives         = objectEmissives;
        frame.objectReflectivity      = objectReflectivity;
        frame.objectModels            = objectModels;
        frame.objectMeshWorldBounds   = sharedMeshBounds;

        // All visible until the first captureRenderFrame() runs its cull.
        frame.objectMeshVisible.resize(objectMeshWorldBounds.size());
        for (auto& masks : frame.objectMeshVisibleLight) {
            masks.resize(objectMeshWorldBounds.size());
        }
        cameraCutCache.meshes.resize(objectMeshWorldBounds.size());
        cameraCutValid.resize(objectMeshWorldBounds.size());
        for (size_t i = 0; i < objectMeshWorldBounds.size(); i++) {
            cameraCutCache.meshes[i].assign(objectMeshWorldBounds[i].size(),
                                            {});
            cameraCutValid[i].assign(objectMeshWorldBounds[i].size(), 0);
        }
        // Zero slices: LOD0 until the first cull makes a cut.
        frame.cameraCut.meshes.resize(objectMeshWorldBounds.size());
        for (size_t i = 0; i < objectMeshWorldBounds.size(); i++) {
            frame.cameraCut.meshes[i].assign(objectMeshWorldBounds[i].size(),
                                             {});
            frame.objectMeshVisible[i].assign(objectMeshWorldBounds[i].size(),
                                              1);
            for (auto& masks : frame.objectMeshVisibleLight) {
                masks[i].assign(objectMeshWorldBounds[i].size(), 1);
            }
        }
    }
}

void MazeLayer::finishLoading(std::vector<std::shared_ptr<Model>> builtModels) {
    for (const auto& object : sceneDesc.objects) {
        // model matrix never changes after this point
        objectModelMatrices.push_back(glm::scale(
            glm::rotate(glm::translate(glm::mat4(1.0f), object.translation),
                        object.rotation.angle, object.rotation.axis),
            object.scale));
        objectEmissives.push_back(object.emissive);
        objectReflectivity.push_back(object.reflective);
        if (object.planar) {
            if (planarObject) {
                SPONGE_WARN("Scene object '{}' is a second planar mirror, it "
                            "uses SSR",
                            object.name);
            } else {
                planarObject = objectReflectivity.size() - 1;
            }
        }
    }
    objectModels = std::move(builtModels);

    buildCollision();
    collectModelLights();
    computeWorldBounds();
    resolveAnimations();

    const auto width  = Maze::get().getWindow()->getWidth();
    const auto height = Maze::get().getWindow()->getHeight();

    const auto gameCameraCreateInfo =
        scene::GameCameraCreateInfo{ .name = std::string(cameraName) };
    camera = std::make_shared<scene::GameCamera>(gameCameraCreateInfo);
    camera->setViewportSize(width, height);
    camera->setFov(sceneDesc.camera.fov);
    camera->setOrientation(sceneDesc.camera.yaw, sceneDesc.camera.pitch);
    camera->setPosition(sceneDesc.camera.position.value_or(
        findSpawnPoint().value_or(scene::defaultCameraPosition)));

    // A scene with no models has built no Mesh, so the shader may not exist.
    Mesh::initShader();
    const auto shader = Mesh::getShader();
    objectUniforms    = {
        .mvp          = shader->findUniform("mvp"),
        .model        = shader->findUniform("model"),
        .normalMatrix = shader->findUniform("normalMatrix"),
        .emissive     = shader->findUniform("emissive"),
    };
    shader->setFloat("ao", ao);
    shader->setBoolean("ssaoEnabled", live.ssaoEnabled);
    shader->setBoolean("translucencyEnabled", translucencyEnabled);

    shader->setFloat("ambientStrength", ambientStrength);
    shader->setFloat("giStrength", sceneDesc.lighting.ambient.giStrength);

    const auto savedQuality = sponge::core::Settings::getUInt32(
        "video.shadowQuality", static_cast<uint32_t>(shadowQuality));
    if (savedQuality < static_cast<uint32_t>(ShadowQuality::Count)) {
        shadowQuality = static_cast<ShadowQuality>(savedQuality);
    }
    const auto& preset = shadowPresets[static_cast<size_t>(shadowQuality)];
    edit([&](auto& s) {
        s.shadowCascades = preset.cascades;
        s.directional    = {
            .enabled      = sceneDesc.lighting.directional.enabled,
            .castShadow   = sceneDesc.lighting.directional.castShadow,
            .color        = sceneDesc.lighting.directional.color,
            .direction    = sceneDesc.lighting.directional.direction,
            .shadowMapRes = preset.resolution,
        };
    });
    const auto& directional = live.directional;

    shader->setBoolean("directionalLight.enabled", directional.enabled);
    shader->setBoolean("directionalLight.castShadow", directional.castShadow);
    shader->setFloat3("directionalLight.direction", directional.direction);
    shader->setFloat3("directionalLight.color", directional.color);
    shader->setFloat("evsmBleedThreshold", 0.2F);

    shadows = std::make_unique<passes::Shadowpass>(directional.shadowMapRes);

    auto scale = sponge::core::Settings::getUInt32("video.renderScalePercent",
                                                   maxRenderScalePercent);
    if (const auto forced =
            Maze::get().getCaptureHooks().scalePercentOverride();
        forced != 0) {
        scale = forced;
    }
    renderScalePercent =
        std::clamp(scale, minRenderScalePercent, maxRenderScalePercent);
    const auto renderWidth  = scaledSize(width);
    const auto renderHeight = scaledSize(height);

    post = std::make_unique<passes::Postpass>(renderWidth, renderHeight);
    post->setOutputSize(width, height);

    reflections = std::make_unique<passes::Reflectionpass>(
        planarObject.has_value(), renderWidth, renderHeight, sceneDesc.probe);

    sceneTarget = std::make_unique<SceneTarget>(renderWidth, renderHeight);

    queueResize(width, height);

    const auto w = static_cast<int>(renderWidth);
    const auto h = static_cast<int>(renderHeight);
    screenWidth  = w;
    screenHeight = h;
    clusteredLights =
        std::make_unique<ClusteredLights>(camera->getNear(), camera->getFar());

    prepass = std::make_unique<passes::Prepass>(static_cast<uint32_t>(w),
                                                static_cast<uint32_t>(h),
                                                objectModels.size());

    shader->setFloat("clusterNear", ClusteredLights::clusterNear);
    shader->setFloat("farPlane", camera->getFar());
    shader->setFloat("clusterSliceScale",
                     ClusteredLights::sliceScale(camera->getFar()));
    shader->setFloat("clusterSliceBias",
                     ClusteredLights::sliceBias(camera->getFar()));
    shader->setInteger("clusterDebug", static_cast<int>(clusterDebug));
    shader->setFloat2("screenSize",
                      glm::vec2(static_cast<float>(w), static_cast<float>(h)));
    // A smaller render target samples coarser mips; bias them back so the
    // textures keep the detail the window size would give.
    shader->setFloat("mipBias", std::log2(static_cast<float>(w) /
                                          static_cast<float>(width)));

    setNumLights(live.numLights);

    seedRenderFrame();

    // must precede setActive(true) in activate(): onUpdate/onRender only run
    // while isActive()
    resourcesReady.store(true, std::memory_order_release);
    activate();
}

void MazeLayer::activate() {
    if (isImguiOpen) {
        Maze::get().getImGuiLayer()->setActive(true);
    }
    setActive(true);
}

bool MazeLayer::coversScreen() const {
    return !Maze::get().isOptionsOpen();
}

void MazeLayer::onDetach() {
    prepass.reset();
}

void MazeLayer::onEvent(Event& event) {
    sponge::event::EventDispatcher dispatcher(event);

    dispatcher.dispatch<MouseButtonPressedEvent>(
        [this](const MouseButtonPressedEvent& mbEvent) {
            return isActive() ? this->onMouseButtonPressed(mbEvent) : false;
        });
    dispatcher.dispatch<MouseButtonReleasedEvent>(
        [this](const MouseButtonReleasedEvent& mrEvent) {
            return isActive() ? this->onMouseButtonReleased(mrEvent) : false;
        });
    dispatcher.dispatch<MouseScrolledEvent>(
        [this](const MouseScrolledEvent& msEvent) {
            return isActive() ? this->onMouseScrolled(msEvent) : false;
        });
    dispatcher.dispatch<WindowFocusEvent>(
        [this](const WindowFocusEvent& wfEvent) {
            if (isActive()) {
                this->onWindowFocus(wfEvent);
            }
            return false;
        });
    dispatcher.dispatch<WindowResizeEvent>(
        [this](const WindowResizeEvent& wsEvent) {
            return this->onWindowResize(wsEvent);
        });
}

bool MazeLayer::onUpdate(const double elapsedTime) {
    // No GPU calls here: onRender() issues them.
    if (!resourcesReady.load(std::memory_order_acquire)) {
        return true;
    }

    Maze::get().getCaptureHooks().beforeUpdate(*this);

    auto&      inputManager = Application::get().getInputManager();
    const bool overlayActive =
        Maze::get().getExitMenu()->isActive() || Maze::get().isOptionsOpen();
    if (!overlayActive) {
        inputManager.setActiveContext(sponge::input::InputContext::Gameplay);
    }
    const InputSnapshot& snap = inputManager.getSnapshot();

    if (Application::get().isEventHandledByImGui()) {
        mouseButtonPressed = false;
    } else if (!overlayActive) {
        if (snap.isActive(GameAction::Pause)) {
            Maze::get().getExitMenu()->setActive(true);
            Application::get().requestMouseVisible(true);
            inputManager.setMouseLookActive(false);
            mouseButtonPressed = false;
            inputManager.setActiveContext(sponge::input::InputContext::Menu);
            if (isImguiOpen) {
                Maze::get().getImGuiLayer()->setActive(false);
            }
        }

        if (snap.isActive(GameAction::ToggleDebugUI)) {
            isImguiOpen = !isImguiOpen;
            Maze::get().getImGuiLayer()->setActive(isImguiOpen);
        }

        updateCamera(snap, elapsedTime);
    }

    // A menu stops the clips, as it stops the camera. A step of 0 poses each
    // model where it is, so nothing counts as moved.
    updateAnimations(
        overlayActive ?
            0. :
            Maze::get().getCaptureHooks().animationStep(elapsedTime));

    captureRenderFrame();

    return true;
}

void MazeLayer::cullCamera(thread::MazeRenderFrame& frame) {
    SPONGE_PROFILE_SECTION("frustum cull");
    const auto cullStart = std::chrono::steady_clock::now();

    // Unjittered: the frustum a jittered MVP implies is the same one, off
    // by a sub-pixel translation not worth the extra matrix.
    const sponge::math::Frustum frustum(frame.cameraViewProj);

    // proj[1][1] is 1 / tan(fovY / 2).
    const float pixelsPerUnit = static_cast<float>(frame.screenHeight) *
                                frame.cameraProjection[1][1] * 0.5F;
    const auto  passes = [&](const sponge::asset::ClusterBounds& bounds) {
        return sponge::math::withinPixelError(bounds, frame.cameraPos,
                                              pixelsPerUnit, frame.nearPlane,
                                              lodPixelError);
    };
    auto& cut = frame.cameraCut;
    // The cut depends only on these, so it holds while the camera stands
    // still or turns.
    const CameraCutKey key{ frame.cameraPos, pixelsPerUnit, frame.nearPlane };
    if (!(key == cameraCutKey)) {
        cameraCutKey = key;
        cameraCutCache.ranges.clear();
        for (auto& valid : cameraCutValid) {
            std::ranges::fill(valid, 0);
        }
    }
    uint64_t indices    = 0;
    uint32_t rangeCount = 0;

    uint32_t visible = 0;
    uint32_t total   = 0;
    for (size_t i = 0; i < objectMeshWorldBounds.size(); i++) {
        const auto& bounds  = objectMeshWorldBounds[i];
        auto&       visMask = frame.objectMeshVisible[i];
        auto&       meshCut = cut.meshes[i];
        for (size_t m = 0; m < bounds.size(); m++) {
            const bool vis = frustum.intersects(bounds[m]);
            visMask[m]     = vis ? 1 : 0;
            meshCut[m]     = {};
            visible += vis ? 1U : 0U;
            if (!vis) {
                continue;
            }
            if (lodOff) {
                indices += frame.objectModels[i]->getMeshLod0IndexCount(m);
                continue;
            }
            const auto slice = objectMeshClusters[i][m];
            const auto clusters =
                std::span(worldClusters).subspan(slice.first, slice.count);
            if (!cameraCutValid[i][m]) {
                cameraCutCache.meshes[i][m] = sponge::math::appendCut(
                    clusters, passes, cameraCutCache.ranges);
                cameraCutValid[i][m] = 1;
            }
            meshCut[m] = cameraCutCache.meshes[i][m];
            rangeCount += meshCut[m].count;
            if (meshCut[m].count == 0) {
                // No clusters (a mesh built without a hierarchy): LOD0.
                indices += frame.objectModels[i]->getMeshLod0IndexCount(m);
                continue;
            }
            for (uint32_t r = 0; r < meshCut[m].count; r++) {
                indices +=
                    cameraCutCache.ranges[meshCut[m].first + r].indexCount;
            }
        }
        total += static_cast<uint32_t>(bounds.size());
    }
    visibleMeshCount.store(visible, std::memory_order_relaxed);
    totalMeshCount.store(total, std::memory_order_relaxed);
    drawnTriangleCount.store(static_cast<uint32_t>(indices / 3),
                             std::memory_order_relaxed);
    cut.ranges = cameraCutCache.ranges;
    drawnRangeCount.store(rangeCount, std::memory_order_relaxed);

    const auto cullUs = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - cullStart)
                            .count();
    cullMicros.store(static_cast<uint32_t>(cullUs), std::memory_order_relaxed);
}

void MazeLayer::capturePlanar(thread::MazeRenderFrame&    frame,
                              const thread::LiveSettings& s) {
    // Planar mirror: the camera reflected in the mirror's top face, with its
    // near plane moved onto the mirror so nothing below it is drawn. Skipped
    // when the mirror itself is frustum-culled, so a mirror behind the camera
    // costs nothing beyond the object it already is.
    frame.planarActive = false;
    if (s.planarEnabled && planarObject &&
        std::ranges::any_of(frame.objectMeshVisible[*planarObject],
                            [](const uint8_t v) { return v != 0; })) {
        const auto&     model = objectModelMatrices[*planarObject];
        const glm::vec3 point(model * glm::vec4(0.F, 1.F, 0.F, 1.F));
        const glm::vec3 normal =
            glm::normalize(glm::transpose(glm::inverse(glm::mat3(model))) *
                           glm::vec3(0.F, 1.F, 0.F));
        const glm::vec4 plane(normal, -glm::dot(normal, point));

        // From behind, the top face is not visible, so there is nothing to
        // reflect. The oblique near plane also degenerates when the camera
        // sits on the plane, so require some clearance in front of it.
        if (glm::dot(glm::vec4(frame.cameraPos, 1.F), plane) > 0.01F) {
            const auto reflection = PlanarReflection::reflectionMatrix(plane);
            const auto view       = frame.cameraView * reflection;
            const auto viewPlane  = glm::transpose(glm::inverse(view)) * plane;
            const auto projection = PlanarReflection::obliqueProjection(
                frame.cameraProjection, viewPlane);
            // Empty when the whole view is past the plane, e.g. a mirror that
            // passes the conservative cull from just outside a corner.
            if (projection) {
                frame.planarViewProj = *projection * view;
                frame.planarViewPos =
                    glm::vec3(reflection * glm::vec4(frame.cameraPos, 1.F));
                frame.planarNormal = normal;
                frame.planarIndex  = *planarObject;
                frame.planarActive = true;

                const sponge::math::Frustum frustum(frame.cameraProjection *
                                                    view);
                frame.planarObjectVisible.resize(objectWorldBounds.size());
                for (size_t i = 0; i < objectWorldBounds.size(); i++) {
                    frame.planarObjectVisible[i] =
                        frustum.intersects(objectWorldBounds[i]) ? 1 : 0;
                }
            }
        }
    }
}

void MazeLayer::captureSettings(thread::MazeRenderFrame&    frame,
                                const thread::LiveSettings& s) {
    frame.settings              = s;
    frame.settings.probeEnabled = s.probeEnabled && reflections->hasProbe();

    const auto& directional = s.directional;
    if (directional.enabled && directional.castShadow) {
        frame.cascadeCount = s.shadowCascades;
        const auto& proj   = frame.cameraProjection;
        // Pure function: onRender() may be rebuilding the shadow map.
        frame.lightSpaceMatrices = ShadowMap::fitLightSpace(
            glm::normalize(directional.direction), sceneBounds,
            { .position    = frame.cameraPos,
              .nearPlane   = frame.nearPlane,
              .farPlane    = frame.farPlane,
              .tanHalfFovY = 1.F / proj[1][1],
              .aspect      = proj[1][1] / proj[0][0] },
            frame.cascadeCount, directional.shadowMapRes, s.shadowSplitLambda);

        for (uint32_t c = 0; c < frame.cascadeCount; c++) {
            const auto& light = frame.lightSpaceMatrices[c];
            // Row 0 of an orthographic light matrix has length 2 / box
            // width.
            // Rounded to 1e-5: the box edges are cx +- r, so the width
            // changes in the last float bit as the camera moves, and an
            // exact compare would make the cut again on those frames.
            const float texelSize =
                std::round(
                    2.F /
                    (glm::length(
                         glm::vec3(light[0][0], light[1][0], light[2][0])) *
                     static_cast<float>(std::min(directional.shadowMapRes,
                                                 ShadowMap::maxResolution))) *
                    1e5F) /
                1e5F;
            if (!lodOff && (!shadowCuts[c] || shadowCutTexel[c] != texelSize)) {
                shadowCuts[c] =
                    std::make_shared<const sponge::math::ClusterCut>(
                        makeShadowCut(worldClusters, objectMeshClusters,
                                      texelSize));
                shadowCutTexel[c] = texelSize;
            }
            frame.shadowCuts[c] = lodOff ? nullptr : shadowCuts[c];

            const sponge::math::Frustum lightFrustum(
                frame.lightSpaceMatrices[c]);
            for (size_t i = 0; i < objectMeshWorldBounds.size(); i++) {
                const auto& bounds  = objectMeshWorldBounds[i];
                auto&       visMask = frame.objectMeshVisibleLight[c][i];
                for (size_t m = 0; m < bounds.size(); m++) {
                    visMask[m] = lightFrustum.intersects(bounds[m]) ? 1 : 0;
                }
            }
        }
    }

    if (s.numLights != builtLights) {
        buildPointLights(s.numLights);
    }
    for (int32_t i = 0; i < s.numLights; i++) {
        frame.lights[i]             = pointLights.at(i);
        frame.prevLightPositions[i] = prevLightPositions.at(i);
        if (modelLights.empty()) {
            frame.lights[i].range = s.pointRange;
        }
        prevLightPositions.at(i) = pointLights.at(i).position;
    }
}

void MazeLayer::captureRenderFrame() {
    auto& frame = renderFrame;

    // One locked copy for the whole snapshot, so the jitter branch below, the
    // planar mirror and every pass that reads frame.settings agree. Reading a
    // setting twice would let a change land between the reads.
    const auto settings = snapshotSettings();

    frame.cameraMVP      = camera->getMVP();
    frame.cameraViewProj = frame.cameraMVP;
    frame.jitter         = glm::vec2(0.F);
    if (settings.antiAliasing == AntiAliasing::Taa) {
        const auto upscaleRatio = static_cast<float>(maxRenderScalePercent) /
                                  static_cast<float>(renderScalePercent.load());
        const auto jitter       = TAA::haltonJitter(
            jitterIndex++, static_cast<uint32_t>(screenWidth.load()),
            static_cast<uint32_t>(screenHeight.load()),
            TAA::jitterPhaseCount(upscaleRatio));
        frame.jitter = jitter;
        frame.cameraMVP =
            glm::translate(glm::mat4(1.F), glm::vec3(jitter, 0.F)) *
            frame.cameraMVP;
    }
    frame.invCameraMVP       = glm::inverse(frame.cameraMVP);
    frame.prevCameraViewProj = prevCameraViewProj;
    prevCameraViewProj       = frame.cameraViewProj;

    frame.cameraView       = camera->getViewMatrix();
    frame.cameraProjection = camera->getProjectionMatrix();
    frame.cameraPos        = camera->getPosition();
    frame.nearPlane        = camera->getNear();
    frame.farPlane         = camera->getFar();
    frame.screenWidth      = screenWidth;
    frame.screenHeight     = screenHeight;

    cullCamera(frame);

    capturePlanar(frame, settings);

    captureSettings(frame, settings);

    // Last: everything above is real per-frame state now, not finishLoading()'s
    // pre-seeded defaults.
    frame.populated = true;
}

void MazeLayer::applyPendingChanges() {
    if (pendingShadowRebuild.load(std::memory_order_acquire)) {
        const auto res =
            pendingShadowRebuildRes.load(std::memory_order_relaxed);
        shadows->rebuild(res);
        pendingShadowRebuild.store(false, std::memory_order_relaxed);
    }

    if (pendingResize.load(std::memory_order_acquire)) {
        const auto dims =
            pendingResizeDimensions.load(std::memory_order_relaxed);
        const auto windowWidth  = static_cast<uint32_t>(dims >> 32U);
        const auto windowHeight = static_cast<uint32_t>(dims & 0xFFFFFFFFU);
        const auto w            = scaledSize(windowWidth);
        const auto h            = scaledSize(windowHeight);
        sponge::gpu::setViewport(0, 0, static_cast<int32_t>(windowWidth),
                                 static_cast<int32_t>(windowHeight));
        post->setOutputSize(windowWidth, windowHeight);
        post->resize(w, h);
        reflections->resize(w, h);
        sceneTarget->resize(w, h);
        screenWidth  = static_cast<int32_t>(w);
        screenHeight = static_cast<int32_t>(h);
        prepass->resize(w, h);

        const auto shader = Mesh::getShader();
        shader->setFloat2("screenSize", glm::vec2(static_cast<float>(w),
                                                  static_cast<float>(h)));
        shader->setFloat("mipBias", std::log2(static_cast<float>(w) /
                                              static_cast<float>(windowWidth)));
        pendingResize.store(false, std::memory_order_relaxed);
    }
}

void MazeLayer::onRender() {
    SPONGE_PROFILE_SECTION("onRender");
    // Render thread only — all GPU calls here.
    applyPendingChanges();

    // The snapshot onUpdate() filled for this frame.
    const auto& frame = renderFrame;

    // Draw nothing in two cases, and the frame keeps what is on screen. The
    // options screens paint an opaque full-screen quad over the scene. And
    // until the first real snapshot, finishLoading() has seeded placeholders
    // with no camera, so the scene would show only its tone-mapped clear
    // colour for a few frames.
    if (Maze::get().isOptionsOpen() || !frame.populated) {
        return;
    }

    // The passes below draw at the render size. The resolve switches to the
    // window size, where the menus and the UI draw after it.
    sponge::gpu::setViewport(0, 0, screenWidth.load(), screenHeight.load());

    if (Maze::get().getCaptureHooks().wantsGpuTimer()) {
        if (!gpuTimer) {
            gpuTimer.emplace();
        }
        SPONGE_PROFILE_SECTION("gpu timer begin");
        gpuTimer->nextFrame();
    }

    Maze::get().getCaptureHooks().beforeRender();

    // Pick up whichever occlusion queries resolved since last frame, before
    // any pass decides what's visible.
    {
        SPONGE_PROFILE_SECTION("occlusion poll");
        prepass->setOcclusionMode(occlusionMode);
        prepass->pollOcclusion();
    }

    // Decided once, after occlusion results are in: the mirrored render and
    // the composite that draws it must agree, or the composite can draw a
    // stale or cleared reflection texture.
    const bool planarDrawn = frame.planarActive && reflections->hasPlanar() &&
                             prepass->visible(frame.planarIndex);

    // The matrices of the moving meshes, before any pass draws them.
    for (const auto& animation : animations) {
        frame.objectModels[animation.object]->uploadPose();
    }

    // Shadow cascades and point light cubes.
    shadows->render(frame, gpuTimer);

    // The reflection probe, once, after the shadow map it lights with.
    if (reflections->hasProbe() && !reflections->probeReady()) {
        reflections->captureProbe(frame, *shadows);
    }

    // Depth prepass.
    gpuBegin("prepass");
    [[maybe_unused]] const size_t prepassIndices =
        prepass->draw(frame, sceneDesc.lighting.point.debugCubeScale);
    gpuEnd();

    // Occlusion queries against the depth just rasterized —
    // results feed next frame's occlusion skip, not this one's.
    gpuBegin("occlusion");
    prepass->queryOcclusion(frame, objectWorldBounds);
    gpuEnd();
    // Start the GPU on the prepass while the CPU records the opaque pass.
    sponge::gpu::flush();

    // The scene seen in the planar mirror.
    if (planarDrawn) {
        gpuBegin("planar");
        reflections->renderPlanar(frame, *shadows);
        gpuEnd();
    }

    // Light culling.
    if (frame.settings.numLights > 0) {
        SPONGE_PROFILE_SECTION("lightcull");
        gpuBegin("lightcull");
        clusteredLights->update(frame.lights.data(), frame.settings.numLights,
                                frame.cameraView, frame.cameraProjection);
        gpuEnd();
    }

    // SSAO, against the depth prepass's depth + view-space normal.
    post->renderSsao(frame, prepass->target(), gpuTimer);

    // Opaque pass, into the linear HDR scene target.
    const bool fxaaActive = frame.settings.antiAliasing == AntiAliasing::Fxaa;
    const bool taaActive  = frame.settings.antiAliasing == AntiAliasing::Taa;

    gpuBegin("opaque");
    {
        SPONGE_PROFILE_SECTION("opaque setup");
        // Depth is already in the buffer from the prepass, so the opaque pass
        // draws with LessEqual and depth writes off: zero overdraw.
        constexpr sponge::gpu::PipelineState opaqueState{
            .depthFunc  = DepthFunc::LessEqual,
            .depthWrite = false,
        };
        sceneTarget->begin(opaqueState);

        // Blit prepass depth in so the opaque pass can use LessEqual (zero
        // overdraw). Both targets use the same depth format.
        prepass->target().blitDepthToBound();
        sponge::gpu::clearColor();
    }

    [[maybe_unused]] const size_t opaqueIndices = renderGameObjects(frame);
    Maze::get().getCaptureHooks().checkLod(prepassIndices, opaqueIndices);

    // The cubes are in the prepass too, so their depth is already in the
    // buffer — Less would reject every one of their fragments. They stay
    // on the opaque pass's LessEqual / depth-write-off state.
    prepass->drawLightCubes(frame, sceneDesc.lighting.point.debugCubeScale);

    if (planarDrawn) {
        reflections->compositePlanar(frame, screenWidth.load(),
                                     screenHeight.load());
    }

    // After everything opaque, since a blended surface reads what is behind
    // it. It is not in the prepass, so SSR and TAA see the surface behind it.
    renderBlendedObjects(frame);
    gpuEnd();
    // Same for the opaque pass, while the CPU records bloom and the resolve.
    sponge::gpu::flush();

    post->renderSsr(frame, *sceneTarget, prepass->target(), gpuTimer);

    {
        SPONGE_PROFILE_SECTION("scene end");
        sceneTarget->end();
    }

    // Bloom.
    const auto bloom = post->renderBloom(frame, *sceneTarget, gpuTimer);

    // Resolve to display.
    post->resolve(frame, *sceneTarget, prepass->target(), bloom, fxaaActive,
                  taaActive, gpuTimer);

    if (gpuTimer) {
        SPONGE_PROFILE_SECTION("gpu timer end");
        gpuTimer->endFrame();
    }

    Maze::get().getCaptureHooks().afterRender(*this, frame, fxaaActive,
                                              taaActive, bloom.texture);
}

float MazeLayer::getAmbientStrength() const {
    return ambientStrength;
}

void MazeLayer::setAmbientStrength(const float val) {
    ambientStrength = val;

    const auto shader = Mesh::getShader();
    shader->setFloat("ambientStrength", ambientStrength);
}

std::shared_ptr<scene::GameCamera> MazeLayer::getCamera() const {
    return camera;
}

void MazeLayer::setDirectionalLightCastsShadow(const bool value) {
    edit([value](auto& s) { s.directional.castShadow = value; });

    const auto shader = Mesh::getShader();
    shader->setBoolean("directionalLight.castShadow", value);
}

void MazeLayer::setDirectionalLightColor(const glm::vec3& color) {
    edit([&color](auto& s) { s.directional.color = color; });

    const auto shader = Mesh::getShader();
    shader->setFloat3("directionalLight.color", color);
}

void MazeLayer::setDirectionalLightDirection(const glm::vec3& direction) {
    edit([&direction](auto& s) { s.directional.direction = direction; });

    const auto shader = Mesh::getShader();
    shader->setFloat3("directionalLight.direction", direction);
}

void MazeLayer::setDirectionalLightEnabled(const bool value) {
    edit([value](auto& s) { s.directional.enabled = value; });

    const auto shader = Mesh::getShader();
    shader->setBoolean("directionalLight.enabled", value);
}

void MazeLayer::setShadowQuality(const ShadowQuality quality) {
    shadowQuality      = quality;
    const auto& preset = shadowPresets[static_cast<size_t>(quality)];
    setShadowCascades(preset.cascades);
    if (preset.resolution != live.directional.shadowMapRes) {
        edit([&preset](auto& s) {
            s.directional.shadowMapRes = preset.resolution;
        });
        pendingShadowRebuildRes.store(preset.resolution,
                                      std::memory_order_relaxed);
        pendingShadowRebuild.store(true, std::memory_order_release);
    }
}

int32_t MazeLayer::maxNumLights() const {
    return modelLights.empty() ? maxPointLights :
                                 static_cast<int32_t>(modelLights.size());
}

void MazeLayer::setNumLights(const int32_t val) {
    const auto most = maxNumLights();
    edit([val, most](auto& s) { s.numLights = std::clamp(val, 0, most); });

    const auto shader = Mesh::getShader();
    shader->setInteger("numLights", live.numLights);
}

void MazeLayer::setClusterDebug(const sponge::render::ClusterDebugView view) {
    clusterDebug = view;
    Mesh::getShader()->setInteger("clusterDebug", static_cast<int>(view));
}

void MazeLayer::buildPointLights(const int32_t count) {
    if (!modelLights.empty()) {
        for (int32_t i = 0; i < count; i++) {
            pointLights.at(i) = modelLights.at(i);
        }
        builtLights = count;
        return;
    }

    const auto& params = sceneDesc.lighting.point;

    // NOLINTNEXTLINE(bugprone-random-generator-seed) fixed layout
    std::mt19937                   rng(42U);
    std::uniform_real_distribution jitterAngle(-params.jitterAngle,
                                               params.jitterAngle);
    std::uniform_real_distribution jitterRadius(-params.jitterRadius,
                                                params.jitterRadius);

    // Lights sit on a fixed ellipse: radiusMin is the short (Z) semi-axis,
    // radiusMin + radiusSpan the long (X) one — the same two knobs that
    // used to bound the spiral now shape the oval.
    const float radiusX = params.radiusMin + params.radiusSpan;
    const float radiusZ = params.radiusMin;

    for (int32_t i = 0; i < count; i++) {
        const float angle = glm::two_pi<float>() * i / count + jitterAngle(rng);
        auto&       light = pointLights.at(i);
        light.color    = scene::Light::toColor(params.color, params.intensity);
        light.position = glm::vec3(
            (radiusX + jitterRadius(rng)) * glm::sin(angle), params.height,
            -(radiusZ + jitterRadius(rng)) * glm::cos(angle));
    }
    builtLights = count;
}

void MazeLayer::onWindowFocus(const WindowFocusEvent& event) {
    if (!event.isFocused()) {
        mouseButtonPressed = false;
        Application::get().setMouseVisible(true);
        Application::get().getInputManager().setMouseLookActive(false);
    }
}

bool MazeLayer::onMouseButtonPressed(const MouseButtonPressedEvent& event) {
    if (event.getMouseButton() == sponge::input::MouseButton::Button0) {
        Application::get().centerMouse();
        Application::get().setMouseVisible(false);
        Application::get().getInputManager().setMouseLookActive(true);
        mouseButtonPressed = true;
        return true;
    }
    return false;
}

bool MazeLayer::onMouseButtonReleased(const MouseButtonReleasedEvent& event) {
    if (event.getMouseButton() == sponge::input::MouseButton::Button0) {
        Application::get().setMouseVisible(true);
        Application::get().getInputManager().setMouseLookActive(false);
        mouseButtonPressed = false;
        return true;
    }
    return false;
}

bool MazeLayer::onMouseScrolled(const MouseScrolledEvent& event) const {
    camera->mouseScroll({ event.getXOffset(), event.getYOffset() });
    return true;
}

bool MazeLayer::onWindowResize(const WindowResizeEvent& event) const {
    if (!camera) {
        // camera not created until finishLoading(); resize is moot before then
        return false;
    }
    camera->setViewportSize(event.getWidth(), event.getHeight());
    queueResize(event.getWidth(), event.getHeight());
    return false;
}

uint32_t MazeLayer::scaledSize(const uint32_t windowSize) const {
    constexpr uint32_t percentBase = 100;
    return std::max(1U,
                    (windowSize * renderScalePercent.load() + percentBase / 2) /
                        percentBase);
}

void MazeLayer::setRenderScalePercent(const uint32_t percent) {
    renderScalePercent =
        std::clamp(percent, minRenderScalePercent, maxRenderScalePercent);
    pendingResize.store(true, std::memory_order_release);
}

void MazeLayer::queueResize(const uint32_t w, const uint32_t h) const {
    // Defer viewport/FXAA resize to onRender() on the render thread.
    // Store dimensions before setting the flag so the release fence on
    // pendingResize makes the relaxed store visible to the acquire reader.
    pendingResizeDimensions.store((static_cast<uint64_t>(w) << 32U) |
                                      static_cast<uint64_t>(h),
                                  std::memory_order_relaxed);
    pendingResize.store(true, std::memory_order_release);
}

void MazeLayer::bindLitShader(const std::shared_ptr<Shader>& shader,
                              const thread::MazeRenderFrame& frame) const {
    clusteredLights->bindSSBOs();
    shader->setFloat2("screenSize",
                      glm::vec2(static_cast<float>(frame.screenWidth),
                                static_cast<float>(frame.screenHeight)));
    shader->setFloat3("viewPos", frame.cameraPos);
    // World-space camera forward = -(third row of the view matrix).
    shader->setFloat3("viewForward",
                      -glm::vec3(frame.cameraView[0][2], frame.cameraView[1][2],
                                 frame.cameraView[2][2]));

    shadows->bind(*shader, frame);
    shadows->bindPoint(*shader, frame);

    sponge::gpu::bindTexture(10, post->ssaoTexture());

    const bool useProbe =
        frame.settings.probeEnabled && reflections->probeReady();
    shader->setBoolean("probeEnabled", useProbe);
    shader->setBoolean("giEnabled", frame.settings.giEnabled);
    if (useProbe) {
        reflections->bindProbe(12);
        reflections->bindProbeIrradiance(15);
    }
}

void MazeLayer::setObjectUniforms(const std::shared_ptr<Shader>& shader,
                                  const thread::MazeRenderFrame& frame,
                                  const size_t                   object) const {
    const auto& modelMatrix = frame.objectModelMatrices[object];

    shader->setMat4(objectUniforms.mvp, frame.cameraMVP * modelMatrix);
    shader->setMat4(objectUniforms.model, modelMatrix);
    const auto normalMatrix =
        glm::mat4(glm::transpose(glm::inverse(glm::mat3(modelMatrix))));
    shader->setMat4(objectUniforms.normalMatrix, normalMatrix);
    shader->setFloat3(objectUniforms.emissive, frame.objectEmissives[object]);
}

size_t
    MazeLayer::renderGameObjects(const thread::MazeRenderFrame& frame) const {
    SPONGE_PROFILE_SECTION("renderGameObjects");
    const auto shader = Mesh::getShader();
    shader->bind();
    bindLitShader(shader, frame);

    uint32_t occlusionVisible = 0;
    size_t   drawn            = 0;
    for (size_t i = 0; i < frame.objectModels.size(); i++) {
        if (!prepass->visible(i)) {
            continue;
        }
        occlusionVisible++;

        setObjectUniforms(shader, frame, i);

        drawn += frame.objectModels[i]->render(
            shader, frame.objectMeshVisible[i], AlphaPass::All,
            frame.cameraCut.meshes[i], frame.cameraCut.ranges);
    }
    occlusionVisibleCount.store(occlusionVisible, std::memory_order_relaxed);
    occlusionTotalCount.store(static_cast<uint32_t>(frame.objectModels.size()),
                              std::memory_order_relaxed);

    shader->unbind();
    return drawn;
}

size_t MazeLayer::renderBlendedObjects(
    const thread::MazeRenderFrame& frame) const {
    SPONGE_PROFILE_SECTION("renderBlendedObjects");
    if (!frame.objectMeshWorldBounds) {
        return 0;
    }

    struct BlendedDraw {
        float  distanceSquared;
        size_t object;
        size_t mesh;
    };
    // Only the render thread draws, so the scratch array is reused.
    static thread_local std::vector<BlendedDraw> draws;
    draws.clear();
    for (size_t i = 0; i < frame.objectModels.size(); i++) {
        const auto& model = frame.objectModels[i];
        if (!model->hasBlendedMeshes() || !prepass->visible(i)) {
            continue;
        }
        for (size_t m = 0; m < model->getMeshCount(); m++) {
            if (!model->meshBlended(m) || frame.objectMeshVisible[i][m] == 0) {
                continue;
            }
            const auto& box  = (*frame.objectMeshWorldBounds)[i][m];
            const auto  away = (box.min + box.max) * 0.5F - frame.cameraPos;
            draws.push_back({ glm::dot(away, away), i, m });
        }
    }
    if (draws.empty()) {
        return 0;
    }
    std::ranges::sort(draws, std::greater{}, &BlendedDraw::distanceSquared);

    const auto shader = Mesh::getShader();
    shader->bind();
    bindLitShader(shader, frame);
    size_t drawn = 0;
    for (const auto& draw : draws) {
        setObjectUniforms(shader, frame, draw.object);
        drawn += frame.objectModels[draw.object]->renderMesh(
            shader, draw.mesh, frame.cameraCut.meshes[draw.object][draw.mesh],
            frame.cameraCut.ranges);
    }
    shader->unbind();
    return drawn;
}

void MazeLayer::collideCamera(const glm::vec3& from) const {
    if (!collision) {
        return;
    }
    const auto to = camera->getPosition();
    camera->setPosition(collision->moveSphere(from, to - from, cameraRadius));
}

void MazeLayer::updateCamera(const InputSnapshot& snap,
                             const double         elapsedTime) const {
    const auto from = camera->getPosition();

    camera->moveForward(elapsedTime * static_cast<double>(snap.getAxis(
                                          GameAction::MoveForward)));
    camera->moveBackward(
        elapsedTime * static_cast<double>(snap.getAxis(GameAction::MoveBack)));
    camera->strafeLeft(elapsedTime *
                       static_cast<double>(snap.getAxis(GameAction::MoveLeft)));
    camera->strafeRight(
        elapsedTime * static_cast<double>(snap.getAxis(GameAction::MoveRight)));

    // Apply mouse look only when the mouse is captured (left button held),
    // or always for gamepad look (right stick).
    const bool useMouse =
        mouseButtonPressed &&
        snap.activeDevice == sponge::input::ActiveDevice::KeyboardMouse;
    const bool useGamepad =
        snap.activeDevice == sponge::input::ActiveDevice::Gamepad;

    if (useMouse || useGamepad) {
        const float lookH = snap.getAxis(GameAction::LookHorizontal);
        const float lookV = snap.getAxis(GameAction::LookVertical);
        if (lookH != 0.F || lookV != 0.F) {
            camera->mouseMove({ lookH, lookV });
        }
    }

    collideCamera(from);
}

void MazeLayer::setAntiAliasing(const AntiAliasing val) {
    edit([val](auto& s) { s.antiAliasing = val; });
    if (post) {
        post->invalidateTaaHistory();
    }
}

void MazeLayer::setSsaoEnabled(const bool val) {
    edit([val](auto& s) { s.ssaoEnabled = val; });

    // The mesh shader does not exist until the maze has loaded; finishLoading()
    // sends it the stored value then.
    if (const auto shader = Mesh::getShader()) {
        shader->setBoolean("ssaoEnabled", val);
    }
}

bool MazeLayer::isTranslucencyEnabled() const {
    return translucencyEnabled;
}

void MazeLayer::setTranslucencyEnabled(const bool val) {
    translucencyEnabled = val;

    // A shader uniform, so it needs no per-frame copy in the snapshot. Before
    // the maze has loaded there is no shader; finishLoading() sends the value.
    if (const auto shader = Mesh::getShader()) {
        shader->setBoolean("translucencyEnabled", val);
    }
}

bool MazeLayer::isImguiActive() const {
    return isImguiOpen;
}
}  // namespace game::layer
