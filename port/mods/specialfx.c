/* specialfx.c -- Freefall: "Special FX" (Display page, with GPU rendering): the explosions and the
 * lasers made again on the graphics card, as effects that move and light the land, in place of
 * the game's sprites and flat lines.  Only the main view's sharp drawing changes: the game's own
 * picture, and whatever the game takes from it, stays the original's.
 *
 *  - Explosions: the game's animations of a death's fireball (1171), an explosion (1190, 1191),
 *    a big explosion (1193) and an energy hit (1180, lasers and particle beams on units) are not
 *    drawn (drawobj_29AF98 asks port_sfx_sprite first), nor an effects pack's pictures for them.
 *    Each one seen is kept here with its place
 *    in the world, its size (the sprite's width in the world; a vehicle's death bigger, as
 *    effects.c makes them), the time it started (the game's clock, less how far its animation
 *    already is, so one turned to midway is midway) and a seed of its own, and lives on after the
 *    game's animation for its smoke.  Each frame it is made from its age alone (no state): a
 *    flash, a shockwave ring, puffs of fire that burst out, rise and burn out from yellow-hot to
 *    soot, sparks that fly and fall, pieces that fly, smoke and land (glowing, trailing smoke),
 *    fires that burn on where it was for a few seconds (flames flickering up again and again, their
 *    glow and light), and smoke that billows up and drifts for several seconds, all in the world (faded against the
 *    ground's depth: hidden behind hills, soft where a puff meets the ground), drawn by
 *    gpusfx.frag.hlsl without pictures.  No two are alike.
 *  - Lasers: drawn as the game draws them, frame by frame, in high definition: a tracer's beam
 *    (drawobj_29DE8C, port_sfx_beam) is solid, the game's two bands in their colours and widths
 *    (beam_bands) as an opaque band and a near-white core over it with a soft glow around; the
 *    particles a shot leaves along its path (sfx_28D730 kinds 2, 5, 7 and 8: the lasers' red dots,
 *    their groups tagged as sfx_28D368 makes them) are each a glowing dot of its colour where the
 *    game puts it (port_sfx_dot), so they stream, gather and drain as the game's do.  Where a shot
 *    lands (port_sfx_shot) sparks of its colour fly.  An energy hit takes the colour of the beam
 *    that ends at it.
 *  - Hits: the small animations where a shot lands are made the same way, after the game's look
 *    (hit_make): a hit on the ground (1182, the brown sparks) throws up clods of dirt, hot sparks
 *    of its beam's colour and dust; one in water (1179, the blue sparks) drops, mist and a ripple;
 *    on metal (1188, 1189) sparks and dark specks; the red spray (1166, 1173) red drops and mist.
 *  - Buildings: one destroyed (an installation's death, effects.c) burns on for 40 to 60 s, flames
 *    over where it stood and a column of dark smoke that goes on for a while after, and the ground
 *    there is burnt black, embers glowing in it while it burns, until the mission ends (the GPU
 *    ground's burnt patches, gpuland.frag.hlsl: the 16 nearest).
 *  - Light: the brightest explosions and laser hits light the ground around them (up to 8, in
 *    gpuland.frag.hlsl).
 *  - The fog: each effect is faded into the fog's colour by its distance, as the ground is.
 *  - Not in the infrared (the game's own then) nor in the water's reflection.
 *
 * Units: the world in squares of the map (east, south) and its heights in squares (the game's
 * height * 24 is its view's height unit); the view space is the ground's (gpufar.c), whose y is
 * longer than its x (AY: the projection squeezes it back), so a round quad is AY times as tall in
 * view space.  Testing: FREEFALL_SFX_TEST and FREEFALL_SFX_KINDS (docs/PORTING.md). */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "2d.h"
#include "res.h"
#include "support.h"
#include "port.h"
#include "fxpack.h"
#include "gpuland.h"

extern int port_s3d_on;                 /* sharp3d.c: drawing the sharp view */
extern unsigned long tn_ticks;          /* the game's clock: milliseconds (its 250 Hz tick adds 4) */
int port_burn_hides(long slot, void *anim);         /* burn.c */
int port_sky_trans_rgb(long id, float rgb[3], float *op);   /* rndsky.c */
int port_fx_dead_kind(long slot, void *anim);       /* effects.c */
int port_fx_dead_inst(long slot, void *anim);
fix map_2949C4(fix x, fix y);           /* the ground's height (map.c) */
float port_fx_anim_time(void *anim, long ref, float *len);

int port_sfx_on;                        /* the setting (screen.c: screen_specialfx=on) */

#define G 1.6f                          /* the fall (squares a second squared: a little over 1 g) */
#define PI2 6.2831853f

/* ------------------------------------------------------------------ the kinds of explosion */
/* (the hits, after BK_N: hit_make, no recipe) */
enum { BK_FIRE, BK_BLAST, BK_BIG, BK_ENERGY, BK_SMOKE, BK_GLOW, BK_N, BK_DIRT = BK_N + 1, BK_SPLASH, BK_METAL, BK_SPRAY,
       BK_LAST = BK_SPRAY };
#define HIT_LIFE 2.2f                   /* how long a hit lives (s): its dust or mist */
typedef struct {
    float fire_life, smoke_life;        /* s */
    float linger;                       /* how long fires burn on where it was (s; 0: none) */
    float flash, ring, light;           /* their size against the explosion's (0: none) */
    int nfire, nsmoke, nspark, nchunk;
    float spark_speed;
} Recipe;
static const Recipe recipes[BK_N] = {
    /* a death's fireball */ { 1.8f, 3.5f, 2.5f, 1.0f, 0.0f, 1.0f, 26, 16, 34, 5, 1.0f },
    /* an explosion */       { 1.4f, 3.0f, 2.0f, 1.3f, 1.0f, 1.2f, 24, 14, 46, 8, 1.3f },
    /* a big explosion */    { 2.4f, 6.0f, 4.0f, 1.8f, 1.4f, 1.8f, 38, 26, 70, 16, 1.5f },
    /* an energy hit */      { 0.0f, 0.0f, 0.0f, 0.8f, 0.6f, 0.7f, 0, 0, 26, 0, 1.8f },
    /* smoke (a puff, a column) */ { 0.0f, 5.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 14, 0, 0, 0.0f },
    /* a glow */             { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0, 0, 0, 0, 0.0f },
};

typedef struct {
    void *anim;                         /* the game's effect: its animation and object slot */
    long slot;
    int used, kind, heavy;
    float x, y, h, size;                /* its foot in the world, its width (squares) */
    float t0, life;                     /* when it started, how long it lives (s) */
    unsigned seed;
    float rgb[3];                       /* an energy hit's: its beam's colour */
    int has_rgb;
} Boom;
#define BOOMS 64
static Boom booms[BOOMS];

/* a beam: the game's tracer's two bands (drawobj_29DE8C), their colours and widths */
typedef struct {
    float a[3], b[3];                   /* from, to (world) */
    float rgb[3], rgb2[3];              /* the outer band's colour, the inner one's (the palette's) */
    float w, w2;                        /* ... their widths (the view's units, as the game's) */
    float glow[3];                      /* the inner colour at full strength (its light, its sparks) */
} Beam;
#define BEAMS 128
static Beam beams[BEAMS];
static int nbeams;
static float beam_rgb[3] = { 1.0f, 0.3f, 0.25f };  /* the last beam's colour */

/* a destroyed building: it burns on for a while, flames over where it stood and a column of dark
 * smoke, and leaves the ground there burnt black (the GPU ground's burnt patches) until the
 * mission ends */
typedef struct {
    float x, y, h, size;                /* its foot, how wide (squares) */
    float t0, burn;                     /* when it went, how long it burns (s) */
    unsigned seed;
    int used;
} Ruin;
#define RUINS 48
#define RUIN_SMOKE 25.0f                /* how long its smoke goes on after its fire (s) */
static Ruin ruins[RUINS];

/* the frame's view (port_sfx_emit) */
static float M[9], MZ[3], VX, VY;
static float AY = 1;                    /* the view's y units against its x (its rows' lengths) */
static float fog_s, fog_e, fog_rgb[3];
static int fog_on;
static float last_now;

/* FREEFALL_SFX_KINDS=<mask> (testing): only the kinds of quad (1 << SFX_K_) in the mask */
static int kinds_shown(int kind)
{
    static int mask = -2;
    if (mask == -2) {
        const char *t = getenv("FREEFALL_SFX_KINDS");
        mask = t && *t ? atoi(t) : -1;
    }
    return mask & 1 << kind;
}

/* (it was tn_ticks / 250, as if the clock counted its 250 Hz ticks: every effect ran 4 times too fast) */
static float now_s(void)
{
    return tn_ticks / 1000.0f;
}

