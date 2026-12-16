/* gpuland.frag.hlsl -- the GPU ground (port/video/gpuland.c): a texel's colour number through
 * the game's light table and palette, as the game's lit mappers do (pixel = ltab[row << 8 |
 * texel]), in full colour, the light smooth between the table's rows (the game steps from row to
 * row).  The texture, by how many of its texels fall on a pixel:
 *   - near (a texel over a pixel or more): the game's square texels with their edges smoothed
 *     over one pixel ("crisp": sharp as the game's, but no stair steps or crawling edges), each
 *     of the four texels lit exactly through the table;
 *   - far (more texels than pixels): the texture's full-colour mipmaps (gpuland.c makes them from
 *     the colour numbers), lit by the table row's fit (colour * a + b, per channel: the game's
 *     light and fog rows are close to that), so the far ground doesn't shimmer;
 *   - between: the two mixed.
 * params.x = 0: the game's texels as they are (nearest, no mipmaps).
 * The fog (port/video/fog.c, when fog.y > fog.x): each pixel by its own distance on the map from the
 * viewer (its view-space point turned back by the view's inverse), t^2 (2 - t) of the way from the
 * fog's start to its end, toward its colour, in full colour (the game's light tables fog each
 * square through one of 16 levels).
 * "Special FX" (port/mods/specialfx.c): up to 8 lights (explosions, laser hits) light the ground
 * around them before the fog, by their distance in view space (squares), (1 - d^2 / r^2)^2; up to
 * 16 burnt patches (destroyed buildings) blacken it, by its place on the map (the view's inverse,
 * so they stay put as the view moves): ragged at their edge, charred black in the middle, with
 * embers glowing while the ruin burns.  params.y: the game's time (s), the embers' flicker.
 * "Ground pack" (port/mods/hdground.c): a texture the pack has (hdmap) is its picture instead,
 * 256 x 256 with mipmaps, filtered, lit by the light row's fit as the far land is.
 * The shadows (gpuland.c): the sun's depth map (sun_lit), the shade keeping the ambient light's
 * share of the colour, before the effects' lights and the fog.
 * SDL_GPU's layout for fragment shaders: textures and samplers in space 2, uniforms in space 3. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 2)) Texture2DArray<float> texels : register(t0, space2);    /* 64 x 64 colour numbers / 255 */
VK(binding(1, 2)) Texture2DArray<float> ltabs : register(t1, space2);     /* 256 x 24: colour number by light row */
VK(binding(2, 2)) Texture2D<float4> pal : register(t2, space2);           /* 256 x 1 */
VK(binding(3, 2)) Texture2DArray<float4> colours : register(t3, space2);  /* the textures in colour, mipmapped */
VK(binding(4, 2)) Texture2DArray<float4> fits : register(t4, space2);     /* 2 x 24: each row's a, b */
VK(binding(5, 2)) SamplerState s0 : register(s0, space2);
VK(binding(6, 2)) SamplerState s1 : register(s1, space2);
VK(binding(7, 2)) SamplerState s2 : register(s2, space2);
VK(binding(8, 2)) SamplerState trilinear : register(s3, space2);
VK(binding(9, 2)) SamplerState s4 : register(s4, space2);
VK(binding(10, 2)) Texture2DArray<float4> hd : register(t5, space2);      /* "Ground pack"'s textures, mipmapped */
VK(binding(11, 2)) SamplerState hds : register(s5, space2);
VK(binding(12, 2)) Texture2DArray<float4> skytex : register(t6, space2);  /* the water's sky: the clouds in colour, a layer
                                                                          * for each distance shade, mipmapped */
VK(binding(13, 2)) SamplerState skys : register(s6, space2);
VK(binding(14, 2)) Texture2D<float> shmap : register(t7, space2);           /* the sun's depth map (the shadows) */
VK(binding(15, 2)) SamplerComparisonState shs : register(s7, space2);
VK(binding(16, 2)) Texture2D<float4> slmap : register(t8, space2);          /* the sun's light on the land: its angle,
                                                                          * the sun seen (the hills' shadows) */
VK(binding(17, 2)) SamplerState slms : register(s8, space2);
VK(binding(18, 2)) Texture2DArray<float4> hdn : register(t9, space2);     /* the ground pack's normal maps */
VK(binding(19, 2)) SamplerState hdns : register(s9, space2);
VK(binding(20, 2)) Texture2D<float4> mtmap : register(t10, space2);       /* the ground's materials' map */
VK(binding(21, 2)) SamplerState mtms : register(s10, space2);

