// DAO-NX (2026-12-28, gpu-upscale-cost): a Catmull-Rom (bicubic) upscale of the final pass's tonemap, the cheap
// alternative to FSR 1 EASU before RCAS sharpens it (draw.cpp UiUpscaleSurfaceLocked, me2_renut_ui_upscale 2). Run 20
// (handheld, GPU 460 MHz): EASU + RCAS took 5.9 ms of a 30 ms frame; EASU compiles to ~650 instructions a pixel and the
// Switch's toolchain (uam) has no packed half-precision maths to halve that.
// Catmull-Rom's 4x4 taps through bilinear reads: each axis's two middle weights merge into one bilinear read between
// their texels, leaving 3x3 reads; the four corners (products of the small outer lobes) are dropped and the five left
// renormalised. ~40 instructions and 5 texture reads a pixel.
//   g_Push.textureIndex: the input (its whole texture), samplerIndex: linear clamp.
//   present_vs draws the fullscreen triangle (scale 1, translate 0); uv covers the input.
#include "utility.hlsli"

float4 main(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    const Texture2D<float4> source = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)];
    const SamplerState linearClamp = g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)];
    uint width, height;
    source.GetDimensions(width, height);
    const float2 size = float2(width, height);
    const float2 texel = 1.0 / size;
    // The texel centre at or left of / above the sample, and the sample's fraction past it.
    const float2 samplePos = uv * size;
    const float2 centre1 = floor(samplePos - 0.5) + 0.5;
    const float2 f = samplePos - centre1;
    // Catmull-Rom weights of the texels at -1, 0, +1, +2 from centre1.
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2;
    const float2 tc0 = (centre1 - 1.0) * texel;
    const float2 tc3 = (centre1 + 2.0) * texel;
    const float2 tc12 = (centre1 + w2 / w12) * texel;
    const float wTop = w12.x * w0.y, wLeft = w0.x * w12.y, wMid = w12.x * w12.y, wRight = w3.x * w12.y,
                wBottom = w12.x * w3.y;
    float4 color = source.SampleLevel(linearClamp, float2(tc12.x, tc0.y), 0.0) * wTop;
    color += source.SampleLevel(linearClamp, float2(tc0.x, tc12.y), 0.0) * wLeft;
    color += source.SampleLevel(linearClamp, tc12, 0.0) * wMid;
    color += source.SampleLevel(linearClamp, float2(tc3.x, tc12.y), 0.0) * wRight;
    color += source.SampleLevel(linearClamp, float2(tc12.x, tc3.y), 0.0) * wBottom;
    color /= wTop + wLeft + wMid + wRight + wBottom;
    // The negative lobes can ring below zero at hard edges; the 8-bit target clamps the top.
    return float4(max(color.rgb, 0.0), color.a);
}
