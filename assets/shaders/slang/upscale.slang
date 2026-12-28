// upscale.slang: scales the tone-mapped render-size image to the back buffer
// and sharpens it. It runs when anti-aliasing is off, so tone mapping runs
// once per rendered pixel and not once per sharpening tap.
#include "include/dither.slang"
#include "include/sharpen.slang"

struct FSInput {
    float2 texCoords : TEXCOORD0;
};

[[vk::binding(0)]] Sampler2D<float4> screenTexture;

// clang-format off
[shader("fragment")]
float4 fragMain(FSInput input, float4 fragCoord : SV_Position) : SV_Target {
    // clang-format on
    float2 uv    = input.texCoords;
    float3 color = screenTexture.Sample(uv).rgb;
    if (sharpness > 0.0) {
        color = casSharpen(color,
                           screenTexture.Sample(uv + float2(0.0, -rcpOutput.y)).rgb,
                           screenTexture.Sample(uv + float2(-rcpOutput.x, 0.0)).rgb,
                           screenTexture.Sample(uv + float2(rcpOutput.x, 0.0)).rgb,
                           screenTexture.Sample(uv + float2(0.0, rcpOutput.y)).rgb);
    }
    return float4(dither8(color, fragCoord.xy), 1.0);
};