VK(binding(0, 3))
cbuffer Look : register(b0, space3) {
    float4 params;
    float4 fog;         /* start, end (squares), on */
    float4 fog_colour;
    float4 inv0, inv1, inv2;    /* the view's inverse: view space to (ey, height, ex) */
    float4 mz;          /* the view's offset */
    float4 lpos[8];     /* "Special FX"'s lights: view x, y, z, radius (0: none) */
    float4 lcol[8];     /* ... their colour */
    float4 spos[16];    /* the burnt patches: from the viewer south, east (squares), radius, how black (0: none) */
    float4 sinfo[16];   /* ... seed, embers' glow */
    float4 hdmap[64];   /* each texture's "Ground pack" layer + 1 (0: none), four to a float4 */
    float4 water;       /* the card's water: on, the viewer south, east (squares, mod 256), time (s) */
    float4 water_sky;   /* ... the cloud layer: its height above the eye, its texel under the eye (south,
                         * east), the angle the view spans below its middle */
    float4 water_flat;  /* ... the plain sky's colour, clouds (1) or the plain sky (0) */
    float4 water_dist[3];   /* ... the clouds' distance steps (squares, 11) */
    uint4 wbits[2];     /* ... the shores' colour numbers that are water (bit c) */
    uint4 wlay[4];      /* ... each layer's water, 2 bits: 0 none, 1 all over, 2 a shore */
    float4 water_tint;  /* ... the lake's one colour (its all-water textures' mean; w: known) */
    float4 water_light; /* ... its one light (its points' mean), known */
    float4 sglow[4];    /* "True colour"'s sun glow (truecol.c, as gpuland_mix's glow): on, the camera's
                         * half_w, half_h, zx; zy, the sun's angles a, b, the horizon's; how low the sun
                         * is, the light's r, g, b; its strength, the fog on */
    float4 sglow_px;    /* ... the canvas's pixels a pixel here (x, y) */
    float4 sh0, sh1, sh2;   /* the shadows: view space to the sun's depth map (u, v, depth) */
    float4 shp;         /* ... on, the shade's strength (1 - its colour kept), a texel (u), the depth's bias */
    float4 slp;         /* the sun's light on the land (gpufar.c sun_lightmap): on, the light row's fit c0, c1,
                         * the map's texels across */
    float4 slv;         /* ... the viewer on the map (south, east, squares) */
    uint4 uni[2];       /* the ground's variety: each texture's content the same all over (bit l) */
    float4 var;         /* ... on, the colour's drift, the grain close by, the squares' turns (0..1) */
    float4 rel;         /* the ground pack's relief: the sun on the map (east, up, south), its strength (0: none) */
    float4 rain;        /* the rain on the land: on, how hard, the time (s) */
    float4 sunm;        /* the sun on the map (south, up, east), how much of the light it gives (0: none) */
    float4 matp;        /* the ground's materials: on (their map, gpufar.c ground_materials) */
    float4 dayp;        /* "Daylight": its parts (bits, daylit) */
};

static float2 g_px;     /* the pixel drawn, on the canvas (for the glow) */
static float g_water = 0;               /* the water's share of the pixel (watered): the land's effects
                                         * (Daylight, the rain, the glint) leave the water alone */
static float g_lam = 1, g_occ = 1;
     /* the sun's angle here (0..1), the sky seen (the bake's) */
static float g_sun = 1; /* the sun seen here (the hills' shadows, baked): the objects' shadows only where it is */

float hash2(int2 i)
{
    uint n = uint(i.x) * 1973u + uint(i.y) * 9277u + 0x68e31da4u;
    n = (n << 13u) ^ n;
    n = n * (n * n * 15731u + 789221u) + 1376312589u;
    return float(n & 0x7fffffffu) / float(0x7fffffff);
}

float vnoise(float2 p)
{
    int2 i = int2(floor(p));
    float2 f = p - floor(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash2(i), hash2(i + int2(1, 0)), u.x), lerp(hash2(i + int2(0, 1)), hash2(i + int2(1, 1)), u.x), u.y);
}

float3 scorched(float3 c, float3 view)
{
    if (spos[0].w <= 0.0)
        return c;
    float3 p = view - mz.xyz;
    float2 d2 = float2(dot(inv0.xyz, p), dot(inv2.xyz, p));
    for (int k = 0; k < 16; k++) {
        if (spos[k].w <= 0.0)
            break;
        float2 q = (d2 - spos[k].xy) / spos[k].z;
        float r = length(q);
        if (r > 1.4)
            continue;
        float2 o = sinfo[k].x * float2(13.1, 7.7);
        float n = vnoise(q * 3.0 + o) * 0.65 + vnoise(q * 8.0 + o * 1.7) * 0.35;
        float edge = 0.7 + 0.55 * n;
        float m = saturate((edge - r) * 3.0) * spos[k].w;              /* scorched */
        float core = saturate((edge * 0.65 - r) * 4.0) * spos[k].w;   /* charred */
        c = lerp(c, c * 0.3, m * 0.85);
        c = lerp(c, c * 0.06 + float3(0.012, 0.011, 0.01), core);
        if (sinfo[k].y > 0.0) {         /* embers: hot specks in the char, flickering */
            float e = vnoise(q * 14.0 + o * 2.3);
            e *= 0.65 + 0.35 * vnoise(q * 5.0 + o + params.y * float2(0.7, 1.1));
            c += float3(1.0, 0.3, 0.04) * pow(saturate(e * 1.8 - 0.95), 1.5) * core * sinfo[k].y * 2.5;
        }
    }
    return c;
}

/* the sun's shadow at view-space point v: the colour's share kept (1 in the sun).  Its depth in
 * the sun's map against the map's, softened over 3 x 3 texels (each compared by the sampler:
 * bilinear between them), faded out toward the map's edges */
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

#define LAND_SHADE 1.35
#define LAND_SHADE_MAX 0.68
#define LAND_AWAY 0.25
#define LAND_SHADE_CAP 0.60
#define LAND_DARK_LO 0.10
#define LAND_DARK_HI 0.32

