#pragma once

#include "asset/format/modeldata.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace sponge::render {

// Plays the clips of one model. It holds the node tree and the keys, and turns
// a clip and a time into matrices. It touches no GPU object, so any thread may
// call it.
class Animator {
public:
    explicit Animator(sponge::asset::ModelAnimation animation);

    std::optional<uint32_t> findClip(std::string_view name) const;
    uint32_t                clipCount() const {
        return static_cast<uint32_t>(animation.clips.size());
    }
    float duration(uint32_t clip) const;

    // For each node in `nodes`, the matrix that carries a point from the pose
    // of the node at rest to its pose at `time` seconds into `clip`. A node no
    // channel drives, with no driven node above it, gets the identity. Time
    // before the first key and after the last holds the end values.
    void pose(uint32_t clip, float time, std::span<const uint32_t> nodes,
              std::span<glm::mat4> out) const;

private:
    glm::mat4 world(uint32_t node, std::span<const glm::vec3> translations,
                    std::span<const glm::quat> rotations,
                    std::span<const glm::vec3> scales) const;

    sponge::asset::ModelAnimation animation;
    // The inverse of the world matrix of each node at rest.
    std::vector<glm::mat4> restInverse;
};

}  // namespace sponge::render
