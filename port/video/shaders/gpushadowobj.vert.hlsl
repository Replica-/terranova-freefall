/* gpushadowobj.vert.hlsl -- the shadows (port/video/gpuland.c): an object's polygon (gpuobj.vert.hlsl's
 * points, in view space) into the sun's depth map through its view (gpushadow.vert.hlsl), with
 * its texel for the see-through test (gpushadowobj.frag.hlsl).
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
    VK(location(0)) float4 a : TEXCOORD0;   /* x, y, z, light */
    VK(location(1)) float4 b : TEXCOORD1;   /* u, v (texels), texture layer, light table */
    VK(location(2)) float4 c : TEXCOORD2;   /* the texture's width, height, see-through */
};

struct VSOutput {
    float4 pos : SV_Position;
    VK(location(0)) float2 uv : TEXCOORD0;
    VK(location(1)) nointerpolation float4 tex : TEXCOORD1;    /* width, height, see-through, layer */
};

VSOutput main(VSInput i)
{
    VSOutput o;
    float4 q = float4(i.a.xyz, 1.0);
    o.pos = float4(dot(s0, q), dot(s1, q), dot(s2, q), 1.0);
    o.uv = i.b.xy;
    o.tex = float4(i.c.xyz, i.b.z);
    return o;
}
