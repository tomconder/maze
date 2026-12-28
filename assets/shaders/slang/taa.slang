// taa.slang: temporal anti-aliasing resolve (velocity reprojection + 3x3
// neighborhood clamp) and the dithered present blit.
// Geometry covered by the depth prepass carries its own screen-space motion,
// so an object that moves reprojects correctly. Pixels the prepass never
// touched (background, light cubes) fall back to reconstructing the world
// position from depth and reprojecting it with the camera alone.
#include "include/dither.slang"
#include "include/sharpen.slang"

struct FSInput {
    float2 texCoords : TEXCOORD0;
};

[[vk::binding(0)]] Sampler2D<float4> currentTex;
[[vk::binding(1)]] Sampler2D<float4> historyTex;
[[vk::binding(2)]] Sampler2D<float4> depthTex;
[[vk::binding(4)]] Sampler2D<float4> velocityTex;

// One texel of the render-size input, depth and velocity.
uniform float2 rcpFrame;
// One texel of the output-size history.
uniform float2 rcpHistory;
// 1.0 discards history entirely (first frame after a resize or a mode change)
uniform float    historyBlend;
uniform float4x4 invViewProj;   // inverse of this frame's jittered view-proj
uniform float4x4 prevViewProj;  // last frame's unjittered view-proj
// The prepass clears the velocity to this where no moving object drew. Must
// match DepthPrepass::noObjectMotion. Real velocities are UV deltas, well under
// 1, so anything past the limit includes some of the cleared value, even
// where a linear read blends it with a real velocity.
static const float noObjectMotion    = 1000.0;
static const float objectMotionLimit = 8.0;
// The input is smaller than the history: rebuild it from the jittered samples.
uniform bool   upscaling;
uniform float2 jitterUV;  // this frame's camera offset, in texture coordinates

// The input is already the resolved display image (bloom composited, tone
// mapped), so the clamp box and the history are in the same space.
float3 sceneColor(float2 uv) {
    return currentTex.Sample(uv).rgb;
}

// Catmull-Rom history filter (5-tap form of the 9-tap bicubic).
// prevUV almost never lands on a texel centre while the camera moves, so the
// history is resampled every frame. Bilinear iterated ~10 deep is a low-pass
// filter and the image goes soft in motion; Catmull-Rom's negative lobes keep
// the high frequencies. Its overshoot is bounded by the neighbourhood clamp
// applied to the result.
float3 sampleHistory(float2 uv) {
    float2 texSize   = 1.0 / rcpHistory;
    float2 samplePos = uv * texSize;
    float2 texPos1   = floor(samplePos - 0.5) + 0.5;
    float2 f         = samplePos - texPos1;

    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);

    // Fold the middle pair into one bilinear tap at their weighted centre.
    float2 w12      = w1 + w2;
    float2 offset12 = w2 / w12;

    float2 texPos0  = (texPos1 - 1.0) * rcpHistory;
    float2 texPos3  = (texPos1 + 2.0) * rcpHistory;
    float2 texPos12 = (texPos1 + offset12) * rcpHistory;

    float3 result = float3(0.0);
    result += historyTex.Sample(float2(texPos12.x, texPos0.y)).rgb * w12.x * w0.y;
    result += historyTex.Sample(float2(texPos0.x, texPos12.y)).rgb * w0.x * w12.y;
    result += historyTex.Sample(float2(texPos12.x, texPos12.y)).rgb * w12.x * w12.y;
    result += historyTex.Sample(float2(texPos3.x, texPos12.y)).rgb * w3.x * w12.y;
    result += historyTex.Sample(float2(texPos12.x, texPos3.y)).rgb * w12.x * w3.y;

    // Dropping the four corner taps loses a little weight (~1.6% at the worst
    // sub-texel offset), so renormalise rather than dim the history.
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y +
                   w3.x * w12.y + w12.x * w3.y;
    return result / weight;
}