float3 lit_by_fx(float3 c, float3 view)
{
    float3 l = 0;
    /* the hills' shade (baked) as the objects' and trees' (the sun's map, only where the sun is
     * seen): the same share of the colour taken (shp.y) */
    /* the land's own shading told apart more: the hills' shade deeper than the objects' share
     * (LAND_SHADE of it, at most LAND_SHADE_MAX of the colour taken), and the slopes turned from
     * the sun darker than the game's light rows make them (LAND_AWAY of the colour where the sun
     * only grazes them, none on the flat); not the water.  Only where the land is light enough
     * to take it (from LAND_DARK_LO of the light up, whole from LAND_DARK_HI): what was dark
     * already stays as dark as it was, no darker */
    float sk = shp.x > 0.5 ? shp.y : 0.0, away = 0.0;
    if (slp.x > 0.5 && sunm.w > 0.0) {
        float flat_lam = max(normalize(sunm.xyz).y, 0.05);     /* the flat land's angle to the sun */
        away = saturate((flat_lam - g_lam) / max(flat_lam, 0.35)) * (1.0 - g_water);   /* (a low sun: not all at once) */
    }
    float keep = 1.0 - sk * (1.0 - g_sun);
    float more = (1.0 - lerp(min(sk * LAND_SHADE, LAND_SHADE_MAX), sk, g_water) * (1.0 - g_sun)) / keep * (1.0 - LAND_AWAY * away);
    /* (the two together take at most LAND_SHADE_CAP of the colour) */
    float lum = dot(c, float3(0.3, 0.55, 0.15)) * keep;
    c *= max(keep * lerp(1.0, more, smoothstep(LAND_DARK_LO, LAND_DARK_HI, lum)), min(keep, 1.0 - LAND_SHADE_CAP));
    c *= lerp(1.0, sun_lit(view), g_sun);
    for (int k = 0; k < 8; k++) {
        if (lpos[k].w <= 0.0)
            break;
        float3 d = view - lpos[k].xyz;
        float f = saturate(1.0 - dot(d, d) / (lpos[k].w * lpos[k].w));
        l += lcol[k].rgb * f * f;
    }
    return c + c * l * 2.0 + l * 0.06;
}

struct PSInput {
    float4 pos : SV_Position;
    VK(location(0)) float2 uv : TEXCOORD0;
    VK(location(1)) float shade : TEXCOORD1;
    VK(location(2)) nointerpolation float2 sel : TEXCOORD2;
    VK(location(3)) float3 view : TEXCOORD3;
};

/* the sun's glow on the fog at canvas pixel q (truecol.c glow_at, the fog on): 0..0.85 */
float fog_glow(float2 q)
{
    float ax = atan((q.x + 0.5 - sglow[0].y) * 65536.0 / sglow[0].w);
    float ay = atan((q.y + 0.5 - sglow[0].z) * 65536.0 / sglow[1].x);
    float dx = ax - sglow[1].y, dy = ay - sglow[1].z, low = sglow[2].x * sglow[2].x, d2, s1, s2, el, g = 0;
    if (dx > 3.14159265)
        dx -= 6.2831853;
    if (dx < -3.14159265)
        dx += 6.2831853;
    d2 = dx * dx + dy * dy;
    s1 = 0.045 + 0.03 * low;
    s2 = 0.20 + 0.15 * low;
    if (d2 < 0.64)
        g = 0.45 * exp(-d2 / (2 * s1 * s1)) + (0.22 + 0.12 * low) * exp(-d2 / (2 * s2 * s2));
    el = sglow[1].w - ay;
    g += sglow[2].x * 0.42 * exp(-dx * dx / (2 * 0.55 * 0.55)) * (el <= 0 ? 1.0 : exp(-el * el / (2 * 0.10 * 0.10)));
    return min(g * sglow[3].x, 0.85);
}

/* into the fog by the distance on the map; with "True colour"'s glow the fog's colour lit by the
 * sun there first, as the game's fogged land (truecol.c: glow_px on the fog colour, then mixed) */
float3 fogged(float3 c, float3 view)
{
    if (fog.z < 0.5)
        return c;
    float3 p = view - mz.xyz;
    float2 d2 = float2(dot(inv0.xyz, p), dot(inv2.xyz, p));      /* (ey, ex): squares from the viewer */
    float t = saturate((length(d2) - fog.x) / max(fog.y - fog.x, 1e-3));
    float3 fc = fog_colour.rgb;
    if (sglow[0].x > 0.5 && sglow[3].y > 0.5) {
        float l = floor(fog_glow(g_px) * 256.0) / 256.0;
        if (l > 0) {                    /* lighter by the light, and toward its colour by half as much */
            fc += (1.0 - fc) * l * sglow[2].yzw;
            fc = lerp(fc, sglow[2].yzw, floor(l * 128.0) / 256.0);
        }
    }
    return lerp(c, fc, t * t * (2.0 - t));
}

int colour_at(int2 t, int layer)
{
    return (int)round(texels.Load(int4(t & 63, layer, 0)) * 255.0);
}

/* colour number c at light L (rows, fractional) through table lt */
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

/* a full colour at light L through table lt's fits */
float3 lit_fit(float3 c, float L, int lt)
{
    if (lt < 0)
        return c;
    L = clamp(L, 0.0, 23.0);
    int r0 = (int)floor(L);
    int r1 = min(r0 + 1, 23);
    float3 c0 = c * fits.Load(int4(0, r0, lt, 0)).rgb + fits.Load(int4(1, r0, lt, 0)).rgb;
    float3 c1 = c * fits.Load(int4(0, r1, lt, 0)).rgb + fits.Load(int4(1, r1, lt, 0)).rgb;
    return saturate(lerp(c0, c1, L - r0));
}

/* ------------------------------------------------------------ the card's water
 * On the planets where the game draws its water as land (port_gl_water): the water textures
 * (a shore's texels whose colour is the water's) become a surface in the texture's own colour (its average, lit), reflecting
 * the sky more the flatter it is seen (Fresnel), with waves that move: sines over the map,
 * repeating every 256 squares (as the viewer's place is sent), the ones finer than a few
 * pixels left out so the far water stays still.  The shore: the water texels' share, smoothed.
 * The angles on the map (south, up, east in squares: the view's inverse, its heights in 24ths of
 * a square), where they are true: the view space is squeezed differently along each axis. */

bool is_water(int c)
{
    return ((wbits[c >> 7][(c >> 5) & 3] >> (uint)(c & 31)) & 1u) != 0;
}

float water_share(float2 uv, int layer)
{
    float2 p = uv - 0.5;
    int2 t = int2(floor(p));
    float2 f = p - floor(p);
    f = f * f * (3.0 - 2.0 * f);
    float w00 = is_water(colour_at(t, layer)) ? 1.0 : 0.0;
    float w10 = is_water(colour_at(t + int2(1, 0), layer)) ? 1.0 : 0.0;
    float w01 = is_water(colour_at(t + int2(0, 1), layer)) ? 1.0 : 0.0;
    float w11 = is_water(colour_at(t + int2(1, 1), layer)) ? 1.0 : 0.0;
    return lerp(lerp(w00, w10, f.x), lerp(w01, w11, f.x), f.y);
}

