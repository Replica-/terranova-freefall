/* gpuland.vert.hlsl -- the GPU ground (port/video/gpuland.c): a terrain point in the game's view
 * space projected as the game projects it (sx = half_w * (x / z + 1), sy = half_h * (y / z + 1),
 * in the sharp view's canvas), but with w = z, so the card interpolates the texture and the
 * light perspective-correct across every polygon (the game's linear bands swam).
 * The far land kept on the card (mode.x 1; gpuland.h port_gl_far_mesh) comes in map space around a
 * square: east and south of it and the height, turned into view space here as gpufar.c turned it
 * (the view's matrix m, its offset mz, the square less the viewer dd), its texture and light
 * table numbers (the planet's, the haze level) through the picture's layers (texmap, ltmap).
 * SDL_GPU's layout for vertex shaders: uniform buffers in space 1; inputs named TEXCOORD<n>. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 1))
cbuffer Camera : register(b0, space1) {
    float4 proj;    /* x_clip = proj.x * x + proj.y * z, y_clip = proj.z * y + proj.w * z */
    float4 depth;   /* z_clip = depth.x * z + depth.y */
    float4 mode;    /* x 1: the far land in map space */
    float4 m0, m1, m2;  /* ... the view's matrix by rows (x, y, z from south, height, east) */
    float4 mzd;     /* ... its offset */
    float4 dd;      /* ... the mesh's square less the viewer (east, south) */
    float4 texmap[16];  /* ... the planet's 64 textures' layers */
    float4 ltmap[4];    /* ... the 16 haze levels' light table layers */
};

struct VSInput {
    VK(location(0)) float4 a : TEXCOORD0;   /* x, y, z, light */
    VK(location(1)) float4 b : TEXCOORD1;   /* u, v (texels), texture layer (-1 - colour: flat), light table (-1: none) */
};

struct VSOutput {
    float4 pos : SV_Position;
    VK(location(0)) float2 uv : TEXCOORD0;
    VK(location(1)) float shade : TEXCOORD1;
    VK(location(2)) nointerpolation float2 sel : TEXCOORD2;
    VK(location(3)) float3 view : TEXCOORD3;     /* the point in view space (the fog's distance) */
};

VSOutput main(VSInput i)
{
    VSOutput o;
    float3 v = i.a.xyz;
    float2 sel = i.b.zw;
    if (mode.x > 0.5) {
        float3 p = float3(i.a.y + dd.y, i.a.z, i.a.x + dd.x);   /* south, height, east */
        int t = (int)i.b.z, l = (int)i.b.w;
        v = float3(dot(m0.xyz, p), dot(m1.xyz, p), dot(m2.xyz, p)) + mzd.xyz;
        sel = float2(texmap[t >> 2][t & 3], ltmap[l >> 2][l & 3]);
    }
    float z = v.z;
    o.pos = float4(proj.x * v.x + proj.y * z, proj.z * v.y + proj.w * z, depth.x * z + depth.y, z);
    o.uv = i.b.xy;
    o.shade = i.a.w;
    o.sel = sel;
    o.view = v;
    return o;
}
