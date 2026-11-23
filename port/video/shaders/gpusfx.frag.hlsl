/* gpusfx.frag.hlsl -- GPU rendering's "Special FX" (port/mods/specialfx.c): each quad's look,
 * made here (no pictures), premultiplied: the colour times the shape, and alpha where it hides
 * what is behind it (smoke, soot, debris); light (fire, sparks, flashes, beams) has none and is
 * added.  The kinds (gpuland.h SFX_K_):
 *   glow:  a soft round light (a flash, the fire's light, a beam's ends);
 *   fire:  a puff of flame, its edge broken by moving noise, white-hot in the middle and early,
 *          through yellow and orange to dark red and soot as it burns out (q.w its life);
 *   smoke: a soft billow, its edge broken by slowly turning noise;
 *   spark: a streak, its head (q.y 0) hottest;
 *   ring:  the shockwave, a thin bright ring with a soft trail inside;
 *   beam:  a laser's band, bright in its colour, soft at its edges, pulses and a crackle running
 *          along it (q.x across, q.y along 0..1, q.w its length in pixels), a little alpha so it
 *          shows against a bright sky; its core is a narrower one in near-white;
 *   chunk: a piece of debris, a dark jagged blot;
 *   halo:  a beam's glow around it, wide and soft, broken by noise drifting along it (a streak);
 *   flare: a star of light where a beam leaves and lands: a hot middle and thin rays.
 * Each is faded by how far in front of the ground it is (the ground's depth read, as view z): a
 * puff over a third of its size up to 0.3 squares (its kind's 16s, in 1/64 squares), so where one meets the ground it fades
 * instead of being cut straight; the sparks, beams and pieces over a little, hidden behind it as
 * by a depth test.
 * SDL_GPU's layout for fragment shaders: textures and samplers in space 2, uniforms in space 3. */
#ifdef __spirv__
#define VK(x) [[vk::x]]
#else
#define VK(x)
#endif

VK(binding(0, 2)) Texture2D<float> ground : register(t0, space2);     /* the ground's depth */
VK(binding(1, 2)) SamplerState s0 : register(s0, space2);

VK(binding(0, 3))
cbuffer Sfx : register(b0, space3) {
    float4 tm;      /* the game's time (s), the depth's z_clip = y * z + z: (y, z) */
    float4 size;    /* the picture's width and height */
};

struct PSInput {
    float4 pos : SV_Position;
    VK(location(0)) float4 q : TEXCOORD0;
    VK(location(1)) nointerpolation float kind : TEXCOORD1;
    VK(location(2)) float4 col : TEXCOORD2;
    VK(location(3)) float z : TEXCOORD3;
};

/* a lattice point's value (integers: a float hash of big coordinates loses its bits and the
 * noise turns into flat patches with straight edges) */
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

float fbm(float2 p)
{
    float s = 0.0, a = 0.5;
    for (int k = 0; k < 3; k++) {
        s += a * vnoise(p);
        p = p * 2.03 + float2(17.1, 9.7);
        a *= 0.5;
    }
    return s;
}

/* a flame's colour by its heat (0 burnt out .. 1 its hottest: a warm yellow, not white, so a
 * blast doesn't dazzle) */
float3 fire_ramp(float T)
{
    float3 c = lerp(float3(0.22, 0.03, 0.0), float3(1.0, 0.30, 0.03), saturate(T * 2.5));
    c = lerp(c, float3(1.0, 0.72, 0.22), saturate(T * 2.5 - 1.0));
    return lerp(c, float3(1.0, 0.84, 0.5), saturate(T * 2.5 - 1.5));
}

float4 look(PSInput i);

float4 main(PSInput i) : SV_Target0
{
    int kind = (int)round(fmod(i.kind, 16.0));
    float r = length(i.q.xy);
    if (r >= 1.0 && kind != 3 && kind != 5 && kind != 7 && kind != 10)
        discard;                        /* (a round one's corners: nothing, the most costly part skipped) */
    float d = ground.Load(int3(int2(i.pos.xy), 0));
    float zg = d < 1.0 ? tm.z / min(d - tm.y, -1e-7) : 1e9;  /* the ground's view z (none: far) */
    float fade = max(floor(i.kind / 16.0) / 64.0, 0.02);   /* (squares) */
    float f = saturate((zg - i.z) / fade);
    if (f <= 0.0)
        discard;
    return look(i) * f;
}