/* smooth noise's slope at p (cells), its cells' values repeating every n cells (n whole) */
float2 noise_slope(float2 p, int n)
{
    float2 i = floor(p), f = p - i;
    float2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    int2 c = int2(i) % n;
    c += select(c < 0, n, 0);
    int2 c1 = (c + 1) % n;
    float a = hash2(c), b = hash2(int2(c1.x, c.y)), e = hash2(int2(c.x, c1.y)), d = hash2(c1);
    return du * (float2(b - a, e - a) + (a - b - e + d) * u.yx);
}

/* the waves' slope (south, east) at map point a (squares, the map's repeating every 256), pixels
 * of px squares: smooth noise of cells a square down to a sixteenth, each twice over drifting
 * two ways (so the surface changes, not only slides), the ones finer than a few pixels left out
 * so the far water stays still.  (Not a few sines: those lined up into stripes across the lake) */
float2 water_slope(float2 a, float t, float px)
{
    static const float3 O[5] = {        /* cells a square, steepness, drift (squares a second) */
        float3(1, 0.060, 0.40), float3(2, 0.080, 0.30), float3(4, 0.065, 0.22), float3(8, 0.050, 0.15),
        float3(16, 0.035, 0.10) };
    float2 s = 0;
    for (int k = 0; k < 5; k++) {
        float f = O[k].x;
        float fade = saturate(1.0 / f / (px * 3.0) - 1.0);     /* its cell against the pixel */
        if (fade <= 0.0)
            break;
        int n = (int)(256.0 * f);
        float2 d0 = float2(0.8, 0.6) * (O[k].z * t), d1 = float2(-0.5, 0.87) * (O[k].z * t);
        float2 g = noise_slope((a + d0) * f, n) + noise_slope((a + d1) * f + 17.0, n);
        s += g * (0.5 * O[k].y * fade);
    }
    return s;
}

#define WATER_HS (1.0 / 24.0)           /* the view's height unit in squares */

/* the sky ray r (the map's south, up, east, in squares) meets: the cloud layer as the game's reflection maps it (rndsky.c
 * water_full_setup: from the eye, its texel along the map's south and east, shaded by its
 * distance's step; the steps blended so they don't band), filtered over the pixel's footprint
 * there; or the plain sky */
float3 sky_in(float3 r)
{
    float3 R = r;
    float2 hit = R.xz * (water_sky.x * WATER_HS / max(R.y, 1e-4));
    float2 q = (water_sky.yz + hit) / 256.0;
    float2 gx = ddx(q), gy = ddy(q);    /* (before the branches below) */
    if (water_flat.w < 0.5)
        return water_flat.rgb;
    if (R.y <= 1e-4)
        return skytex.SampleLevel(skys, float3(0, 0, 11), 8.0).rgb;
    float d = length(hit);
    float row = 0.0;
    if (d >= water_dist[0].x) {
        int k = 1;
        while (k < 11 && d >= water_dist[k >> 2][k & 3])
            k++;
        if (k < 11) {
            float a = water_dist[(k - 1) >> 2][(k - 1) & 3], b = water_dist[k >> 2][k & 3];
            row = (k - 1) + saturate((d - a) / max(b - a, 1e-3));
        } else
            row = 11.0;
    }
    float r0 = floor(row);
    float3 c0 = skytex.SampleGrad(skys, float3(q, r0), gx, gy).rgb;
    float3 c1 = skytex.SampleGrad(skys, float3(q, min(r0 + 1.0, 11.0)), gx, gy).rgb;
    return lerp(c0, c1, row - r0);
}

/* the water: the sky mirrored, filtered and covered by the water's own colour (its texture's
 * average, lit) more the steeper it is seen, as the game's reflection tables blend them
 * (rndsky.c water_full_tables: step k of 16 by the angle below the horizon over the view's
 * half-height, held from 11; opacity 1/4 + 3/64 a step, a third of the rest filtered) */
float3 watered(float3 ground, float2 uv, int layer, float L, int lt, float tpp, float3 view)
{
    if (water.x < 0.5)
        return ground;
    uint st = (wlay[layer >> 6][(layer >> 4) & 3] >> (uint)((layer & 15) * 2)) & 3u;
    if (st == 0u)
        return ground;
    float share = st == 1u ? 1.0 : water_share(uv, layer);
    if (share <= 0.0)
        return ground;
    float3 p = view - mz.xyz;
    float3 w = float3(dot(inv0.xyz, p), dot(inv1.xyz, p) * WATER_HS, dot(inv2.xyz, p));    /* from the eye */
    float3 d = normalize(w);
    float2 sl = water_slope(w.xz + water.yz, water.w, max(tpp, 1e-4) / 64.0);
    float3 n = normalize(float3(-sl.x, 1.0, -sl.y));
    float3 refl = sky_in(reflect(d, n));
    /* its colour: the lake's one (the squares' own textures' averages differ: blocks), else its
     * texture's average (the lake has large flecks) */
    float WL = water_light.y > 0.5 ? water_light.x - 0.5 : L;  /* (one light: L is half a row down, main) */
    float3 tint = lit_fit(water_tint.w > 0.5 ? water_tint.rgb : colours.SampleLevel(trilinear, float3(uv / 64.0, layer), 6.0).rgb, WL, lt);
    float k = min(16.0 * asin(saturate(-dot(d, n))) / max(water_sky.w, 0.1), 11.0);
    float op = 0.25 + k * (3.0 / 64.0), filt = (1.0 - op) / 3.0;
    float3 c = refl * (1.0 - op - filt + tint * filt) + tint * op;
    g_water = smoothstep(0.25, 0.75, share);
    return lerp(ground, c, g_water);
}

