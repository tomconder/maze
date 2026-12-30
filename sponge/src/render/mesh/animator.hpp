#pragma once

#include "asset/format/modeldata.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace sponge::render {

// Plays the clips of one model. It holds the node tree, the keys and the
// joints of the skins, and turns a clip and a time into matrices. It touches no
// GPU object, so any thread may call it.
class Animator {
public:
    explicit Animator(sponge::asset::ModelAnimation animation);

    std::optional<uint32_t> findClip(std::string_view name) const;
    uint32_t                clipCount() const {
        return static_cast<uint32_t>(animation.clips.size());
    }
    float    duration(uint32_t clip) const;
    uint32_t jointCount() const {
        return static_cast<uint32_t>(animation.joints.size());
    }

    // For each node in `nodes`, the matrix that carries a point from the pose
    // of the node at rest to its pose at `time` seconds into `clip`. A node no
    // channel drives, with no driven node above it, gets the identity. Time
    // before the first key and after the last holds the end values.
    void pose(uint32_t clip, float time, std::span<const uint32_t> nodes,
              std::span<glm::mat4> out) const;

    // For each joint, the matrix that carries a point of a skinned mesh to its
    // place at `time` seconds into `clip`: the world matrix of the joint node
    // times the inverse bind matrix. `out` has jointCount() entries.
    void jointPose(uint32_t clip, float time, std::span<glm::mat4> out) const;
    // The same with every node at rest.
    void jointRest(std::span<glm::mat4> out) const;

    // Sets the weights of the morph targets of `node` that a channel of `clip`
    // drives, at `time` seconds in. The weights no channel drives stay as they
    // are in `weights`, which has one entry for each target.
    void morphWeights(uint32_t clip, float time, uint32_t node,
                      std::span<float> weights) const;
    // For each target, the largest magnitude a channel of any clip gives the
    // weights of `node`. 0 for a target none drives.
    std::array<float, sponge::asset::maxMorphTargets>
        morphWeightBound(uint32_t node) const;

private:
    // The local transform of each node: at rest, then as the clip sets it.
    struct Locals {
        std::vector<glm::vec3> translations;
        std::vector<glm::quat> rotations;
        std::vector<glm::vec3> scales;
    };
    Locals    restLocals() const;
    Locals    localsAt(uint32_t clip, float time) const;
    glm::mat4 world(uint32_t node, const Locals& locals) const;

    sponge::asset::ModelAnimation animation;
    // The inverse of the world matrix of each node at rest.
    std::vector<glm::mat4> restInverse;
};

}  // namespace sponge::render
