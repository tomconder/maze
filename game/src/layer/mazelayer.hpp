#pragma once

#include "event/applicationevent.hpp"
#include "event/event.hpp"
#include "event/mouseevent.hpp"
#include "gpu/debug/gputimer.hpp"
#include "gpu/scenetarget.hpp"
#include "gpu/shader.hpp"
#include "input/inputsnapshot.hpp"
#include "layer/layer.hpp"
#include "layer/passes/gpupass.hpp"
#include "layer/passes/postpass.hpp"
#include "layer/passes/prepass.hpp"
#include "layer/passes/reflectionpass.hpp"
#include "layer/passes/shadowpass.hpp"
#include "math/clustercut.hpp"
#include "math/collisionmesh.hpp"
#include "math/frustum.hpp"
#include "render/light/clusteredlights.hpp"
#include "render/light/pointshadowmap.hpp"
#include "render/light/shadowmap.hpp"
#include "render/mesh/model.hpp"
#include "scene/gamecamera.hpp"
#include "scene/scenefile.hpp"
#include "thread/mazerenderframe.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace game::capture {
class CaptureHooks;
}

namespace game::layer {
// Saved as video.shadowQuality. Keep the order: the options list and the
// saved value use it as an index.
enum class ShadowQuality : uint32_t { Low, Medium, High, Count };

class MazeLayer final : public sponge::layer::Layer {
public:
    static constexpr std::string_view defaultScenePath = "/scenes/maze.yaml";

    explicit MazeLayer(std::string_view scenePath = defaultScenePath);

    // The final pass writes the whole back buffer, unless an options screen
    // has taken over and onRender() skips the scene.
    bool coversScreen() const override;

    void onDetach() override;

    void onEvent(sponge::event::Event& event) override;

    // Camera logic + fill per-frame snapshot. No GPU calls.
    bool onUpdate(double elapsedTime) override;

    // Render thread: all GPU commands, reads from latest update snapshot.
    void onRender() override;

    float getAmbientStrength() const;

    void setAmbientStrength(float val);

    std::shared_ptr<scene::GameCamera> getCamera() const;

    // The live settings. The render thread (debug UI, options screens,
    // startup) is the only writer, so it may read settings() directly. The
    // snapshot takes one copy per frame with snapshotSettings().
    const thread::LiveSettings& settings() const {
        return live;
    }
    thread::LiveSettings snapshotSettings() const {
        std::scoped_lock lock(settingsMutex);
        return live;
    }
    // Render thread only: change fields under the lock. A setting that also
    // needs a shader uniform or a rebuild has a setter below that does both.
    template <typename Func>
    void edit(Func&& func) {
        std::scoped_lock lock(settingsMutex);
        std::forward<Func>(func)(live);
    }

    // Whether the models set the lights, which then keep their own range.
    bool hasModelLights() const {
        return !modelLights.empty();
    }
    // The most lights the debug slider may ask for.
    int32_t maxNumLights() const;

    void setPointRange(const float val) {
        edit([val](auto& s) { s.pointRange = val; });
    }

    void setDirectionalLightCastsShadow(bool value);

    void setDirectionalLightColor(const glm::vec3& color);

    void setDirectionalLightDirection(const glm::vec3& direction);

    void setDirectionalLightEnabled(bool value);

    // Low, Medium and High each set the map size and the cascade count. The
    // size change rebuilds the map on the render thread.
    ShadowQuality getShadowQuality() const {
        return shadowQuality;
    }
    void setShadowQuality(ShadowQuality quality);

    // The scene renders at this percent of the window size and the resolve
    // scales it up to the back buffer. The change applies on the render thread.
    static constexpr uint32_t minRenderScalePercent = 25;
    static constexpr uint32_t maxRenderScalePercent = 100;
    void                      setRenderScalePercent(uint32_t percent);
    uint32_t                  getRenderScalePercent() const {
        return renderScalePercent.load();
    }

    void setShadowCascades(const uint32_t count) {
        edit([count](auto& s) {
            s.shadowCascades =
                std::clamp(count, 1U, sponge::render::ShadowMap::maxCascades);
        });
    }
    void setShadowSplitLambda(const float lambda) {
        edit([lambda](auto& s) {
            s.shadowSplitLambda = std::clamp(lambda, 0.F, 1.F);
        });
    }

    void setNumLights(int32_t val);

