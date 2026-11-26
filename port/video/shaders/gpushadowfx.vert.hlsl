/* gpushadowfx.vert.hlsl -- the shadows (port/video/gpuland.c): a tree's, bush's or rock's picture
 * (the game's sprites, drawn on the card as gpufx) into the sun's depth map: stood upright at its
 * place, side-on to the sun (port_gl_caster, in view space), through the sun's view
 * (gpushadow.vert.hlsl), its picture's texel for the see-through test (gpushadowfx.frag.hlsl).
 * SDL_GPU's layout for vertex shaders: uniform buffers in space 1; inputs named TEXCOORD<n>. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 1))
cbuffer Shadow : register(b0, space1) {
    float4 s0, s1, s2;  /* the sun's view by rows */
};

struct VSInput {
    VK(location(0)) float4 a : TEXCOORD0;   /* x, y, z (view space), 0 */
    VK(location(1)) float4 b : TEXCOORD1;   /* u, v (in the slot, 0 .. 1), the picture's slot, 0 */
};

struct VSOutput {
    float4 pos : SV_Position;
    VK(location(0)) float3 uvl : TEXCOORD0;
};

VSOutput main(VSInput i)
{
    VSOutput o;
    float4 q = float4(i.a.xyz, 1.0);
    o.pos = float4(dot(s0, q), dot(s1, q), dot(s2, q), 1.0);
    o.uvl = i.b.xyz;
    return o;
}
