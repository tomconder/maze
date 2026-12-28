#pragma once

// Contrast-adaptive sharpening (AMD FidelityFX CAS, Lottes), cross-shaped and
// per channel. Runs on the display image, in the pass that writes the back
// buffer, so it sharpens the upscale from a smaller render size.
// sharpness 0 is off. rcpOutput is one output pixel in texture coordinates.
uniform float  sharpness;
uniform float2 rcpOutput;

// e is the centre; b, d, f, h are the pixels above, left, right and below.
float3 casSharpen(float3 e, float3 b, float3 d, float3 f, float3 h) {
    float3 mn = min(min(min(d, e), min(f, b)), h);
    float3 mx = max(max(max(d, e), max(f, b)), h);

    float3 amp  = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4)));
    float  peak = -1.0 / lerp(8.0, 5.0, sharpness);
    float3 w    = amp * peak;
    return saturate((b * w + d * w + f * w + h * w + e) / (1.0 + 4.0 * w));
}
