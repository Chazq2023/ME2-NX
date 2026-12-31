// me2-nx-deko (2026-10-27, me2_renut_ui_fsr): AMD FidelityFX Super Resolution 1 EASU (ffx_fsr1.h, MIT, see
// ffx_fsr1_LICENSE.txt) for the HDR scene the frame's final pass reads (textures.cpp UiFsrSceneLocked). With the scene
// at 360p and the final pass (tonemap, HUD, menus) at 720p, the game's tonemap would stretch the scene bilinearly; this
// upscales it edge-aware into a target of the final pass's size first.
//   g_Push.textureIndex: the scene (its whole texture is the input viewport), samplerIndex: linear clamp,
//   easuCon0..3: AMD's constants supplied once per draw by MakeEasuConstants.
//   present_vs draws the fullscreen triangle (scale 1, translate 0).
// Alpha is not part of EASU: it is sampled bilinearly (UE3 keeps data there).
#define UTILITY_EASU_CONSTANTS 1
#include "utility.hlsli"

#define A_GPU 1
#define A_HLSL 1
#include "ffx_a.h"

#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p)
{
    return g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].GatherRed(
        g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)], p);
}
AF4 FsrEasuGF(AF2 p)
{
    return g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].GatherGreen(
        g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)], p);
}
AF4 FsrEasuBF(AF2 p)
{
    return g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].GatherBlue(
        g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)], p);
}
#include "ffx_fsr1.h"

// ME1-NX (2026-12-31): EASU took 4 ms of the GPU's 32 in the Citadel (853x480 to 1280x720), as much in every scene. Two
// changes, FsrEasuF's result kept:
//  - a pixel whose 12 taps hardly differ in green (kFlatRange) gets the bilinear sample. EASU's result is held between
//    the 4 nearest texels and so is the sample, so their green differs by less than that range; in 34 pictures of the
//    game half of the pixels are flat and the whole picture changes by 0.34 of 255 (rms; tools/tests/easu). They read 5 times, not 13, and skip
//    the filter.
//  - the filter is the same one in fewer steps. The distance v = len2 * rotate(off), d2 = v.v is one quadratic form,
//    a * x * x + b * x * y + c * y * y, whose parts the 4x4 grid of taps shares. AMD's weight is
//    (25/16 * (2/5 * d2 - 1)^2 - 9/16) * (lob * d2 - 1)^2 with d2 held at clp = 1 / lob: a constant times
//    (d2 - 1) * (d2 - 4) * (d2 - clp)^2, and constants drop out where the sum is divided by the weights'. With
//    t = min(d2 - clp, 0) that is t * t * (t * t + (2 * clp - 5) * t + (clp - 1) * (clp - 4)).
static const float kFlatRange = 8.0 / 255.0;

void EasuTap(inout float3 color, inout float weight, float d, float2 poly, float3 c)
{
    const float t = min(d, 0.0);  // d2 - clp
    const float w = ((t + poly.x) * t + poly.y) * t * t;
    color += c * w;
    weight += w;
}

