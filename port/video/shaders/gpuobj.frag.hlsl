/* gpuobj.frag.hlsl -- GPU rendering's objects (port/video/gpuland.c, gpuobj.vert.hlsl): the
 * texel's colour number (the texture's own size, wrapping as the game's mappers do), see-through
 * where 0 when the texture is, through the game's light table and palette in full colour, the
 * light smooth between the table's rows (gpuland.frag.hlsl's lit_colour), shaded by the sun's
 * shadows (the sun's depth map, as the ground's).
 * SDL_GPU's layout for fragment shaders: textures and samplers in space 2. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 2)) Texture2DArray<float> otex : register(t0, space2);     /* 256 x 256 slots, colour numbers / 255 */
VK(binding(1, 2)) Texture2DArray<float> ltabs : register(t1, space2);    /* 256 x 24 */
VK(binding(2, 2)) Texture2D<float4> pal : register(t2, space2);          /* 256 x 1 */
VK(binding(3, 2)) SamplerState s0 : register(s0, space2);
VK(binding(4, 2)) SamplerState s1 : register(s1, space2);
VK(binding(5, 2)) SamplerState s2 : register(s2, space2);
VK(binding(6, 2)) Texture2D<float> shmap : register(t3, space2);           /* the sun's depth map (the shadows) */
VK(binding(7, 2)) SamplerComparisonState shs : register(s3, space2);
VK(binding(8, 2)) Texture2D<float2> slmap : register(t4, space2);           /* the hills' shadows (the sun seen, .y) */
VK(binding(9, 2)) SamplerState slms : register(s4, space2);

VK(binding(0, 3))
cbuffer Shade : register(b0, space3) {
    float4 sh0, sh1, sh2;   /* view space to the sun's depth map (u, v, depth) */
    float4 shp;         /* on, the shade's strength, a texel (u), the depth's bias */
    float4 inv0, inv2;  /* the view's inverse: view space to (south, height, east) rows 0 and 2 */
    float4 mz;          /* ... its offset */
    float4 slp;         /* the sun's light on the land: on, the viewer east, -, the viewer south */
};

struct PSInput {
    float4 pos : SV_Position;
    VK(location(0)) float2 uv : TEXCOORD0;
    VK(location(1)) float shade : TEXCOORD1;
    VK(location(2)) nointerpolation float2 sel : TEXCOORD2;
    VK(location(3)) nointerpolation float3 tex : TEXCOORD3;
    VK(location(4)) float3 view : TEXCOORD4;
};

/* the sun's shadow (gpuland.frag.hlsl's sun_lit) */
float sun_lit(float3 v)
{
    if (shp.x < 0.5)
        return 1.0;
    float4 q = float4(v, 1.0);
    float2 uv = float2(dot(sh0, q), dot(sh1, q));
    float d = dot(sh2, q) - shp.w;
    float2 e = min(uv, 1.0 - uv);
    float edge = saturate(min(e.x, e.y) * 20.0);
    if (edge <= 0.0 || d >= 1.0)
        return 1.0;
    float lit = 0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
            lit += shmap.SampleCmpLevelZero(shs, uv + float2(x, y) * shp.z, d);
    lit /= 9.0;
    return 1.0 - shp.y * (1.0 - lit) * edge;
}

float3 lit_colour(int c, float L, int lt)
{
    if (lt < 0)
        return pal.Load(int3(c, 0, 0)).rgb;
    L = clamp(L, 0.0, 23.0);
    int r0 = (int)floor(L);
    int r1 = min(r0 + 1, 23);
    int p0 = (int)round(ltabs.Load(int4(c, r0, lt, 0)) * 255.0);
    int p1 = (int)round(ltabs.Load(int4(c, r1, lt, 0)) * 255.0);
    return lerp(pal.Load(int3(p0, 0, 0)).rgb, pal.Load(int3(p1, 0, 0)).rgb, L - r0);
}

float4 main(PSInput i) : SV_Target0
{
    int2 size = int2(round(i.tex.xy));
    int2 t = int2(floor(i.uv));
    t = ((t % size) + size) % size;
    int c = (int)round(otex.Load(int4(t, (int)round(i.sel.x), 0)) * 255.0);
    if (i.tex.z > 0.5 && c == 0)
        discard;
    /* the hills' shadows (baked, the sun's light on the land) where the object stands, then the
     * objects' and trees' (the sun's map) only where the sun is seen */
    float seen = 1.0;
    if (slp.x > 0.5) {
        float3 p = i.view - mz.xyz;
        float2 se = float2(dot(inv0.xyz, p) + slp.w, dot(inv2.xyz, p) + slp.y);
        seen = slmap.SampleLevel(slms, float2(se.y, se.x) / 512.0, 0.0).y;
    }
    float k = shp.x > 0.5 ? shp.y : 0.0;
    return float4(lit_colour(c, i.shade - 0.5, (int)round(i.sel.y)) * (1.0 - k * (1.0 - seen)) *
                  lerp(1.0, sun_lit(i.view), seen), 1.0);
}
