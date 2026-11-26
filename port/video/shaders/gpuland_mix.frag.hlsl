/* gpuland_mix.frag.hlsl -- GPU rendering (port/video/gpuland.c) put into the view's picture: a
 * custom render state of SDL's GPU renderer for drawing the picture's texture (platform.c).
 * The display gives the 3D's pixels alpha 254, those that show the ground 253 and those of an object
 * the card drew 252, their colours kept.  On those the card's ground or objects are taken where the
 * card drew any (alpha 1), the picture's own colour where it drew none (a silhouette the two draw a
 * little differently).
 * 3 less (251, 250, 249) where an effects pack's picture shows over the pixel: the card's effects
 * layer (the pictures in their own colours and alpha, premultiplied) is laid over it.
 * A 3D pixel of the water that mirrors the land (refl: the marks of rndsky.c, gpuland.h
 * port_gl_refl) gets the detail of the card's ground at the pixel it mirrors: the game mirrored its
 * own plain colour there, so the difference between the card's ground and that colour, through
 * the water's tint and fog (the mark's gain, rsky per channel), is added.
 * Alpha 248: a pixel of "True colour"'s clouds the card colours itself (truecol.c PORT_TC_GPU, its
 * colour the game's for when it can't): its row's values (sky_rows: rndsky.c tc_sky_rowinfo, as
 * gpuland.h port_gl_sky has them) give the softened clouds' texel under it (bilinear, sky_soft
 * rgb) and the finer layer's (a, nearest), mixed toward the haze; then the sun's glow (truecol.c
 * glow_at, glow_px) and the colour settings (platform.c tc_px).
 * With the water on the card (wat[0].w; gpuland.h port_gl_water_gpu) the marks are the water's
 * pixels instead: the card works the water out whole there (water(): the view ray down to the
 * water's plane, the waves' slope there (the ground's water_slope), the sky the mirrored ray
 * meets (sky_at, as the ground's sky_in) or the land at the marked pixel (moved by the waves'
 * sideways slope), covered by the water's own colour (the picture's: the game's plain colour of
 * the water there) more the steeper it is seen, then the fog by the distance on the map).
 * Over every 3D pixel (not the HUD's) the card's weather is laid (premultiplied).  The 3D's
 * pixels then get the 3D's alpha (map.w: 254 for the anti-aliasing's mark, or 1); the others are
 * the picture as SDL would draw them.  The picture is drawn 1:1 or with nearest texels, so the
 * marks come through exactly.  Layout as common.hlsli: SDL's texture in space 2 slot 0, the extra
 * samplers (the ground, the weather, the objects, the effects, the water's marks, the clouds' rows
 * and texture) slots 1 to 7, the uniforms in
 * space 3. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(combinedImageSampler) VK(binding(0, 2))
Texture2D u_texture : register(t0, space2);
VK(combinedImageSampler) VK(binding(0, 2))
SamplerState u_sampler : register(s0, space2);
VK(combinedImageSampler) VK(binding(1, 2))
Texture2D ground : register(t1, space2);
VK(combinedImageSampler) VK(binding(1, 2))
SamplerState ground_sampler : register(s1, space2);
VK(combinedImageSampler) VK(binding(2, 2))
Texture2D weather : register(t2, space2);
VK(combinedImageSampler) VK(binding(2, 2))
SamplerState weather_sampler : register(s2, space2);
VK(combinedImageSampler) VK(binding(3, 2))
Texture2D objects : register(t3, space2);
VK(combinedImageSampler) VK(binding(3, 2))
SamplerState objects_sampler : register(s3, space2);
VK(combinedImageSampler) VK(binding(4, 2))
Texture2D effects : register(t4, space2);
VK(combinedImageSampler) VK(binding(4, 2))
SamplerState effects_sampler : register(s4, space2);
VK(combinedImageSampler) VK(binding(5, 2))
Texture2D refl : register(t5, space2);
VK(combinedImageSampler) VK(binding(5, 2))
SamplerState refl_sampler : register(s5, space2);
VK(combinedImageSampler) VK(binding(6, 2))
Texture2D sky_rows : register(t6, space2);
VK(combinedImageSampler) VK(binding(6, 2))
SamplerState sky_rows_sampler : register(s6, space2);
VK(combinedImageSampler) VK(binding(7, 2))
Texture2D sky_soft : register(t7, space2);
VK(combinedImageSampler) VK(binding(7, 2))
SamplerState sky_soft_sampler : register(s7, space2);
VK(combinedImageSampler) VK(binding(8, 2))
Texture2DArray skytex : register(t8, space2);
VK(combinedImageSampler) VK(binding(8, 2))
SamplerState skys : register(s8, space2);
VK(combinedImageSampler) VK(binding(9, 2))
Texture2D shallows : register(t9, space2);
VK(combinedImageSampler) VK(binding(9, 2))
SamplerState shallows_sampler : register(s9, space2);
VK(combinedImageSampler) VK(binding(10, 2))
Texture2D<int4> wgrid : register(t10, space2);
VK(combinedImageSampler) VK(binding(10, 2))
SamplerState wgrid_sampler : register(s10, space2);

VK(binding(0, 3))
cbuffer Map : register(b0, space3) {
    float4 map;     /* the card's texel: (u * map.x, v * map.y + map.z); map.w the 3D's alpha */
    float4 rfl;     /* the water's marks: the canvas (x, y), its rows marked (z .. w - 1) */
    float4 rsky;    /* ... the tint's gain per channel at gain 1 */
    float4 sky;     /* the clouds: x on, (y, z) the canvas */
    float4 glow[4]; /* the glow (truecol.c): on, the camera's half_w, half_h, zx; zy, the sun's angles a, b,
                     * the horizon's; how low the sun is, the light's r, g, b (0..1); its strength, the fog */
    float4 lut[65]; /* the colour settings: 256 per channel, then the colour's strength */
    float4 wat[15]; /* the water on the card: the view ray's middle (w: on), per pixel across, down
                     * (the map's x, y, the height); half_w, half_h, zx, zy; the eye above the water,
                     * the viewer south, east (mod 256), the time; the sky: its layer's height (the
                     * view's units), its texel under the eye (south, east), the view's half-angle
                     * down; the plain sky's colour, clouds; its distance steps (11); the fog's start,
                     * end, on, the ripples; the fog's colour; the water's colour (the game's
                     * plain colour of the nearest water: the reflection tables come out in it);
                     * the shallows (on), the viewer on the map (x, y squares), the rings; High's
                     * traced places (on), their step across, down, the fade's rows */
    float4 wring[64];   /* the rings (rndsky.c wr_rings): the middle (the map's x, y), radius,
                         * strength; wavelength, a splash's (1), its start's strength, its age */
    float4 shimn;       /* the shimmering discs (gpuland.h port_gl_shimmer): how many, the canvas (w, h) */
    float4 shim[32];    /* ... each: its middle and half sizes (canvas pixels); the offset its pixels
                         * are shown from */
};