    void setClusterDebug(sponge::render::ClusterDebugView view);
    sponge::render::ClusterDebugView getClusterDebug() const {
        return clusterDebug;
    }

    void setAntiAliasing(thread::AntiAliasing val);

    void setSsaoEnabled(bool val);

    // Diffuse transmission, the approximate subsurface scattering. Off lights
    // every surface as plain diffuse.
    bool isTranslucencyEnabled() const;
    void setTranslucencyEnabled(bool val);

    bool isImguiActive() const;

    // This frame's frustum-culling stats, for the debug UI. Updated in
    // captureRenderFrame().
    uint32_t getVisibleMeshCount() const {
        return visibleMeshCount.load(std::memory_order_relaxed);
    }
    uint32_t getTotalMeshCount() const {
        return totalMeshCount.load(std::memory_order_relaxed);
    }
    // Triangles in the camera cut of the meshes that passed frustum culling
    // in the last frame. Meshes that occlusion culling removes later are
    // still counted.
    uint32_t getDrawnTriangleCount() const {
        return drawnTriangleCount.load(std::memory_order_relaxed);
    }
    // Index ranges in the camera cut: about the number of draws the GPU gets
    // per camera pass after the multi-draws are split.
    uint32_t getDrawnRangeCount() const {
        return drawnRangeCount.load(std::memory_order_relaxed);
    }

    // Wall-clock cost of the cull test itself.
    uint32_t getCullMicros() const {
        return cullMicros.load(std::memory_order_relaxed);
    }

    // This frame's occlusion-culling stats, for the debug UI. Written from
    // renderGameObjects() (render thread), read from the render thread too —
    // atomic only so the type matches the frustum counters above.
    uint32_t getOcclusionVisibleCount() const {
        return occlusionVisibleCount.load(std::memory_order_relaxed);
    }
    uint32_t getOcclusionTotalCount() const {
        return occlusionTotalCount.load(std::memory_order_relaxed);
    }

    // True once finishLoading() has run; LoadingLayer skips reloading if set.
    bool isLoaded() const {
        return resourcesReady.load(std::memory_order_acquire);
    }

    // Load requests for LoadingLayer, in the order finishLoading() expects.
    std::vector<sponge::render::ModelCreateInfo> getModelLoadRequests() const;

    // Finishes sync setup (camera/shader/shadow map/FXAA/bloom/clustered
    // lights) from LoadingLayer's built models and activates the layer.
    void finishLoading(
        std::vector<std::shared_ptr<sponge::render::Model>> builtModels);

    // Re-activates an already-loaded layer without going through LoadingLayer.
    void activate();

    // Debug capture runs read and drive the layer; see
    // capture/capturehooks.hpp.
    friend class capture::CaptureHooks;

private:
    // The three steps of finishLoading() that need no GPU and no thread: the
    // per-mesh and per-object world bounds and the world-space clusters, and
    // the static data both snapshot slots start with.
    void computeWorldBounds();
    // The first spawn point of any scene object, in world space.
    std::optional<glm::vec3> findSpawnPoint() const;
    // Merges the collision meshes of the scene objects into `collision`.
    void buildCollision();
    // Moves the camera from `from` to where it is now, stopping at collision.
    void collideCamera(const glm::vec3& from) const;
    void seedRenderFrame();

    // Loaded in the constructor, before any other member reads it.
    const scene::Scene sceneDesc;

    std::shared_ptr<scene::GameCamera> camera;
    // Empty when no model has a collision mesh.
    std::optional<sponge::math::CollisionMesh> collision;
    std::vector<glm::mat4>                     objectModelMatrices;
    std::vector<glm::vec3>                     objectEmissives;
    std::vector<float>                         objectReflectivity;
    // Index of the one object drawn with planar reflection, if any.
    std::optional<size_t>                               planarObject;
    std::vector<std::shared_ptr<sponge::render::Model>> objectModels;
    // World-space per-mesh AABB, index-locked with objectModels/[mesh index].
    // Objects never move after finishLoading(), so this is computed once
    // there rather than every frame like the visibility test that reads it.
    std::vector<std::vector<sponge::math::AABB>> objectMeshWorldBounds;
    // Per-object union of objectMeshWorldBounds, index-locked with
    // objectModels — the box occlusionCuller tests each object against. Same
    // one-time computation, same reason: objects never move.
    std::vector<sponge::math::AABB> objectWorldBounds;
    // Every cluster of every mesh, with its spheres and errors in world
    // units, built once in finishLoading. objectMeshClusters[i][m] is the
    // slice of worldClusters that holds mesh m of object i.
    std::vector<sponge::asset::MeshCluster>         worldClusters;
    std::vector<std::vector<sponge::math::MeshCut>> objectMeshClusters;
    // What the camera cut depends on: the eye and the screen scale.
    struct CameraCutKey {
        glm::vec3 eye{};
        float     pixelsPerUnit{ 0.F };
        float     zNear{ 0.F };