/* (the main view only: a side screen, a target's camera, is kept simple, the game's own explosions'
 * pictures as the original's; gpuland.c weather_pass) */
int port_sfx_active(void)
{
    static int side = -1;               /* testing: FREEFALL_GL_SIDE_WX=1, in the side screens too (gpuland.c) */
    if (side < 0)
        side = getenv("FREEFALL_GL_SIDE_WX") != NULL;
    return port_sfx_on && port_s3d_on && port_gl_capturing && (side || !port_gl_cur_view()) && port_gl_sfx_ready() &&
           !grd_canvas->gc.fill_type;
}

/* ------------------------------------------------------------------ randomness and the view */
static float rnd(unsigned s, unsigned i)
{
    s ^= i * 0x9E3779B9u;
    s ^= s >> 16;
    s *= 0x7FEB352Du;
    s ^= s >> 15;
    s *= 0x846CA68Bu;
    s ^= s >> 16;
    return (s & 0xFFFFFF) / 16777216.0f;
}

/* a direction, its height (z) between zlo and 1 */
static void rdir(unsigned s, unsigned i, float zlo, float d[3])
{
    float z = zlo + (1 - zlo) * rnd(s, i), a = PI2 * rnd(s, i + 1), r = sqrtf(1 - z * z);
    d[0] = r * cosf(a);
    d[1] = r * sinf(a);
    d[2] = z;
}

/* a place in the world (east, south, height) in view space */
static void tv(const float w[3], float o[3])
{
    float a = w[1] - VY, b = w[2] * 24, c = w[0] - VX;
    int i;
    for (i = 0; i < 3; i++)
        o[i] = M[3 * i] * a + M[3 * i + 1] * b + M[3 * i + 2] * c + MZ[i];
}

/* how far into the fog a place is (0..1), as gpuland.frag.hlsl fogs the ground */
static float fog_at(const float w[3])
{
    float dx = w[0] - VX, dy = w[1] - VY, t;
    if (!fog_on)
        return 0;
    t = (sqrtf(dx * dx + dy * dy) - fog_s) / (fog_e - fog_s);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (2 - t);
}

/* ------------------------------------------------------------------ the quads */
/* glare: the light the effects add over the picture (flashes, glows, flares, halos, rings, sparks)
 * kept this bright, and their light on the ground this strong, so a fight doesn't dazzle; fire,
 * smoke, debris, beams and particles keep their own colours */
#define GLARE 0.45f
#define GLARE_LIGHT 0.5f
#define GLARE_SIZE 0.75f                /* the flashes' size against what they were */

static int glaring(int kind)
{
    return kind == SFX_K_GLOW || kind == SFX_K_FLARE || kind == SFX_K_HALO || kind == SFX_K_RING ||
           kind == SFX_K_SPARK;
}

/* a quad facing the view at v (view space), s across from its middle, turned by rot; pulled
 * toward the eye by pull of its size (and made as much smaller), so the ground just in front of
 * a puff doesn't cut it straight */
static void quad(const float v[3], float s, float rot, int kind, float seed, float life, const float c0[4], float pull)
{
    static const float cx[6] = { -1, 1, 1, -1, 1, -1 }, cy[6] = { -1, -1, 1, -1, 1, 1 };
    PortGlSfxVert *o;
    float cs, sn, z, f, fade, c[4];
    int k;
    memcpy(c, c0, sizeof c);
    if (glaring(kind)) {
        for (k = 0; k < 3; k++)
            c[k] *= GLARE;
        if (kind == SFX_K_GLOW || kind == SFX_K_FLARE)
            s *= GLARE_SIZE;
    }
    cs = cosf(rot);
    sn = sinf(rot);
    z = v[2] - s * pull;
    if (z < 0.03f) {
        if (v[2] < 0.06f)
            return;
        z = 0.03f;
    }
    f = z / v[2];
    if (!kinds_shown(kind))
        return;
    {
        /* at the eye: a puff that fills the view (its half-width against its depth past 1.2,
         * about the view's own) fades out, gone at 3 views across.  A fight's smoke and sprays at
         * the lens made hundreds of quads each many times the picture, the noise worked out for
         * every pixel of each: GPU hangs (DXGI_ERROR_DEVICE_HUNG) at the missions' ends, and
         * the frame rate down while walking through a fire's smoke */
        float t = s * f / z;
        if (t >= 3.0f)
            return;
        if (t > 1.2f) {
            float a = (3.0f - t) / 1.8f;
            for (k = 0; k < 4; k++)
                c[k] *= a;
        }
    }
    o = port_gl_sfx_alloc(6);
    if (!o)
        return;
    fade = s * f * 0.3f;                /* faded out near the ground: over a third of its size, at most */
    fade = (float)(int)((fade > 0.3f ? 0.3f : fade) * 64);     /* 0.3 squares (behind a big puff seen from above the ground is near) */
    for (k = 0; k < 6; k++) {
        float ux = cx[k] * cs - cy[k] * sn, uy = cx[k] * sn + cy[k] * cs;
        o[k].a[0] = (v[0] + ux * s) * f;
        o[k].a[1] = (v[1] + uy * s * AY) * f;
        o[k].a[2] = z;
        o[k].a[3] = (float)kind + 16 * fade;
        o[k].b[0] = cx[k];
        o[k].b[1] = cy[k];
        o[k].b[2] = seed;
        o[k].b[3] = life;
        memcpy(o[k].c, c, 4 * sizeof(float));
    }
}

/* a streak from h (its head) to t (view space), w across each side (view units; at least minpx
 * pixels, at most maxpx); life: a beam's length in pixels */
static void streak(const float h0[3], const float t0[3], float w, float minpx, float maxpx, int kind, float seed, float life,
                   const float c0[4])
{
    float h[3], t[3], dx, dy, l, nx, ny, wh, wt, pts[4][3], c[4];
    static const int tri[6] = { 0, 1, 2, 0, 2, 3 };
    static const float qx[4] = { -1, 1, 1, -1 }, qy[4] = { 0, 0, 1, 1 };
    PortGlSfxVert *o;
    int k;
    memcpy(c, c0, sizeof c);
    if (glaring(kind))
        for (k = 0; k < 3; k++)
            c[k] *= GLARE;
    memcpy(h, h0, sizeof h);
    memcpy(t, t0, sizeof t);
    if (h[2] < 0.05f && t[2] < 0.05f)
        return;
    if (h[2] < 0.05f || t[2] < 0.05f) {     /* the part in front of the eye */
        float *n = h[2] < 0.05f ? h : t, *f = h[2] < 0.05f ? t : h, k2 = (f[2] - 0.05f) / (f[2] - n[2]);
        for (k = 0; k < 3; k++)
            n[k] = f[k] + (n[k] - f[k]) * k2;
    }
    dx = t[0] / t[2] - h[0] / h[2];
    dy = (t[1] / t[2] - h[1] / h[2]) / AY;     /* (on the screen: y as long as x) */
    l = sqrtf(dx * dx + dy * dy);
    if (l < 1e-6f) {
        dx = 1;
        dy = 0;
    } else {
        dx /= l;
        dy /= l;
    }
    nx = -dy;
    ny = dx;
    wh = w > port_gl_px(h[2]) * minpx ? w : port_gl_px(h[2]) * minpx;
    wt = w > port_gl_px(t[2]) * minpx ? w : port_gl_px(t[2]) * minpx;
    if (wh > port_gl_px(h[2]) * maxpx)  /* (one starting at the eye is not a wedge across the view) */
        wh = port_gl_px(h[2]) * maxpx;
    if (wt > port_gl_px(t[2]) * maxpx)
        wt = port_gl_px(t[2]) * maxpx;
    for (k = 0; k < 4; k++) {
        const float *p = qy[k] > 0.5f ? t : h;
        float ww = (qy[k] > 0.5f ? wt : wh) * qx[k];
        pts[k][0] = p[0] + nx * ww;
        pts[k][1] = p[1] + ny * ww * AY;
        pts[k][2] = p[2];
    }
    if (kind == SFX_K_BEAM || kind == SFX_K_HALO)
        life = port_gl_px(1) > 0 ? l / port_gl_px(1) : 0;
    if (!kinds_shown(kind))
        return;
    o = port_gl_sfx_alloc(6);
    if (!o)
        return;
    for (k = 0; k < 6; k++) {
        int j = tri[k];
        memcpy(o[k].a, pts[j], 3 * sizeof(float));
        o[k].a[3] = (float)kind;
        o[k].b[0] = qx[j];
        o[k].b[1] = qy[j];
        o[k].b[2] = seed;
        o[k].b[3] = life;
        memcpy(o[k].c, c, 4 * sizeof(float));
    }
}