float4 look(PSInput i)
{
    int kind = (int)round(fmod(i.kind, 16.0));
    float2 q = i.q.xy;
    float r = length(q), seed = i.q.z, life = i.q.w;
    float s, a;

    if (kind == 1) {                    /* fire */
        if ((1.0 - r) * 1.8 * 1.4 - 0.3 - life * 0.5 <= 0.0)
            discard;                    /* (no noise could reach this far out) */
        float2 p = q * 1.7 + seed * 13.7;
        float n = fbm(p + float2(0.0, life * 2.2) + tm.x * float2(0.15, 0.9));
        float d = saturate((1.0 - r) * 1.8 * (0.45 + n) - 0.3 - life * 0.5);
        float T = saturate(d * 1.5 * (1.0 - life) + (1.0 - life) * 0.35 - r * 0.25);
        float3 rgb = fire_ramp(T) * i.col.rgb * d * 0.5;      /* (puffs overlap: kept from burning out white) */
        a = d * (0.35 + 0.45 * (1.0 - smoothstep(0.0, 0.5, T))) * i.col.a;    /* some body; soot where it has cooled */
        return float4(rgb, a);
    }
    if (kind == 2) {                    /* smoke */
        if ((1.0 - r) * 1.7 * 1.33 - 0.3 <= 0.0)
            discard;
        float2 p = q * 1.9 + seed * 7.1;
        float ang = tm.x * 0.12 + seed;
        p = float2(p.x * cos(ang) - p.y * sin(ang), p.x * sin(ang) + p.y * cos(ang));
        float n = fbm(p + float2(0.0, -life * 1.5));
        float d = saturate((1.0 - r) * 1.7 * (0.15 + n * 1.25) - 0.3);
        a = d * i.col.a;
        return float4(i.col.rgb * a, a);
    }
    if (kind == 3) {                    /* spark: q.x across, q.y along from the head */
        s = (1.0 - q.x * q.x) * (1.0 - q.x * q.x) * (1.0 - smoothstep(0.15, 1.0, q.y)) * (0.6 + 0.4 * (1.0 - q.y));
        return float4(i.col.rgb * s, 0.0);
    }
    if (kind == 4) {                    /* ring */
        float w = (r - 0.84) / 0.06;
        s = exp(-w * w) + 0.3 * exp(-((r - 0.7) / 0.18) * ((r - 0.7) / 0.18));
        s *= 0.75 + 0.5 * vnoise(float2(atan2(q.y, q.x) * 6.0 + seed * 9.0, seed));
        s *= 1.0 - smoothstep(0.95, 1.0, r);
        return float4(i.col.rgb * s, 0.0);
    }
    if (kind == 5) {                    /* beam: q.x across, q.y along */
        float band = exp(-q.x * q.x * 2.2) * (1.0 - smoothstep(0.75, 1.0, abs(q.x)));
        float along = q.y * max(life, 1.0);
        float pulse = 0.8 + 0.2 * sin(along * 0.12 - tm.x * 45.0 + seed * 6.0);
        pulse *= 0.8 + 0.4 * vnoise(float2(along * 0.06 - tm.x * 60.0, seed * 3.0));
        float ends = smoothstep(0.0, 0.01, q.y) * (1.0 - smoothstep(0.99, 1.0, q.y));
        s = band * ends;
        return float4(i.col.rgb * pulse * s, s * i.col.a);
    }
    if (kind == 6) {                    /* chunk */
        float jag = 0.75 + 0.35 * vnoise(float2(atan2(q.y, q.x) * 2.5 + seed * 5.0, seed * 3.0));
        a = (1.0 - smoothstep(0.75 * jag, 0.95 * jag, r)) * i.col.a;
        return float4(i.col.rgb * a, a);
    }
    if (kind == 7) {                    /* halo: q.x across, q.y along */
        float along = q.y * max(life, 1.0);
        float n = fbm(float2(along * 0.025 - tm.x * 3.0, q.x * 1.5 + seed * 5.0 + tm.x * 1.3));
        float ends = smoothstep(0.0, 0.03, q.y) * (1.0 - smoothstep(0.97, 1.0, q.y));
        s = exp(-q.x * q.x * 3.0) * (1.0 - smoothstep(0.85, 1.0, abs(q.x))) * (0.3 + 1.2 * n) * ends;
        return float4(i.col.rgb * s, 0.0);
    }
    if (kind == 8) {                    /* flare: a hot middle, rays turned by seed */
        float ang = atan2(q.y, q.x) + seed;
        float rays = pow(abs(cos(ang * 2.0)), 40.0) + 0.5 * pow(abs(cos(ang * 2.0 + 0.785)), 60.0);
        s = exp(-r * r * 14.0) * 1.6 + exp(-r * r * 3.0) * 0.35 + rays * exp(-r * 3.5) * (1.0 - r);
        return float4(i.col.rgb * s, 0.0);
    }
    if (kind == 9) {                    /* dot: a particle, solid in its middle, glowing round it */
        float core = 1.0 - smoothstep(0.22, 0.42, r);
        float glow = exp(-r * r * 5.0) * (1.0 - smoothstep(0.8, 1.0, r));
        float3 rgb = lerp(i.col.rgb, float3(1.0, 0.9, 0.75), core * 0.15) * (core + glow * 0.5);
        return float4(rgb, core * i.col.a);
    }
    if (kind == 11) {                   /* puff: a particle of the game's smoke, dust or sparks, soft
                                         * and round, a little uneven, in its colour and opacity */
        if (r >= 1.0)
            discard;
        float d = 1.0 - smoothstep(0.3, 1.0, r);
        d *= 0.8 + 0.4 * vnoise(q * 2.3 + seed * 3.7);
        a = saturate(d) * i.col.a;
        return float4(i.col.rgb * a, a);
    }
    if (kind == 10) {                   /* solid: a band, opaque across, its edges smoothed (q.x across) */
        s = 1.0 - smoothstep(0.6, 1.0, abs(q.x));
        return float4(i.col.rgb * s, s * i.col.a);
    }
    /* glow */
    s = exp(-r * r * 3.2) * (1.0 - smoothstep(0.8, 1.0, r));
    return float4(i.col.rgb * s, i.col.a * s);
}
