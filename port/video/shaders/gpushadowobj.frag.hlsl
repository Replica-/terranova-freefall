/* gpushadowobj.frag.hlsl -- the shadows (port/video/gpuland.c): an object's polygon into the sun's
 * depth map, its see-through texels (colour 0 of a see-through texture, as gpuobj.frag.hlsl) left
 * out, so a fence or a tree's leaves cast their holes too.
 * SDL_GPU's layout for fragment shaders: textures and samplers in space 2. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 2)) Texture2DArray<float> otex : register(t0, space2);     /* 256 x 256 slots, colour numbers / 255 */
VK(binding(1, 2)) SamplerState s0 : register(s0, space2);

struct PSInput {
    float4 pos : SV_Position;
    VK(location(0)) float2 uv : TEXCOORD0;
    VK(location(1)) nointerpolation float4 tex : TEXCOORD1;
};

void main(PSInput i)
{
    if (i.tex.z > 0.5) {
        int2 size = int2(round(i.tex.xy));
        int2 t = int2(floor(i.uv));
        t = ((t % size) + size) % size;
        if ((int)round(otex.Load(int4(t, (int)round(i.tex.w), 0)) * 255.0) == 0)
            discard;
    }
}