/* ------------------------------------------------------------------ lights on the ground */
typedef struct { float v[3], r, rgb[3], k; } Light;
static Light lights[64];
static int nlights;

static void light(const float w[3], float radius, float r, float g, float b, float k)
{
    Light *l;
    k *= GLARE_LIGHT;
    if (k < 0.05f || nlights == 64)
        return;
    l = &lights[nlights++];
    tv(w, l->v);
    l->r = radius;
    l->rgb[0] = r * k;
    l->rgb[1] = g * k;
    l->rgb[2] = b * k;
    l->k = k * radius;
}

static void lights_out(void)
{
    int i, n = 0;
    while (n < PORT_GL_LIGHTS && n < nlights) {     /* the strongest first */
        int best = -1;
        for (i = 0; i < nlights; i++)
            if (lights[i].k > 0 && (best < 0 || lights[i].k > lights[best].k))
                best = i;
        if (best < 0)
            break;
        port_gl_sfx_light(lights[best].v, lights[best].r, lights[best].rgb);
        lights[best].k = 0;
        n++;
    }
    nlights = 0;
}

/* ------------------------------------------------------------------ an explosion at its age t */
/* where a thing thrown from c at v (squares a second) is after a seconds, stopping on the ground
 * (the explosion's foot height h0); its time flying (*fly) */
static void thrown(const float c[3], const float v[3], float a, float h0, float o[3], float *fly)
{
    /* h(a) = c2 + v2 a - G a^2 / 2 = h0 */
    float dh = c[2] - h0, land = (v[2] + sqrtf(v[2] * v[2] + 2 * G * (dh > 0 ? dh : 0))) / G;
    if (a > land)
        a = land;
    o[0] = c[0] + v[0] * a;
    o[1] = c[1] + v[1] * a;
    o[2] = c[2] + v[2] * a - G * a * a / 2;
    if (o[2] < h0)
        o[2] = h0;
    *fly = land;
}

/* flames on the ground at (x, y, h) over a round of radius rad: n of them, each flickering up again
 * and again (a new look each time), size S's; at strength env (0..1); their glow and light */
static void flames(float x, float y, float h, float S, float rad, int n, float env, float t, unsigned s, float keep,
                   float lit)
{
    float w[3], v[3], col[4];
    int i;
    if (env <= 0 || keep <= 0)
        return;
    for (i = 0; i < n; i++) {
        unsigned k = 5000 + i * 16;
        /* a lick: it fades in at the foot, rises, narrows and fades out, and the next comes up
         * somewhere near (no flame pops in or out at its full size) */
        float period = 0.55f + 0.45f * rnd(s, k), ph = t + period * rnd(s, k + 1), a = fmodf(ph, period),
              p = a / period;
        unsigned c = k + 64 * (unsigned)(ph / period);  /* this lick's own randomness */
        float ang = PI2 * rnd(s, c + 2), out = rad * sqrtf(rnd(s, c + 3));
        float e = env * (0.6f + 0.4f * rnd(s, k + 4)) * sinf(3.1415927f * (p < 0.25f ? p * 2 : 0.5f + (p - 0.25f) / 1.5f));
        w[0] = x + cosf(ang) * out;
        w[1] = y + sinf(ang) * out;
        w[2] = h + S * (0.04f + 0.45f * a);
        tv(w, v);
        col[0] = col[1] = col[2] = 1.1f * keep * e;
        col[3] = keep * e;
        quad(v, S * (0.09f + 0.06f * rnd(s, c + 5)) * (0.6f + 0.4f * env) * (1.15f - 0.55f * p),
             PI2 * rnd(s, c + 6), SFX_K_FIRE, rnd(s, c + 7) * 10, 0.15f + 0.75f * p, col, 0.4f);
    }
    {                                   /* their glow */
        float g = 0.3f * env * keep;
        w[0] = x;
        w[1] = y;
        w[2] = h + S * 0.1f;
        tv(w, v);
        col[0] = 1.0f * g;
        col[1] = 0.45f * g;
        col[2] = 0.12f * g;
        col[3] = 0;
        quad(v, rad * 2.6f, 0, SFX_K_GLOW, 0, 0, col, 0.6f);
        light(w, S * 3 * lit, 1.0f, 0.5f, 0.18f, 0.6f * env * keep * (0.85f + 0.15f * sinf(t * 23 + s % 7)));
    }
}

