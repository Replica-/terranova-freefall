/* gpusfx.vert.hlsl -- GPU rendering's "Special FX" (port/mods/specialfx.c, port/video/gpuland.c):
 * the explosions' and beams' quads, made in the game's view space on the game's thread, projected
 * as the ground is (w = z), their depth handed on (the fragment shader fades them against the ground's).
 * SDL_GPU's layout for vertex shaders: uniform buffers in space 1. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 1))
cbuffer Camera : register(b0, space1) {
    float4 proj;    /* x_clip = proj.x * x + proj.y * z, y_clip = proj.z * y + proj.w * z */
    float4 depth;   /* z_clip = depth.x * z + depth.y */
};

struct VSInput {
    VK(location(0)) float4 a : TEXCOORD0;   /* x, y, z, kind */
    VK(location(1)) float4 b : TEXCOORD1;   /* the place in the quad, seed, life (beam: length, px) */
    VK(location(2)) float4 c : TEXCOORD2;   /* colour, alpha */
};

struct VSOutput {
    float4 pos : SV_Position;
    VK(location(0)) float4 q : TEXCOORD0;
    VK(location(1)) nointerpolation float kind : TEXCOORD1;
    VK(location(2)) float4 col : TEXCOORD2;
    VK(location(3)) float z : TEXCOORD3;       /* the depth (view z) */
};

VSOutput main(VSInput i)
{
    VSOutput o;
    float z = i.a.z;
    o.pos = float4(proj.x * i.a.x + proj.y * z, proj.z * i.a.y + proj.w * z, depth.x * z + depth.y, z);
    o.q = i.b;
    o.kind = i.a.w;
    o.col = i.c;
    o.z = z;
    return o;
}