        bool operator==(const CameraCutKey&) const = default;
    };
    // The camera cut made for cameraCutKey, per mesh once it is first
    // visible. cameraCutValid[i][m] is 1 when mesh m of object i is in it.
    // A new key empties it.
    CameraCutKey                      cameraCutKey;
    sponge::math::ClusterCut          cameraCutCache;
    std::vector<std::vector<uint8_t>> cameraCutValid;
    // The last shadow cut of each cascade, and the texel size it was made
    // for.
    std::array<std::shared_ptr<const sponge::math::ClusterCut>,
               sponge::render::ShadowMap::maxCascades>
                                                              shadowCuts;
    std::array<float, sponge::render::ShadowMap::maxCascades> shadowCutTexel{};
    // Union of objectMeshWorldBounds, for fitting the shadow frustum to the
    // scene. Same one-time computation as above, same reason.
    sponge::math::AABB                               sceneBounds;
    std::unique_ptr<sponge::render::ClusteredLights> clusteredLights;
    std::unique_ptr<passes::Prepass>                 prepass;
    std::unique_ptr<passes::Postpass>                post;
    std::unique_ptr<sponge::gpu::SceneTarget>        sceneTarget;
    std::unique_ptr<passes::Shadowpass>              shadows;
    std::unique_ptr<passes::Reflectionpass>          reflections;

    sponge::render::ClusterDebugView clusterDebug =
        sponge::render::ClusterDebugView::Off;

    // Set and read on the render thread (options, ImGui, startup).
    ShadowQuality shadowQuality = ShadowQuality::Medium;

    // The snapshot onUpdate() fills and onRender() reads in the same frame.
    thread::MazeRenderFrame renderFrame;

    // Deferred viewport/FXAA resize: set by onWindowResize(), applied in
    // onRender(). Dimensions are packed into one uint64_t (width << 32 |
    // height) so the pair is always read and written atomically — no torn
    // width/height.
    mutable std::atomic<bool>     pendingResize{ false };
    mutable std::atomic<uint64_t> pendingResizeDimensions{ 0 };

    std::atomic<uint32_t> renderScalePercent{ maxRenderScalePercent };

    // The window size scaled by renderScalePercent, never below one pixel.
    uint32_t scaledSize(uint32_t windowSize) const;

    // Deferred shadow map FBO rebuild: set from any thread, applied in
    // onRender() on the render thread.
    mutable std::atomic<bool>     pendingShadowRebuild{ false };
    mutable std::atomic<uint32_t> pendingShadowRebuildRes{ 0 };

    void captureRenderFrame();
    void cullCamera(thread::MazeRenderFrame& frame);
    void capturePlanar(thread::MazeRenderFrame&    frame,
                       const thread::LiveSettings& s);
    void captureSettings(thread::MazeRenderFrame&    frame,
                         const thread::LiveSettings& s);
    void buildPointLights(int32_t count);

    // Render thread: the pieces of onRender().
    void applyPendingChanges();

    // The previous snapshot's unjittered view-projection, published into the
    // next frame so TAA's camera history and object history always describe
    // the same past frame. Never read the live camera at resolve time.
    glm::mat4 prevCameraViewProj{ 1.F };

    // Last frame's light positions, published into the
    // next snapshot so the light cubes get motion vectors of their own.
    std::array<glm::vec3, thread::MazeRenderFrame::maxLights>
        prevLightPositions{};

    // Index into the Halton jitter sequence.
    uint32_t jitterIndex{ 0 };

    void queueResize(uint32_t w, uint32_t h) const;

    // Set by finishLoading(); onUpdate()/onRender() no-op until then.
    std::atomic<bool> resourcesReady{ false };

    // The settings the render thread writes (debug UI, options, startup) and
    // captureRenderFrame() copies. settingsMutex guards
    // them; it is uncontended except while a debug slider is dragged.
    thread::LiveSettings live;
    mutable std::mutex   settingsMutex;