#define WATER_HS (1.0 / 24.0)           /* the view's height unit in squares */

float grade1(float v);

float hash2(int2 i)
{
    uint n = uint(i.x) * 1973u + uint(i.y) * 9277u + 0x68e31da4u;
    n = (n << 13u) ^ n;
    n = n * (n * n * 15731u + 789221u) + 1376312589u;
    return float(n & 0x7fffffffu) / float(0x7fffffff);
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
 * of px squares, as gpuland.frag.hlsl's: smooth noise of cells a square down to a sixteenth, each
 * twice over drifting two ways, the ones finer than a few pixels left out (not a few sines: those
 * lined up into stripes and rings across the lake) */
float2 water_slope(float2 a, float t, float px)
{
    static const float3 O[5] = {        /* cells a square, steepness, drift (squares a second) */
        float3(1, 0.060, 0.40), float3(2, 0.080, 0.30), float3(4, 0.065, 0.22), float3(8, 0.050, 0.15),
        float3(16, 0.035, 0.10) };
    float2 s = 0;
    for (int k = 0; k < 5; k++) {
        float f = O[k].x;
        float fade = saturate(1.0 / f / (px * 3.0) - 1.0);
        if (fade <= 0.0)
            break;
        int n = (int)(256.0 * f);
        float2 d0 = float2(0.8, 0.6) * (O[k].z * t), d1 = float2(-0.5, 0.87) * (O[k].z * t);
        float2 g = noise_slope((a + d0) * f, n) + noise_slope((a + d1) * f + 17.0, n);
        s += g * (0.5 * O[k].y * fade);
    }
    return s;
}

/* the sky ray r (south, up, east) meets, as gpuland.frag.hlsl's sky_in, its detail by the ray's
 * footprint there (fp: a pixel's angle, radians) */
float3 sky_at(float3 r, float fp)
{
    if (wat[6].w < 0.5)
        return wat[6].rgb;
    if (r.y <= 1e-4)
        return skytex.SampleLevel(skys, float3(0, 0, 11), 8.0).rgb;
    float2 hit = r.xz * (wat[5].x * WATER_HS / r.y);
    float2 q = (wat[5].yz + hit) / 256.0;
    float d = length(hit), row = 0.0;
    if (d >= wat[7].x) {
        int k = 1;
        while (k < 11 && d >= wat[7 + (k >> 2)][k & 3])
            k++;
        if (k < 11) {
            float a = wat[7 + ((k - 1) >> 2)][(k - 1) & 3], b = wat[7 + (k >> 2)][k & 3];
            row = (k - 1) + saturate((d - a) / max(b - a, 1e-3));
        } else
            row = 11.0;
    }
    /* the texels (squares) a pixel up there: its angle times the reflected ray's length to the
     * layer, wider seen at a low angle */
    float lod = log2(max(fp * length(float2(d, wat[5].x * WATER_HS)) / max(r.y, 0.05), 1e-3));
    float r0 = floor(row);
    float3 c0 = skytex.SampleLevel(skys, float3(q, r0), clamp(lod, 0.0, 8.0)).rgb;
    float3 c1 = skytex.SampleLevel(skys, float3(q, min(r0 + 1.0, 11.0)), clamp(lod, 0.0, 8.0)).rgb;
    return lerp(c0, c1, row - r0);
}

/* High's traced places (wgrid, rndsky.c wt_row): the pixel of the land pixel p's water mirrors (x
 * < 0 the sky); bad: not traced (its water point under the land) */
static const int WT_NONE = -32768, WT_BAD = -32767;
int2 wt_corner(int gx, int gy)
{
    return wgrid.Load(int3(gx, gy, 0)).xy;
}

int2 traced(int2 p, out bool bad)
{
    int stx = (int)wat[14].y, sty = (int)wat[14].z;
    int gx = p.x / stx, fx = p.x - gx * stx, gy = p.y / sty, fy = p.y - gy * sty, k;
    int2 c[4] = { wt_corner(gx, gy), wt_corner(gx + 1, gy), wt_corner(gx, gy + 1), wt_corner(gx + 1, gy + 1) };
    float vx, vy;
    bad = false;
    if (c[0].y > WT_BAD && c[1].y > WT_BAD && c[2].y > WT_BAD && c[3].y > WT_BAD) {
        float u = (float)fx / stx, v = (float)fy / sty;
        float2 a = lerp(float2(c[0]), float2(c[2]), v), b = lerp(float2(c[1]), float2(c[3]), v);
        float2 q = lerp(a, b, u);       /* (1/4 pixels) */
        return int2(floor(q / 4.0));
    }
    /* the nearest traced corner; land: from each corner that met land, moved as a mirror moves it */
    int ix = fx * 2 >= stx ? 1 : 0, iy = fy * 2 >= sty ? 1 : 0, first = WT_BAD;
    for (k = 0; k < 4; k++) {
        int j = (ix ^ (k & 1)) + 2 * (iy ^ (k >> 1));
        if (c[j].y != WT_BAD) {
            first = c[j].y;
            break;
        }
    }
    if (first == WT_BAD) {
        bad = true;
        return int2(-1, 0);
    }
    if (first == WT_NONE)
        return int2(-1, 0);
    float sx = 0, sy = 0, sw = 0;
    for (k = 0; k < 4; k++) {
        if (c[k].y <= WT_BAD)
            continue;
        int cx = gx + (k & 1), cy = gy + (k >> 1);
        float wg = ((k & 1) ? fx + 1 : stx - fx) * ((k >> 1) ? fy + 1 : sty - fy);
        sx += wg * (c[k].x + 4 * (p.x - cx * stx));
        sy += wg * (c[k].y - 4 * (p.y - cy * sty));
        sw += wg;
    }
    return int2(floor(float2(sx, sy) / sw / 4.0));
}

/* the water at canvas pixel p (tint: the game's colour there, when it has no ray); land: the pixel
 * src it mirrors (the canvas's; x < 0 none); the card's texel of the canvas's (as map: uv) */
float3 water(float2 p, float3 tint, float2 src, float2 cuv, float4 mp)
{
    float u = (p.x - wat[3].x) / wat[3].z, v = (p.y - wat[3].y) / wat[3].w;
    float3 dm = wat[0].xyz + u * wat[1].xyz + v * wat[2].xyz;  /* the map's x, y, the height */
    if (dm.z > -1e-6)
        return tint;
    float t = wat[4].x / -dm.z;
    float3 d = normalize(float3(dm.y, dm.z, dm.x));     /* south, up, east */
    float dist = t * length(dm.xy);
    float fp = t * length(dm) / wat[3].z / max(-d.y, 0.05);   /* squares a pixel there */
    float2 sl = wat[10].w > 0.5 ? water_slope(float2(t * dm.y, t * dm.x) + wat[4].yz, wat[4].w, fp) : float2(0, 0);
    float2 at = wat[13].yz + t * dm.xy;     /* the water point (the map's x, y) */
    float lat = t * length(dm) / wat[3].z;  /* squares a pixel across */
    float ga = 0, fo = 0;
    for (int i = 0; i < (int)wat[13].w; i++) {  /* the rings (rndsky.c wr_ring_tilt) */
        float4 a = wring[2 * i], b = wring[2 * i + 1];
        float2 v = at - a.xy;
        float dr = length(v), u = (dr - a.z) / (b.x * 0.6);
        if (b.y > 0.5) {                /* a splash's foam: a white disc growing for 0.6 s */
            float age = a.z / 1.0, rf = (0.12 + age * 0.45) * (b.z > 0.07 ? 1.0 : 0.6);
            if (age < 0.6 && dr < rf)
                fo += 14.0 * (1.0 - age / 0.6) * sqrt(1.0 - dr / rf);
        }
        if (abs(u) > 2.5 || dr < 1e-3)
            continue;
        /* a short wave train, faded out from 6 to 3 pixels a wavelength */
        float e = a.w * saturate((b.x / max(lat, 1e-4) - 3.0) / 3.0) * exp(-u * u) * sin(u * 0.6 * 6.2831853);
        sl += e * float2(v.y, v.x) / dr;
        ga += e;
    }
    float3 n = normalize(float3(-sl.x, 1.0, -sl.y));
    float3 refl = sky_at(reflect(d, n), 1.0 / wat[3].z);
    if (src.x >= 0) {                   /* the land, moved as the waves turn the ray sideways */
        float3 side = normalize(float3(wat[1].y, 0, wat[1].x));
        float2 s = src + float2(2.0 * dot(float2(sl.x, sl.y), side.xz) * wat[3].z, 0);
        float4 g = ground.SampleLevel(ground_sampler, (s + 0.5) * cuv, 0);
        float2 su = (s + 0.5) * cuv;    /* (the picture's texel: its sky's colour is the card's) */
        float4 o = u_texture.SampleLevel(u_sampler, float2(su.x / mp.x, (su.y - mp.z) / mp.y), 0);
        float oa = o.a * 255.0;
        if (g.a > 0.5 && abs(oa - 253.0) < 0.5)
            refl = g.rgb;
        else if (oa > 248.5 && oa < 254.5)  /* (the 3D's own pixels: not the HUD over it) */
            refl = o.rgb;
    }
    /* the game's tint (rndsky.c water_full_tables): step k of the angle, the mirrored light
     * through (1 - op) of it, a third of that filtered by the colour, and op of the colour; the
     * colour the water's own (the game's tables come out in the water's colours) */
    float k = min(16.0 * asin(saturate(-dot(d, n))) / max(wat[5].w, 0.1), 15.0);
    float op = 0.25 + k * (3.0 / 64.0);
    float3 sc = wat[12].rgb;
    float3 c = refl * ((1.0 - op) * (2.0 / 3.0 + sc / 3.0)) + sc * op;
    if (wat[10].z > 0.5) {
        float f = saturate((dist - wat[10].x) / max(wat[10].y - wat[10].x, 1e-3));
        c = lerp(c, wat[11].rgb, f * f * (2.0 - f));
    }
    /* the rings' light and dark bands (WR_RBAND: 1/16 colour steps a unit of slope, the steps about
     * 4% of the light), a splash's foam the water's white */
    c *= 1.0 + clamp(ga * (1000.0 / 16.0 * 0.04), -0.1, 0.1);
    c = lerp(c, float3(grade1(225.0), grade1(238.0), grade1(246.0)), saturate(fo / 16.0));
    if (wat[13].x > 0.5) {              /* the shallows (rndsky.c ws_part, after the fog as there) */
        float fade = saturate(1.5 - lat);
        if (fade > 0 && all(at >= 0) && all(at < 512)) {
            float dd = shallows.SampleLevel(shallows_sampler, (at + 0.5) / 513.0, 0).r * 255.0;   /* 1/32 squares */
            float a = shallows.Load(int3(int2(at + 0.5), 0)).g;
            float e = length(float3(t * dm.xy, wat[4].x));
            float bw = e <= 12.0 ? 32.0 : e >= 64.0 ? 96.0 : 32.0 + (e - 12.0) * (64.0 / 52.0);
            if (dd < bw) {
                float k = (bw - dd) / bw * 6.0 * fade * a;
                float3 lb = float3(grade1(170.0), grade1(212.0), grade1(232.0));
                c = lerp(c, lb, saturate(0.13 * k));
            }
        }
    }
    return c;
}

float grade1(float v)                   /* a channel (0..255) through the colour settings */
{
    int i = clamp((int)v, 0, 255);
    return lut[i >> 2][i & 3];
}

/* the clouds' colour at canvas pixel (x, y), 0..255 */
float3 clouds(int x, int y, float3 fall)
{
    float4 r0 = sky_rows.Load(int3(0, y, 0)), r1 = sky_rows.Load(int3(1, y, 0)), r2 = sky_rows.Load(int3(2, y, 0));
    float u, v, f, l, g = 0;
    float3 t, col;
    if (r2.y < 0.5)
        return fall;
    u = r0.x + r0.z * x;
    v = r0.y + r0.w * x;
    t = sky_soft.SampleLevel(sky_soft_sampler, float2(u, v) / 256.0, 0).rgb * 255.0;
    f = sky_soft.Load(int3((int)floor(3.0 * (u - 0.5) + 90.0) & 255, (int)floor(3.0 * (v - 0.5) + 55.0) & 255, 0)).a *
        255.0 - 128.0;
    col = clamp(t * (1.0 - r1.x) + r1.yzw + f * r2.x, 0.0, 255.0);
    if (glow[0].x > 0.5) {
        float ax = atan((x + 0.5 - glow[0].y) * 65536.0 / glow[0].w);
        float ay = atan((y + 0.5 - glow[0].z) * 65536.0 / glow[1].x);
        float dx = ax - glow[1].y, dy = ay - glow[1].z, low = glow[2].x * glow[2].x, d2, s1, s2, az, el, hz, k;
        if (dx > 3.14159265)
            dx -= 6.2831853;
        if (dx < -3.14159265)
            dx += 6.2831853;
        d2 = dx * dx + dy * dy;
        s1 = 0.045 + 0.03 * low;
        s2 = 0.20 + 0.15 * low;
        if (d2 < 0.64)
            g = 0.45 * exp(-d2 / (2 * s1 * s1)) + (0.22 + 0.12 * low) * exp(-d2 / (2 * s2 * s2));
        az = glow[2].x * 0.42 * exp(-dx * dx / (2 * 0.55 * 0.55));
        el = glow[1].w - ay;
        hz = el <= 0 ? 1.0 : exp(-el * el / (2 * 0.10 * 0.10));
        if (glow[3].y > 0.5)
            g += az * hz;
        else {
            k = el <= 0 ? 0.0 : el < 0.02 ? el / 0.02 : 1.0;
            g = g * k + az * hz * k;
        }
        g = min(g * glow[3].x, 0.85);
        l = floor(g * 256.0) / 256.0;
        if (l > 0) {                    /* lighter by the light, and toward its colour by half as much */
            float3 lc = glow[2].yzw * 255.0;
            col += (255.0 - col) * l * glow[2].yzw;
            col = floor(col);
            col = col + (lc - col) * (floor(l * 128.0) / 256.0);
        }
    }
    return col;
}

struct PSInput {
    VK(location(0)) float4 v_color : TEXCOORD0;
    VK(location(1)) float2 v_uv : TEXCOORD1;
};

float4 shade(float2 v_uv, float4 v_color);

/* the 3D's pixels (not the HUD's) inside a shimmering disc are shown from its offset, as the game
 * moves the canvas's (rndsky.c s3d_shimmer), here with the card's ground, objects and effects */
float4 main(PSInput i) : SV_Target
{
    float2 v = i.v_uv;
    if (shimn.x > 0.5) {
        float2 p = float2(v.x * map.x, v.y * map.y + map.z) * shimn.yz;
        for (int k = 0; k < 16 && k < (int)shimn.x; k++) {
            float2 q = (p - shim[2 * k].xy) / shim[2 * k].zw;
            if (dot(q, q) <= 1.0) {
                float2 s = (p + shim[2 * k + 1].xy) / shimn.yz;
                float2 sv = float2(s.x / map.x, (s.y - map.z) / map.y);
                float ad = u_texture.Sample(u_sampler, v).a * 255.0, as = u_texture.Sample(u_sampler, sv).a * 255.0;
                if (ad > 247.5 && ad < 254.5 && as > 247.5 && as < 254.5)
                    v = sv;
                break;
            }
        }
    }
    return shade(v, i.v_color);
}

float4 shade(float2 v_uv, float4 v_color)
{
    PSInput i;
    i.v_uv = v_uv;
    i.v_color = v_color;
    float4 c = u_texture.Sample(u_sampler, i.v_uv);
    float a = c.a * 255.0;
    if (abs(a - 248.0) < 0.5) {         /* the clouds (the game's colour when the card has none) */
        float2 uv = float2(i.v_uv.x * map.x, i.v_uv.y * map.y + map.z);
        int2 p = int2(uv * sky.yz);
        float3 col = sky.x > 0.5 ? clouds(p.x, p.y, float3(-1, -1, -1)) : float3(-1, -1, -1);
        if (col.x >= 0) {
            float l;
            col = float3(grade1(col.r), grade1(col.g), grade1(col.b));
            l = dot(col, float3(77.0, 150.0, 29.0) / 256.0);
            c.rgb = saturate(l + (col - l) * lut[64].x);
        }
        {                               /* the land rounded (gpufar.c, gpuland.c): the card's land where it
                                         * rises above the game's outline, over the sky */
            float4 g = ground.Sample(ground_sampler, uv);
            if (g.a > 0.5)
                c.rgb = g.rgb;
        }
        float4 w = weather.Sample(weather_sampler, uv);
        c.rgb = c.rgb * (1.0 - w.a) + w.rgb;
        c.a = map.w;
    } else if (a > 248.5 && a < 254.5) {
        float2 uv = float2(i.v_uv.x * map.x, i.v_uv.y * map.y + map.z);
        int d = 254 - (int)round(a);    /* 0 the 3D, 1 the ground, 2 an object; 3 more: an effect over it */
        int k = d >= 3 ? d - 3 : d;
        bool wet = false;
        if (wat[0].w > 0.5 && rfl.w > rfl.z) {     /* the water on the card */
            int2 p = int2(uv * rfl.xy);
            if (p.y >= (int)rfl.z && p.y < (int)rfl.w && p.x >= 0 && p.x < (int)rfl.x) {
                uint4 b = (uint4)round(refl.Load(int3(p, 0)) * 255.0);
                uint m = b.r | b.g << 8 | b.b << 16 | b.a << 24;
                if (m & 0x80000000u) {
                    float2 src = (m & 1u) ? float2((m >> 19) & 0xFFFu, (m >> 8) & 0x7FFu) : float2(-1, -1);
                    bool bad = false;
                    if (wat[14].x > 0.5) {      /* High: the traced land, as water_rows takes it */
                        static const int bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
                        int2 t = traced(p, bad);
                        int fade = (int)wat[14].w, by = bayer[(p.y & 3) * 4 + ((p.x + 1) & 3)];
                        src = float2(-1, -1);
                        if (!bad && t.x >= 0 && t.x < (int)rfl.x && t.y < p.y &&
                            (t.y >= fade || (t.y >= 0 && t.y * 16 > by * fade))) {
                            /* the land when the pixel it mirrors is not the water's */
                            uint4 sb = (uint4)round(refl.Load(int3(t, 0)) * 255.0);
                            if (!((sb.a >> 7) & 1u) || t.y < (int)rfl.z)
                                src = float2(t);
                        }
                    }
                    if (!bad) {
                        c.rgb = water(float2(p) + 0.5, c.rgb, src, 1.0 / rfl.xy, map);
                        wet = true;
                    }
                }
            }
        }
        if (wet) {
        } else if (k == 2) {
            float4 g = objects.Sample(objects_sampler, uv);
            if (g.a > 0.5)
                c.rgb = g.rgb;
        } else if (k == 1) {
            float4 g = ground.Sample(ground_sampler, uv);
            if (g.a > 0.5)
                c.rgb = g.rgb;
            else {                      /* the land rounded dips below the game's outline here, or a
                                         * hairline between two pieces: the nearest land or sky above */
                for (int up = 1; up <= 16 && sky.z > 0.5; up++) {
                    float2 su = i.v_uv - float2(0, up * (1.0 / sky.z) / map.y);
                    float4 o = u_texture.Sample(u_sampler, su);
                    float2 gu = float2(su.x * map.x, su.y * map.y + map.z);
                    float4 g2 = ground.Sample(ground_sampler, gu);
                    if (g2.a > 0.5) {           /* (a crack between two pieces: the land beside it) */
                        c.rgb = g2.rgb;
                        break;
                    }
                    if (abs(o.a * 255.0 - 248.0) < 0.5) {
                        float2 uv2 = float2(su.x * map.x, su.y * map.y + map.z);
                        int2 p2 = int2(uv2 * sky.yz);
                        float3 col = sky.x > 0.5 ? clouds(p2.x, p2.y, float3(-1, -1, -1)) : float3(-1, -1, -1);
                        c.rgb = o.rgb;
                        if (col.x >= 0) {
                            float l;
                            col = float3(grade1(col.r), grade1(col.g), grade1(col.b));
                            l = dot(col, float3(77.0, 150.0, 29.0) / 256.0);
                            c.rgb = saturate(l + (col - l) * lut[64].x);
                        }
                        break;
                    }
                }
            }
        } else if (rfl.w > rfl.z && wat[0].w < 0.5) {
            int2 p = int2(uv * rfl.xy);
            if (p.y >= (int)rfl.z && p.y < (int)rfl.w && p.x >= 0 && p.x < (int)rfl.x) {
                uint4 b = (uint4)round(refl.Load(int3(p, 0)) * 255.0);
                uint m = b.r | b.g << 8 | b.b << 16 | b.a << 24;
                if (m & 0x80000000u) {
                    /* the pixel mirrored: the card's ground there, and the game's own (marked as
                     * the ground: its plain colour) */
                    float2 s = (float2((m >> 19) & 0xFFFu, (m >> 8) & 0x7FFu) + 0.5) / rfl.xy;
                    float4 g = ground.Sample(ground_sampler, s);
                    float4 o = u_texture.Sample(u_sampler, float2(s.x / map.x, (s.y - map.z) / map.y));
                    if (g.a > 0.5 && abs(o.a * 255.0 - 253.0) < 0.5)
                        c.rgb = saturate(c.rgb + (float)(m & 0xFFu) / 255.0 * rsky.rgb * (g.rgb - o.rgb));
                }
            }
        }
        if (d >= 3) {
            float4 e = effects.Sample(effects_sampler, uv);
            c.rgb = c.rgb * (1.0 - e.a) + e.rgb;
        }
        float4 w = weather.Sample(weather_sampler, uv);
        c.rgb = c.rgb * (1.0 - w.a) + w.rgb;
        c.a = map.w;
    }
    return c * i.v_color;
}