/* A blast mark's copy (blasttm.c; gpuland.c tells which layer is one, and the clean texture
 * under it): the game's mark (where the copy differs from the ground: alpha 0 in its colours)
 * only says where the ground burnt, taken coarse (its 16 x 16 level: smooth blobs); the burn is
 * drawn at full resolution over the clean ground, as the effects' burnt patches (scorched):
 * darkened, charred in the middle, a ragged edge and a fine grain.  The noise is on the map
 * (squares: the viewer, params.zw, plus the point from it), so neighbouring squares' burns
 * meet and nothing slides as the viewer moves.  q: the point in its square (texels) */
float3 burnt(float3 c, float2 q, int mark, float tpp, float3 view)
{
    float cov = 1.0 - colours.SampleLevel(trilinear, float3(clamp(q, 2.0, 62.0) / 64.0, mark), 2.0).a;
    float3 p = view - mz.xyz;
    float2 w = float2(dot(inv0.xyz, p), dot(inv2.xyz, p)) + params.zw;
    float n = (vnoise(w * 2.5) - 0.5) * 0.9 + (vnoise(w * 8.0 + 31.0) - 0.5) * 0.45 +
              (vnoise(w * 24.0 + 57.0) - 0.5) * 0.2;
    float k = cov * 1.5 + n;
    float aa = max(tpp / 64.0 * 20.0, 0.02);       /* (the edge about a pixel soft: k changes ~12 a square) */
    float m = smoothstep(0.6 - aa, 0.6 + aa, k) * 0.75 + smoothstep(0.25, 0.75, k) * 0.25;
    if (m <= 0.0)
        return c;
    float core = smoothstep(1.0 - aa, 1.0 + aa * 3.0, k);
    float g = vnoise(w * 60.0) * 0.6 + vnoise(w * 150.0 + 13.0) * 0.4;     /* the char's grain */
    c = lerp(c, c * (0.42 + 0.16 * g), m);
    c = lerp(c, c * (0.04 + 0.07 * g) + float3(0.014, 0.012, 0.01), core);
    /* a faint brown ring at the soot's edge: the ground scorched, not burnt black */
    float ring = smoothstep(0.3, 0.55, k) * (1.0 - smoothstep(0.6, 0.85, k));
    return lerp(c, c * float3(0.8, 0.6, 0.42), ring * 0.6);
}


/* ------------------------------------------------------------ the ground's variety ("Ground
 * variety", gpuland.c): the same texture on square after square showed as a repeating pattern.
 *  - var.y: the colour drifts over the land, slowly (noise tens of squares across): a little
 *    lighter or darker, warmer or cooler, about the same on average.
 *  - var.z: a fine grain close by (a sixteenth of a square and finer), gone with distance.
 *  - var.w: a texture whose content is the same all over (uni, gpuland.c: grass, sand, rock; not
 *    a road, a shore, a pad) shows each square's own turn or mirror of it in the square's middle,
 *    here and there, the edges as the game's so they meet their neighbours.
 * All on the land's place on the map (the view's inverse), so it stays put as the viewer moves. */
float2 map_at(float3 view)
{
    float3 p = view - mz.xyz;
    return float2(dot(inv0.xyz, p), dot(inv2.xyz, p)) + slv.xy;    /* (south, east), squares */
}

float3 variety(float3 c, float2 w, float tpp)
{
    if (var.x < 0.5)
        return c;
    if (var.y > 0.0) {
        float a = vnoise(w / 37.0) * 0.6 + vnoise(w / 11.0 + 41.0) * 0.4 - 0.5;    /* light */
        float b = vnoise(w / 53.0 + 97.0) - 0.5;                                   /* warm / cool */
        c *= 1.0 + a * 0.22 * var.y;
        c *= 1.0 + float3(0.07, 0.0, -0.07) * b * var.y;
    }
    if (var.z > 0.0) {
        float near = 1.0 - smoothstep(0.25, 1.0, tpp);     /* (texels a pixel: close by only) */
        if (near > 0.0) {
            float g = vnoise(w * 16.0) * 0.6 + vnoise(w * 41.0 + 7.0) * 0.4 - 0.5;
            c *= 1.0 + g * 0.16 * var.z * near;
        }
    }
    return saturate(c);
}

/* the square's turned copy: q (0..64, in its square) turned k x 90 degrees and mirrored if m,
 * about the middle; and how much of it shows (0 at the edges and where the noise says none) */
float2 rot_uv(float2 q, int r)
{
    float2 d = q - 32.0;
    if (r & 4)
        d.x = -d.x;
    if (r & 1)
        d = float2(-d.y, d.x);
    if (r & 2)
        d = -d;
    return d + 32.0;
}

float2 rot_d(float2 g, int r)          /* (a gradient turned the same way) */
{
    if (r & 4)
        g.x = -g.x;
    if (r & 1)
        g = float2(-g.y, g.x);
    if (r & 2)
        g = -g;
    return g;
}

bool is_uniform(int layer)
{
    return ((uni[layer >> 7][(layer >> 5) & 3] >> (uint)(layer & 31)) & 1u) != 0;
}

/* the share of the turned copy at q in its square (cell: the square on the map) */
float turn_share(float2 q, float2 cell, int layer)
{
    if (var.x < 0.5 || var.w <= 0.0 || !is_uniform(layer))
        return 0.0;
    float2 e = min(q, 64.0 - q);
    float mid = smoothstep(3.0, 11.0, min(e.x, e.y));
    float n = smoothstep(0.15, 0.45, vnoise((cell * 64.0 + q) / 64.0 * 0.55 + 17.0));
    return mid * n * var.w;
}