static void boom_make(const Boom *b, float t)
{
    const Recipe *R = &recipes[b->kind];
    float S = b->size, C[3], v[3], w[3], col[4], fog, keep;
    unsigned s = b->seed;
    int i, energy = b->kind == BK_ENERGY, nchunk = R->nchunk * (b->heavy ? 2 : 1);
    float hot[3] = { 1.0f, 0.86f, 0.62f };

    C[0] = b->x;
    C[1] = b->y;
    C[2] = b->h + S * (energy ? 0.15f : 0.3f);
    fog = fog_at(C);
    keep = 1 - fog;
    if (energy)
        memcpy(hot, b->rgb, sizeof hot);

    /* smoke, at the back: it billows up and drifts, lit by the fire at first */
    for (i = 0; i < R->nsmoke; i++) {
        unsigned k = 1000 + i * 16;
        float delay = 0.12f + (i < R->nsmoke / 2 ? 0.45f : 0.45f + R->linger * 0.5f) * rnd(s, k);
        float life = R->smoke_life * (0.6f + 0.6f * rnd(s, k + 1));
        float a = t - delay, p, ang = PI2 * rnd(s, k + 2), out = 0.6f * rnd(s, k + 3), heat, g;
        if (a < 0 || a > life)
            continue;
        p = a / life;
        w[0] = C[0] + cosf(ang) * out * S * 0.5f * (1 - expf(-a * 2.5f)) + S * 0.18f * a;
        w[1] = C[1] + sinf(ang) * out * S * 0.5f * (1 - expf(-a * 2.5f)) + S * 0.05f * a;
        w[2] = C[2] + S * (0.2f + 0.3f * a);
        tv(w, v);
        heat = R->nfire || R->flash > 0 ? expf(-a * 2.2f) : 0;    /* (plain smoke: no fire to light it) */
        g = 0.12f + 0.08f * rnd(s, k + 4) + 0.12f * p;     /* dark, greyer as it thins */
        if (b->kind == BK_SMOKE)        /* the game's smoke puffs and columns: grey and see-through */
            g += 0.22f;
        col[0] = (g + 0.55f * heat) * keep + fog_rgb[0] * fog;
        col[1] = (g + 0.24f * heat) * keep + fog_rgb[1] * fog;
        col[2] = (g + 0.05f * heat) * keep + fog_rgb[2] * fog;
        col[3] = (b->kind == BK_SMOKE ? 0.42f : 0.78f) * (p < 0.1f ? p / 0.1f : 1.0f) * powf(1 - p, 0.9f) * (1 - fog * 0.5f);
        quad(v, S * (0.35f + 0.25f * rnd(s, k + 5)) * (0.8f + 2.2f * sqrtf(p)), PI2 * rnd(s, k + 6) + a * 0.3f,
             SFX_K_SMOKE, rnd(s, k + 7) * 10, p, col, 0.5f);
    }

    /* pieces: they fly, fall and lie, glowing and trailing smoke while they fly */
    for (i = 0; i < nchunk; i++) {
        unsigned k = 2000 + i * 16;
        float d[3], vel[3], sp = S * (2.0f + 3.5f * rnd(s, k + 3)) * R->spark_speed * 0.6f, fly, life = 2.4f, a = t, p;
        float sz = S * (0.035f + 0.05f * rnd(s, k + 4));
        int j;
        if (a > life)
            continue;
        p = a / life;
        rdir(s, k, 0.25f, d);
        vel[0] = d[0] * sp;
        vel[1] = d[1] * sp;
        vel[2] = d[2] * sp;
        for (j = 4; j >= 1; j--) {      /* the trail, its oldest first */
            float aj = a - j * 0.07f;
            thrown(C, vel, aj, b->h, w, &fly);
            if (aj <= 0 || aj >= fly)
                continue;
            tv(w, v);
            col[0] = 0.2f * keep + fog_rgb[0] * fog;
            col[1] = 0.19f * keep + fog_rgb[1] * fog;
            col[2] = 0.18f * keep + fog_rgb[2] * fog;
            col[3] = 0.4f * (1 - j / 5.0f) * (1 - p);
            quad(v, sz * (1.5f + j * 0.6f), PI2 * rnd(s, k + 8 + j), SFX_K_SMOKE, rnd(s, k + j) * 10, 0.5f, col, 0.3f);
        }
        thrown(C, vel, a, b->h, w, &fly);
        tv(w, v);
        col[0] = 0.06f * keep + fog_rgb[0] * fog;
        col[1] = 0.05f * keep + fog_rgb[1] * fog;
        col[2] = 0.045f * keep + fog_rgb[2] * fog;
        col[3] = p > 0.7f ? (1 - p) / 0.3f : 1.0f;
        quad(v, sz, PI2 * rnd(s, k + 5) + a * 6 * (rnd(s, k + 6) - 0.5f), SFX_K_CHUNK, rnd(s, k + 7) * 10, p, col, 0.0f);
        if (a < fly) {                  /* an ember while it flies */
            float e = expf(-a * 1.8f) * 0.8f * keep;
            col[0] = 1.0f * e;
            col[1] = 0.45f * e;
            col[2] = 0.1f * e;
            col[3] = 0;
            quad(v, sz * 2.5f, 0, SFX_K_GLOW, 0, 0, col, 0.0f);
        }
    }

    /* fires burning on where it was, fading out at the end */
    if (R->linger > 0) {
        float on = t < 0.3f ? 0 : t < 0.8f ? (t - 0.3f) / 0.5f : 1;
        float left = R->fire_life * 0.5f + R->linger - t;
        flames(b->x, b->y, b->h, S, S * 0.32f, 6 + R->nfire / 3 + (b->heavy ? 4 : 0),
               on * (left <= 0 ? 0 : left < R->linger * 0.5f ? left / (R->linger * 0.5f) : 1), t, s, keep, R->light);
    }

    /* fire: puffs that burst out, rise, swell and burn out */
    for (i = 0; i < R->nfire; i++) {
        unsigned k = 3000 + i * 16;
        float d[3], delay = 0.06f * rnd(s, k + 2), life = R->fire_life * (0.55f + 0.6f * rnd(s, k + 3));
        float a = t - delay, p, spread;
        if (a < 0 || a > life)
            continue;
        p = a / life;
        rdir(s, k, -0.1f, d);
        spread = S * (0.25f + 0.45f * rnd(s, k + 4)) * (1 - expf(-a * 7));
        w[0] = C[0] + d[0] * spread;
        w[1] = C[1] + d[1] * spread;
        w[2] = C[2] + d[2] * spread * 0.7f + S * (0.45f * a + 0.25f * p * p);
        tv(w, v);
        col[0] = col[1] = col[2] = 1.1f * keep;
        col[3] = keep;
        quad(v, S * (0.28f + 0.22f * rnd(s, k + 5)) * (0.55f + 0.9f * (1 - expf(-a * 6)) + 0.3f * p),
             PI2 * rnd(s, k + 6) + a * 1.5f * (rnd(s, k + 7) - 0.5f), SFX_K_FIRE, rnd(s, k + 8) * 10, p, col, 0.5f);
    }

    /* sparks: they fly out and fall, white-hot to orange */
    for (i = 0; i < R->nspark; i++) {
        unsigned k = 4000 + i * 16;
        float d[3], vel[3], sp = S * (3.0f + 6.0f * rnd(s, k + 3)) * R->spark_speed;
        float life = energy ? 0.15f + 0.3f * rnd(s, k + 4) : 0.35f + 0.8f * rnd(s, k + 4);
        float a = t - 0.02f * rnd(s, k + 5), p, fly, h1[3], v1[3], heat;
        if (a <= 0 || a > life)
            continue;
        p = a / life;
        rdir(s, k, energy ? -0.6f : -0.3f, d);
        vel[0] = d[0] * sp;
        vel[1] = d[1] * sp;
        vel[2] = d[2] * sp;
        thrown(C, vel, a, b->h, w, &fly);
        if (a >= fly)
            continue;
        thrown(C, vel, a > 0.035f ? a - 0.035f : 0, b->h, h1, &fly);
        tv(w, v);
        tv(h1, v1);
        heat = 1 - p;
        if (energy) {
            col[0] = (hot[0] * 0.6f + 0.4f) * 1.8f * heat * keep;
            col[1] = (hot[1] * 0.6f + 0.4f) * 1.8f * heat * keep;
            col[2] = (hot[2] * 0.6f + 0.4f) * 1.8f * heat * keep;
        } else {
            col[0] = 1.6f * heat * keep;
            col[1] = (0.55f + 0.4f * heat) * 1.6f * heat * keep;
            col[2] = (0.15f + 0.6f * heat * heat) * 1.6f * heat * keep;
        }
        col[3] = 0;
        streak(v, v1, S * 0.012f, 1.3f, 4.0f, SFX_K_SPARK, 0, p, col);
    }

    tv(C, v);
    /* the flash, and the fire's glow */
    if (t < 0.22f && R->flash > 0) {
        float k = (1 - t / 0.22f) * (1 - t / 0.22f) * 1.0f * keep;
        col[0] = hot[0] * k;
        col[1] = hot[1] * k;
        col[2] = hot[2] * k;
        col[3] = 0;
        quad(v, S * 1.1f * R->flash * (0.6f + t * 3), 0, SFX_K_GLOW, 0, 0, col, 0.6f);
    }
    if (R->fire_life > 0 && t < R->fire_life * 1.5f) {
        float k = 0.5f * expf(-t * 1.4f) * keep;
        col[0] = 1.0f * k;
        col[1] = 0.5f * k;
        col[2] = 0.15f * k;
        col[3] = 0;
        quad(v, S * 2.0f, 0, SFX_K_GLOW, 0, 0, col, 0.6f);
    }
    if (energy && t < 0.3f) {
        float k = (1 - t / 0.3f) * 0.9f * keep;
        col[0] = hot[0] * k;
        col[1] = hot[1] * k;
        col[2] = hot[2] * k;
        col[3] = 0;
        quad(v, S * 1.1f, 0, SFX_K_GLOW, 0, 0, col, 0.6f);
    }
    /* the shockwave */
    if (R->ring > 0 && t < 0.4f) {
        float k = 0.85f * (1 - t / 0.4f) * (1 - t / 0.4f) * keep;
        col[0] = hot[0] * k;
        col[1] = hot[1] * k;
        col[2] = hot[2] * k;
        col[3] = 0;
        quad(v, S * (0.3f + 7 * t) * R->ring, PI2 * rnd(s, 7), SFX_K_RING, rnd(s, 8) * 10, t / 0.4f, col, 0.2f);
    }
    /* its light on the ground */
    w[0] = C[0];
    w[1] = C[1];
    w[2] = C[2] + S * 0.3f;
    if (energy)
        light(w, S * 3 * R->light, hot[0], hot[1], hot[2], 1.8f * expf(-t * 7) * keep);
    else
        light(w, S * 5 * R->light, 1.0f, 0.55f, 0.22f,
              (2.2f * expf(-t * 5) + (t < R->fire_life * 1.5f ? 0.8f * expf(-t * 1.0f) : 0)) * keep);
}

/* the hits (the game's small animations where a shot lands), as the game's look: clods of dirt
 * thrown up with hot sparks and dust (1182, the brown sparks), drops and mist of a splash (1179, the
 * blue sparks), sparks and specks off metal (1188, 1189), a red spray (1166, 1173) */
typedef struct {
    int nbit, nspark, npuff;
    float bit_rgb[3], bit_a, bit_zlo, bit_speed, bit_size;
    float puff_rgb[3], puff_a, puff_life;
    float flash, flash_rgb[3];          /* (flash_rgb 0: the hit's colour, its beam's) */
} Hit;
static const Hit hits[BK_LAST - BK_DIRT + 1] = {
    /* dirt */   { 14, 12, 4, { 0.30f, 0.21f, 0.12f }, 1.0f, 0.45f, 3.5f, 0.05f, { 0.42f, 0.34f, 0.24f }, 0.55f, 1.6f, 0.8f, { 0, 0, 0 } },
    /* splash */ { 18, 0, 4, { 0.78f, 0.86f, 0.95f }, 0.85f, 0.7f, 4.5f, 0.04f, { 0.80f, 0.86f, 0.92f }, 0.45f, 1.3f, 0.0f, { 0, 0, 0 } },
    /* metal */  { 8, 22, 2, { 0.16f, 0.16f, 0.17f }, 1.0f, 0.2f, 4.0f, 0.035f, { 0.30f, 0.30f, 0.31f }, 0.5f, 1.2f, 1.0f, { 0, 0, 0 } },
    /* spray */  { 14, 0, 3, { 0.42f, 0.03f, 0.02f }, 0.95f, 0.3f, 2.5f, 0.05f, { 0.50f, 0.05f, 0.04f }, 0.6f, 0.9f, 0.3f, { 1.0f, 0.15f, 0.1f } },
};

