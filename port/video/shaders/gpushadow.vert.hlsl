/* gpushadow.vert.hlsl -- the shadows (port/video/gpuland.c): the ground's polygons into the sun's
 * depth map.  A point in view space (the ground's, gpuland.vert.hlsl; the far land kept on the
 * card in map space around a square, mode.x 1, turned into view space as there) goes through the
 * sun's view: rows s0, s1 its clip x, y across the map the sun sees, s2 its depth (0 nearest the
 * sun), all of (x, y, z, 1).  Orthographic: w 1.
 * SDL_GPU's layout for vertex shaders: uniform buffers in space 1; inputs named TEXCOORD<n>. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 1))
cbuffer Shadow : register(b0, space1) {
    float4 s0, s1, s2;  /* the sun's view by rows */
    float4 mode;        /* x 1: the far land in map space */
    float4 m0, m1, m2;  /* ... the view's matrix by rows (x, y, z from south, height, east) */
    float4 mzd;         /* ... its offset */
    float4 dd;          /* ... the mesh's square less the viewer (east, south) */
};

struct VSInput {
    VK(location(0)) float4 a : TEXCOORD0;   /* x, y, z, light */
    VK(location(1)) float4 b : TEXCOORD1;
};

float4 main(VSInput i) : SV_Position
{
    float3 v = i.a.xyz;
    if (mode.x > 0.5) {
        float3 p = float3(i.a.y + dd.y, i.a.z, i.a.x + dd.x);   /* south, height, east */
        v = float3(dot(m0.xyz, p), dot(m1.xyz, p), dot(m2.xyz, p)) + mzd.xyz;
    }
    float4 q = float4(v, 1.0);
    return float4(dot(s0, q), dot(s1, q), dot(s2, q), 1.0);
}