/* the square on the map (the far land's quads repeat a texture over several squares, their texels
 * from 0 on each: the square from them alone was the same on every quad); taken at the point's
 * middle of its square (q: the point in it, texels), so it doesn't change near an edge */
float2 map_cell(float3 view, float2 q)
{
    float2 w = map_at(view);            /* (south, east); q: x east, y south */
    return floor(float2(w.y, w.x) - (q - 32.0) / 64.0);    /* (the square's middle, then its corner) */
}

/* a direction in the texture (u right, v down) back to the square's (rot_d's inverse) */
float2 rot_d_inv(float2 g, int r)
{
    if (r & 2)
        g = -g;
    if (r & 1)
        g = float2(g.y, -g.x);
    if (r & 4)
        g.x = -g.x;
    return g;
}

/* the ground pack's relief: its normal map's light against flat ground's, from the sun on the map
 * (rel.xyz: east, up, south); its normal OpenGL's (green up the picture: v down, so south -g).
 * r: the turn the texel was read with (0: none) */
float relief(float4 nm, int r)
{
    float3 n = nm.xyz * 2.0 - 1.0;
    float2 t = rot_d_inv(float2(n.x, -n.y), r);         /* (u, v) in the square: east, south */
    float3 m = normalize(float3(t.x, max(n.z, 0.05), t.y));     /* east, up, south */
    return saturate(dot(m, rel.xyz)) / max(rel.y, 0.15);
}

int square_turn(float2 cell)
{
    return 1 + (int)(hash2(int2(cell) + int2(311, 977)) * 6.999);   /* (1 .. 7: never the same) */
}

/* ... and shifted: a texture that turns tiles with itself (the game lays it side by side), so a
 * shift round it leaves no seam; a feature in its middle (a turn keeps it there) moves too */
float2 square_shift(float2 cell)
{
    return floor(float2(hash2(int2(cell) + int2(57, 1301)), hash2(int2(cell) + int2(733, 89))) * 48.0) + 8.0;
}


/* ------------------------------------------------------------ the rain on the land (gpuland.c,
 * rain.x: while it rains): the ground wet, darker and deeper in colour, a sheen of the grey sky
 * (fog_colour) the flatter it is seen; puddles in patches fixed to the map (the low noise), the sky
 * mirrored more in them, and drops' rings spreading in them, each from a spot at its own moment
 * (rain.z: the time, s).  rain.y: how hard it rains (the game's drops, 0..1+) */

/* ------------------------------------------------------------ the ground's materials: how the
 * land takes the rain and the sun, from their map (gpufar.c ground_materials: each square's by its
 * texture, blended across the squares, so a change is gradual).  x: wet, its colour times this;
 * y: its gloss (the sky's sheen, the sun's glint, wet); z: puddles on it; w: dry, its sun glint */
float4 material_at(float3 view)
{
    if (matp.x < 0.5)
        return float4(0.84, 0.3, 1.0, 0.02);
    float2 w = map_at(view);
    return mtmap.SampleLevel(mtms, float2(w.y, w.x) / 512.0, 0.0);
}

/* the sun's glint on the ground: the half way between the sun and the eye against the ground's up
 * (its fine relief's, when the pack has it: n, map frame south, up, east), sharp and small;
 * where the sun is seen (g_sun), by the material's gloss (dry, or wet by wetk) */
float3 glinted(float3 c, float3 view, float4 m, float wetk, float3 n)
{
    if (sunm.w < 0.5)
        return c;
    float3 d = normalize(float3(dot(inv0.xyz, view), dot(inv1.xyz, view) / 24.0, dot(inv2.xyz, view)));
    float3 h = normalize(sunm.xyz - d);
    float g = lerp(m.w, m.y, wetk);
    float sp = pow(saturate(dot(h, n)), lerp(24.0, 200.0, wetk)) * lerp(1.0, 2.0, wetk);
    float sky = rain.x > 0.5 ? 1.0 - 0.75 * saturate(rain.y) : 1.0;  /* (the rain's overcast dims the sun) */
    return c + float3(1.0, 0.96, 0.88) * sp * g * g_sun * sunm.w * sky * 0.5;
}

float3 rained(float3 c, float3 view, float tpp, float4 m)
{
    if (g_water >= 1.0)
        return c;
    float3 c0 = c;
    if (rain.x < 0.5)
        return glinted(c, view, m, 0.0, float3(0, 1, 0));
    float k = saturate(rain.y);
    float2 w = map_at(view);                        /* (south, east), squares */
    float3 d = normalize(view);
    float flat = saturate(1.0 - abs(d.y) * 1.6);    /* (grazing: view nearly level) */
    float3 sky = fog_colour.rgb * 0.9 + 0.05;
    /* wet: darker, a little deeper in colour */
    float l = dot(c, float3(0.3, 0.55, 0.15));
    c = lerp(c, lerp(float3(l, l, l), c, 1.2) * m.x, k);
    /* puddles where the low noise is lowest */
    float pn = vnoise(w * 0.9 + 211.0) * 0.7 + vnoise(w * 2.7 + 37.0) * 0.3;
    float aa = max(tpp / 64.0 * 6.0, 0.02);
    float pud = smoothstep(0.24 + aa, 0.24 - aa, pn) * k * m.z;
    /* the drops' rings in the puddles, close by (cells of a fifth of a square, each a ring every 1.1 s
     * at its own phase, from a spot in its cell) */
    float ring = 0.0;
    if (pud > 0.0 && tpp < 2.0) {
        float2 g = w * 5.0;
        float2 ci = floor(g);
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++) {
                int2 id = int2(ci) + int2(x, y);
                float ph = frac(rain.z / 1.1 + hash2(id + int2(13, 71)));
                float2 at = float2(id) + float2(hash2(id + int2(5, 9)), hash2(id + int2(91, 3))) * 0.8 + 0.1;
                float r = length(g - at), rr = ph * 0.9;
                ring += smoothstep(0.08, 0.0, abs(r - rr)) * (1.0 - ph) * (1.0 - ph);
            }
        ring *= 1.0 - smoothstep(0.5, 2.0, tpp);
    }
    /* the sheen: the sky a little, the flatter seen the more; a puddle: dark water, the sky in it
     * by the angle (Fresnel), its rings catching the light */
    c = lerp(c, sky, (0.08 + 0.3 * m.y) * flat * k);
    float3 water = lerp(c * 0.5, sky * 0.85, 0.15 + 0.6 * flat * flat);
    c = lerp(c, water, pud);
    c += sky * saturate(ring) * 0.3 * pud;
    c = glinted(c, view, m, saturate(k * (0.6 + 0.4 * pud)), float3(0, 1, 0));
    return lerp(saturate(c), c0, g_water);
}