static void hit_make(const Boom *b, float t)
{
    const Hit *H = &hits[b->kind - BK_DIRT];
    float S = b->size, C[3], v[3], w[3], col[4], fog, keep, hot[3];
    unsigned s = b->seed;
    int i, k;
    C[0] = b->x;
    C[1] = b->y;
    C[2] = b->h + S * 0.15f;
    fog = fog_at(C);
    keep = 1 - fog;
    memcpy(hot, H->flash_rgb[0] > 0 ? H->flash_rgb : b->rgb, sizeof hot);

    /* dust or mist: puffs that burst out low, swell, drift up and thin */
    for (i = 0; i < H->npuff; i++) {
        unsigned q = 1000 + i * 16;
        float life = H->puff_life * (0.6f + 0.6f * rnd(s, q)), a = t - 0.04f * rnd(s, q + 1), p, ang = PI2 * rnd(s, q + 2);
        float out = S * (0.25f + 0.35f * rnd(s, q + 3)) * (1 - expf(-a * 6));
        if (a < 0 || a > life)
            continue;
        p = a / life;
        w[0] = C[0] + cosf(ang) * out;
        w[1] = C[1] + sinf(ang) * out;
        w[2] = b->h + S * (0.2f + 0.25f * rnd(s, q + 4) + 0.35f * a);
        tv(w, v);
        for (k = 0; k < 3; k++)
            col[k] = H->puff_rgb[k] * (0.85f + 0.3f * rnd(s, q + 5)) * keep + fog_rgb[k] * fog;
        col[3] = H->puff_a * (p < 0.08f ? p / 0.08f : 1.0f) * (1 - p) * (1 - p) * (1 - fog * 0.5f);
        quad(v, S * (0.3f + 0.15f * rnd(s, q + 6)) * (0.6f + 1.6f * sqrtf(p)), PI2 * rnd(s, q + 7) + a * 0.4f, SFX_K_SMOKE,
             rnd(s, q + 8) * 10, p, col, 0.5f);
    }

    /* the bits: clods, drops or specks thrown up, falling back */
    for (i = 0; i < H->nbit; i++) {
        unsigned q = 2000 + i * 16;
        float d[3], vel[3], sp = S * H->bit_speed * (0.5f + rnd(s, q + 3)), fly, a = t, sz = S * H->bit_size * (0.6f + 0.8f * rnd(s, q + 4));
        rdir(s, q, H->bit_zlo, d);
        for (k = 0; k < 3; k++)
            vel[k] = d[k] * sp;
        thrown(C, vel, a, b->h, w, &fly);
        if (a >= fly + 0.15f)
            continue;
        tv(w, v);
        for (k = 0; k < 3; k++)
            col[k] = H->bit_rgb[k] * (0.8f + 0.4f * rnd(s, q + 5)) * keep + fog_rgb[k] * fog;
        col[3] = H->bit_a * (a > fly ? 1 - (a - fly) / 0.15f : 1.0f);
        quad(v, sz, PI2 * rnd(s, q + 6) + a * 8 * (rnd(s, q + 7) - 0.5f), SFX_K_CHUNK, rnd(s, q + 8) * 10, a / fly, col, 0.0f);
    }

    /* sparks: they fly out and fall, white-hot to the hit's colour */
    for (i = 0; i < H->nspark; i++) {
        unsigned q = 4000 + i * 16;
        float d[3], vel[3], sp = S * (4.0f + 8.0f * rnd(s, q + 3)), life = 0.15f + 0.35f * rnd(s, q + 4);
        float a = t - 0.02f * rnd(s, q + 5), p, fly, h1[3], v1[3], heat;
        if (a <= 0 || a > life)
            continue;
        p = a / life;
        rdir(s, q, -0.2f, d);
        for (k = 0; k < 3; k++)
            vel[k] = d[k] * sp;
        thrown(C, vel, a, b->h, w, &fly);
        if (a >= fly)
            continue;
        thrown(C, vel, a > 0.03f ? a - 0.03f : 0, b->h, h1, &fly);
        tv(w, v);
        tv(h1, v1);
        heat = 1 - p;
        for (k = 0; k < 3; k++)
            col[k] = (hot[k] * 0.5f + 0.5f * heat) * 1.7f * heat * keep;
        col[3] = 0;
        streak(v, v1, S * 0.01f, 1.2f, 3.0f, SFX_K_SPARK, 0, p, col);
    }

    tv(C, v);
    if (H->flash > 0 && t < 0.15f) {    /* the flash where it landed */
        float f = (1 - t / 0.15f) * H->flash * keep;
        for (k = 0; k < 3; k++)
            col[k] = (hot[k] * 0.7f + 0.3f) * f;
        col[3] = 0;
        quad(v, S * 1.2f * (0.7f + t * 3), 0, SFX_K_GLOW, 0, 0, col, 0.4f);
        quad(v, S * 1.4f, 0, SFX_K_FLARE, rnd(s, 9) * PI2, 0, col, 0.4f);
        light(C, S * 4, hot[0], hot[1], hot[2], 1.2f * f);
    }
    if (b->kind == BK_SPLASH && t < 0.35f) {    /* a splash's ripple */
        float f = 0.35f * (1 - t / 0.35f) * keep;
        w[0] = C[0];
        w[1] = C[1];
        w[2] = b->h;
        tv(w, v);
        col[0] = 0.8f * f;
        col[1] = 0.88f * f;
        col[2] = 1.0f * f;
        col[3] = 0;
        quad(v, S * (0.3f + 4 * t), PI2 * rnd(s, 7), SFX_K_RING, rnd(s, 8) * 10, t / 0.35f, col, 0.1f);
    }
}

/* a ruin at its age t: flames that take hold over its first seconds, burn on and die down, a column
 * of dark smoke that thins after them (embers glow in its burnt patch: scorches_out) */
static void ruin_make(const Ruin *r, float t)
{
    float S = r->size, w[3], v[3], col[4], fog, keep, env, smoke;
    unsigned s = r->seed;
    int i;
    w[0] = r->x;
    w[1] = r->y;
    w[2] = r->h;
    fog = fog_at(w);
    keep = 1 - fog;
    env = t < 0.4f ? 0 : t < 2.0f ? (t - 0.4f) / 1.6f : t < r->burn * 0.6f ? 1 : t < r->burn ? (r->burn - t) / (r->burn * 0.4f) : 0;
    env *= 0.85f + 0.15f * sinf(t * 0.7f + (float)(s % 13));    /* (it flares and dies back) */
    flames(r->x, r->y, r->h, S * 1.3f, S * 0.55f, 14 + (int)(S * 6 > 12 ? 12 : S * 6), env, t, s, keep, 0.45f);
    smoke = t < 1.0f ? 0 : t < r->burn ? 1 : t < r->burn + RUIN_SMOKE ? 1 - (t - r->burn) / RUIN_SMOKE : 0;
    for (i = 0; smoke > 0 && keep > 0 && i < 14; i++) {     /* the smoke: puffs rising one after another */
        unsigned k = 6000 + i * 16;
        float P = 6.0f, ph = P * i / 14.0f + 0.3f * rnd(s, k), a = fmodf(t + ph, P), p = a / P, g, ang = PI2 * rnd(s, k + 1);
        if (t - a < 1.0f)
            continue;                   /* (none before it started) */
        w[0] = r->x + cosf(ang) * S * 0.25f * rnd(s, k + 2) + S * 0.35f * a;
        w[1] = r->y + sinf(ang) * S * 0.25f * rnd(s, k + 2) + S * 0.1f * a;
        w[2] = r->h + S * (0.35f + 0.55f * a);
        tv(w, v);
        g = 0.07f + 0.06f * rnd(s, k + 3) + 0.1f * p;
        col[0] = (g + 0.25f * env * (1 - p) * (1 - p)) * keep + fog_rgb[0] * fog;
        col[1] = (g + 0.1f * env * (1 - p) * (1 - p)) * keep + fog_rgb[1] * fog;
        col[2] = g * keep + fog_rgb[2] * fog;
        col[3] = 0.6f * smoke * (p < 0.12f ? p / 0.12f : 1.0f) * (1 - p) * (1 - fog * 0.5f);
        quad(v, S * (0.4f + 0.2f * rnd(s, k + 4)) * (0.6f + 2.2f * sqrtf(p)), PI2 * rnd(s, k + 5) + a * 0.25f,
             SFX_K_SMOKE, rnd(s, k + 6) * 10 + floorf((t + ph) / P) * 2.3f, p, col, 0.5f);
    }
}

