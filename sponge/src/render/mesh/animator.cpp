#include "render/mesh/animator.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using sponge::asset::AnimationChannel;
using sponge::asset::ChannelPath;
using sponge::asset::Interpolation;

// A cubic spline key holds the in tangent, the value and the out tangent.
constexpr size_t splineInTangent  = 0;
constexpr size_t splineValue      = 1;
constexpr size_t splineOutTangent = 2;
constexpr size_t splineParts      = 3;

// Four floats of a key part: x y z w for a rotation, x y z for a translation
// or a scale, one to four weights. The floats past the width of the value are
// 0.
glm::vec4 read(const AnimationChannel& channel, const size_t key,
               const size_t part) {
    const size_t w     = channel.width;
    const auto   parts = channel.interpolation == Interpolation::CubicSpline ?
                             splineParts :
                             size_t{ 1 };
    const auto*  at    = channel.values.data() + (((key * parts) + part) * w);
    glm::vec4    value(0.F);
    for (size_t i = 0; i < w; i++) {
        value[static_cast<glm::length_t>(i)] = at[i];
    }
    return value;
}

// The value of a channel at `time`, as four floats.
glm::vec4 sample(const AnimationChannel& channel, const float time) {
    const auto&  times = channel.times;
    const bool   cubic = channel.interpolation == Interpolation::CubicSpline;
    const size_t value = cubic ? splineValue : 0;
    if (times.size() == 1 || time <= times.front()) {
        return read(channel, 0, value);
    }
    if (time >= times.back()) {
        return read(channel, times.size() - 1, value);
    }

    const auto next = static_cast<size_t>(
        std::distance(times.begin(), std::ranges::upper_bound(times, time)));
    const auto first = next - 1;
    const auto span  = times[next] - times[first];
    if (channel.interpolation == Interpolation::Step || span <= 0.F) {
        return read(channel, first, value);
    }
    const auto u = (time - times[first]) / span;

    const bool rotation = channel.path == ChannelPath::Rotation;
    if (channel.interpolation == Interpolation::Linear) {
        const auto a = read(channel, first, value);
        const auto b = read(channel, next, value);
        if (!rotation) {
            return glm::mix(a, b, u);
        }
        const auto q = glm::slerp(glm::quat(a.w, a.x, a.y, a.z),
                                  glm::quat(b.w, b.x, b.y, b.z), u);
        return { q.x, q.y, q.z, q.w };
    }

    // The Hermite spline of the glTF specification. The tangents are per
    // second, so they scale by the time between the keys.
    const auto p0 = read(channel, first, splineValue);
    const auto m0 = read(channel, first, splineOutTangent) * span;
    const auto p1 = read(channel, next, splineValue);
    const auto m1 = read(channel, next, splineInTangent) * span;
    const auto u2 = u * u;
    const auto u3 = u2 * u;
    const auto v  = (((2.F * u3) - (3.F * u2) + 1.F) * p0) +
                    ((u3 - (2.F * u2) + u) * m0) +
                    (((-2.F * u3) + (3.F * u2)) * p1) + ((u3 - u2) * m1);
    if (!rotation) {
        return v;
    }
    const auto q = glm::normalize(glm::quat(v.w, v.x, v.y, v.z));
    return { q.x, q.y, q.z, q.w };
}
}  // namespace

