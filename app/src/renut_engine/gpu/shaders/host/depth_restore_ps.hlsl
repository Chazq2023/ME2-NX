// DAO-NX (2026-12-28, me2nx_renut_edram_depth_reload, draw.cpp EdramDepthReloadLocked): a depth target filled from a depth
// resolve's float depth. DAO's EDRAM reload writes the resolved scene depth back through a colour view over the depth
// target's EDRAM; Renut keeps that view as a colour target of its own, so this pass puts the depth where the depth
// target is. present_vs draws the fullscreen triangle; g_Push.scale is source texels per target pixel, g_Push.textureIndex
// the float depth (a resolve destination's own R32 target, or a depth view of the image it was handed).
#include "utility.hlsli"

float main(float4 position : SV_Position) : SV_Depth
{
    const int2 texel = int2(position.xy * g_Push.scale);
    return g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(int3(texel, 0)).r;
}