/* ------------------------------------------------------------ "Daylight" (gpuland.c; dayp.x its parts:
 * 1 the sky's fill, 2 the valleys, 4 the distance's blue, 8 the grade), in the sun, not in the rain:
 *  - the sky's fill: in the shade (the hills' or the slope's away from the sun) the light is the
 *    sky's, cooler: the colour tinted toward the planet's haze pushed to blue;
 *  - the valleys: the sky seen from the land (baked with the sun's light, gpufar.c) darkens a
 *    little where the land around rises;
 *  - the distance's blue: the land fades toward the sky's blue with distance before the fog;
 *  - the grade: a little more contrast and colour. */

float3 sky_tint()
{
    float3 f = fog_colour.rgb;
    float l = max(dot(f, float3(0.3, 0.55, 0.15)), 0.05);
    return normalize(lerp(float3(0.78, 0.9, 1.25), f / l, 0.3)) * 1.732;
}

float3 daylit(float3 c0, float3 view)
{
    uint b = (uint)round(dayp.x);
    float3 c = c0;
    if (b == 0u || sunm.w <= 0.0 || g_water >= 1.0)
        return c;
    if (b & 2u)
        c *= lerp(1.0, saturate(g_occ * 1.2), 0.7);
    if (b & 1u) {                       /* (the shade a little cool, the sun a little warm: the two apart) */
        float shade = saturate(max(1.0 - g_sun, 1.0 - g_lam * 2.2));
        c *= lerp(float3(1.04, 1.0, 0.94), sky_tint(), shade * 0.14);
    }
    if (b & 4u) {
        float3 p = view - mz.xyz;
        float d = length(float2(dot(inv0.xyz, p), dot(inv2.xyz, p)));
        float a = (1.0 - exp(-d / 110.0)) * 0.2;
        float3 blue = lerp(fog_colour.rgb, sky_tint() * max(dot(fog_colour.rgb, float3(0.3, 0.55, 0.15)), 0.3) * 0.85, 0.5);
        c = lerp(c, blue, a);
    }
    if (b & 8u) {
        float l = dot(c, float3(0.3, 0.55, 0.15));
        c = lerp(float3(l, l, l), c, 1.18);
        c = (c - 0.42) * 1.1 + 0.42;
    }
    return lerp(saturate(c), c0, g_water);
}

