#pragma once

// KHR_texture_transform: translate(offset) * rotate(rotation) * scale(scale).
// t.xy = offset, t.zw = scale, r = (cos, sin) of the rotation.
float2 applyUVTransform(float2 uv, float4 t, float2 r) {
    float2 s = uv * t.zw;
    return float2(r.x * s.x + r.y * s.y, -r.y * s.x + r.x * s.y) + t.xy;
}
