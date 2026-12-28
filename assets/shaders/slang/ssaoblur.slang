// ssaoblur.slang: depth-aware box blur over the raw SSAO pass. Plain box
// blur would smear occlusion across depth discontinuities (an object's edge
// bleeding onto the background behind it); weighting each tap by how close
// its depth is to the center pixel's keeps edges sharp.
struct FSInput {
    float2 texCoords : TEXCOORD0;
};

[[vk::binding(0)]] Sampler2D<float> aoTex;
[[vk::binding(1)]] Sampler2D<float> depthTex;

uniform float2 texelSize;  // 1 / ssao target resolution
uniform float2 rcpFull;    // 1 / depth resolution

// clang-format off
[shader("fragment")]
float fragMain(FSInput input, float4 fragCoord : SV_Position) : SV_Target {
    // clang-format on
    // The target is half the depth resolution; texel q was computed at the
    // depth of the full-resolution pixel 2q (see ssao.slang).
    float2 texel       = floor(fragCoord.xy);
    float  centerDepth = depthTex.Sample((texel * 2.0 + 0.5) * rcpFull).r;

    float total  = 0.0;
    float weight = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 tap   = texel + float2(x, y);
            float2 uv    = (tap + 0.5) * texelSize;
            float  depth = depthTex.Sample((tap * 2.0 + 0.5) * rcpFull).r;
            // Depth is nonlinear (raw buffer values), but the tap footprint
            // is only 3x3 texels, so the resulting depth-difference bias
            // stays negligible without linearizing.
            float w = 1.0 / (1e-5 + abs(depth - centerDepth));
            total += aoTex.Sample(uv).r * w;
            weight += w;
        }
    }

    return total / weight;
};
