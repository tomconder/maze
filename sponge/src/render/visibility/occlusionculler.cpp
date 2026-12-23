#include "render/visibility/occlusionculler.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/deletionqueue.hpp"
#include "render/draw/unitcube.hpp"

#include <glm/gtc/matrix_transform.hpp>

namespace sponge::render {
using gpu::AssetManager;

OcclusionCuller::OcclusionCuller(const size_t objectCount) :
    queries(objectCount), visible(objectCount, 1), issued(objectCount, 0) {
    if (objectCount == 0) {
        return;
    }

    shader = AssetManager::createShader({
        .name           = "occlusionbox",
        .vertexShader   = "occlusionbox.vert",
        .fragmentShader = "occlusionbox.frag",
    });
    vao    = std::make_unique<gpu::VertexArray>();
    vbo    = std::make_unique<gpu::VertexBuffer>(unitCubeVertices.data(),
                                                 sizeof(unitCubeVertices));
    vao->setVertexBuffer(*vbo, sizeof(glm::vec3));

    constexpr uint32_t positionLoc = 0;
    vao->addAttribute(positionLoc, 3, 0);
}

OcclusionCuller::~OcclusionCuller() = default;

void OcclusionCuller::query(const std::vector<sponge::math::AABB>& worldBounds,
                            const glm::mat4&                       viewProj,
                            const glm::vec3&                       eyePos) {
    // With no objects the constructor made no shader or queries.
    if (visible.empty()) {
        return;
    }

    // Depth-test only: no colour, no depth write, so this can't perturb the
    // depth buffer it tests against.
    // Back-face culling would cull every face of a box the camera is inside
    // — true for any large object's AABB, e.g. sponza's — leaving the query
    // with nothing to rasterize and the object stuck permanently "occluded".
    // The proxy has no back faces to hide anyway.
    const gpu::StateScope scope(
        gpu::PipelineState{ .depthWrite = false,
                            .colorWrite = false,
                            .cull       = gpu::CullMode::None });

    shader->bind();
    vao->bind();

    // A tight-fitting mesh's own AABB sits at almost exactly its rendered
    // depth, so LessEqual against the depth just rasterized for that same
    // object is a coin flip between the proxy's and the mesh's independently
    // built matrices — worst up close, where depth precision stops rounding
    // the noise away. Bias the proxy toward the camera so it reliably reads
    // as visible against its own geometry without masking real occluders.
    gpu::enablePolygonOffset(-1.F, -1.F);

    const sponge::math::Frustum frustum(viewProj);

    for (size_t i = 0; i < worldBounds.size(); i++) {
        const auto& box = worldBounds[i];

        const bool eyeInside = eyePos.x >= box.min.x && eyePos.x <= box.max.x &&
                               eyePos.y >= box.min.y && eyePos.y <= box.max.y &&
                               eyePos.z >= box.min.z && eyePos.z <= box.max.z;
        // A box outside the frustum rasterizes nothing, which reads as
        // "occluded". Left that way, the object would stay hidden for the
        // frames it takes a fresh result to arrive after the camera turns
        // back, so leave it unissued: pollResults() marks it visible until a
        // query fired while the box is in view gives a real answer.
        if (eyeInside || !frustum.intersects(box)) {
            issued[i] = 0;
            continue;
        }

        const auto center   = (box.min + box.max) * 0.5F;
        const auto size     = box.max - box.min;
        const auto boxModel = glm::translate(glm::mat4(1.F), center) *
                              glm::scale(glm::mat4(1.F), size);
        shader->setMat4("mvp", viewProj * boxModel);

        queries.begin(i);
        gpu::drawArrays(gpu::Topology::Triangles, unitCubeVertexCount);
        queries.end();
        issued[i] = 1;
    }

    gpu::disablePolygonOffset();
    vao->unbind();
    shader->unbind();
}

void OcclusionCuller::pollResults() {
    for (size_t i = 0; i < visible.size(); i++) {
        // Set here and not in query(), which runs between the depth prepass
        // and the opaque pass: both passes must see the same visibility.
        if (!issued[i]) {
            visible[i] = 1;
            continue;
        }

        const auto result = queries.result(i);
        if (result == gpu::QueryResult::NotReady) {
            continue;
        }
        visible[i] = result == gpu::QueryResult::Visible ? 1 : 0;
    }
}

}  // namespace sponge::render
