/* gpushadowfx.frag.hlsl -- the shadows (port/video/gpuland.c): a sprite's picture into the sun's
 * depth map where it is solid (alpha half or more: its leaves' holes let the light through).
 * SDL_GPU's layout for fragment shaders: textures and samplers in space 2. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 2)) Texture2DArray pics : register(t0, space2);
VK(binding(1, 2)) SamplerState lin : register(s0, space2);

struct PSInput {
    float4 pos : SV_Position;
    VK(location(0)) float3 uvl : TEXCOORD0;
};

void main(PSInput i)
{
    if (pics.SampleLevel(lin, i.uvl, 0.0).a < 0.5)
        discard;
}