/* a destroyed building at (x, y), size wide, from t0 (s, now_s: its explosion's start) */
static void ruin_start(float x, float y, float size, unsigned seed, float t0)
{
    int i, k = -1;
    for (i = 0; i < RUINS; i++)         /* one already there (another blast of the same): that one */
        if (ruins[i].used && fabsf(ruins[i].x - x) < 0.6f && fabsf(ruins[i].y - y) < 0.6f) {
            if (size > ruins[i].size)
                ruins[i].size = size > 2.5f ? 2.5f : size;
            return;
        }
    for (i = 0; i < RUINS; i++)         /* a free one, or the oldest */
        if (!ruins[i].used) {
            k = i;
            break;
        } else if (k < 0 || ruins[i].t0 < ruins[k].t0)
            k = i;
    ruins[k].used = 1;
    ruins[k].x = x;
    ruins[k].y = y;
    ruins[k].h = map_2949C4((fix)(x * 65536), (fix)(y * 65536)) / 65536.0f;   /* on the ground there */
    ruins[k].size = size < 0.4f ? 0.4f : size > 2.5f ? 2.5f : size;
    ruins[k].t0 = t0;
    ruins[k].seed = seed;
    ruins[k].burn = 40 + 20 * rnd(seed, 77);
    port_log("Special FX: a building destroyed (%.2f squares wide, at %.1f, %.1f)\n", ruins[k].size, x, y);
}

/* the burnt patches of the ruins nearest the viewer, for the GPU ground, with their embers' glow
 * while they burn */
static void scorches_out(float now)
{
    float d[RUINS];
    int i, n, used[RUINS] = { 0 };
    for (i = 0; i < RUINS; i++) {
        float dx = ruins[i].x - VX, dy = ruins[i].y - VY;
        d[i] = dx * dx + dy * dy;
    }
    for (n = 0; n < PORT_GL_SCORCH; n++) {
        const Ruin *r;
        float t, k, glow;
        int best = -1;
        for (i = 0; i < RUINS; i++)
            if (ruins[i].used && !used[i] && (best < 0 || d[i] < d[best]))
                best = i;
        if (best < 0)
            break;
        used[best] = 1;
        r = &ruins[best];
        t = now - r->t0;
        k = t < 0 ? 0 : t < 1.5f ? t / 1.5f : 1;
        glow = t < r->burn ? 1 : t < r->burn + RUIN_SMOKE ? 1 - (t - r->burn) / RUIN_SMOKE : 0;
        port_gl_sfx_scorch(r->y - VY, r->x - VX, r->size * 0.9f, k, (float)(r->seed % 977), glow);
    }
}

/* ------------------------------------------------------------------ the game's hooks */
/* drawobj_29AF98, in the sharp view: the effect object slot's animation anim shows the frame
 * ref, scale wide in the world, at (x, y, z): 1 when it is made here (the game draws nothing) */
int port_sfx_sprite(void *anim, long slot, long ref, fix scale, fix x, fix y, fix z)
{
    ulong id = REFID((ulong)ref);
    int kind, i, k = -1, dk;
    float now, into, len;
    Boom *b;

    if (!anim || !port_sfx_active() || port_burn_hides(slot, anim))
        return 0;
    switch (id) {
    case 1171: kind = BK_FIRE; break;
    case 1190:
    case 1191: kind = BK_BLAST; break;
    case 1193: kind = BK_BIG; break;
    case 1180: kind = BK_ENERGY; break;
    case 1182: kind = BK_DIRT; break;
    case 1179: kind = BK_SPLASH; break;
    case 1188:
    case 1189: kind = BK_METAL; break;
    case 1166:
    case 1173: kind = BK_SPRAY; break;
    /* the game's other effect animations (docs/modding/EFFECT-PACKS.md), by what their frames show */
    case 1165:                          /* small red sprays */
    case 1172:
    case 1174: kind = BK_SPRAY; break;
    case 1168:                          /* a blast throwing up rock and debris */
    case 1176: kind = BK_BLAST; break;  /* a fireball with sparks */
    case 1169:                          /* a red ring spreading */
    case 1178: kind = BK_ENERGY; break; /* a glowing bloom */
    case 1177: kind = BK_DIRT; break;   /* a burst of brown dust */
    case 1181: kind = BK_METAL; break;  /* small white sparks */
    case 1185:                          /* a smoke puff, a smoke column (see-through in the game) */
    case 1186: kind = BK_SMOKE; break;
    case 1187: kind = BK_GLOW; break;   /* a glow */
    default: {
        static unsigned char told[64];  /* (each left to the game once, in tnfree.log) */
        if (id >= 1160 && id < 1224 && !told[id - 1160]) {
            told[id - 1160] = 1;
            port_log("Special FX: res %lu left to the game's drawing\n", id);
        }
        return 0;
    }
    }
    for (i = 0; i < BOOMS; i++)
        if (booms[i].used && booms[i].anim == anim && booms[i].slot == slot && booms[i].kind == kind &&
            fabsf(booms[i].x - x / 65536.0f) < 0.5f && fabsf(booms[i].y - y / 65536.0f) < 0.5f)
            return 1;                   /* known: made at the frame's end (the same slot elsewhere: a new one) */
    now = now_s();
    for (i = 0; i < BOOMS; i++)         /* a free one, or the one nearest its end */
        if (!booms[i].used) {
            k = i;
            break;
        } else if (k < 0 || booms[i].t0 + booms[i].life < booms[k].t0 + booms[k].life)
            k = i;
    b = &booms[k];
    memset(b, 0, sizeof *b);
    b->used = 1;
    b->anim = anim;
    b->slot = slot;
    b->kind = kind;
    b->x = x / 65536.0f;
    b->y = y / 65536.0f;
    b->h = z / 65536.0f;
    b->size = scale / 65536.0f;
    dk = kind == BK_FIRE ? port_fx_dead_kind(slot, anim) : 0;
    if (dk == 4) {                      /* a vehicle or a gun turret: bigger, more pieces */
        b->size *= 1.5f;
        b->heavy = 1;
    } else if (dk == 3)
        b->size *= 1.25f;
    into = port_fx_anim_time(anim, ref, &len);
    if (into < 0 || into > 10)
        into = 0;
    b->t0 = now - into;
    /* its seed by what it is (the game's slot, its kind and picture, its place in 16ths of a
     * square), not by when or in which entry it was first seen here: that depends on when the
     * card's effects were ready (fx_ready, the display thread), and the same explosion came out
     * differently from run to run (lockstep, tools/baseline.py) */
    b->seed = (unsigned)slot * 2654435761u ^ (unsigned)kind * 0x9E3779B1u ^ (unsigned)id * 40503u ^
              (unsigned)(x >> 12) * 0x85EBCA6Bu ^ (unsigned)(y >> 12) * 0xC2B2AE35u;
    if (kind < BK_ENERGY && port_fx_dead_inst(slot, anim))     /* a building: it burns on */
        ruin_start(b->x, b->y, b->size, b->seed ^ 0x2545F491u, b->t0);
    {
        static unsigned char told[64];  /* (the first of each resource, in tnfree.log) */
        if (id >= 1160 && id < 1224 && !told[id - 1160]) {
            told[id - 1160] = 1;
            port_log("Special FX: an explosion (res %lu, %.2f squares wide, %.2f s into it)\n", id, b->size, into);
        }
    }
    if (kind > BK_N)
        b->life = HIT_LIFE;
    else {
        const Recipe *R = &recipes[kind];
        float l = R->smoke_life * 1.2f + R->linger + 0.6f;
        b->life = (l > R->fire_life ? l : R->fire_life) + 0.6f;
    }
    return 1;
}

/* e's bands as drawobj_29DE8C draws a tracer of colour c: colour 0x28 bands 0x25 (0xC0 wide) and
 * 0x20 (0x50), any other c + 6 (0x200) and c (0xC0) */
static void beam_bands(Beam *e, int c)
{
    long r, g, b;
    float mx;
    int outer = c == 0x28 ? 0x25 : c + 6, inner = c == 0x28 ? 0x20 : c;
    e->w = (c == 0x28 ? 0xC0 : 0x200) / 65536.0f;
    e->w2 = (c == 0x28 ? 0x50 : 0xC0) / 65536.0f;
    port_fx_rgb(outer, &r, &g, &b);
    e->rgb[0] = r / 255.0f;
    e->rgb[1] = g / 255.0f;
    e->rgb[2] = b / 255.0f;
    port_fx_rgb(inner, &r, &g, &b);
    e->rgb2[0] = r / 255.0f;
    e->rgb2[1] = g / 255.0f;
    e->rgb2[2] = b / 255.0f;
    mx = (float)(r > g ? (r > b ? r : b) : (g > b ? g : b));
    if (mx < 1)
        mx = 1;
    e->glow[0] = r / mx;
    e->glow[1] = g / mx;
    e->glow[2] = b / mx;
}

/* drawobj_29DE8C, in the sharp view: a tracer's beam from a to b (the game's place and height) of
 * colour c (its record's +0x18): 1 when it is made here */
