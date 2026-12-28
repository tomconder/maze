// ssaoupsample.slang: depth-aware upsample of the half-resolution SSAO. A
// plain bilinear read would carry occlusion across a depth edge (a dark halo
// round an object). Each of the four nearest half-resolution texels is
// weighted by the bilinear weight and by how close the depth it was computed
// at is to this pixel's depth.
struct FSInput {
    float2 texCoords : TEXCOORD0;
};

[[vk::binding(0)]] Sampler2D<float> aoTex;     // half resolution
[[vk::binding(1)]] Sampler2D<float> depthTex;  // full resolution

uniform float2 halfTexelSize;  // 1 / ssao target resolution
uniform float2 rcpFull;        // 1 / depth resolution

// clang-format off
[shader("fragment")]
float fragMain(FSInput input, float4 fragCoord : SV_Position) : SV_Target {
    // clang-format on
    float centerDepth = depthTex.Sample(input.texCoords).r;

    // The half-resolution texel j was computed at the depth of the
    // full-resolution pixel 2j (see ssao.slang), so pixel p sits at p / 2 in
    // half-resolution texel coordinates.
    float2 h    = floor(fragCoord.xy) * 0.5;
    float2 base = floor(h);
    float2 f    = h - base;

    float total  = 0.0;
    float weight = 0.0;
    for (int y = 0; y <= 1; ++y) {
        for (int x = 0; x <= 1; ++x) {
            float2 texel   = base + float2(x, y);
            float2 aoUV    = (texel + 0.5) * halfTexelSize;
            float2 depthUV = (texel * 2.0 + 0.5) * rcpFull;

            float bilinear = (x == 0 ? 1.0 - f.x : f.x) * (y == 0 ? 1.0 - f.y : f.y);
            float w        = bilinear / (1e-5 + abs(depthTex.Sample(depthUV).r - centerDepth));
            total += aoTex.Sample(aoUV).r * w;
            weight += w;
        }
    }

    return total / weight;
};
