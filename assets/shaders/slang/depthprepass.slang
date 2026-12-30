// depthprepass.slang: camera-space depth-only prepass, plus the screen-space
// velocity buffer TAA resolves through and the view-space normal buffer SSAO
// reads. The normal alpha holds the reflection strength SSR reads.
#include "include/alphamask.slang"
#include "include/instance.slang"
#include "include/meshinstance.slang"
#include "include/morph.slang"
#include "include/skin.slang"

uniform float4x4 mvp;              // jittered; must match the scene pass
uniform float4x4 mvpNoJitter;      // this frame, unjittered
uniform float4x4 prevMvpNoJitter;  // last frame, unjittered
uniform float4x4 normalMatrix;     // transpose(inverse(view * model))
uniform float    reflectivity;     // 0 = no reflection; read by ssr.slang
// Where the matrices of the previous pose start in meshInstances, counted from
// the current ones. 0 for a model that does not move.
uniform uint previousInstanceOffset;

// Same VSInput layout as pbr.slang (position/texCoord/normal/tangent), so
// slangc assigns the same attribute locations the mesh VAO was built
// against. texCoord/tangent go unused here. Light cubes use vertCubeMain
// below: they have no normal, so theirs is (0,0,0) — filtered out downstream by the
// zero-length check in ssao.slang. That zero normal is written here as
// float4(0), so its alpha is 0 too, and ssr.slang skips those pixels.
struct VSInput {
    float3 position : POSITION;
    float2 texCoord : TEXCOORD0;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    uint   instance : SV_InstanceID;
    uint   firstInstance : SV_StartInstanceLocation;
    uint   vertex : SV_VertexID;
};
struct VSOutput {
    float4 pos : SV_Position;
    float2 texCoord : TEXCOORD3;
    // Unjittered clip positions: motion is measured between pixel centres, so
    // the sub-pixel jitter must not enter the difference.
    float4 currClip : TEXCOORD0;
    float4 prevClip : TEXCOORD1;
    float3 viewNormal : TEXCOORD2;
};
struct FSOutput {
    float2 velocity : SV_Target0;
    float4 normal : SV_Target1;
};

// clang-format off
[shader("vertex")]
VSOutput vertMain(VSInput input) {
    // clang-format on
    VSOutput o;
    float4x4 instance        = mul(meshInstances[input.firstInstance + input.instance], skinMatrix(input.vertex, 0));
    float4x4 previous        = mul(meshInstances[input.firstInstance + input.instance + previousInstanceOffset], skinMatrix(input.vertex, previousInstanceOffset));
    float3   morphed         = morphPosition(input.vertex, 0, input.position);
    float3   previousMorphed = morphPosition(input.vertex, previousInstanceOffset, input.position);
    float3   normal          = morphNormal(input.vertex, 0, input.normal);
    float4   position        = mul(instance, float4(morphed, 1.0));
    o.pos                    = mul(mvp, position);
    o.currClip               = mul(mvpNoJitter, position);
    o.prevClip               = mul(prevMvpNoJitter, mul(previous, float4(previousMorphed, 1.0)));
    o.viewNormal             = mul((float3x3)normalMatrix, instanceNormal(instance, normal));
    o.texCoord               = input.texCoord;
    return o;
};

// The light cubes: the position-only cube VAO, drawn instanced.
struct CubeVSInput {
    float3 position : POSITION;
    uint   instance : SV_InstanceID;
};

// clang-format off
[shader("vertex")]
VSOutput vertCubeMain(CubeVSInput input) {
    // clang-format on
    VSOutput o;
    uint     instance = input.instance;
    float3   scaled   = input.position * cubeScale;
    float4   position = float4(scaled + cubeInstances[instance * 3].xyz, 1.0);
    float4   previous = float4(scaled + cubeInstances[instance * 3 + 1].xyz, 1.0);
    o.pos             = mul(mvp, position);
    o.currClip        = mul(mvpNoJitter, position);
    o.prevClip        = mul(prevMvpNoJitter, previous);
    o.viewNormal      = float3(0.0);
    o.texCoord        = float2(0.0);
    return o;
};

FSOutput shade(VSOutput input, bool frontFacing) {
    FSOutput o;
    float2   currUV = input.currClip.xy / input.currClip.w * 0.5 + 0.5;
    float2   prevUV = input.prevClip.xy / input.prevClip.w * 0.5 + 0.5;
    o.velocity      = currUV - prevUV;

    // Guard against normalizing a true-zero normal (light cubes / geometry
    // with no NORMAL attribute bound): 0/0 is NaN, and a NaN sentinel breaks
    // the "no surface here" length check ssao.slang relies on.
    // A back face is only drawn for a double-sided mesh; SSAO and SSR want the
    // normal on the side the camera sees.
    float3 viewNormal = frontFacing ? input.viewNormal : -input.viewNormal;
    float  len        = length(viewNormal);
    o.normal          = len > 1e-4 ? float4(viewNormal / len, reflectivity) : float4(0.0);
    return o;
};

// clang-format off
[shader("fragment")]
FSOutput fragMain(VSOutput input, bool frontFacing : SV_IsFrontFace) {
    // clang-format on
    return shade(input, frontFacing);
};

// clang-format off
[shader("fragment")]
FSOutput fragMainMasked(VSOutput input, bool frontFacing : SV_IsFrontFace) {
    // clang-format on
    if (maskedOut(input.texCoord)) {
        discard;
    }
    return shade(input, frontFacing);
};