// The input pixels around an output pixel, weighted by how far each sample
// sits from it. The camera was offset by jitterUV, so the texel at coordinate
// t shows the scene at t - jitterUV. Gaussian weights, sigma about 0.41 input pixel.
// confidence is the weight of the nearest sample: a sample that lands on the
// output pixel is trusted more than one a pixel away.
float3 reconstructCurrent(float2 uv, out float3 boxMin, out float3 boxMax,
                          out float confidence) {
    float2 inputSize = 1.0 / rcpFrame;
    float2 pos       = (uv + jitterUV) * inputSize - 0.5;
    float2 base      = round(pos);

    float3 sum   = float3(0.0);
    float  total = 0.0;
    boxMin       = float3(1e9);
    boxMax       = float3(-1e9);
    confidence   = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            float2 tap    = base + float2(x, y);
            float2 offset = tap - pos;
            float  weight = exp(-3.0 * dot(offset, offset));
            float3 color  = currentTex.Sample((tap + 0.5) * rcpFrame).rgb;
            sum += color * weight;
            total += weight;
            boxMin     = min(boxMin, color);
            boxMax     = max(boxMax, color);
            confidence = max(confidence, weight);
        }
    }
    return sum / total;
}

// clang-format off
[shader("fragment")]
float4 resolveFragMain(FSInput input) : SV_Target {
    // clang-format on
    float2 uv = input.texCoords;

    float3 current;
    float3 boxMin;
    float3 boxMax;
    float  confidence = 1.0;
    if (upscaling) {
        current = reconstructCurrent(uv, boxMin, boxMax, confidence);
    } else {
        current = sceneColor(uv);
    }

    // Depth is 1.0 exactly where the prepass drew nothing, so it doubles as
    // the velocity buffer's coverage mask — no sentinel value needed.
    float  depth    = depthTex.Sample(uv).r;
    float2 velocity = velocityTex.Sample(uv).rg;
    float2 prevUV;
    bool   valid;
    if (depth < 1.0 && all(abs(velocity) < objectMotionLimit)) {
        // A moving object drew this pixel.
        prevUV = uv - velocity;
        valid  = true;
    } else {
        // Reconstruct the world position from depth and reproject it with the
        // camera alone: the background, and every object that stood still.
        // The depth belongs to the input texel under uv, which is not at uv
        // when the input is smaller than the output. Reproject that texel's
        // centre and carry its motion over to uv. The camera was offset by
        // jitterUV, so the texel shows the scene at texelUV - jitterUV, and
        // that is where the motion starts: the history is unjittered.
        float2 texelUV    = (floor(uv / rcpFrame) + 0.5) * rcpFrame;
        float  texelDepth = depthTex.Sample(texelUV).r;
        float4 clipPos    = float4(texelUV * 2.0 - 1.0, texelDepth, 1.0);
        float4 worldPos   = mul(invViewProj, clipPos);
        worldPos /= worldPos.w;
        float4 prevClip = mul(prevViewProj, worldPos);
        prevUV          = uv + ((prevClip.xy / prevClip.w) * 0.5 + 0.5 - (texelUV - jitterUV));
        valid           = prevClip.w > 0.0;
    }

    // Written as positive tests so a non-finite prevUV fails them and discards
    // the history: one NaN in a float history poisons it for good.
    valid = valid && all(prevUV >= 0.0) && all(prevUV <= 1.0);

    float blend = valid ? historyBlend : 1.0;
    if (blend < 1.0) {
        blend *= confidence;
    }

    if (blend >= 1.0) {
        return float4(current, 1.0);
    }

    // Clamping the history to the current 3x3 colour box is what keeps
    // reprojection error (disocclusion, geometry missing from the prepass)
    // from turning into a ghost trail.
    if (!upscaling) {
        boxMin = current;
        boxMax = current;
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                float3 neighbor =
                    sceneColor(uv + float2(x, y) * rcpFrame);
                boxMin = min(boxMin, neighbor);
                boxMax = max(boxMax, neighbor);
            }
        }
    }

    float3 history = clamp(sampleHistory(prevUV), boxMin, boxMax);
    return float4(lerp(history, current, blend), 1.0);
};

// clang-format off
[shader("fragment")]
float4 presentFragMain(FSInput input, float4 fragCoord : SV_Position) : SV_Target {
    // clang-format on
    // The slot just written by resolveFragMain, still on binding 1.
    float3 color = historyTex.Sample(input.texCoords).rgb;
    if (sharpness > 0.0) {
        float2 uv = input.texCoords;
        color     = casSharpen(color,
                               historyTex.Sample(uv + float2(0.0, -rcpOutput.y)).rgb,
                               historyTex.Sample(uv + float2(-rcpOutput.x, 0.0)).rgb,
                               historyTex.Sample(uv + float2(rcpOutput.x, 0.0)).rgb,
                               historyTex.Sample(uv + float2(0.0, rcpOutput.y)).rgb);
    }
    return float4(dither8(color, fragCoord.xy), 1.0);
};
