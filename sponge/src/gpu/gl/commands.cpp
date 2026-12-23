#include "gpu/commands.hpp"

#include "debug/profiler.hpp"
#include "gpu/gl/gl.hpp"
#include "gpu/hazardcheck.hpp"

#include <cstdint>
#include <vector>

namespace sponge::gpu {

namespace {

// Written by every call below, and read by currentState(). Render thread only.
PipelineState current;

// The last viewport. setScissor() measures from its top edge.
int32_t viewportY      = 0;
int32_t viewportHeight = 0;

void setEnabled(const GLenum capability, const bool enabled) {
    if (enabled) {
        glEnable(capability);
    } else {
        glDisable(capability);
    }
}

}  // namespace

PipelineState currentState() {
    return current;
}

void apply(const PipelineState& state) {
    setDepthTest(state.depthTest);
    setDepthFunc(state.depthFunc);
    setDepthWrite(state.depthWrite);
    setColorMask(state.colorWrite);
    setBlend(state.blend);
    setBlendMode(state.blendMode);
    setCullFace(state.cull == CullMode::Back);
    setFrontFace(state.frontFace);
    current.scissorTest = state.scissorTest;
    setEnabled(GL_SCISSOR_TEST, state.scissorTest);
}

void setViewport(const int32_t x, const int32_t y, const int32_t width,
                 const int32_t height) {
    viewportY      = y;
    viewportHeight = height;
    glViewport(x, y, width, height);
}

void clearColor() {
    glClear(GL_COLOR_BUFFER_BIT);
}

void setDepth(const DepthFunc func, const bool write) {
    setDepthFunc(func);
    setDepthWrite(write);
}

void setDepthFunc(const DepthFunc func) {
    current.depthFunc = func;
    glDepthFunc(func == DepthFunc::Less ? GL_LESS : GL_LEQUAL);
}

void setDepthTest(const bool enabled) {
    current.depthTest = enabled;
    setEnabled(GL_DEPTH_TEST, enabled);
}

void setDepthWrite(const bool enabled) {
    current.depthWrite = enabled;
    glDepthMask(enabled ? GL_TRUE : GL_FALSE);
}

void setBlend(const bool enabled) {
    current.blend = enabled;
    setEnabled(GL_BLEND, enabled);
}

void setBlendMode(const BlendMode mode) {
    current.blendMode = mode;
    if (mode == BlendMode::DualSourceText) {
        glBlendFunc(GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR);
    } else {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
}

void setCullFace(const bool enabled) {
    current.cull = enabled ? CullMode::Back : CullMode::None;
    glCullFace(GL_BACK);
    setEnabled(GL_CULL_FACE, enabled);
}

void setFrontFace(const FrontFace frontFace) {
    current.frontFace = frontFace;
    glFrontFace(frontFace == FrontFace::Clockwise ? GL_CW : GL_CCW);
}

void setColorMask(const bool enabled) {
    current.colorWrite = enabled;
    const auto value   = enabled ? GL_TRUE : GL_FALSE;
    glColorMask(value, value, value, value);
}

void setAttachmentColorMask(const uint32_t attachment, const bool red,
                            const bool green, const bool blue,
                            const bool alpha) {
    glColorMaski(attachment, red ? GL_TRUE : GL_FALSE,
                 green ? GL_TRUE : GL_FALSE, blue ? GL_TRUE : GL_FALSE,
                 alpha ? GL_TRUE : GL_FALSE);
}

void enablePolygonOffset(const float factor, const float units) {
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(factor, units);
}

void disablePolygonOffset() {
    glDisable(GL_POLYGON_OFFSET_FILL);
}

void setAlphaBlend(const bool enabled) {
    if (enabled) {
        setBlendMode(BlendMode::AlphaOver);
    }
    setBlend(enabled);
}

void setScissor(const int32_t x, const int32_t y, const int32_t width,
                const int32_t height) {
    current.scissorTest = true;
    glEnable(GL_SCISSOR_TEST);
    // GL counts from the bottom edge.
    glScissor(x, viewportY + viewportHeight - y - height, width, height);
}

void disableScissor() {
    current.scissorTest = false;
    glDisable(GL_SCISSOR_TEST);
}

void bindTexture(const uint32_t unit, const TextureHandle texture) {
    glBindTextureUnit(unit, texture.id);
}

namespace {
GLenum glTopology(const Topology topology) {
    switch (topology) {
        case Topology::Triangles:
            return GL_TRIANGLES;
        case Topology::TriangleStrip:
            return GL_TRIANGLE_STRIP;
    }
    return GL_TRIANGLES;
}

const void* indexOffset(const uint32_t firstIndex) {
    return reinterpret_cast<const void*>(
        static_cast<std::uintptr_t>(firstIndex) * sizeof(uint32_t));
}
}  // namespace

void drawArrays(const Topology topology, const uint32_t vertexCount) {
    glDrawArrays(glTopology(topology), 0, static_cast<GLsizei>(vertexCount));
}

void drawArraysInstanced(const Topology topology, const uint32_t vertexCount,
                         const uint32_t instanceCount) {
    glDrawArraysInstanced(glTopology(topology), 0,
                          static_cast<GLsizei>(vertexCount),
                          static_cast<GLsizei>(instanceCount));
}

void drawIndexed(const IndexRange& range) {
    glDrawElementsBaseVertex(
        GL_TRIANGLES, static_cast<GLsizei>(range.indexCount), GL_UNSIGNED_INT,
        indexOffset(range.firstIndex), range.baseVertex);
}

void multiDrawIndexed(const std::span<const IndexRange> ranges) {
    // Only the render thread draws, so the scratch arrays are reused.
    thread_local std::vector<GLsizei>     counts;
    thread_local std::vector<const void*> offsets;
    thread_local std::vector<GLint>       baseVertices;
    counts.clear();
    offsets.clear();
    baseVertices.clear();
    for (const auto& range : ranges) {
        counts.push_back(static_cast<GLsizei>(range.indexCount));
        offsets.push_back(indexOffset(range.firstIndex));
        baseVertices.push_back(range.baseVertex);
    }
    glMultiDrawElementsBaseVertex(
        GL_TRIANGLES, counts.data(), GL_UNSIGNED_INT, offsets.data(),
        static_cast<GLsizei>(ranges.size()), baseVertices.data());
}

void bindWriteImage(const uint32_t unit, const TextureHandle texture,
                    const ColorFormat format) {
    glBindImageTexture(unit, texture.id, 0, GL_FALSE, 0, GL_WRITE_ONLY,
                       internalFormat(format));
}

void barrier(const Barrier kind) {
    noteBarrier(kind);
    switch (kind) {
        case Barrier::StorageBuffer:
            glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
            return;
        case Barrier::SampledTexture:
            glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
            return;
    }
}

void flush() {
    SPONGE_PROFILE_SECTION("glFlush");
    glFlush();
}

void pushGroup(const std::string_view name) {
    glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0,
                     static_cast<GLsizei>(name.size()), name.data());
}

void popGroup() {
    glPopDebugGroup();
}

}  // namespace sponge::gpu
