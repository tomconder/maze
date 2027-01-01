// hiz.slang: the hierarchical depth pyramid and the occlusion test against it,
// as compute passes. A texel of the pyramid holds the farthest depth of the
// area it covers, so a box nearer than that texel can still be seen.

// The pyramid holds this many levels. Keep it equal to HiZCuller::levelCount.
static const int LEVEL_COUNT = 8;

[[vk::binding(0)]] Sampler2D<float>                    hiz0;
[[vk::binding(1)]] Sampler2D<float>                    hiz1;
[[vk::binding(2)]] Sampler2D<float>                    hiz2;
[[vk::binding(3)]] Sampler2D<float>                    hiz3;
[[vk::binding(4)]] Sampler2D<float>                    hiz4;
[[vk::binding(5)]] Sampler2D<float>                    hiz5;
[[vk::binding(6)]] Sampler2D<float>                    hiz6;
[[vk::binding(7)]] Sampler2D<float>                    hiz7;
[format("r32f")] [[vk::binding(8)]] RWTexture2D<float> dst;

struct Bounds {
    float4 minimum;
    float4 maximum;
};
[[vk::binding(9)]] StructuredBuffer<Bounds>  bounds;
[[vk::binding(10)]] RWStructuredBuffer<uint> visibility;

// The reduce pass reads hiz0 and writes dst. Sizes are uniforms: slangc turns
// imageSize() into an extension this driver lacks.
uniform float2 sourceSize;
uniform float2 targetSize;

uniform float4x4 viewProj;
uniform float3   eyePos;
uniform int      objectCount;
uniform int      levelCount;
uniform float2   baseSize;
// Bias toward the camera, for the noise between the box depth and the depth
// of the mesh it holds.
uniform float depthBias;

float sampleLevel(int level, float2 uv) {
    switch (level) {
        case 0:
            return hiz0.SampleLevel(uv, 0.0);
        case 1:
            return hiz1.SampleLevel(uv, 0.0);
        case 2:
            return hiz2.SampleLevel(uv, 0.0);
        case 3:
            return hiz3.SampleLevel(uv, 0.0);
        case 4:
            return hiz4.SampleLevel(uv, 0.0);
        case 5:
            return hiz5.SampleLevel(uv, 0.0);
        case 6:
            return hiz6.SampleLevel(uv, 0.0);
        default:
            return hiz7.SampleLevel(uv, 0.0);
    }
}

// The farthest source depth under one destination texel. The footprint is the
// texels the destination texel covers, rounded out, so an odd size loses none.
// clang-format off
[shader("compute")] [numthreads(8, 8, 1)]
void reduceMain(uint3 tid : SV_DispatchThreadID) {
    // clang-format on
    if (float(tid.x) >= targetSize.x || float(tid.y) >= targetSize.y) {
        return;
    }
    float2 first = floor(float2(tid.xy) * sourceSize / targetSize);
    float2 last  = ceil(float2(tid.xy + 1) * sourceSize / targetSize) - 1.0;
    last         = min(last, sourceSize - 1.0);

    float farthest = 0.0;
    for (float y = first.y; y <= last.y; y += 1.0) {
        for (float x = first.x; x <= last.x; x += 1.0) {
            farthest = max(farthest, hiz0.SampleLevel((float2(x, y) + 0.5) / sourceSize, 0.0));
        }
    }
    dst[tid.xy] = farthest;
};

// One thread per object. An object the test cannot judge stays visible: a box
// around the eye, a corner behind the camera, a box outside the view, or one
// larger than the top level can hold.
// clang-format off
[shader("compute")] [numthreads(64, 1, 1)]
void cullMain(uint3 tid : SV_DispatchThreadID) {
    // clang-format on
    int index = int(tid.x);
    if (index >= objectCount) {
        return;
    }
    visibility[index] = 1u;

    float3 lo = bounds[index].minimum.xyz;
    float3 hi = bounds[index].maximum.xyz;
    if (all(eyePos >= lo) && all(eyePos <= hi)) {
        return;
    }

    float3 ndcMin = float3(1e30);
    float3 ndcMax = float3(-1e30);
    for (int corner = 0; corner < 8; corner++) {
        float3 p    = float3((corner & 1) != 0 ? hi.x : lo.x,
                             (corner & 2) != 0 ? hi.y : lo.y,
                             (corner & 4) != 0 ? hi.z : lo.z);
        float4 clip = mul(viewProj, float4(p, 1.0));
        if (clip.w <= 0.0) {
            return;
        }
        float3 ndc = clip.xyz / clip.w;
        ndcMin     = min(ndcMin, ndc);
        ndcMax     = max(ndcMax, ndc);
    }
    if (ndcMax.x < -1.0 || ndcMin.x > 1.0 || ndcMax.y < -1.0 || ndcMin.y > 1.0 ||
        ndcMax.z < 0.0 || ndcMin.z > 1.0) {
        return;
    }

    float2 uvMin  = clamp(ndcMin.xy * 0.5 + 0.5, 0.0, 1.0);
    float2 uvMax  = clamp(ndcMax.xy * 0.5 + 0.5, 0.0, 1.0);
    float2 texels = (uvMax - uvMin) * baseSize;
    // One level finer than a single texel can cover the box, so a box that
    // spans up to three texels a side reads the few texels it is over and not
    // a coarse texel that holds the far background next to it.
    int level = int(ceil(log2(max(max(texels.x, texels.y), 1.0)))) - 1;
    level     = max(level, 0);
    if (level >= levelCount) {
        return;
    }

    float2 size     = max(floor(baseSize / exp2(float(level))), 1.0);
    float2 first    = min(floor(uvMin * size), size - 1.0);
    float2 last     = min(floor(uvMax * size), size - 1.0);
    float  farthest = 0.0;
    for (float y = first.y; y <= last.y; y += 1.0) {
        for (float x = first.x; x <= last.x; x += 1.0) {
            farthest = max(farthest, sampleLevel(level, (float2(x, y) + 0.5) / size));
        }
    }
    if (max(ndcMin.z, 0.0) - depthBias > farthest) {
        visibility[index] = 0u;
    }
};