float4 main(PSInput i) : SV_Target0
{
    g_px = i.pos.xy * sglow_px.xy;
    int layer = (int)round(i.sel.x);
    int lt = (int)round(i.sel.y);
    /* the game's row is the light's whole part: half a row down makes the mix centred on it */
    float L = i.shade - 0.5;
    if (slp.x > 0.5) {                  /* the sun's light, smooth: the light row from the slope at this point */
        float3 pv = i.view - mz.xyz;
        float2 se = float2(dot(inv0.xyz, pv), dot(inv2.xyz, pv)) + slv.xy;
        float4 sl = slmap.SampleLevel(slms, float2(se.y, se.x) / 512.0, 0.0);
        g_sun = sl.y;
        g_lam = sl.x;
        g_occ = sl.z;
        L = slp.y + slp.z * sl.x;
    }
    /* texels per pixel (before any branch: the derivatives need every pixel of the quad) */
    float2 dx = ddx(i.uv), dy = ddy(i.uv);
    float tpp = sqrt(length(dx) * length(dy));      /* (a low angle stretches one way only) */
    float2 fw = max(abs(dx) + abs(dy), 1e-4);
    if (layer < 0)
        return float4(fogged(lit_by_fx(scorched(lit_colour(-1 - layer, L, lt), i.view), i.view), i.view), 1.0);
    /* hdmap: the ground pack's layer + 1 (0: none); a blast mark's copy: -(1 + the clean
     * texture's layer + 256 x (its pack layer + 1)), drawn as that texture, burnt (burnt) */
    float hv = hdmap[layer >> 2][layer & 3];
    int mark = -1, hl = (int)round(hv) - 1;
    if (hv < -0.5) {
        int v = (int)round(-hv) - 1;
        mark = layer;
        layer = v & 255;
        hl = (v >> 8) - 1;
    }
    float2 sq = i.uv - floor(i.uv / 64.0) * 64.0;
    if (hl >= 0) {                      /* the ground pack's: full colour, lit by the row's fit */
        /* the point in its square (texels), kept off the square's edges by half a texel of the
         * level read, so the filter never reaches round to the texture's far side */
        float2 base = floor(i.uv / 64.0) * 64.0;
        float2 q = i.uv - base;
        float3 c = hd.SampleGrad(hds, float3(clamp(q, 0.125, 63.875) / 64.0, hl), dx / 64.0, dy / 64.0).rgb;
        float2 mcell = map_cell(i.view, q);
        float ts = 0.0;                 /* (no turned copy on the pack's pictures: their seams and panels
                                         * can't be told from the game's texture, and a shift moved them
                                         * into the square's middle) */
        float rl = rel.w > 0.0 ? relief(hdn.SampleGrad(hdns, float3(clamp(q, 0.125, 63.875) / 64.0, hl), dx / 64.0, dy / 64.0), 0) : 1.0;
        if (ts > 0.0) {                 /* (the square's turned copy in its middle) */
            int r = square_turn(mcell);
            float3 tq = float3((rot_uv(q, r) + square_shift(mcell)) / 64.0, hl);
            float3 t = hd.SampleGrad(hds, tq, rot_d(dx, r) / 64.0, rot_d(dy, r) / 64.0).rgb;
            c = lerp(c, t, ts);
            if (rel.w > 0.0)
                rl = lerp(rl, relief(hdn.SampleGrad(hdns, tq, rot_d(dx, r) / 64.0, rot_d(dy, r) / 64.0), r), ts);
        }
        if (rel.w > 0.0)                /* (where the sun is seen; the shade's light comes from all round) */
            c *= lerp(1.0, clamp(rl, 0.45, 1.6), rel.w * g_sun);
        /* near the square's edge the pack's colours at large scale put back to the game's
         * texture's (whose edges meet their neighbours'), its detail kept: no seam between squares */
        float2 e = min(q, 64.0 - q);
        float near_edge = 1.0 - smoothstep(0.0, 4.0, min(e.x, e.y));
        if (near_edge > 0.0) {
            float lh = max(2.0, log2(max(tpp, 1e-4) * 4.0));   /* the pack's level of 64 x 64 or coarser */
            float lo = lh - 2.0;                                /* ... the game texture's at that scale */
            float hh = 32.0 / exp2(8.0 - floor(lh)), ho = 32.0 / exp2(6.0 - floor(lo));
            float3 hd_low = hd.SampleLevel(hds, float3(clamp(q, hh, 64.0 - hh) / 64.0, hl), lh).rgb;
            float3 og_low = colours.SampleLevel(trilinear, float3(clamp(q, ho, 64.0 - ho) / 64.0, layer), lo).rgb;
            c = saturate(c + (og_low - hd_low) * near_edge);
        }
        c = variety(c, map_at(i.view), tpp);
        if (mark >= 0)
            c = burnt(c, sq, mark, tpp, i.view);
        c = daylit(rained(watered(lit_fit(c, L, lt), i.uv, layer, L, lt, tpp, i.view), i.view, tpp, material_at(i.view)), i.view);
        return float4(fogged(lit_by_fx(scorched(c, i.view), i.view), i.view), 1.0);
    }
    if (params.x < 0.5) {
        float3 c0 = lit_colour(colour_at(int2(floor(i.uv)), layer), L, lt);
        if (mark >= 0)
            c0 = burnt(c0, sq, mark, tpp, i.view);
        return float4(fogged(lit_by_fx(scorched(watered(c0, i.uv, layer, L, lt, tpp, i.view), i.view), i.view), i.view), 1.0);
    }

    float3 nearc = 0, farc = 0;
    float far_k = saturate(log2(max(tpp, 1e-4)) + 0.5);     /* 0 up to 0.7 texels a pixel, 1 from 1.4 */
    if (far_k < 1.0) {
        /* crisp: the four texels around the point, the mix's step squeezed into one pixel */
        float2 p = i.uv - 0.5;
        int2 t = int2(floor(p));
        float2 f = saturate((p - floor(p) - 0.5) / fw + 0.5);
        float3 c00 = lit_colour(colour_at(t, layer), L, lt);
        float3 c10 = lit_colour(colour_at(t + int2(1, 0), layer), L, lt);
        float3 c01 = lit_colour(colour_at(t + int2(0, 1), layer), L, lt);
        float3 c11 = lit_colour(colour_at(t + int2(1, 1), layer), L, lt);
        nearc = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
    }
    if (far_k > 0.0)
        farc = lit_fit(colours.SampleGrad(trilinear, float3(i.uv / 64.0, layer), dx / 64.0, dy / 64.0).rgb, L, lt);
    float3 c = lerp(nearc, farc, far_k);
    {                                   /* the square's turned copy in its middle (crisp or filtered as above) */
        float2 cell = floor(i.uv / 64.0), mcell = map_cell(i.view, sq);
        float ts = turn_share(sq, mcell, layer);
        if (ts > 0.0) {
            int r = square_turn(mcell);
            float2 rq = rot_uv(sq, r) + square_shift(mcell), ruv = cell * 64.0 + rq;
            float3 tn = 0, tf = 0;
            if (far_k < 1.0) {
                float2 p = ruv - 0.5;
                int2 t = int2(floor(p));
                float2 f = saturate((p - floor(p) - 0.5) / max(abs(rot_d(dx, r)) + abs(rot_d(dy, r)), 1e-4) + 0.5);
                tn = lerp(lerp(lit_colour(colour_at(t, layer), L, lt), lit_colour(colour_at(t + int2(1, 0), layer), L, lt), f.x),
                          lerp(lit_colour(colour_at(t + int2(0, 1), layer), L, lt), lit_colour(colour_at(t + int2(1, 1), layer), L, lt),
                               f.x), f.y);
            }
            if (far_k > 0.0)
                tf = lit_fit(colours.SampleGrad(trilinear, float3(ruv / 64.0, layer), rot_d(dx, r) / 64.0, rot_d(dy, r) / 64.0).rgb,
                             L, lt);
            c = lerp(c, lerp(tn, tf, far_k), ts);
        }
    }
    c = variety(c, map_at(i.view), tpp);
    if (mark >= 0)
        c = burnt(c, sq, mark, tpp, i.view);
    c = daylit(rained(watered(c, i.uv, layer, L, lt, tpp, i.view), i.view, tpp, material_at(i.view)), i.view);
    return float4(fogged(lit_by_fx(scorched(c, i.view), i.view), i.view), 1.0);
}