namespace sponge::render {

Animator::Animator(sponge::asset::ModelAnimation modelAnimation) :
    animation(std::move(modelAnimation)) {
    const auto rest = restLocals();
    restInverse.reserve(animation.nodes.size());
    for (uint32_t i = 0; i < animation.nodes.size(); i++) {
        restInverse.push_back(glm::inverse(world(i, rest)));
    }
}

std::optional<uint32_t> Animator::findClip(const std::string_view name) const {
    for (uint32_t i = 0; i < animation.clips.size(); i++) {
        if (animation.clips[i].name == name) {
            return i;
        }
    }
    return std::nullopt;
}

float Animator::duration(const uint32_t clip) const {
    return animation.clips[clip].duration;
}

Animator::Locals Animator::restLocals() const {
    Locals locals;
    locals.translations.reserve(animation.nodes.size());
    locals.rotations.reserve(animation.nodes.size());
    locals.scales.reserve(animation.nodes.size());
    for (const auto& node : animation.nodes) {
        locals.translations.push_back(node.translation);
        locals.rotations.push_back(node.rotation);
        locals.scales.push_back(node.scale);
    }
    return locals;
}

Animator::Locals Animator::localsAt(const uint32_t clip,
                                    const float    time) const {
    auto locals = restLocals();
    for (const auto& channel : animation.clips[clip].channels) {
        const auto value = sample(channel, time);
        switch (channel.path) {
            case ChannelPath::Translation:
                locals.translations[channel.node] = glm::vec3(value);
                break;
            case ChannelPath::Rotation:
                // Some files have keys that are not quite unit length.
                locals.rotations[channel.node] = glm::normalize(
                    glm::quat(value.w, value.x, value.y, value.z));
                break;
            case ChannelPath::Scale:
                locals.scales[channel.node] = glm::vec3(value);
                break;
            case ChannelPath::Weights:
                break;
        }
    }
    return locals;
}

glm::mat4 Animator::world(const uint32_t node, const Locals& locals) const {
    auto matrix = glm::mat4(1.F);
    // The parent chain has no loop: the reader checked it.
    for (auto at = static_cast<int32_t>(node); at >= 0;
         at      = animation.nodes[static_cast<size_t>(at)].parent) {
        const auto i = static_cast<size_t>(at);
        const auto local =
            glm::translate(glm::mat4(1.F), locals.translations[i]) *
            glm::mat4_cast(locals.rotations[i]) *
            glm::scale(glm::mat4(1.F), locals.scales[i]);
        matrix = local * matrix;
    }
    return matrix;
}

void Animator::pose(const uint32_t clip, const float time,
                    const std::span<const uint32_t> nodes,
                    const std::span<glm::mat4>      out) const {
    const auto locals = localsAt(clip, time);
    for (size_t i = 0; i < nodes.size(); i++) {
        out[i] = world(nodes[i], locals) * restInverse[nodes[i]];
    }
}

void Animator::jointPose(const uint32_t clip, const float time,
                         const std::span<glm::mat4> out) const {
    const auto locals = localsAt(clip, time);
    for (size_t i = 0; i < animation.joints.size(); i++) {
        const auto& joint = animation.joints[i];
        out[i]            = world(joint.node, locals) * joint.inverseBind;
    }
}

void Animator::jointRest(const std::span<glm::mat4> out) const {
    for (size_t i = 0; i < animation.joints.size(); i++) {
        const auto& joint = animation.joints[i];
        out[i] = glm::inverse(restInverse[joint.node]) * joint.inverseBind;
    }
}

void Animator::morphWeights(const uint32_t clip, const float time,
                            const uint32_t         node,
                            const std::span<float> weights) const {
    for (const auto& channel : animation.clips[clip].channels) {
        if (channel.path != ChannelPath::Weights || channel.node != node) {
            continue;
        }
        const auto value = sample(channel, time);
        for (size_t i = 0; i < std::min<size_t>(channel.width, weights.size());
             i++) {
            weights[i] = value[static_cast<glm::length_t>(i)];
        }
    }
}

std::array<float, sponge::asset::maxMorphTargets>
    Animator::morphWeightBound(const uint32_t node) const {
    std::array<float, sponge::asset::maxMorphTargets> bound{};
    for (const auto& clip : animation.clips) {
        for (const auto& channel : clip.channels) {
            if (channel.path != ChannelPath::Weights || channel.node != node) {
                continue;
            }
            for (size_t key = 0; key < channel.times.size(); key++) {
                const auto value =
                    read(channel, key,
                         channel.interpolation == Interpolation::CubicSpline ?
                             splineValue :
                             0);
                for (size_t i = 0; i < channel.width; i++) {
                    bound[i] = std::max(
                        bound[i],
                        std::abs(value[static_cast<glm::length_t>(i)]));
                }
            }
        }
    }
    return bound;
}

}  // namespace sponge::render