float4 main(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    const Texture2D<float4> source = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)];
    const SamplerState linearClamp = g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)];
    const float4 con0 = asfloat(g_Push.easuCon0);
    const float4 con1 = asfloat(g_Push.easuCon1);
    const float4 con2 = asfloat(g_Push.easuCon2);
    float2 pp = floor(position.xy) * con0.xy + con0.zw;
    const float2 fp = floor(pp);
    pp -= fp;
    // The 12 taps and their gathers (ffx_fsr1.h):   b c
    //                                             e f g h
    //                                             i j k l
    //                                               n o
    // (The constants FsrEasuCon makes equal are read once: con1.z = con1.x, con2.z = con1.x, con2.w = con2.y.)
    const float2 p0 = fp * con1.xy + con1.xw;
    const float2 p1 = p0 + con2.xy;
    const float2 p2 = p0 + float2(con1.x, con2.y);
    const float2 p3 = p0 + float2(0.0, asfloat(g_Push.easuCon3.y));
    const float4 bczzG = source.GatherGreen(linearClamp, p0);
    const float4 ijfeG = source.GatherGreen(linearClamp, p1);
    const float4 klhgG = source.GatherGreen(linearClamp, p2);
    const float4 zzonG = source.GatherGreen(linearClamp, p3);
    const float4 bcon = float4(bczzG.xy, zzonG.zw);
    const float4 low = min(min(ijfeG, klhgG), bcon), high = max(max(ijfeG, klhgG), bcon);
    // Alpha is not part of EASU either: always the bilinear sample's.
    const float4 bilinear = source.SampleLevel(linearClamp, uv, 0.0);
    [branch] if (max(max(high.x, high.y), max(high.z, high.w)) - min(min(low.x, low.y), min(low.z, low.w)) <= kFlatRange)
        return bilinear;

    const float4 bczzR = source.GatherRed(linearClamp, p0), bczzB = source.GatherBlue(linearClamp, p0);
    const float4 ijfeR = source.GatherRed(linearClamp, p1), ijfeB = source.GatherBlue(linearClamp, p1);
    const float4 klhgR = source.GatherRed(linearClamp, p2), klhgB = source.GatherBlue(linearClamp, p2);
    const float4 zzonR = source.GatherRed(linearClamp, p3), zzonB = source.GatherBlue(linearClamp, p3);
    const float4 bczzL = bczzB * 0.5 + (bczzR * 0.5 + bczzG);
    const float4 ijfeL = ijfeB * 0.5 + (ijfeR * 0.5 + ijfeG);
    const float4 klhgL = klhgB * 0.5 + (klhgR * 0.5 + klhgG);
    const float4 zzonL = zzonB * 0.5 + (zzonR * 0.5 + zzonG);
    AF2 dir = 0.0;
    AF1 len = 0.0;
    FsrEasuSetF(dir, len, pp, true, false, false, false, bczzL.x, ijfeL.w, ijfeL.z, klhgL.w, ijfeL.y);
    FsrEasuSetF(dir, len, pp, false, true, false, false, bczzL.y, ijfeL.z, klhgL.w, klhgL.z, klhgL.x);
    FsrEasuSetF(dir, len, pp, false, false, true, false, ijfeL.z, ijfeL.x, ijfeL.y, klhgL.x, zzonL.w);
    FsrEasuSetF(dir, len, pp, false, false, false, true, klhgL.w, ijfeL.y, klhgL.x, klhgL.y, zzonL.z);
    // As FsrEasuF from here to the kernel's shape.
    float dirR = dot(dir, dir);
    const bool zro = dirR < 1.0 / 32768.0;
    dirR = zro ? 1.0 : APrxLoRsqF1(dirR);
    dir.x = zro ? 1.0 : dir.x;
    dir *= dirR;
    len *= 0.5;
    len *= len;
    const float2 dir2 = dir * dir;
    const float stretch = (dir2.x + dir2.y) * APrxLoRcpF1(max(abs(dir.x), abs(dir.y)));
    const float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    const float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    const float clp = rcp(lob);
    const float2 poly = float2(2.0 * clp - 5.0, (clp - 1.0) * (clp - 4.0));
    // d2 - clp at the tap (x, y) = xx[column] + yy[row] + xy[column] * y[row].
    const float2 sq = len2 * len2;
    const float a = dir2.x * sq.x + dir2.y * sq.y;
    const float c = dir2.y * sq.x + dir2.x * sq.y;
    const float b = 2.0 * dir.x * dir.y * (sq.x - sq.y);
    const float4 x = float4(-1.0, 0.0, 1.0, 2.0) - pp.x, y = float4(-1.0, 0.0, 1.0, 2.0) - pp.y;
    const float4 xx = x * x * a - clp, yy = y * y * c, xy = x * b;
    const float3 F = float3(ijfeR.z, ijfeG.z, ijfeB.z), G = float3(klhgR.w, klhgG.w, klhgB.w);
    const float3 J = float3(ijfeR.y, ijfeG.y, ijfeB.y), K = float3(klhgR.x, klhgG.x, klhgB.x);
    float3 color = 0.0;
    float weight = 0.0;
    EasuTap(color, weight, xy.y * y.x + (xx.y + yy.x), poly, float3(bczzR.x, bczzG.x, bczzB.x));  // b
    EasuTap(color, weight, xy.z * y.x + (xx.z + yy.x), poly, float3(bczzR.y, bczzG.y, bczzB.y));  // c
    EasuTap(color, weight, xy.x * y.y + (xx.x + yy.y), poly, float3(ijfeR.w, ijfeG.w, ijfeB.w));  // e
    EasuTap(color, weight, xy.y * y.y + (xx.y + yy.y), poly, F);
    EasuTap(color, weight, xy.z * y.y + (xx.z + yy.y), poly, G);
    EasuTap(color, weight, xy.w * y.y + (xx.w + yy.y), poly, float3(klhgR.z, klhgG.z, klhgB.z));  // h
    EasuTap(color, weight, xy.x * y.z + (xx.x + yy.z), poly, float3(ijfeR.x, ijfeG.x, ijfeB.x));  // i
    EasuTap(color, weight, xy.y * y.z + (xx.y + yy.z), poly, J);
    EasuTap(color, weight, xy.z * y.z + (xx.z + yy.z), poly, K);
    EasuTap(color, weight, xy.w * y.z + (xx.w + yy.z), poly, float3(klhgR.y, klhgG.y, klhgB.y));  // l
    EasuTap(color, weight, xy.y * y.w + (xx.y + yy.w), poly, float3(zzonR.w, zzonG.w, zzonB.w));  // n
    EasuTap(color, weight, xy.z * y.w + (xx.z + yy.w), poly, float3(zzonR.z, zzonG.z, zzonB.z));  // o
    const float3 min4 = min(min(F, G), min(J, K)), max4 = max(max(F, G), max(J, K));
    return float4(clamp(color * rcp(weight), min4, max4), bilinear.a);
}