    // The point lights, rebuilt from live.numLights when
    // that count changes. builtLights is the count they were built for.
    std::array<sponge::render::ClusteredLights::LightSource,
               thread::MazeRenderFrame::maxLights>
            pointLights;
    int32_t builtLights = -1;

    // The point lights of the models. When there are any, they take the place
    // of the ellipse of lights the scene file describes.
    std::vector<sponge::render::ClusteredLights::LightSource> modelLights;
    void collectModelLights();

    // A clip that plays on one object, from the start of the scene.
    struct ObjectAnimation {
        size_t               object = 0;
        uint32_t             clip   = 0;
        scene::AnimationMode mode   = scene::AnimationMode::Loop;
        float                time   = 0.F;
    };
    std::vector<ObjectAnimation> animations;
    // Finds the clip of each animated object in its model.
    void resolveAnimations();
    // Moves each clip on by `seconds` and poses its model. No GPU call.
    void updateAnimations(double seconds);

    std::atomic<int32_t> screenWidth{ 0 };
    std::atomic<int32_t> screenHeight{ 0 };

    // Frustum-cull stats from the last captureRenderFrame(), for the debug
    // UI.
    std::atomic<uint32_t> visibleMeshCount{ 0 };
    std::atomic<uint32_t> totalMeshCount{ 0 };
    std::atomic<uint32_t> cullMicros{ 0 };
    std::atomic<uint32_t> drawnTriangleCount{ 0 };
    std::atomic<uint32_t> drawnRangeCount{ 0 };
    // Set only by --capture-off=lod, before the first frame: draw LOD0 always.
    bool lodOff = false;
    // Hi-Z unless --capture-occlusion says otherwise, set before the first
    // frame.
    passes::OcclusionMode occlusionMode = passes::OcclusionMode::HiZ;
    // Set from renderGameObjects(), which is const (render-thread methods
    // are const throughout this class).
    mutable std::atomic<uint32_t> occlusionVisibleCount{ 0 };
    mutable std::atomic<uint32_t> occlusionTotalCount{ 0 };
    float                         ambientStrength     = .25F;
    float                         ao                  = .25F;
    bool                          translucencyEnabled = false;
    bool                          mouseButtonPressed  = false;
    bool                          isImguiOpen         = true;

    // Capture runs only; null otherwise, which turns gpuBegin and gpuEnd into
    // no-ops.
    mutable std::optional<sponge::gpu::debug::GpuTimer> gpuTimer;

    void onWindowFocus(const sponge::event::WindowFocusEvent& event);

    bool onMouseButtonPressed(
        const sponge::event::MouseButtonPressedEvent& event);

    bool onMouseButtonReleased(
        const sponge::event::MouseButtonReleasedEvent& event);

    bool onMouseScrolled(const sponge::event::MouseScrolledEvent& event) const;

    bool onWindowResize(const sponge::event::WindowResizeEvent& event) const;

    // Returns the indices drawn for models, for the stale-cut check.
    size_t renderGameObjects(const thread::MazeRenderFrame& frame) const;

    // Draws the glTF BLEND meshes over the opaque scene, farthest first.
    // Returns the indices drawn.
    size_t renderBlendedObjects(const thread::MazeRenderFrame& frame) const;

    // The per-object uniforms of the lit program, found once in finishLoading.
    struct ObjectUniforms {
        using Handle = sponge::gpu::Shader::UniformHandle;
        Handle mvp;
        Handle model;
        Handle normalMatrix;
        Handle emissive;
    };
    ObjectUniforms objectUniforms;

    // Sets the per-object uniforms of the lit program.
    void setObjectUniforms(const std::shared_ptr<sponge::gpu::Shader>& shader,
                           const thread::MazeRenderFrame&              frame,
                           size_t object) const;

    // What a draw with the lit (PBR) program reads that is the same for the
    // whole frame: light grid, camera, shadow map, SSAO and probe. The program
    // must be bound.
    void bindLitShader(const std::shared_ptr<sponge::gpu::Shader>& shader,
                       const thread::MazeRenderFrame&              frame) const;
    // Names a pass in the GPU timer and in RenderDoc / Nsight captures.
    void gpuBegin(std::string_view name) const {
        passes::gpuBegin(gpuTimer, name);
    }
    void gpuEnd() const {
        passes::gpuEnd(gpuTimer);
    }

    void updateCamera(const sponge::input::InputSnapshot& snap,
                      double                              elapsedTime) const;
};
}  // namespace game::layer