int port_sfx_beam(fix ax, fix ay, fix az, fix bx, fix by, fix bz, int c)
{
    Beam *e;
    if (!port_sfx_active() || nbeams == BEAMS)
        return 0;
    e = &beams[nbeams++];
    e->a[0] = ax / 65536.0f;
    e->a[1] = ay / 65536.0f;
    e->a[2] = az / 65536.0f;
    e->b[0] = bx / 65536.0f;
    e->b[1] = by / 65536.0f;
    e->b[2] = bz / 65536.0f;
    beam_bands(e, c);
    memcpy(beam_rgb, e->glow, sizeof beam_rgb);
    return 1;
}

/* a tracer's beam e, as the game draws it this frame: solid, the game's two bands in their colours
 * and widths (world-sized: wide by the eye; drawobj_29D2B0's widths are half again these across
 * each side) opaque, the inner over the outer, a thin hot core down its middle, a soft glow
 * around, light where it ends */
static void beam_make(const Beam *e, float s)
{
    float va[3], vb[3], col[4], mid[3], fog, keep;
    int k;
    for (k = 0; k < 3; k++)
        mid[k] = (e->a[k] + e->b[k]) / 2;
    fog = fog_at(mid);
    keep = 1 - fog;
    tv(e->a, va);
    tv(e->b, vb);
    for (k = 0; k < 3; k++)             /* the glow around it */
        col[k] = (e->glow[k] * 0.8f + 0.1f) * 0.4f * keep;
    col[3] = 0;
    streak(va, vb, e->w * 3.0f, 4.0f, 384.0f, SFX_K_HALO, s + 2, 0, col);
    for (k = 0; k < 3; k++) {           /* the outer band */
        float c = e->rgb[k] * 1.15f + 0.02f;
        col[k] = (c > 1 ? 1 : c) * keep + fog_rgb[k] * fog;
    }
    col[3] = 1;
    streak(va, vb, e->w * 1.5f, 1.5f, 256.0f, SFX_K_SOLID, s, 0, col);
    for (k = 0; k < 3; k++) {           /* the inner band */
        float c = e->rgb2[k] * 1.1f + 0.02f;
        col[k] = (c > 1 ? 1 : c) * keep + fog_rgb[k] * fog;
    }
    col[3] = 1;
    streak(va, vb, e->w2 * 1.5f, 1.0f, 160.0f, SFX_K_SOLID, s + 1, 0, col);
    for (k = 0; k < 3; k++)             /* the core: hot, near white */
        col[k] = (e->rgb2[k] * 0.4f + 0.6f) * keep + fog_rgb[k] * fog;
    col[3] = 1;
    streak(va, vb, e->w2 * 0.35f, 0.5f, 48.0f, SFX_K_SOLID, s + 3, 0, col);
    light(e->b, 1.0f, e->glow[0], e->glow[1], e->glow[2], 1.0f * keep);
}

/* ------------------------------------------------------------------ the particles */
/* the particle groups' particles, as the game draws them this frame (particle.c, in the sharp
 * view): each at its place in view space, drawn by the card (port_sfx_emit): a shot's a dot of its
 * colour, any other group's (smoke, dust, sparks, debris clouds) a soft particle the size the game
 * gives it; and the lines of the groups drawn as pairs */
#define DOTS 32768
static float dots[DOTS][5];             /* view x, y, z, the colour (a translucency table's | 0x100),
                                         * its size across (view units; 0: a shot's dot) */
static int ndots;
#define LINES 4096
static float lines[LINES][7];           /* view x, y, z of both ends, the colour (the palette's) */
static int nlines;
int port_sfx_dots;                      /* drawobj.c: the group being drawn (port_sfx_ptc_hd) */

/* the canvas point (x, y), w = 1 / its depth (fix), in view space by the projection's middle
 * (cx, cy, fix) and scale (sx, sy) */
static void canvas_view(float *v, long x, long y, fix w, fix cx, fix cy, fix sx, fix sy)
{
    float z = 65536.0f / w;
    v[0] = ((x + 0.5f) - cx / 65536.0f) / sx * z;
    v[1] = ((y + 0.5f) - cy / 65536.0f) / sy * z;
    v[2] = z;
}

/* particle.c particle_2A59DC: a particle at (x, y) on the canvas, w = 1 / its depth (fix), of
 * colour c (a palette colour, or a translucency table | 0x100), px pixels across (0: a shot's
 * dot), the projection's middle (cx, cy, fix) and scale (sx, sy): 1 when it is made here */
int port_sfx_dot(long x, long y, fix w, int c, long px, fix cx, fix cy, fix sx, fix sy)
{
    if (!port_sfx_dots || !port_sfx_active() || ndots == DOTS || w <= 0 || !sx || !sy)
        return 0;
    canvas_view(dots[ndots], x, y, w, cx, cy, sx, sy);
    dots[ndots][3] = (float)(c & 0x1FF);
    dots[ndots][4] = px > 0 ? px / (float)sx * dots[ndots][2] : 0;
    ndots++;
    return 1;
}

/* particle.c particle_2A5BF4: a line of a group of pairs from (x0, y0) to (x1, y1) on the canvas
 * (w0, w1: 1 / their depths, fix) of the palette's colour c: 1 when it is made here */
int port_sfx_line(long x0, long y0, fix w0, long x1, long y1, fix w1, int c, fix cx, fix cy, fix sx, fix sy)
{
    if (port_sfx_dots != 2 || !port_sfx_active() || nlines == LINES || w0 <= 0 || w1 <= 0 || !sx || !sy)
        return 0;
    canvas_view(lines[nlines], x0, y0, w0, cx, cy, sx, sy);
    canvas_view(lines[nlines] + 3, x1, y1, w1, cx, cy, sx, sy);
    lines[nlines][6] = (float)(c & 0xFF);
    nlines++;
    return 1;
}

/* a particle's colour c (a translucency table's | 0x100: its own colour and opacity; else the
 * palette's, opaque) into col, its opacity into *op */
static void ptc_rgb(int c, float col[3], float *op)
{
    *op = 1;
    if (!(c & 0x100) || !port_sky_trans_rgb(c & 0xFF, col, op)) {
        long r, g, b;
        port_fx_rgb(c & 0xFF, &r, &g, &b);
        col[0] = r / 255.0f;
        col[1] = g / 255.0f;
        col[2] = b / 255.0f;
    }
}

/* the fog's share at depth z in view space (0..1) */
static float fog_depth(float z)
{
    float t;
    if (!fog_on)
        return 0;
    t = (z - fog_s) / (fog_e - fog_s);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (2 - t);
}

/* the frame's dots: each a glow of its colour (a translucency table's own colour, brightened; a
 * hot middle), about as wide as the game's pixel-sized dots, a little bigger near, into the fog by
 * its depth */
static void dots_make(void)
{
    int i, k;
    for (i = 0; i < ndots; i++) {
        float col[4], t = fog_depth(dots[i][2]), px = port_gl_px(dots[i][2]), op = 1;
        int c = (int)dots[i][3];
        ptc_rgb(c, col, &op);
        if (dots[i][4] > 0) {
            /* a group's particle (smoke, dust, sparks): a soft round puff the game's size across
             * (at least a pixel and a half, so the far ones don't flicker), of its colour and
             * opacity, into the fog by its depth */
            float s = dots[i][4] * 0.5f;
            if (s < px * 0.75f)
                s = px * 0.75f;
            for (k = 0; k < 3; k++)
                col[k] = col[k] * (1 - t) + fog_rgb[k] * t;
            col[3] = op * (1 - t * 0.6f);
            quad(dots[i], s, (float)(i % 13) * 0.48f, SFX_K_PUFF, (float)(i % 97), 0, col, 0.3f);
            continue;
        }
        for (k = 0; k < 3; k++) {
            float v = col[k] * 1.15f + 0.02f;
            col[k] = (v > 1 ? 1 : v) * (1 - t) + fog_rgb[k] * t;
        }
        col[3] = (0.55f + 0.45f * op) * (1 - t * 0.5f);
        quad(dots[i], px * 2.2f + 0.004f, 0, SFX_K_DOT, (float)(i % 97), 0, col, 0.0f);
    }
    ndots = 0;
    for (i = 0; i < nlines; i++) {      /* the groups' lines: thin and solid, of their colour */
        float col[4], op, t = fog_depth((lines[i][2] + lines[i][5]) * 0.5f);
        ptc_rgb((int)lines[i][6], col, &op);
        for (k = 0; k < 3; k++)
            col[k] = col[k] * (1 - t) + fog_rgb[k] * t;
        col[3] = 1;
        streak(lines[i], lines[i] + 3, 0.0001f, 1.0f, 3.0f, SFX_K_SOLID, (float)(i % 97), 0, col);
    }
    nlines = 0;
}

/* ------------------------------------------------------------------ the shots (sfx.c) */
/* A shot of the kinds the game draws as particles along its path (sfx_28D730 kinds 2, 5, 7 and 8:
 * the lasers' red dots): sparks of its colour where it ended (its tracer and its particles are the
 * game's, drawn in high definition: beam_make, port_sfx_dot).
 * FREEFALL_SFX_TEST=<n> (testing): each shot also sets off an explosion of kind n (0 a death's
 * fireball, 1 an explosion, 2 a big one, 3 an energy hit, 4 a big one and a building destroyed,
 * 9 smoke, 10 a glow) a square wide where it ended, or a hit of kind n (5 dirt, 6 a splash, 7 metal,
 * 8 a red spray) 0.3 squares wide. */
int port_sfx_shot_ptc;                  /* sfx.c: a shot is making its particles */
#define PTC_HANDLES 1024
static unsigned char ptc_shot[PTC_HANDLES];     /* each particle group's handle: a shot's (1) */

void port_sfx_shot(fix x, fix y, fix z, fix nx, fix ny, fix nz, int color, int kind)
{
    Beam e;
    Boom *b;
    unsigned seed;
    int i, k = -1;
    static int test = -2, nshot;
    if (test == -2) {
        const char *t = getenv("FREEFALL_SFX_TEST");
        test = t && *t ? atoi(t) : -1;
    }
    (void)x;
    (void)y;
    (void)z;
    if (!port_sfx_on || !port_gl || (kind != 2 && kind != 5 && kind != 7 && kind != 8))
        return;
    seed = (unsigned)tn_ticks * 2654435761u ^ (unsigned)++nshot * 40503u;
    beam_bands(&e, color);              /* its colour, as its tracer's pieces are drawn (drawobj_29DE8C) */
    memcpy(beam_rgb, e.glow, sizeof beam_rgb);
    for (i = 0; i < BOOMS; i++)         /* its sparks where it ended: a free explosion, or the one nearest its end */
        if (!booms[i].used) {
            k = i;
            break;
        } else if (k < 0 || booms[i].t0 + booms[i].life < booms[k].t0 + booms[k].life)
            k = i;
    b = &booms[k];
    memset(b, 0, sizeof *b);
    b->used = 1;
    b->slot = -1;
    b->kind = BK_ENERGY;
    b->x = nx / 65536.0f;
    b->y = ny / 65536.0f;
    b->h = nz / 65536.0f;
    b->size = 0.12f;
    b->t0 = now_s();
    b->seed = seed ^ 0x5bd1e995u;
    b->life = 0.6f;
    memcpy(b->rgb, e.glow, sizeof b->rgb);
    b->has_rgb = 1;
    if (test == 4)                      /* (testing: a building destroyed) */
        ruin_start(b->x, b->y, 1.0f, b->seed ^ 0x777u, b->t0);
    if (test >= 0 && test <= 10) {      /* (testing: the test's number, its kind) */
        static const int tk[11] = { BK_FIRE, BK_BLAST, BK_BIG, BK_ENERGY, BK_BIG, BK_DIRT, BK_SPLASH, BK_METAL,
                                    BK_SPRAY, BK_SMOKE, BK_GLOW };
        Boom *t = &booms[(k + 1) % BOOMS];
        int hit = tk[test] > BK_N;
        memcpy(t, b, sizeof *t);
        t->kind = tk[test];
        t->size = hit ? 0.3f : 1.0f;
        t->seed ^= 0x1234567u;
        t->life = hit ? HIT_LIFE : 6.0f;
        if (hit)
            t->has_rgb = 1;             /* (the shot's colour) */
    }
}

void port_sfx_ptc(long h, int shot)
{
    if (h >= 0 && h < PTC_HANDLES)
        ptc_shot[h] = (unsigned char)(shot != 0);
}

/* drawobj.c: how the sharp view's group h is drawn: 1 a shot's dots, 2 soft particles, 0 the game's */
int port_sfx_ptc_hd(long h)
{
    if (h < 0 || h >= PTC_HANDLES || !port_sfx_active())
        return 0;
    return ptc_shot[h] ? 1 : 2;
}

/* gpufar.c port_gl_far, the game's thread, the main view caught and drawn: the view (M: the matrix
 * on (ey, height, ex), mz its offset, the viewer's place) and the fog (fog on, start, end in
 * squares, its colour number); the frame's explosions and beams made */
void port_sfx_emit(const float m[9], const float mz[3], float vx, float vy, int fog, float fs, float fe, int fc)
{
    float now = now_s(), d[BOOMS];
    int i, j, order[BOOMS], n = 0;

    if (!port_sfx_active()) {
        nbeams = 0;
        ndots = 0;
        nlines = 0;
        return;
    }
    if (now < last_now - 0.5f) {        /* the clock went back: a mission started again */
        memset(booms, 0, sizeof booms);
        memset(ruins, 0, sizeof ruins);
    }
    last_now = now;
    memcpy(M, m, sizeof M);
    memcpy(MZ, mz, sizeof MZ);
    VX = vx;
    VY = vy;
    fog_on = fog && fe > fs;
    fog_s = fs;
    fog_e = fe;
    if (fog_on) {
        long r, g, b;
        port_fx_rgb(fc, &r, &g, &b);
        fog_rgb[0] = r / 255.0f;
        fog_rgb[1] = g / 255.0f;
        fog_rgb[2] = b / 255.0f;
    }
    {   /* the view's y against its x: its rows' lengths, on (ey, height in squares, ex) */
        float r0 = sqrtf(M[0] * M[0] + 576 * M[1] * M[1] + M[2] * M[2]);
        float r1 = sqrtf(M[3] * M[3] + 576 * M[4] * M[4] + M[5] * M[5]);
        static int told;
        AY = r0 > 0 ? r1 / r0 : 1;
        if (!told) {
            told = 1;
            port_log("Special FX: the view's y %.3f of its x (M %.3f %.3f %.3f / %.3f %.3f %.3f / %.3f %.3f %.3f)\n",
                     AY, M[0], M[1], M[2], M[3], M[4], M[5], M[6], M[7], M[8]);
        }
    }
    port_gl_sfx_time(fmodf(now, 256));  /* (small: the shader's noise and flicker keep their bits) */
    for (i = 0; i < BOOMS; i++) {
        Boom *b = &booms[i];
        float v[3], w[3];
        if (!b->used)
            continue;
        if (now - b->t0 > b->life) {
            b->used = 0;
            continue;
        }
        if ((b->kind == BK_ENERGY || b->kind == BK_DIRT || b->kind == BK_METAL) && !b->has_rgb) {
            /* the colour of the beam that hit there (a hit by none: hot orange) */
            static const float orange[3] = { 1.0f, 0.62f, 0.3f };
            float best = (b->size * 2 + 0.3f) * (b->size * 2 + 0.3f);
            memcpy(b->rgb, b->kind == BK_ENERGY ? beam_rgb : orange, sizeof b->rgb);
            for (j = 0; j < nbeams; j++) {
                float dx = beams[j].b[0] - b->x, dy = beams[j].b[1] - b->y, dz = beams[j].b[2] - b->h;
                if (dx * dx + dy * dy + dz * dz < best) {
                    best = dx * dx + dy * dy + dz * dz;
                    memcpy(b->rgb, beams[j].rgb, sizeof b->rgb);
                }
            }
            b->has_rgb = 1;
        }
        w[0] = b->x;
        w[1] = b->y;
        w[2] = b->h;
        tv(w, v);
        order[n] = i;
        d[n++] = v[2];
    }
    for (i = 1; i < n; i++)             /* the farthest first */
        for (j = i; j > 0 && d[j] > d[j - 1]; j--) {
            float t = d[j];
            int o = order[j];
            d[j] = d[j - 1];
            d[j - 1] = t;
            order[j] = order[j - 1];
            order[j - 1] = o;
        }
    for (i = 0; i < RUINS; i++)         /* the ruins, first: behind their explosions */
        if (ruins[i].used && now - ruins[i].t0 < ruins[i].burn + RUIN_SMOKE)
            ruin_make(&ruins[i], now - ruins[i].t0);
    scorches_out(now);
    for (i = 0; i < n; i++)
        if (booms[order[i]].kind > BK_N)
            hit_make(&booms[order[i]], now - booms[order[i]].t0);
        else
            boom_make(&booms[order[i]], now - booms[order[i]].t0);
    for (i = 0; i < nbeams; i++)
        beam_make(&beams[i], (float)(i * 37 % 64) / 6.4f);
    nbeams = 0;
    dots_make();
    lights_out();
}
