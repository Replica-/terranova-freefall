/* gpuland.c -- Freefall: the GPU ground (FREEFALL_GPU_LAND=1, a first step of the GPU 3D view).
 *
 * While the game draws the main view's sharp picture (sharp3d.c port_s3d_render), the terrain's
 * polygon routines (weather.c) hand every polygon to port_gl_poly as well: its points in the
 * game's view space with their texels and light, its texture (64 x 64 colour numbers) and the
 * light table it is drawn through.  The game's drawing is not changed.  Each of the view's three
 * pictures (making, done, shown) has its own capture, with copies of the textures and light
 * tables it used, so the display never sees one being made and a picture it skips loses
 * nothing.  The captures come from the system's memory, not the game's heap (frame comparisons,
 * lockstep.c), as truecol.c's planes.
 *
 * The display (platform.c) then draws the picture's capture on the renderer's graphics card
 * (SDL_gpu, the device of SDL's "gpu" renderer): the points projected as the game projects them
 * but with the depth kept (w = z), so the textures and the light are interpolated
 * perspective-correct (no swimming) with a depth buffer instead of the game's far-to-near order,
 * in full colour: the light smooth between the table's rows, the texture filtered
 * (shaders/gpuland.frag.hlsl).  For now it is shown in place of the whole picture, to compare
 * with the game's (the objects, the sky and the water are not drawn yet).
 *
 * DXIL shaders only so far (Direct3D 12); without them the GPU ground stays off. */
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "gpuland.h"
#include "shaders/gpuland_vert.dxil.h"
#include "shaders/gpuland.dxil.h"
#include "shaders/gpuland_mix.dxil.h"
#include "shaders/gpuwx_vert.dxil.h"
#include "shaders/gpuwx.dxil.h"
#include "shaders/gpuobj_vert.dxil.h"
#include "shaders/gpuobj.dxil.h"
#include "shaders/gpufx_vert.dxil.h"
#include "shaders/gpufx.dxil.h"
#include "shaders/gpusfx_vert.dxil.h"
#include "shaders/gpusfx.dxil.h"
#include "shaders/gpushadow_vert.dxil.h"
#include "shaders/gpushadow.dxil.h"
#include "shaders/gpushadowobj_vert.dxil.h"
#include "shaders/gpushadowobj.dxil.h"
#include "shaders/gpushadowfx_vert.dxil.h"
#include "shaders/gpushadowfx.dxil.h"

void port_log(const char *fmt, ...);

int port_gl;
int port_gl_capturing;
unsigned port_gl_gen;                   /* captures begun */
uint16_t *port_gl_sh;
uint16_t port_gl_sh_val = 0x100;
uint16_t *port_gl_shc;
uint16_t *port_gl_fxsh;
static uint16_t *fxsh_buf;              /* the effects' shadow (port_gl_fx's callers), as sh_buf */
static size_t fxsh_n;
static int fx_used;                     /* (cleared on its first use in a drawing) */
/* ... the part of it the drawing's effects and sprites cover (their rows, as places in it: i0 ..
 * i1 - 1), and the part not cleared since an earlier drawing's (d0 .. d1 - 1): a frame's sprites,
 * thousands of trees, lie in a band of the canvas's rows; clearing and reading all of it was more
 * than drawing them */
static size_t fx_i0, fx_i1, fx_d0, fx_d1;
static volatile int fx_ready;           /* the card draws the effects: their callers may leave them out */
volatile int port_gl_ok;                /* the card has drawn the ground: the game's may be plain (weather.c) */
const uint8_t *port_gl_sh_base;
static uint16_t *sh_buf;                /* the shadow of the canvas (the game's thread) */
static size_t sh_n;

#define TEX_MAX 256                     /* textures in one picture (the planet's 64, blast marks) */
#define LT_MAX 64                       /* light tables in one picture (haze and fog levels) */
#define LT_SIZE 0x1800                  /* 24 rows of 256 */
#define TEX_SIZE 4096                   /* 64 x 64 */
#define NEAR_Z (1.0f / 64)
#define FAR_Z 8192.0f
#define MIPS 7                          /* 64 .. 1 */
#define OTEX_MAX 192                    /* objects' textures in one picture */
#define OTEX_DIM 256                    /* ... at most this wide and high (a bigger one stays the game's) */
#define OPOOL (4 << 20)                 /* ... their texels a picture, at most */
#define SLM_TEX (0x200 * 4)             /* the sun's light on the land: texels across (gpufar.c SLM_DIM) */
#define FX_MAX 160                      /* effects pack pictures kept on the card (the last used) */
#define FX_DIM 256                      /* ... at most this wide and high (a bigger one stays the game's) */
#define FX_LEVELS 9                     /* ... with mipmaps (256 .. 1: a far tree does not shimmer) */
#define FXS_MAX 4096                    /* effects (and the game's sprites) in one picture */
#define SFX_MAX (1 << 20)               /* "Special FX" vertices in one picture, at most */

/* an effects pack picture where the game placed it (port_gl_fx) */
typedef struct {
    const uint8_t *rgba;
    const void *key;
    int w, h, mirror, lit;
    float x0, y0, x1, y1, op, fit[6];
    int cast;                           /* the shadows: it casts one (a plant's, a rock's: port_gl_caster) */
    float cw[7];                        /* ... standing there on the map (east, south, height, width,
                                         * height, anchor across, down: squares) */
} FxSprite;
#define MIP_BYTES (4 * (64 * 64 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1))
#define SKY_MIPS 9                      /* the water's sky: the clouds in colour, 256 .. 1, */
#define SKY_LAYER (4 * (256 * 256 + 128 * 128 + 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1))
#define SKY_BYTES (12 * SKY_LAYER)      /* ... one layer for each distance shade */
#define FIT_BYTES (2 * 24 * 16)

/* a point as the card gets it: x, y, z, light | u, v, texture layer, light table */
typedef struct {
    float a[4], b[4];
} GpuVert;

/* an object's point: as GpuVert, plus its texture's width, height and see-through (gpuobj shaders) */
typedef struct {
    float a[4], b[4], c[4];
} GpuObjVert;

typedef struct {
    int W, H;
    int GW, GH;                         /* the card's picture (W x H times port_gl_begin's up) */
    float hw, hh;
    GpuVert *v;
    size_t nv, cap;
    int ntex, nlt;
    const uint8_t *tex_ptr[TEX_MAX];
    const uint8_t *lt_ptr[LT_MAX];
    uint8_t (*tex)[TEX_SIZE];
    const uint8_t *base_ptr[TEX_MAX];   /* a blast mark's copy (blasttm.c): the planet texture under it */
    uint8_t (*base)[TEX_SIZE];          /* ... its texels (NULL ptr: not a copy) */
    int base_layer[TEX_MAX];            /* ... and its layer (-1: none) */
    float view_x, view_y;               /* the viewer on the map (squares east, south: the burns' grain) */
    int view;                           /* the view it is (gl_views: 0 the main view, 1 .. 3 the side screens) */
    float sun[3], sun_k;                /* the shadows: toward the sun in view space, the shade's strength */
    float sun_h[2];                     /* ... its way on the map (south, east; a unit) */
    const uint8_t *slm;                 /* the sun's light on the land (port_gl_sunlight; NULL: none) */
    const uint8_t *mtm;                 /* the ground's materials' map (port_gl_matmap; NULL: none) */
    unsigned mtm_gen;
    int slm_dim;
    float slm_c0, slm_c1;
    unsigned slm_gen;
    int sun_on;                         /* ... (port_gl_sun; 0: none) */
    uint8_t (*lt)[LT_SIZE];
    unsigned long dropped;
    unsigned serial;
    int wx_kind, wx_colour;             /* the weather (port_gl_weather): -1 none, 0 rain, 1 snow */
    float wx_density, wx_wind, wx_time, cam_x, cam_y;
    int fog, fog_colour;                /* the fog for each pixel (port_gl_view) */
    int water;                          /* the card's water (port_gl_water): on, */
    PortGlSky sky;                      /* ... the sky it reflects, */
    uint32_t water_bits[8];             /* ... the colour numbers that are water, */
    const uint8_t *water_tex[64];       /* ... the textures that are water, their states, */
    uint8_t water_state[64];
    int nwater;
    uint32_t water_hist[256];           /* ... how many texels of each colour the all-water textures have */
    float water_x, water_y, water_t;    /* ... the viewer, the time */
    float fog_start, fog_end, m[9], mz[3];
    FxSprite fx[FXS_MAX];               /* the effects, in the order drawn */
    int nfx;
    GpuObjVert *ov;                     /* the objects' triangles, in the order drawn */
    size_t onv, ocap;
    int notex;
    const void *otex_key[OTEX_MAX];
    int otex_w[OTEX_MAX], otex_h[OTEX_MAX];
    size_t otex_at[OTEX_MAX];
    uint8_t *opool;                     /* their texels (OPOOL) */
    size_t opool_used;
    PortGlSfxVert *sv;                  /* "Special FX" (specialfx.c): their quads, in the order drawn */
    size_t snv, scap;
    float lights[PORT_GL_LIGHTS][8];    /* ... the lights they cast on the ground: view x, y, z, radius,
                                         * r, g, b */
    int nlights;
    float scorch[PORT_GL_SCORCH][8];    /* ... the burnt patches: from the viewer south, east, radius,
                                         * how black; seed, embers */
    int nscorch;
    float sfx_time;                     /* ... the game's time (s), their flicker */
    uint16_t *mask;                     /* W x H: what the 3D shows (1 the ground, 2 an object, 4 an effect
                                         * over it) << 8 | the canvas's colour then (port_gl_mask) */
    size_t mask_n;
    const uint8_t *canvas;
    uint32_t *refl;                     /* W x H: the water's reflections (port_gl_refl), rows refl_r0 .. */
    uint8_t *refl_c;                    /* ... each marked pixel's colour then */
    size_t refl_n;
    int refl_r0, refl_r1;
    float rsky[3];
    float *sky_rows;                    /* "True colour"'s clouds (port_gl_sky): rows 0 .. sky_h - 1 */
    int sky_h;
    uint32_t *sky_soft;                 /* ... the softened clouds and the finer layer (RGBA), */
    unsigned long sky_key;              /* ... made from this (0: none) */
    float glow[PORT_GL_GLOW];
    int ws_on;                          /* its shallows (port_gl_shallows): their field (RG), made anew
                                         * at ws_gen */
    uint8_t *ws;
    unsigned ws_gen;
    float rings[PORT_GL_RINGS * 8];     /* its rings (port_gl_water_rings) */
    int16_t *grid;                      /* High's traced places (port_gl_water_grid): x, y a sample */
    int grid_nx, grid_ny, grid_st[3];   /* ... 0 none; the samples' step, the fade's rows */
    int nrings;
    int wg_on;                          /* the water on the card (port_gl_water_gpu): its values */
    float wg[PORT_GL_WGPU];
    unsigned far_gen;                   /* the far land kept on the card (port_gl_far_draw): its mesh, 0 none */
    float far_d[2];                     /* ... its square less the viewer */
    float far_tex[64], far_lt[16];      /* ... the layers of its textures and light tables */
    float shim[PORT_GL_SHIMMERS][8];    /* the shimmering discs (port_gl_shimmer): middle, half sizes,
                                         * the offset (pixels) */
    int nshim;
} Capture;

static Capture *cur;
/* The views the card draws (the main view, slot 0, and the side screens 1 .. 3: a target's camera,
 * a drone's...): each its own targets, layers, picture and mixing state; the textures, buffers and
 * caches the pictures are made from are shared.  The code below names the view being drawn's by
 * these names (gv, set by port_gl_render and port_gl_state from the capture's or the caller's view) */
#define GL_VIEWS 4
typedef struct {
    SDL_GPUTexture *color, *depth;      /* the picture's colour and depth targets */
    SDL_GPUTexture *wx_tex, *obj_tex, *fx_tex;      /* its weather's, objects', effects' layers */
    SDL_Texture *shown;                 /* the renderer's texture of its colour target */
    int tw, th;
    unsigned drawn_serial;              /* the capture it holds, and the palette it was drawn with */
    uint32_t drawn_pal;
    SDL_GPURenderState *mix;            /* its picture put into the screen (port_gl_state) */
    SDL_GPUTexture *mix_for;
    unsigned targets_gen, mix_gen;
    float shim_v[PORT_GL_SHIMMERS][8];  /* its shimmering discs (for port_gl_state) */
    int shim_n, shim_w, shim_h;
    SDL_GPUBuffer *far_vbuf;            /* the far land kept on the card (port_gl_far_mesh): its points */
    Uint32 far_vbuf_size;
    unsigned far_gpu_gen;               /* ... the mesh they are (0: none) */
    size_t far_gpu_n;
} GlView;
static GlView gl_views[GL_VIEWS];
int port_gl_next_view;                  /* the view the next capture is (sharp3d.c: its screen's slot) */

int port_gl_cur_view(void)
{
    return cur ? cur->view : 0;
}

/* the side screens drawn by the card too (FREEFALL_GL_SIDES=0: the game's, for testing) */
int port_gl_sides(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = SDL_getenv("FREEFALL_GL_SIDES");
        on = !e || *e != '0';
    }
    return on;
}
static GlView *gv = &gl_views[0];
#define color (gv->color)
#define depth (gv->depth)
#define wx_tex (gv->wx_tex)
#define obj_tex (gv->obj_tex)
#define fx_tex (gv->fx_tex)
#define shown (gv->shown)
#define tw (gv->tw)
#define th (gv->th)
#define drawn_serial (gv->drawn_serial)
#define drawn_pal (gv->drawn_pal)
#define mix (gv->mix)
#define mix_for (gv->mix_for)
#define targets_gen (gv->targets_gen)
#define mix_gen (gv->mix_gen)
#define shim_v (gv->shim_v)
#define shim_n (gv->shim_n)
#define shim_w (gv->shim_w)
#define shim_h (gv->shim_h)
#define far_vbuf (gv->far_vbuf)
#define far_vbuf_size (gv->far_vbuf_size)
#define far_gpu_gen (gv->far_gpu_gen)
#define far_gpu_n (gv->far_gpu_n)

/* the view of the capture being made (gpufar.c keeps a far mesh for each) */
int port_gl_cur_view(void);
#define SKY_ROWS_MAX 2048               /* "True colour"'s clouds on the card (port_gl_sky): rows at most */
static float grade[260];                /* the colour settings (port_gl_grade): 256 per channel, 4 a
                                         * float4, then the colour's strength */
static unsigned serial;
static int last_tex = -1, last_lt = -1;

/* ------------------------------------------------------------------ the game's thread */
void port_gl_begin(void **slot, const uint8_t *canvas, int W, int H, long half_w, long half_h, float up)
{
    Capture *c = *slot;
    size_t n = (size_t)W * H;
    if (!port_gl || W <= 0 || H <= 0)
        return;
    if (n > sh_n) {                     /* the shadow, as big as the canvas */
        free(sh_buf);
        sh_buf = malloc(n * sizeof *sh_buf);
        sh_n = sh_buf ? n : 0;
        if (!sh_buf) {
            port_log("GPU ground: no memory for the canvas's shadow, off\n");
            port_gl = 0;
            return;
        }
    }
    memset(sh_buf, 0, n * sizeof *sh_buf);
    if (!c) {
        c = calloc(1, sizeof *c);
        if (c) {
            c->tex = malloc((size_t)TEX_MAX * TEX_SIZE);
            c->base = malloc((size_t)TEX_MAX * TEX_SIZE);
            c->lt = malloc((size_t)LT_MAX * LT_SIZE);
            c->opool = malloc(OPOOL);
        }
        if (!c || !c->tex || !c->base || !c->lt || !c->opool) {
            port_log("GPU ground: no memory for the capture, off\n");
            port_gl = 0;
            return;
        }
        *slot = c;
    }
    if (n > c->mask_n) {
        free(c->mask);
        c->mask = malloc(n * sizeof *c->mask);
        c->mask_n = c->mask ? n : 0;
    }
    c->canvas = canvas;
    c->view = port_gl_next_view >= 0 && port_gl_next_view < GL_VIEWS ? port_gl_next_view : 0;
    port_gl_sh_base = canvas;
    c->W = W;
    c->H = H;
    c->GW = up > 1 ? (int)(W * up + 0.5f) : W;
    c->GH = up > 1 ? (int)(H * up + 0.5f) : H;
    c->hw = (float)half_w;
    c->hh = (float)half_h;
    c->nv = 0;
    c->ntex = c->nlt = 0;
    c->onv = 0;
    c->notex = 0;
    c->nfx = 0;
    c->snv = 0;
    c->nlights = 0;
    c->nscorch = 0;
    c->sun_on = 0;
    c->slm = NULL;
    c->mtm = NULL;
    fx_used = 0;
    if (n > fxsh_n) {                   /* the effects' shadow */
        free(fxsh_buf);
        fxsh_buf = malloc(n * sizeof *fxsh_buf);
        fxsh_n = fxsh_buf ? n : 0;
        fx_d0 = 0;
        fx_d1 = fxsh_n;
    }
    c->opool_used = 0;
    c->fog = 0;
    c->water = 0;
    c->refl_r0 = c->refl_r1 = 0;
    c->far_gen = 0;
    c->wg_on = 0;
    c->ws_on = 0;
    c->nrings = 0;
    c->grid_nx = 0;
    c->sky_h = 0;                       /* (no clouds' rows nor glow of a picture before) */
    c->nshim = 0;
    c->wx_kind = -1;
    c->dropped = 0;
    last_tex = last_lt = -1;
    cur = c;
    port_gl_capturing = 1;
    port_gl_gen++;
    port_gl_shc = sh_buf;
    port_gl_fxsh = NULL;                /* (port_gl_fx gives it, cleared, on the drawing's first effect) */
}

int port_gl_shimmer(const uint8_t *at, int w, int h, int dx, int dy)
{
    Capture *c = cur;
    ptrdiff_t i, x;
    float *s;
    if (!c || !c->canvas || c->W <= 0 || w <= 0 || h <= 0)
        return 0;
    i = at - c->canvas;
    x = (i % c->W + c->W) % c->W;       /* (its corner may lie left of the canvas, or above it) */
    if (c->nshim == PORT_GL_SHIMMERS)
        return 1;                       /* (more than that in one picture: the rest left out) */
    s = c->shim[c->nshim++];
    s[0] = (float)x + w * 0.5f;
    s[1] = (float)((i - x) / c->W) + h * 0.5f;
    s[2] = w * 0.5f;
    s[3] = h * 0.5f;
    s[4] = (float)dx;
    s[5] = (float)dy;
    s[6] = s[7] = 0;
    return 1;
}

void port_gl_view(const float m[9], const float mz[3], int fog, float start, float end, int colour)
{
    Capture *c = cur;
    if (!c)
        return;
    c->view_x = port_gl_vx;
    c->view_y = port_gl_vy;
    memcpy(c->m, m, sizeof c->m);
    memcpy(c->mz, mz, sizeof c->mz);
    c->fog = fog && end > start;
    c->fog_start = start;
    c->fog_end = end;
    c->fog_colour = colour;
}

int port_shadows = 1;
int port_ground_variety = 1;            /* "Ground variety" (screen_variety; FREEFALL_GROUND_VARIETY=bits
                                         * 1 the colour's drift, 2 the grain, 4 the squares' turns) */
int port_wet_ground = 1;                /* the rain wets the land (FREEFALL_WET=0 turns it off for testing) */
int port_daylight = 1;                  /* "Daylight" (screen_daylight): the sky's fill in the shade, the
                                         * valleys' occlusion, the distance's blue, the colours graded */
int port_materials = 1;                 /* the ground's materials (gpufar.c ground_materials: the rain and the
                                         * sun on them; FREEFALL_MATERIALS=0 turns them off for testing) */

/* a texture the ground's variety may turn in a square's middle: one that looks the same turned
 * (grass, sand, rock, a pad's plain middle; not a shore, a transition, a road): its 8 x 8 texel
 * blocks' mean colours against those of each of its 7 turns and mirrors, the mean distance (0..441)
 * at most 36 over the whole and at most 34 over its middle (texels 8 .. 55, the part that turns;
 * a pad's stripes along an edge stay out of it).  Sorted by eye on missions 4 and 9's 119 textures */
static float turn_score(const float b[8][8][3], int lo, int hi)
{
    float worst = 0;
    int k, x, y, j;
    for (k = 1; k < 8; k++) {
        float sum = 0;
        int n = 0;
        for (y = lo; y < hi; y++)
            for (x = lo; x < hi; x++) {
                int u = k & 4 ? 7 - x : x, v = y, t;     /* (mirrored, then turned k & 3 times) */
                for (j = 0; j < (k & 3); j++)
                    t = u, u = 7 - v, v = t;
                {
                    float d0 = b[y][x][0] - b[v][u][0], d1 = b[y][x][1] - b[v][u][1], d2 = b[y][x][2] - b[v][u][2];
                    sum += sqrtf(d0 * d0 + d1 * d1 + d2 * d2);
                    n++;
                }
            }
        worst = sum / n > worst ? sum / n : worst;
    }
    return worst;
}



static int tex_uniform(const uint8_t *t, const uint32_t *pal)
{
    float b[8][8][3];
    int x, y;
    memset(b, 0, sizeof b);
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            uint32_t c = pal[t[y * 64 + x]];
            b[y >> 3][x >> 3][0] += ((c >> 16) & 255) / 64.0f;
            b[y >> 3][x >> 3][1] += ((c >> 8) & 255) / 64.0f;
            b[y >> 3][x >> 3][2] += (c & 255) / 64.0f;
        }
    if (turn_score(b, 0, 8) > 36 || turn_score(b, 1, 7) > 34)
        return 0;
    {   /* no straight lines (panels' seams, grooves): a row's or column's mean luminance away from its
         * neighbours' two either side, against the texture's own spread (over 0.9: a pad's panels) */
        float r[64], cl[64], m = 0, v = 0, worst = 0;
        int i, k;
        memset(r, 0, sizeof r);
        memset(cl, 0, sizeof cl);
        for (y = 0; y < 64; y++)
            for (x = 0; x < 64; x++) {
                uint32_t c = pal[t[y * 64 + x]];
                float l = (((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255)) / 3.0f;
                r[y] += l / 64;
                cl[x] += l / 64;
                m += l / 4096;
                v += l * l / 4096;
            }
        v = sqrtf(v - m * m > 0 ? v - m * m : 0);
        for (k = 0; k < 2; k++) {
            const float *a = k ? cl : r;
            for (i = 0; i < 64; i++) {
                float d = fabsf(a[i] - (a[(i + 2) & 63] + a[(i + 62) & 63]) / 2);
                worst = d > worst ? d : worst;
            }
        }
        return worst / (v + 4) <= 0.9f;
    }
}

int port_gl_sunlight_on(void)
{
    static int env = -1;
    if (env < 0) {
        const char *e = SDL_getenv("FREEFALL_SUNLIGHT");
        env = !e || *e != '0';
    }
    return env && port_shadows;
}

void port_gl_matmap(const uint8_t *map, unsigned gen)
{
    Capture *c = cur;
    if (!c)
        return;
    c->mtm = map;
    c->mtm_gen = gen;
}

void port_gl_sunlight(const uint8_t *map, int dim, float c0, float c1, unsigned gen)
{
    Capture *c = cur;
    if (!c)
        return;
    c->slm = map && dim == SLM_TEX ? map : NULL;
    c->slm_dim = dim;
    c->slm_c0 = c0;
    c->slm_c1 = c1;
    c->slm_gen = gen;
}

void port_gl_sun(const float d[3], float k)
{
    Capture *c = cur;
    static int env = -1;
    if (env < 0) {
        const char *e = SDL_getenv("FREEFALL_SHADOWS");
        env = !e || *e != '0';
    }
    if (!c)
        return;
    c->sun_on = d && env && port_shadows && k > 0.01f;
    if (c->sun_on) {
        memcpy(c->sun, d, sizeof c->sun);
        c->sun_k = k;
        c->sun_h[0] = port_gl_sun_h[0];
        c->sun_h[1] = port_gl_sun_h[1];
    }
}

void port_gl_weather(int kind, int colour, float density, float wind, float time, float cam_x, float cam_y)
{
    Capture *c = cur;
    if (!c)
        return;
    c->wx_kind = kind;
    c->wx_colour = colour;
    c->wx_density = density;
    c->wx_wind = wind;
    c->wx_time = time;
    c->cam_x = cam_x;
    c->cam_y = cam_y;
}

void port_gl_water(const uint32_t bits[8], const uint8_t *const *tex, const uint8_t *state, int n, const PortGlSky *sky,
                   float cam_x, float cam_y, float time)
{
    Capture *c = cur;
    if (!c)
        return;
    c->water = 1;
    memcpy(c->water_bits, bits, sizeof c->water_bits);
    c->nwater = n < 64 ? n : 64;
    memcpy(c->water_tex, tex, c->nwater * sizeof *tex);
    memcpy(c->water_state, state, c->nwater);
    {                                   /* the lake's colours: the all-water textures' texels (kept while
                                         * the textures are the same) */
        static const uint8_t *was[64];
        static int nwas = -1;
        static uint32_t hist[256];
        if (nwas != c->nwater || memcmp(was, tex, c->nwater * sizeof *tex)) {
            int i, k;
            memset(hist, 0, sizeof hist);
            for (k = 0; k < c->nwater; k++)
                if (state[k] == 1 && tex[k])
                    for (i = 0; i < 64 * 64; i++)
                        hist[tex[k][i]]++;
            memcpy(was, tex, c->nwater * sizeof *tex);
            nwas = c->nwater;
        }
        memcpy(c->water_hist, hist, sizeof hist);
    }
    c->sky = *sky;
    c->water_x = cam_x;
    c->water_y = cam_y;
    c->water_t = time;
}

void port_gl_water_gpu(const float *v, const PortGlSky *sky)
{
    Capture *c = cur;
    if (!c)
        return;
    memcpy(c->wg, v, sizeof c->wg);
    c->sky = *sky;
    c->wg_on = 1;
}

void port_gl_water_grid(const short *gx, const short *gy, int stride, int nx, int ny, int stx, int sty, int fade)
{
    Capture *c = cur;
    int x, y;
    if (!c || nx <= 0 || ny <= 0 || nx > PORT_GL_WT_W || ny > PORT_GL_WT_H)
        return;
    if (!c->grid && !(c->grid = malloc((size_t)PORT_GL_WT_W * PORT_GL_WT_H * 2 * sizeof *c->grid)))
        return;
    for (y = 0; y < ny; y++)
        for (x = 0; x < nx; x++) {
            c->grid[2 * (y * nx + x)] = gx[y * stride + x];
            c->grid[2 * (y * nx + x) + 1] = gy[y * stride + x];
        }
    c->grid_nx = nx;
    c->grid_ny = ny;
    c->grid_st[0] = stx;
    c->grid_st[1] = sty;
    c->grid_st[2] = fade;
}

void port_gl_water_rings(const float *r, int n)
{
    Capture *c = cur;
    if (!c)
        return;
    c->nrings = n < PORT_GL_RINGS ? n : PORT_GL_RINGS;
    memcpy(c->rings, r, (size_t)c->nrings * 8 * sizeof(float));
}

void port_gl_shallows(const uint8_t *dist, const uint8_t *amp, unsigned gen)
{
    Capture *c = cur;
    size_t i, n = (size_t)(PORT_WS_N + 1) * (PORT_WS_N + 1);
    if (!c || !gen)
        return;
    if (!c->ws && !(c->ws = malloc(n * 2)))
        return;
    if (c->ws_gen != gen) {             /* (each picture's copy, only when the field is new) */
        for (i = 0; i < n; i++) {
            c->ws[2 * i] = dist[i];
            c->ws[2 * i + 1] = amp[i];
        }
        c->ws_gen = gen;
    }
    c->ws_on = 1;
}

void port_gl_sky(void *capture, const float *rows, int h, const unsigned long *soft, const short *fine,
                 unsigned long key, const float *glow)
{
    Capture *c = capture;
    int i;
    if (!c)
        return;
    c->sky_h = 0;
    if (h <= 0 || h > SKY_ROWS_MAX)
        return;
    if (!c->sky_rows && !(c->sky_rows = malloc((size_t)SKY_ROWS_MAX * PORT_GL_SKYROW * sizeof(float))))
        return;
    if (!c->sky_soft && !(c->sky_soft = malloc(256 * 256 * 4)))
        return;
    memcpy(c->sky_rows, rows, (size_t)h * PORT_GL_SKYROW * sizeof(float));
    if (c->sky_key != key) {            /* (the clouds and their finer layer as RGBA: a the layer + 128) */
        for (i = 0; i < 256 * 256; i++) {
            int f = fine[i] + 128;
            c->sky_soft[i] = (uint32_t)(soft[i] >> 16 & 0xFF) | (uint32_t)(soft[i] & 0xFF00) |
                             (uint32_t)(soft[i] & 0xFF) << 16 | (uint32_t)(f < 0 ? 0 : f > 255 ? 255 : f) << 24;
        }
        c->sky_key = key;
    }
    memcpy(c->glow, glow, sizeof c->glow);
    c->sky_h = h;
}

void port_gl_grade(const uint8_t lut[256], int sat)
{
    int i;
    for (i = 0; i < 256; i++)
        grade[i] = lut[i] / 255.0f;
    grade[256] = sat / 100.0f;
}

uint32_t *port_gl_refl(int W, int r0, int r1, const float rsky[3], uint8_t **note)
{
    Capture *c = cur;
    size_t n;
    if (!c || !port_gl_refl_ok || W != c->W || r0 < 0 || r1 > c->H || r0 >= r1)
        return NULL;
    n = (size_t)c->W * c->H;
    if (n > c->refl_n) {
        free(c->refl);
        free(c->refl_c);
        c->refl = malloc(n * sizeof *c->refl);
        c->refl_c = malloc(n);
        c->refl_n = c->refl && c->refl_c ? n : 0;
        if (!c->refl_n)
            return NULL;
    }
    c->refl_r0 = r0;
    c->refl_r1 = r1;
    memcpy(c->rsky, rsky, sizeof c->rsky);
    *note = c->refl_c;
    return c->refl;
}

/* the shadows: the next sprite's caster (port_gl_caster; cast 0: none), and the sun seen where it
 * stands (port_gl_caster_seen; 1: in the sun) */
static float caster_q[8];
static int caster_on;
static float caster_seen = 1;

void port_gl_caster_seen(float seen)
{
    caster_seen = seen;
}

void port_gl_caster(const float *at)
{
    caster_on = at != NULL;
    if (at)
        memcpy(caster_q, at, sizeof caster_q);
}

/* The casters remembered (the game's thread): a plant or rock is drawn only while in view, so its
 * shadow went as the player turned away from it (one beside or behind, its shadow in front).  Each
 * caster drawn is kept by its picture and its place (they don't move), with a copy of its picture;
 * at the end of each drawing the ones not drawn that are still within CC_NEAR squares cast too (a
 * shadow-only entry: no rectangle on the canvas).  One that should have been drawn (well inside the
 * view and within CC_SEEN squares) but wasn't is gone (burnt, destroyed): forgotten. */
#define CC_MAX 8192                     /* casters kept (a power of two: an open table) */
#define CC_PICS 128                     /* their pictures' copies */
#define CC_NEAR 40.0f
#define CC_SEEN 24.0f
typedef struct {
    float at[7];                        /* as port_gl_caster's; at[3] 0: a free slot */
    int pic;                            /* its picture (cc_pic) */
    unsigned drawn;                     /* the drawing it was last drawn in */
    int mirror;
} CcRec;
static CcRec cc[CC_MAX];
static struct {
    const void *key;
    int w, h;
    uint8_t *rgba;
} cc_pic[CC_PICS];
static int cc_npic;
static unsigned cc_frame = 1, cc_map;

unsigned port_map_gen(void);            /* marks.c: the maps loaded (a new one: all forgotten) */

static unsigned cc_hash(const void *key, const float *at)
{
    unsigned h = (unsigned)(uintptr_t)key * 2654435761u;
    h ^= (unsigned)(long)(at[0] * 64) * 40503u;
    h ^= (unsigned)(long)(at[1] * 64) * 2246822519u;
    return h & (CC_MAX - 1);
}

static void cc_note(const void *key, const uint8_t *rgba, int w, int h, int mirror, const float *at)
{
    unsigned i = cc_hash(key, at), n;
    int p;
    if (cc_map != port_map_gen()) {     /* a new map: none of the old */
        memset(cc, 0, sizeof cc);
        cc_map = port_map_gen();
    }
    for (p = 0; p < cc_npic && cc_pic[p].key != key; p++)
        ;
    if (p == cc_npic) {
        if (cc_npic == CC_PICS || !(cc_pic[p].rgba = malloc((size_t)w * h * 4)))
            return;
        memcpy(cc_pic[p].rgba, rgba, (size_t)w * h * 4);
        cc_pic[p].key = key;
        cc_pic[p].w = w;
        cc_pic[p].h = h;
        cc_npic++;
    } else if (cc_pic[p].w != w || cc_pic[p].h != h)
        return;
    for (n = 0; n < CC_MAX; n++, i = (i + 1) & (CC_MAX - 1)) {
        CcRec *r = &cc[i];
        if (r->at[3] == 0 || (r->pic == p && fabsf(r->at[0] - at[0]) < 1e-3f && fabsf(r->at[1] - at[1]) < 1e-3f)) {
            memcpy(r->at, at, sizeof r->at);
            r->pic = p;
            r->drawn = cc_frame;
            r->mirror = mirror;
            return;
        }
    }
}

/* the end of a drawing: the casters kept that weren't drawn, near enough, cast too */
static void cc_cast(Capture *c)
{
    const float *m = c->m;
    unsigned i;
    if (!c->sun_on || cc_map != port_map_gen())
        return;
    for (i = 0; i < CC_MAX; i++) {
        CcRec *r = &cc[i];
        float ds, de, p[3], xr, yr;
        FxSprite *f;
        if (r->at[3] == 0 || r->drawn == cc_frame)
            continue;
        ds = r->at[1] - c->view_y;
        de = r->at[0] - c->view_x;
        if (ds * ds + de * de > CC_NEAR * CC_NEAR) {
            r->at[3] = 0;               /* (far: forgotten; drawn again when near) */
            continue;
        }
        p[0] = ds * m[0] + r->at[2] * 24 * m[1] + de * m[2] + c->mz[0];
        p[1] = ds * m[3] + r->at[2] * 24 * m[4] + de * m[5] + c->mz[1];
        p[2] = ds * m[6] + r->at[2] * 24 * m[7] + de * m[8] + c->mz[2];
        if (p[2] > 1.0f && ds * ds + de * de < CC_SEEN * CC_SEEN) {
            xr = p[0] / p[2];
            yr = p[1] / p[2];
            if (xr > -0.85f && xr < (float)c->W / c->hw - 1.15f && yr > -0.85f && yr < (float)c->H / c->hh - 1.15f) {
                r->at[3] = 0;           /* in the middle of the view and not drawn: gone */
                continue;
            }
        }
        if (c->nfx == FXS_MAX)
            break;
        f = &c->fx[c->nfx++];           /* a shadow-only entry: no rectangle */
        memset(f, 0, sizeof *f);
        f->rgba = cc_pic[r->pic].rgba;
        f->key = cc_pic[r->pic].key;
        f->w = cc_pic[r->pic].w;
        f->h = cc_pic[r->pic].h;
        f->mirror = r->mirror;
        f->cast = 1;
        memcpy(f->cw, r->at, sizeof f->cw);
    }
}

int port_gl_fx(const uint8_t *rgba, int w, int h, const void *key, float x0, float y0, float x1, float y1,
               int mirror, float op, const float *fit)
{
    Capture *c = cur;
    FxSprite *f;
    if (!c || !fx_ready || !rgba || !fxsh_buf || w <= 0 || h <= 0 || w > FX_DIM || h > FX_DIM || c->nfx == FXS_MAX)
        return 0;
    if (!fx_used) {
        if (fx_d1 > fx_d0)
            memset(fxsh_buf + fx_d0, 0, (fx_d1 - fx_d0) * sizeof *fxsh_buf);
        fx_d0 = fx_d1 = 0;
        fx_i0 = (size_t)c->W * c->H;
        fx_i1 = 0;
        fx_used = 1;
    }
    {                                   /* (its rows, on the canvas) */
        int r0 = y0 < 0 ? 0 : y0 >= c->H ? c->H : (int)y0, r1 = y1 < 0 ? 0 : y1 >= c->H ? c->H : (int)y1 + 1;
        if (r1 > c->H)
            r1 = c->H;
        if ((size_t)r0 * c->W < fx_i0)
            fx_i0 = (size_t)r0 * c->W;
        if ((size_t)r1 * c->W > fx_i1)
            fx_i1 = (size_t)r1 * c->W;
    }
    port_gl_fxsh = fxsh_buf;
    f = &c->fx[c->nfx++];
    f->rgba = rgba;
    f->key = key;
    f->w = w;
    f->h = h;
    f->mirror = mirror;
    f->x0 = x0;
    f->y0 = y0;
    f->x1 = x1;
    f->y1 = y1;
    f->op = op;
    f->lit = fit != NULL;
    f->cast = caster_on;
    if (caster_on) {
        memcpy(f->cw, caster_q, sizeof f->cw);
        if (caster_q[7] > 0.5f && !c->view)    /* (one that never moves: remembered, from the main view) */
            cc_note(key, rgba, w, h, mirror, caster_q);
    }
    caster_on = 0;
    if (fit)
        memcpy(f->fit, fit, sizeof f->fit);
    if (caster_seen < 1 && c->sun_on) {  /* in a hill's shade: the share of its colour the shade takes */
        float k = 1 - (c->sun_k < 0.5f ? c->sun_k : 0.5f) * (1 - caster_seen);
        int i;
        if (!f->lit) {                  /* (unlit: its colours as they are, times k) */
            f->fit[0] = f->fit[1] = f->fit[2] = 1;
            f->fit[3] = f->fit[4] = f->fit[5] = 0;
            f->lit = 1;
        }
        for (i = 0; i < 6; i++)
            f->fit[i] *= k;
    }
    caster_seen = 1;
    return 1;
}

/* "Special FX" (specialfx.c): n more of the frame's vertices (NULL: no room) */
PortGlSfxVert *port_gl_sfx_alloc(int n)
{
    Capture *c = cur;
    PortGlSfxVert *v;
    if (!c || n <= 0)
        return NULL;
    if (c->snv + (size_t)n > c->scap) {
        size_t cap = c->scap ? c->scap * 2 : 8192;
        PortGlSfxVert *nv;
        while (cap < c->snv + (size_t)n)
            cap *= 2;
        if (cap > SFX_MAX)
            return NULL;
        nv = realloc(c->sv, cap * sizeof *nv);
        if (!nv)
            return NULL;
        c->sv = nv;
        c->scap = cap;
    }
    v = &c->sv[c->snv];
    c->snv += (size_t)n;
    return v;
}

void port_gl_sfx_light(const float v[3], float radius, const float rgb[3])
{
    Capture *c = cur;
    float *l;
    if (!c || c->nlights == PORT_GL_LIGHTS || radius <= 0)
        return;
    l = c->lights[c->nlights++];
    l[0] = v[0];
    l[1] = v[1];
    l[2] = v[2];
    l[3] = radius;
    l[4] = rgb[0];
    l[5] = rgb[1];
    l[6] = rgb[2];
    l[7] = 0;
}

void port_gl_sfx_scorch(float dy, float dx, float radius, float k, float seed, float glow)
{
    Capture *c = cur;
    float *s;
    if (!c || c->nscorch == PORT_GL_SCORCH || radius <= 0 || k <= 0)
        return;
    s = c->scorch[c->nscorch++];
    s[0] = dy;
    s[1] = dx;
    s[2] = radius;
    s[3] = k;
    s[4] = seed;
    s[5] = glow;
    s[6] = s[7] = 0;
}

void port_gl_sfx_time(float t)
{
    if (cur)
        cur->sfx_time = t;
}

float port_gl_px(float z)
{
    Capture *c = cur;
    return c && c->hw > 0 && c->GW > 0 ? z * c->W / (c->hw * c->GW) : 0;
}

int port_gl_sfx_ready(void)
{
    return cur && port_gl_sfx_on && port_gl_ok && port_gl_working();
}

int port_gl_obj_canvas(const void *bits)
{
    return cur && bits == cur->canvas;
}

static int lt_layer(Capture *c, const uint8_t *t);
static int tex_layer(Capture *c, const uint8_t *t);

/* the far land kept on the card (port_gl_far_mesh): a few meshes, the newest published ones for
 * the pictures still to be drawn and one being made; gen 0 while it is made (the display's
 * thread copies only a published one, under far_lock) */
#define FAR_SLOTS 8                     /* (a mesh for each view, made and in use: two each and more) */
static struct {
    PortGlFarVert *v;
    size_t n, cap;
    unsigned gen;
} far_slot[FAR_SLOTS];
static SDL_Mutex *far_lock;
static unsigned far_gen_last;
static int far_making = -1;

/* FREEFALL_FRAME_TIMES: the ground textures' mipmaps and the light tables' fits made, a second */
static unsigned long gl_made_n[8];      /* mipmaps, fits, palettes seen anew; 6, 7: the time making
                                         * them took (us) and the pictures */
static uint64_t gl_blk_t0;
static void gl_made_report(void)
{
    static int on = -1;
    static uint64_t last;
    uint64_t now = SDL_GetTicksNS();
    if (on < 0)
        on = SDL_getenv("FREEFALL_FRAME_TIMES") != NULL;
    if (!on)
        return;
    if (!last)
        last = now;
    if (now - last >= 1000000000ull) {
        port_log("GPU ground: %lu mipmaps and %lu light fits made in the last second, %lu palettes, %.2f ms a picture\n",
                 gl_made_n[0], gl_made_n[1], gl_made_n[2], gl_made_n[7] ? gl_made_n[6] / 1000.0 / gl_made_n[7] : 0.0);
        memset(gl_made_n, 0, sizeof gl_made_n);
        last = now;
    }
}

PortGlFarVert *port_gl_far_mesh(size_t n, const unsigned *keep, int nkeep)
{
    int i, j, k = -1;
    if (!far_lock && !(far_lock = SDL_CreateMutex()))
        return NULL;
    SDL_LockMutex(far_lock);
    /* the oldest, not one a view still draws: taking the oldest of all, a side screen's mesh
     * (made again only when its camera moves) went to the main view's next, and that view drew
     * no far land, the fog's grey where it was, until its own was made again */
    for (i = 0; i < FAR_SLOTS; i++) {
        for (j = 0; j < nkeep && (!keep[j] || keep[j] != far_slot[i].gen); j++)
            ;
        if (j == nkeep && (k < 0 || far_slot[i].gen < far_slot[k].gen))
            k = i;
    }
    if (k < 0) {
        SDL_UnlockMutex(far_lock);
        return NULL;
    }
    far_slot[k].gen = 0;
    SDL_UnlockMutex(far_lock);
    if (n > far_slot[k].cap) {
        PortGlFarVert *v = realloc(far_slot[k].v, n * sizeof *v);
        if (!v)
            return NULL;
        far_slot[k].v = v;
        far_slot[k].cap = n;
    }
    far_making = k;
    return far_slot[k].v;
}

unsigned port_gl_far_publish(size_t n)
{
    unsigned g;
    if (far_making < 0)
        return 0;
    SDL_LockMutex(far_lock);
    far_slot[far_making].n = n;
    far_slot[far_making].gen = g = ++far_gen_last;
    SDL_UnlockMutex(far_lock);
    far_making = -1;
    return g;
}

void port_gl_far_draw(unsigned gen, float dx, float dy, const uint8_t *const *tex, int ntex, const uint8_t *const *lt,
                      int nlt)
{
    Capture *c = cur;
    int i;
    if (!c || !gen)
        return;
    for (i = 0; i < 64; i++)
        c->far_tex[i] = (float)(i < ntex && tex[i] ? tex_layer(c, tex[i]) : -1);
    for (i = 0; i < 16; i++)
        c->far_lt[i] = (float)(i < nlt && lt[i] ? lt_layer(c, lt[i]) : -1);
    c->far_d[0] = dx;
    c->far_d[1] = dy;
    c->far_gen = gen;
}

static int otex_slot(Capture *c, const void *key, const uint8_t *bits, int w, int h)
{
    int i;
    for (i = 0; i < c->notex; i++)
        if (c->otex_key[i] == key && c->otex_w[i] == w && c->otex_h[i] == h)
            return i;
    if (c->notex == OTEX_MAX || c->opool_used + (size_t)w * h > OPOOL)
        return -1;
    c->otex_key[i] = key;
    c->otex_w[i] = w;
    c->otex_h[i] = h;
    c->otex_at[i] = c->opool_used;
    memcpy(c->opool + c->opool_used, bits, (size_t)w * h);
    c->opool_used += (size_t)w * h;
    c->notex++;
    return i;
}

void port_gl_obj(const PortGlObjVert *v, int n, const uint8_t *bits, int w, int h, int trans,
                 const uint8_t *ltab, const void *key)
{
    Capture *c = cur;
    int k, j, layer, lt = -1;
    if (!c || n < 3 || w <= 0 || h <= 0 || w > OTEX_DIM || h > OTEX_DIM || c->hw <= 0 || c->hh <= 0)
        return;
    layer = otex_slot(c, key, bits, w, h);
    if (layer < 0) {
        c->dropped++;
        return;
    }
    if (ltab) {
        lt = lt_layer(c, ltab);
        if (lt < 0) {
            c->dropped++;
            return;
        }
    }
    if (c->onv + (size_t)(n - 2) * 3 > c->ocap) {
        size_t cap = c->ocap ? c->ocap * 2 : 16384;
        GpuObjVert *nv;
        while (cap < c->onv + (size_t)(n - 2) * 3)
            cap *= 2;
        nv = realloc(c->ov, cap * sizeof *nv);
        if (!nv) {
            c->dropped++;
            return;
        }
        c->ov = nv;
        c->ocap = cap;
    }
    for (k = 1; k + 1 < n; k++) {       /* a fan from the first point */
        const PortGlObjVert *p[3] = { &v[0], &v[k], &v[k + 1] };
        for (j = 0; j < 3; j++) {
            GpuObjVert *o = &c->ov[c->onv++];
            float z = p[j]->z > 1e-4f ? p[j]->z : 1e-4f;
            /* back from the canvas to the view space the ground's projection takes (w = z: the
             * texture's perspective; its size is the 3D library's, the depth unused) */
            o->a[0] = (p[j]->sx / c->hw - 1) * z;
            o->a[1] = (p[j]->sy / c->hh - 1) * z;
            o->a[2] = z;
            o->a[3] = p[j]->shade;
            o->b[0] = p[j]->u;
            o->b[1] = p[j]->v;
            o->b[2] = (float)layer;
            o->b[3] = (float)lt;
            o->c[0] = (float)w;
            o->c[1] = (float)h;
            o->c[2] = (float)(trans != 0);
            o->c[3] = 0;
        }
    }
}

void port_gl_shadow(int on)
{
    port_gl_sh = on && cur ? sh_buf : NULL;
}

void port_gl_end(void)
{
    Capture *c = cur;
    if (!c)
        return;
    port_gl_sh = NULL;
    port_gl_shc = NULL;
    port_gl_fxsh = NULL;
    if (c->mask) {                      /* the ground: drawn by the terrain, not drawn over since */
        size_t i, n = (size_t)c->W * c->H;
        const uint8_t *cv = c->canvas;
        uint16_t *mk = c->mask;
        size_t i0 = fx_used && fx_i1 > fx_i0 ? fx_i0 : n, i1 = fx_used && fx_i1 > fx_i0 ? fx_i1 : n;
        for (i = 0; i < i0; i++)        /* (branchless: the compiler makes it SSE2) */
            mk[i] = (uint16_t)(((uint8_t)sh_buf[i] == cv[i] ? sh_buf[i] & 0x300 : 0) | cv[i]);
        for (; i < i1; i++)             /* ... and an effect or sprite over it, nothing drawn there since (4) */
            mk[i] = (uint16_t)(((uint8_t)sh_buf[i] == cv[i] ? sh_buf[i] & 0x300 : 0) | cv[i] |
                               ((fxsh_buf[i] & 0x1FF) == (0x100 | cv[i]) ? 0x400 : 0));
        for (; i < n; i++)
            mk[i] = (uint16_t)(((uint8_t)sh_buf[i] == cv[i] ? sh_buf[i] & 0x300 : 0) | cv[i]);
        if (fx_used) {                  /* (to be cleared by the next drawing's first) */
            fx_d0 = fx_i0;
            fx_d1 = fx_i1;
        }
    }
    if (c->refl_r1 > c->refl_r0) {      /* the water's reflections: not drawn over since */
        size_t i = (size_t)c->refl_r0 * c->W, e = (size_t)c->refl_r1 * c->W;
        uint32_t *rf = c->refl;
        const uint8_t *rc = c->refl_c, *cv = c->canvas;
        for (; i < e; i++)
            rf[i] = rc[i] == cv[i] ? rf[i] : 0;
    }
    if (!c->view) {                     /* the shadows: the casters remembered (the main view's) */
        cc_cast(c);
        cc_frame++;
    }
    c->serial = ++serial;
    port_gl_capturing = 0;
    cur = NULL;
}

float port_gl_vx, port_gl_vy;           /* gpufar.c: the viewer on the map, before port_gl_view */

/* port_gl_blast_base: the planet texture under the next polygon's blast mark copy (NULL: none) */
static const uint8_t *next_base;

void port_gl_blast_base(const uint8_t *base)
{
    next_base = base;
}

static int tex_layer(Capture *c, const uint8_t *t)
{
    int i;
    if (last_tex >= 0 && c->tex_ptr[last_tex] == t)
        return last_tex;
    for (i = 0; i < c->ntex; i++)
        if (c->tex_ptr[i] == t)
            return last_tex = i;
    if (c->ntex == TEX_MAX)
        return -1;
    c->tex_ptr[i] = t;
    memcpy(c->tex[i], t, TEX_SIZE);
    c->base_ptr[i] = next_base;
    c->base_layer[i] = -1;
    c->ntex++;
    if (next_base) {                    /* a blast mark's copy: the clean texture its own layer too */
        const uint8_t *b = next_base;
        memcpy(c->base[i], b, TEX_SIZE);
        next_base = NULL;
        c->base_layer[i] = tex_layer(c, b);
    }
    return last_tex = i;
}

static int lt_layer(Capture *c, const uint8_t *t)
{
    int i;
    if (last_lt >= 0 && c->lt_ptr[last_lt] == t)
        return last_lt;
    for (i = 0; i < c->nlt; i++)
        if (c->lt_ptr[i] == t)
            return last_lt = i;
    if (c->nlt == LT_MAX)
        return -2;
    c->lt_ptr[i] = t;
    memcpy(c->lt[i], t, LT_SIZE);
    c->nlt++;
    return last_lt = i;
}

void port_gl_poly(const PortGlVert *v, int n, const uint8_t *tex, int colour, const uint8_t *ltab)
{
    Capture *c = cur;
    float layer, lt;
    int k, j;
    if (!c || n < 3) {
        next_base = NULL;
        return;
    }
    if (tex) {
        int l = tex_layer(c, tex);
        next_base = NULL;
        if (l < 0) {
            c->dropped++;
            return;
        }
        layer = (float)l;
    } else
        layer = (float)(-1 - (colour & 0xFF));
    if (ltab) {
        int l = lt_layer(c, ltab);
        if (l < -1) {
            c->dropped++;
            return;
        }
        lt = (float)l;
    } else
        lt = -1.0f;
    if (c->nv + (size_t)(n - 2) * 3 > c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 65536;
        GpuVert *nvp;
        while (cap < c->nv + (size_t)(n - 2) * 3)
            cap *= 2;
        nvp = realloc(c->v, cap * sizeof *nvp);
        if (!nvp) {
            c->dropped++;
            return;
        }
        c->v = nvp;
        c->cap = cap;
    }
    for (k = 1; k + 1 < n; k++) {       /* a fan from the first point */
        const PortGlVert *p[3] = { &v[0], &v[k], &v[k + 1] };
        for (j = 0; j < 3; j++) {
            GpuVert *o = &c->v[c->nv++];
            o->a[0] = p[j]->x;
            o->a[1] = p[j]->y;
            o->a[2] = p[j]->z;
            o->a[3] = p[j]->shade;
            o->b[0] = p[j]->u;
            o->b[1] = p[j]->v;
            o->b[2] = layer;
            o->b[3] = lt;
        }
    }
}

/* ------------------------------------------------------------------ the display's thread */
static SDL_Renderer *g_r;
static SDL_GPUDevice *dev;
static unsigned pic_no;                 /* the GPU pictures made (the trail's labels, FREEFALL_GPU_SYNC) */
static int gpu_sync_ms = -1;            /* FREEFALL_GPU_SYNC, read once: the pictures logged from this long */
static int gpu_sync_off;                /* ... 0: the pictures are not waited for */
static int broken;

int port_gl_working(void)
{
    return port_gl && !broken;
}

static SDL_GPUGraphicsPipeline *pipe;
static SDL_GPUGraphicsPipeline *wx_pipe;   /* the weather's particles (gpuwx shaders) */
int port_gl_wx_on;                      /* the card draws the weather: the game's drops left out */
static SDL_GPUGraphicsPipeline *sfx_pipe;  /* "Special FX" (gpusfx shaders), into the weather's layer */
static SDL_GPUBuffer *sbuf;
static Uint32 sbuf_size;
volatile int port_gl_sfx_on;            /* ... their pipeline is made */
static SDL_GPUGraphicsPipeline *obj_pipe;  /* the objects (gpuobj shaders) */
static SDL_GPUGraphicsPipeline *sh_pipe, *sho_pipe, *shf_pipe;  /* the shadows: the ground's, the objects', the
                                                                  * sprites' into the sun's map */
static SDL_GPUTexture *shmap;           /* ... the sun's depth map (SH_DIM square) */
static SDL_GPUSampler *shcmp;           /* ... its comparing sampler */
#define SH_DIM 4096
static SDL_GPUTexture *slm_tex;         /* the sun's light on the land (port_gl_sunlight), SLM_TEX square */
static unsigned slm_tex_gen;            /* ... the one it holds (0: none) */
static SDL_GPUTexture *mtm_tex;         /* the ground's materials' map (port_gl_matmap), 512 square */
static unsigned mtm_tex_gen;
static SDL_GPUTexture *otex;           /* ... their textures (256 x 256 slots) */
static SDL_GPUBuffer *obuf;
static Uint32 obuf_size;
static SDL_GPUGraphicsPipeline *fx_pipe;   /* the effects pack's pictures (gpufx shaders) */
static SDL_GPUTexture *fx_pics;        /* ... kept pictures (FX_DIM slots) */
static SDL_GPUSampler *linclamp;
static SDL_GPUBuffer *fxbuf;
static Uint32 fxbuf_size;
static const void *fx_key[FX_MAX];      /* the pictures in the slots, when each was last used */
static unsigned fx_age[FX_MAX], fx_clock;
static SDL_GPUSampler *point;
static SDL_GPUTexture *texels, *ltabs, *paltex;
static SDL_GPUTexture *colours, *fits;  /* the textures in colour (mipmapped), the rows' fits */
static SDL_GPUTexture *hdtex;           /* "Ground pack"'s textures (hdground.c: PORT_HD_SLOTS layers) */
static SDL_GPUTexture *hdntex;          /* ... their normal maps (the same layers) */
static SDL_GPUTexture *skytex;          /* the water's sky: the clouds in colour by shade, mipmapped (SKY_BYTES) */
static uint32_t sky_key;                /* ... what it was made from (0: not made) */
#define RF_W 4096                       /* the water's reflections (port_gl_refl): a canvas's at most */
#define RF_H 2048
static SDL_GPUTexture *refl_tex;        /* ... the drawing's marks (rows rf_r0 .. rf_r1 - 1 of rf_w x rf_h) */
static int rf_w, rf_h, rf_r0, rf_r1;
static float rf_sky[3];
#define SKY_ROWS SKY_ROWS_MAX           /* ... the card's texture of their rows */
static SDL_GPUTexture *sky_rows_tex, *sky_soft_tex;  /* ... each row's values (3 texels), the clouds */
static unsigned long sky_soft_key;      /* ... the clouds the texture has */
static int sky_on, sky_w, sky_h;        /* ... in the picture drawn: on, its canvas */
static float sky_glow[PORT_GL_GLOW];
static float wg_u[60 + PORT_GL_RINGS * 8];
static SDL_GPUTexture *grid_tex;        /* ... High's traced places (port_gl_water_grid) */
static SDL_GPUTexture *ws_tex;          /* ... its shallows' field (port_gl_shallows) */
static unsigned ws_tex_gen;             /* ... the field it has (0: none) */                  /* the water on the card in the picture drawn (port_gl_state's) */
volatile int port_gl_sky_ok;
volatile int port_gl_refl_ok;
#define HD_UP 4                         /* ... loaded at most in one picture */
static SDL_GPUSampler *trilin;
static SDL_GPUTextureFormat depth_fmt;
static int depth_read;                  /* the depth can be sampled ("Special FX": soft against the ground) */
static SDL_GPUBuffer *vbuf;
static Uint32 vbuf_size;
static SDL_GPUTransferBuffer *tbuf;
static Uint32 tbuf_size;
static int filter = 1;
static SDL_GPUShader *mix_sh;

/* GPU rendering cannot go on with this renderer: the game draws everything again (the weather's
 * drops, the effects) */
static void gl_off(void)
{
    broken = 1;
    port_gl_wx_on = 0;
    port_gl_sfx_on = 0;
    fx_ready = 0;
    port_gl_ok = 0;
    port_gl_refl_ok = 0;
    port_gl_sky_ok = 0;
}

static void forget(void)
{
    /* the renderer (and with it its device and textures) is gone or new: start again */
    g_r = NULL;
    dev = NULL;
    pipe = wx_pipe = obj_pipe = fx_pipe = sfx_pipe = sh_pipe = sho_pipe = shf_pipe = NULL;
    shmap = NULL;
    shcmp = NULL;
    slm_tex = NULL;
    slm_tex_gen = 0;
    mtm_tex = NULL;
    mtm_tex_gen = 0;
    sbuf = NULL;
    sbuf_size = 0;
    port_gl_sfx_on = 0;
    wx_tex = otex = obj_tex = fx_pics = fx_tex = NULL;
    linclamp = NULL;
    obuf = fxbuf = NULL;
    obuf_size = fxbuf_size = 0;
    memset(fx_key, 0, sizeof fx_key);
    port_gl_wx_on = 0;
    fx_ready = 0;
    port_gl_ok = 0;
    point = trilin = NULL;
    texels = ltabs = paltex = color = depth = colours = fits = hdtex = hdntex = skytex = refl_tex = NULL;
    sky_rows_tex = sky_soft_tex = ws_tex = grid_tex = NULL;
    ws_tex_gen = 0;
    sky_soft_key = 0;
    port_gl_refl_ok = 0;
    port_gl_sky_ok = 0;
    port_hd_forget();
    vbuf = NULL;
    tbuf = NULL;
    vbuf_size = tbuf_size = 0;
    shown = NULL;
    tw = th = 0;
    drawn_serial = 0;
    mix = NULL;
    mix_sh = NULL;
    mix_for = NULL;
    memset(gl_views, 0, sizeof gl_views);  /* (every view's: gone with the renderer) */
    gv = &gl_views[0];
}

void port_gl_shutdown(void)
{
    if (dev) {
        int v;
        for (v = 1; v < GL_VIEWS; v++) {    /* the side screens' views (the main view's below) */
            gv = &gl_views[v];          /* (the names below are gv's) */
            if (mix)
                SDL_DestroyGPURenderState(mix);
            if (shown)
                SDL_DestroyTexture(shown);
            if (color)
                SDL_ReleaseGPUTexture(dev, color);
            if (depth)
                SDL_ReleaseGPUTexture(dev, depth);
            if (wx_tex)
                SDL_ReleaseGPUTexture(dev, wx_tex);
            if (obj_tex)
                SDL_ReleaseGPUTexture(dev, obj_tex);
            if (fx_tex)
                SDL_ReleaseGPUTexture(dev, fx_tex);
            if (far_vbuf)
                SDL_ReleaseGPUBuffer(dev, far_vbuf);
        }
        gv = &gl_views[0];
        if (mix)
            SDL_DestroyGPURenderState(mix);
        if (mix_sh)
            SDL_ReleaseGPUShader(dev, mix_sh);
        if (shown)
            SDL_DestroyTexture(shown);
        if (pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, pipe);
        if (wx_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, wx_pipe);
        if (wx_tex)
            SDL_ReleaseGPUTexture(dev, wx_tex);
        if (obj_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, obj_pipe);
        if (sh_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, sh_pipe);
        if (sho_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, sho_pipe);
        if (shf_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, shf_pipe);
        if (shmap)
            SDL_ReleaseGPUTexture(dev, shmap);
        if (shcmp)
            SDL_ReleaseGPUSampler(dev, shcmp);
        if (slm_tex)
            SDL_ReleaseGPUTexture(dev, slm_tex);
        if (mtm_tex)
            SDL_ReleaseGPUTexture(dev, mtm_tex);
        if (otex)
            SDL_ReleaseGPUTexture(dev, otex);
        if (obj_tex)
            SDL_ReleaseGPUTexture(dev, obj_tex);
        if (obuf)
            SDL_ReleaseGPUBuffer(dev, obuf);
        if (fx_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, fx_pipe);
        if (sfx_pipe)
            SDL_ReleaseGPUGraphicsPipeline(dev, sfx_pipe);
        if (sbuf)
            SDL_ReleaseGPUBuffer(dev, sbuf);
        if (fx_pics)
            SDL_ReleaseGPUTexture(dev, fx_pics);
        if (fx_tex)
            SDL_ReleaseGPUTexture(dev, fx_tex);
        if (linclamp)
            SDL_ReleaseGPUSampler(dev, linclamp);
        if (fxbuf)
            SDL_ReleaseGPUBuffer(dev, fxbuf);
        if (point)
            SDL_ReleaseGPUSampler(dev, point);
        if (trilin)
            SDL_ReleaseGPUSampler(dev, trilin);
        if (colours)
            SDL_ReleaseGPUTexture(dev, colours);
        if (fits)
            SDL_ReleaseGPUTexture(dev, fits);
        if (hdtex)
            SDL_ReleaseGPUTexture(dev, hdtex);
        if (hdntex)
            SDL_ReleaseGPUTexture(dev, hdntex);
        if (skytex)
            SDL_ReleaseGPUTexture(dev, skytex);
        if (refl_tex)
            SDL_ReleaseGPUTexture(dev, refl_tex);
        if (sky_rows_tex)
            SDL_ReleaseGPUTexture(dev, sky_rows_tex);
        if (sky_soft_tex)
            SDL_ReleaseGPUTexture(dev, sky_soft_tex);
        if (ws_tex)
            SDL_ReleaseGPUTexture(dev, ws_tex);
        if (grid_tex)
            SDL_ReleaseGPUTexture(dev, grid_tex);
        if (texels)
            SDL_ReleaseGPUTexture(dev, texels);
        if (ltabs)
            SDL_ReleaseGPUTexture(dev, ltabs);
        if (paltex)
            SDL_ReleaseGPUTexture(dev, paltex);
        if (color)
            SDL_ReleaseGPUTexture(dev, color);
        if (depth)
            SDL_ReleaseGPUTexture(dev, depth);
        if (vbuf)
            SDL_ReleaseGPUBuffer(dev, vbuf);
        if (tbuf)
            SDL_ReleaseGPUTransferBuffer(dev, tbuf);
        if (far_vbuf)
            SDL_ReleaseGPUBuffer(dev, far_vbuf);
    }
    forget();
}

static SDL_GPUTexture *make_tex(SDL_GPUTextureType type, SDL_GPUTextureFormat fmt, SDL_GPUTextureUsageFlags usage,
                                int w, int h, int layers, int levels)
{
    SDL_GPUTextureCreateInfo ti;
    SDL_zero(ti);
    ti.type = type;
    ti.format = fmt;
    ti.usage = usage;
    ti.width = (Uint32)w;
    ti.height = (Uint32)h;
    ti.layer_count_or_depth = (Uint32)layers;
    ti.num_levels = (Uint32)levels;
    return SDL_CreateGPUTexture(dev, &ti);
}

static int setup(SDL_Renderer *r)
{
    SDL_GPUShaderCreateInfo si;
    SDL_GPUShader *vs, *fs;
    SDL_GPUGraphicsPipelineCreateInfo pi;
    SDL_GPUVertexBufferDescription vb;
    SDL_GPUVertexAttribute va[2];
    SDL_GPUColorTargetDescription ct;
    SDL_GPUSamplerCreateInfo sci;
    const char *f;

    dev = SDL_GetGPURendererDevice(r);
    if (!dev) {
        port_log("GPU ground: the renderer has no graphics card device (Renderer: %s), off\n", SDL_GetRendererName(r));
        return 0;
    }
    if (!(SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_DXIL)) {
        port_log("GPU ground: %s takes no DXIL shaders (only Direct3D 12 for now), off\n", SDL_GetGPUDeviceDriver(dev));
        return 0;
    }
    g_r = r;
    if ((f = SDL_getenv("FREEFALL_GPU_LAND_FILTER")) != NULL)
        filter = *f != '0';

    SDL_zero(si);
    si.format = SDL_GPU_SHADERFORMAT_DXIL;
    si.entrypoint = "main";
    si.code = gpuland_vert_dxil;
    si.code_size = gpuland_vert_dxil_len;
    si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    si.num_uniform_buffers = 1;
    vs = SDL_CreateGPUShader(dev, &si);
    SDL_zero(si);
    si.format = SDL_GPU_SHADERFORMAT_DXIL;
    si.entrypoint = "main";
    si.code = gpuland_dxil;
    si.code_size = gpuland_dxil_len;
    si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    si.num_samplers = 11;
    si.num_uniform_buffers = 1;
    fs = SDL_CreateGPUShader(dev, &si);
    if (!vs || !fs) {
        port_log("GPU ground: shaders not made (%s), off\n", SDL_GetError());
        return 0;
    }

    depth_fmt = SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                             SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
                ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT : SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    depth_read = SDL_GPUTextureSupportsFormat(dev, depth_fmt, SDL_GPU_TEXTURETYPE_2D,
                                              SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    SDL_zero(pi);
    SDL_zero(vb);
    vb.slot = 0;
    vb.pitch = sizeof(GpuVert);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_zero(va);
    va[0].location = 0;
    va[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    va[0].offset = 0;
    va[1].location = 1;
    va[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    va[1].offset = 16;
    SDL_zero(ct);
    ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = va;
    pi.vertex_input_state.num_vertex_attributes = 2;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = true;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.depth_stencil_format = depth_fmt;
    pi.target_info.has_depth_stencil_target = true;
    pipe = SDL_CreateGPUGraphicsPipeline(dev, &pi);
    SDL_ReleaseGPUShader(dev, vs);
    SDL_ReleaseGPUShader(dev, fs);
    {   /* the weather: no vertices (made from the instance), blended premultiplied, under the
         * ground's depth (hills hide it), writing none */
        SDL_GPUShader *wvs, *wfs;
        SDL_GPUGraphicsPipelineCreateInfo wi = pi;
        SDL_GPUColorTargetDescription wct = ct;
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpuwx_vert_dxil;
        si.code_size = gpuwx_vert_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        si.num_uniform_buffers = 1;
        wvs = SDL_CreateGPUShader(dev, &si);
        si.code = gpuwx_dxil;
        si.code_size = gpuwx_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        wfs = SDL_CreateGPUShader(dev, &si);
        wct.blend_state.enable_blend = true;
        wct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        wct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        wct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        wct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        wct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        wct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        wi.vertex_shader = wvs;
        wi.fragment_shader = wfs;
        SDL_zero(wi.vertex_input_state);
        wi.depth_stencil_state.enable_depth_write = false;
        wi.target_info.color_target_descriptions = &wct;
        wx_pipe = wvs && wfs ? SDL_CreateGPUGraphicsPipeline(dev, &wi) : NULL;
        if (wvs)
            SDL_ReleaseGPUShader(dev, wvs);
        if (wfs)
            SDL_ReleaseGPUShader(dev, wfs);
    }
    {   /* the objects: three attributes, drawn in the game's order (no depth), opaque */
        SDL_GPUShader *ovs, *ofs;
        SDL_GPUGraphicsPipelineCreateInfo oi = pi;
        SDL_GPUVertexBufferDescription ovb = vb;
        SDL_GPUVertexAttribute ova[3];
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpuobj_vert_dxil;
        si.code_size = gpuobj_vert_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        si.num_uniform_buffers = 1;
        ovs = SDL_CreateGPUShader(dev, &si);
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpuobj_dxil;
        si.code_size = gpuobj_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        si.num_samplers = 5;
        si.num_uniform_buffers = 1;
        ofs = SDL_CreateGPUShader(dev, &si);
        ovb.pitch = sizeof(GpuObjVert);
        ova[0] = va[0];
        ova[1] = va[1];
        ova[2] = va[1];
        ova[2].location = 2;
        ova[2].offset = 32;
        oi.vertex_shader = ovs;
        oi.fragment_shader = ofs;
        oi.vertex_input_state.vertex_buffer_descriptions = &ovb;
        oi.vertex_input_state.vertex_attributes = ova;
        oi.vertex_input_state.num_vertex_attributes = 3;
        oi.depth_stencil_state.enable_depth_test = false;
        oi.depth_stencil_state.enable_depth_write = false;
        oi.target_info.has_depth_stencil_target = false;
        oi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        obj_pipe = ovs && ofs ? SDL_CreateGPUGraphicsPipeline(dev, &oi) : NULL;
        if (ovs)
            SDL_ReleaseGPUShader(dev, ovs);
        if (ofs)
            SDL_ReleaseGPUShader(dev, ofs);
        otex = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                        OTEX_DIM, OTEX_DIM, OTEX_MAX, 1);
    }
    if (SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                     SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        /* the shadows: the ground's polygons (its points, as the ground's pipeline) and the objects'
         * (theirs, the see-through texels left out) into the sun's depth map, depth alone; biased by
         * the slope so a surface doesn't shadow itself */
        SDL_GPUShader *svs, *sfs, *ovs2, *ofs2;
        SDL_GPUGraphicsPipelineCreateInfo hi = pi;
        SDL_GPUVertexBufferDescription ovb = vb;
        SDL_GPUVertexAttribute ova[3];
        SDL_GPUSamplerCreateInfo csi;
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpushadow_vert_dxil;
        si.code_size = gpushadow_vert_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        si.num_uniform_buffers = 1;
        svs = SDL_CreateGPUShader(dev, &si);
        si.code = gpushadowobj_vert_dxil;
        si.code_size = gpushadowobj_vert_dxil_len;
        ovs2 = SDL_CreateGPUShader(dev, &si);
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpushadow_dxil;
        si.code_size = gpushadow_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        sfs = SDL_CreateGPUShader(dev, &si);
        si.code = gpushadowobj_dxil;
        si.code_size = gpushadowobj_dxil_len;
        si.num_samplers = 1;
        ofs2 = SDL_CreateGPUShader(dev, &si);
        hi.vertex_shader = svs;
        hi.fragment_shader = sfs;
        hi.target_info.num_color_targets = 0;
        hi.target_info.color_target_descriptions = NULL;
        hi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        hi.target_info.has_depth_stencil_target = true;
        hi.depth_stencil_state.enable_depth_test = true;
        hi.depth_stencil_state.enable_depth_write = true;
        hi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        hi.rasterizer_state.enable_depth_bias = true;
        hi.rasterizer_state.depth_bias_constant_factor = 2.0f;
        hi.rasterizer_state.depth_bias_slope_factor = 2.5f;
        sh_pipe = svs && sfs ? SDL_CreateGPUGraphicsPipeline(dev, &hi) : NULL;
        ovb.pitch = sizeof(GpuObjVert);
        ova[0] = va[0];
        ova[1] = va[1];
        ova[2] = va[1];
        ova[2].location = 2;
        ova[2].offset = 32;
        hi.vertex_shader = ovs2;
        hi.fragment_shader = ofs2;
        hi.vertex_input_state.vertex_buffer_descriptions = &ovb;
        hi.vertex_input_state.vertex_attributes = ova;
        hi.vertex_input_state.num_vertex_attributes = 3;
        sho_pipe = ovs2 && ofs2 ? SDL_CreateGPUGraphicsPipeline(dev, &hi) : NULL;
        {   /* the sprites': the ground's layout (two attributes), their pictures' alpha */
            SDL_GPUShader *fvs2, *ffs2;
            SDL_GPUGraphicsPipelineCreateInfo fi2 = hi;
            SDL_zero(si);
            si.format = SDL_GPU_SHADERFORMAT_DXIL;
            si.entrypoint = "main";
            si.code = gpushadowfx_vert_dxil;
            si.code_size = gpushadowfx_vert_dxil_len;
            si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
            si.num_uniform_buffers = 1;
            fvs2 = SDL_CreateGPUShader(dev, &si);
            SDL_zero(si);
            si.format = SDL_GPU_SHADERFORMAT_DXIL;
            si.entrypoint = "main";
            si.code = gpushadowfx_dxil;
            si.code_size = gpushadowfx_dxil_len;
            si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
            si.num_samplers = 1;
            ffs2 = SDL_CreateGPUShader(dev, &si);
            fi2.vertex_shader = fvs2;
            fi2.fragment_shader = ffs2;
            fi2.vertex_input_state = pi.vertex_input_state;
            shf_pipe = fvs2 && ffs2 ? SDL_CreateGPUGraphicsPipeline(dev, &fi2) : NULL;
            if (fvs2)
                SDL_ReleaseGPUShader(dev, fvs2);
            if (ffs2)
                SDL_ReleaseGPUShader(dev, ffs2);
        }
        if (svs)
            SDL_ReleaseGPUShader(dev, svs);
        if (sfs)
            SDL_ReleaseGPUShader(dev, sfs);
        if (ovs2)
            SDL_ReleaseGPUShader(dev, ovs2);
        if (ofs2)
            SDL_ReleaseGPUShader(dev, ofs2);
        mtm_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                           0x200, 0x200, 1, 1);
        slm_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                           SLM_TEX, SLM_TEX, 1, 1);
        shmap = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
                         SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, SH_DIM, SH_DIM, 1, 1);
        SDL_zero(csi);
        csi.min_filter = csi.mag_filter = SDL_GPU_FILTER_LINEAR;
        csi.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        csi.address_mode_u = csi.address_mode_v = csi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        csi.enable_compare = true;
        csi.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;   /* lit where the point is no deeper than the map */
        shcmp = SDL_CreateGPUSampler(dev, &csi);
        if (!sh_pipe || !sho_pipe || !shmap || !shcmp)
            port_log("Shadows: not made (%s), off\n", SDL_GetError());
    }
    if (depth_read) {   /* "Special FX": three attributes, premultiplied into the weather's layer
         * (alpha 0: light added); no depth target: the shader reads the ground's depth and fades
         * each one out as it nears the ground (no hard line where a puff meets it) */
        SDL_GPUShader *svs, *sfs;
        SDL_GPUGraphicsPipelineCreateInfo xi = pi;
        SDL_GPUVertexBufferDescription svb = vb;
        SDL_GPUVertexAttribute sva[3];
        SDL_GPUColorTargetDescription sct = ct;
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpusfx_vert_dxil;
        si.code_size = gpusfx_vert_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        si.num_uniform_buffers = 1;
        svs = SDL_CreateGPUShader(dev, &si);
        si.code = gpusfx_dxil;
        si.code_size = gpusfx_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        si.num_samplers = 1;
        sfs = SDL_CreateGPUShader(dev, &si);
        svb.pitch = sizeof(PortGlSfxVert);
        sva[0] = va[0];
        sva[1] = va[1];
        sva[2] = va[1];
        sva[2].location = 2;
        sva[2].offset = 32;
        sct.blend_state.enable_blend = true;
        sct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        sct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        sct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        sct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        sct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        sct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        xi.vertex_shader = svs;
        xi.fragment_shader = sfs;
        xi.vertex_input_state.vertex_buffer_descriptions = &svb;
        xi.vertex_input_state.vertex_attributes = sva;
        xi.vertex_input_state.num_vertex_attributes = 3;
        xi.depth_stencil_state.enable_depth_test = false;
        xi.depth_stencil_state.enable_depth_write = false;
        xi.target_info.has_depth_stencil_target = false;
        xi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        xi.target_info.color_target_descriptions = &sct;
        sfx_pipe = svs && sfs ? SDL_CreateGPUGraphicsPipeline(dev, &xi) : NULL;
        if (svs)
            SDL_ReleaseGPUShader(dev, svs);
        if (sfs)
            SDL_ReleaseGPUShader(dev, sfs);
    }
    {   /* the effects: four attributes, premultiplied over each other in the game's order */
        SDL_GPUShader *fvs, *ffs;
        SDL_GPUGraphicsPipelineCreateInfo fi = pi;
        SDL_GPUVertexBufferDescription fvb = vb;
        SDL_GPUVertexAttribute fva[4];
        SDL_GPUColorTargetDescription fct = ct;
        SDL_GPUSamplerCreateInfo lsi;
        int k;
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpufx_vert_dxil;
        si.code_size = gpufx_vert_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        si.num_uniform_buffers = 1;
        fvs = SDL_CreateGPUShader(dev, &si);
        SDL_zero(si);
        si.format = SDL_GPU_SHADERFORMAT_DXIL;
        si.entrypoint = "main";
        si.code = gpufx_dxil;
        si.code_size = gpufx_dxil_len;
        si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        si.num_samplers = 1;
        ffs = SDL_CreateGPUShader(dev, &si);
        fvb.pitch = 64;
        for (k = 0; k < 4; k++) {
            fva[k] = va[0];
            fva[k].location = (Uint32)k;
            fva[k].offset = (Uint32)(16 * k);
        }
        fct.blend_state.enable_blend = true;
        fct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        fct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        fct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        fct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        fct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        fct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        fi.vertex_shader = fvs;
        fi.fragment_shader = ffs;
        fi.vertex_input_state.vertex_buffer_descriptions = &fvb;
        fi.vertex_input_state.vertex_attributes = fva;
        fi.vertex_input_state.num_vertex_attributes = 4;
        fi.target_info.color_target_descriptions = &fct;
        fi.depth_stencil_state.enable_depth_test = false;
        fi.depth_stencil_state.enable_depth_write = false;
        fi.target_info.has_depth_stencil_target = false;
        fi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        fx_pipe = fvs && ffs ? SDL_CreateGPUGraphicsPipeline(dev, &fi) : NULL;
        if (fvs)
            SDL_ReleaseGPUShader(dev, fvs);
        if (ffs)
            SDL_ReleaseGPUShader(dev, ffs);
        fx_pics = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                           SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, FX_DIM, FX_DIM, FX_MAX,
                           FX_LEVELS);
        SDL_zero(lsi);
        lsi.min_filter = lsi.mag_filter = SDL_GPU_FILTER_LINEAR;
        lsi.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;     /* (the effects' mipmaps, a little
                                                                 * sharper than the average) */
        lsi.max_lod = 16;
        lsi.mip_lod_bias = -0.5f;
        lsi.address_mode_u = lsi.address_mode_v = lsi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        linclamp = SDL_CreateGPUSampler(dev, &lsi);
        memset(fx_key, 0, sizeof fx_key);
    }
    if (!pipe) {
        port_log("GPU ground: pipeline not made (%s), off\n", SDL_GetError());
        return 0;
    }

    SDL_zero(sci);
    sci.min_filter = sci.mag_filter = SDL_GPU_FILTER_NEAREST;
    sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sci.address_mode_u = sci.address_mode_v = sci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    point = SDL_CreateGPUSampler(dev, &sci);
    sci.min_filter = sci.mag_filter = SDL_GPU_FILTER_LINEAR;
    sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    sci.address_mode_u = sci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    sci.max_lod = 16;
    sci.enable_anisotropy = true;       /* the ground seen at a low angle: sharp along it, not smeared */
    sci.max_anisotropy = 8;
    trilin = SDL_CreateGPUSampler(dev, &sci);
    colours = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                       64, 64, TEX_MAX, MIPS);
    fits = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                    2, 24, LT_MAX, 1);
    texels = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, 64, 64, TEX_MAX, 1);
    ltabs = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, 256, 24, LT_MAX, 1);
    paltex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, 256, 1, 1, 1);
    skytex = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                      256, 256, 12, SKY_MIPS);
    sky_key = 0;
    refl_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                        RF_W, RF_H, 1, 1);
    sky_rows_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
                            SDL_GPU_TEXTUREUSAGE_SAMPLER, 3, SKY_ROWS, 1, 1);
    sky_soft_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                            256, 256, 1, 1);
    sky_soft_key = 0;
    ws_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                      PORT_WS_N + 1, PORT_WS_N + 1, 1, 1);
    ws_tex_gen = 0;
    grid_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R16G16_INT, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                        PORT_GL_WT_W, PORT_GL_WT_H, 1, 1);
    hdtex = make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                     PORT_HD_DIM, PORT_HD_DIM, PORT_HD_SLOTS, PORT_HD_MIPS);
    if (!hdtex)
        port_log("GPU ground: no room for a ground pack's textures (%s)\n", SDL_GetError());
    hdntex = hdtex ? make_tex(SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                              PORT_HD_DIM, PORT_HD_DIM, PORT_HD_SLOTS, PORT_HD_MIPS) : NULL;
    if (!point || !trilin || !texels || !ltabs || !paltex || !colours || !fits || !skytex || !refl_tex || !sky_rows_tex ||
        !sky_soft_tex || !ws_tex || !grid_tex) {
        port_log("GPU ground: textures not made (%s), off\n", SDL_GetError());
        return 0;
    }
    port_gl_wx_on = wx_pipe != NULL;
    port_gl_sfx_on = sfx_pipe != NULL;
    fx_ready = fx_pipe && fx_pics && linclamp;
    port_log("GPU rendering: on (%s, depth %s, texture filter %s, weather %s)\n", SDL_GetGPUDeviceDriver(dev),
             depth_fmt == SDL_GPU_TEXTUREFORMAT_D32_FLOAT ? "32-bit float" : "24-bit", filter ? "on" : "off",
             wx_pipe ? "on" : "the game's");
    return 1;
}

/* the picture's size: the card's colour and depth targets and the renderer's texture of the
 * colour one */
static int targets(int W, int H)
{
    SDL_PropertiesID p;
    if (shown && tw == W && th == H)
        return 1;
    if (shown)                          /* (the draws queued that sample them first) */
        SDL_FlushRenderer(g_r);
    targets_gen++;
    if (shown)
        SDL_DestroyTexture(shown);
    if (color)
        SDL_ReleaseGPUTexture(dev, color);
    if (depth)
        SDL_ReleaseGPUTexture(dev, depth);
    if (wx_tex)
        SDL_ReleaseGPUTexture(dev, wx_tex);
    if (obj_tex)
        SDL_ReleaseGPUTexture(dev, obj_tex);
    if (fx_tex)
        SDL_ReleaseGPUTexture(dev, fx_tex);
    shown = NULL;
    color = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                     SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, W, H, 1, 1);
    depth = make_tex(SDL_GPU_TEXTURETYPE_2D, depth_fmt,
                     SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | (depth_read ? SDL_GPU_TEXTUREUSAGE_SAMPLER : 0), W, H, 1, 1);
    wx_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, W, H, 1, 1);
    obj_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                       SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, W, H, 1, 1);
    fx_tex = make_tex(SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, W, H, 1, 1);
    if (!color || !depth || !wx_tex || !obj_tex || !fx_tex)
        return 0;
    p = SDL_CreateProperties();
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_ABGR8888);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, W);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, H);
    SDL_SetPointerProperty(p, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, color);
    shown = SDL_CreateTextureWithProperties(g_r, p);
    SDL_DestroyProperties(p);
    if (!shown) {
        port_log("GPU ground: the picture's texture not made (%s)\n", SDL_GetError());
        return 0;
    }
    SDL_SetTextureBlendMode(shown, SDL_BLENDMODE_NONE);
    tw = W;
    th = H;
    return 1;
}

static int buffers(Uint32 vbytes, Uint32 tbytes)
{
    if (vbytes > vbuf_size) {
        SDL_GPUBufferCreateInfo bi;
        if (vbuf)
            SDL_ReleaseGPUBuffer(dev, vbuf);
        SDL_zero(bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = vbytes + vbytes / 2;
        vbuf = SDL_CreateGPUBuffer(dev, &bi);
        vbuf_size = vbuf ? bi.size : 0;
    }
    if (tbytes > tbuf_size) {
        SDL_GPUTransferBufferCreateInfo ti;
        if (tbuf)
            SDL_ReleaseGPUTransferBuffer(dev, tbuf);
        SDL_zero(ti);
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = tbytes + tbytes / 2;
        tbuf = SDL_CreateGPUTransferBuffer(dev, &ti);
        tbuf_size = tbuf ? ti.size : 0;
    }
    return vbuf && tbuf;
}

/* the water's sky (SKY_BYTES at d): for each of the 12 distance shades the cloud layer in colour
 * (its colour numbers through the shade's row and the palette), and its mipmaps down to 1 x 1, so
 * the water's reflection of far clouds is their blur, not specks */
static void make_sky(uint8_t *d, const PortGlSky *sky, const uint32_t *pal)
{
    static uint8_t a[256 * 256 * 4], b[128 * 128 * 4];
    int k, i, n, x, y;
    for (k = 0; k < 12; k++) {
        uint8_t *o = d + (size_t)k * SKY_LAYER;
        for (i = 0; i < 256 * 256; i++) {
            uint32_t c = pal[sky->shade[k][sky->cloud[i]]];
            a[i * 4 + 0] = (uint8_t)(c >> 16);
            a[i * 4 + 1] = (uint8_t)(c >> 8);
            a[i * 4 + 2] = (uint8_t)c;
            a[i * 4 + 3] = 255;
        }
        memcpy(o, a, 256 * 256 * 4);
        o += 256 * 256 * 4;
        for (n = 128; n >= 1; n /= 2) {         /* each level the mean of the one before's 2 x 2 */
            for (y = 0; y < n; y++)
                for (x = 0; x < n; x++)
                    for (i = 0; i < 4; i++)
                        b[(y * n + x) * 4 + i] = (uint8_t)((a[((2 * y) * 2 * n + 2 * x) * 4 + i] +
                                                            a[((2 * y) * 2 * n + 2 * x + 1) * 4 + i] +
                                                            a[((2 * y + 1) * 2 * n + 2 * x) * 4 + i] +
                                                            a[((2 * y + 1) * 2 * n + 2 * x + 1) * 4 + i] + 2) >> 2);
            memcpy(o, b, (size_t)n * n * 4);
            memcpy(a, b, (size_t)n * n * 4);
            o += (size_t)n * n * 4;
        }
    }
}

/* a texture's colours (64 x 64 colour numbers through the palette) and its mipmaps down to 1 x 1,
 * one after the other (MIP_BYTES); a blast mark's copy (base: the planet texture under it) has
 * alpha 0 where the mark changed the texel, the mask the card smooths (gpuland.frag.hlsl) */
static void make_mips(uint8_t *d, const uint8_t *idx, const uint8_t *base, const uint32_t *pal)
{
    int i, x, y, n = 64;
    for (i = 0; i < 64 * 64; i++) {
        uint32_t c = pal[idx[i]];
        d[i * 4 + 0] = (uint8_t)(c >> 16);
        d[i * 4 + 1] = (uint8_t)(c >> 8);
        d[i * 4 + 2] = (uint8_t)c;
        d[i * 4 + 3] = base && base[i] != idx[i] ? 0 : 255;
    }
    while (n > 1) {
        uint8_t *s = d, *o = d + (size_t)n * n * 4;
        int h = n / 2, k;
        for (y = 0; y < h; y++)
            for (x = 0; x < h; x++)
                for (k = 0; k < 4; k++) {
                    const uint8_t *a = s + ((size_t)(2 * y) * n + 2 * x) * 4 + k;
                    o[((size_t)y * h + x) * 4 + k] = (uint8_t)((a[0] + a[4] + a[n * 4] + a[n * 4 + 4] + 2) / 4);
                }
        d = o;
        n = h;
    }
}

/* each row of a light table as colour * a + b per channel (least squares over the colours, each
 * weighted by how many texels of this picture's textures have it: the far land's mipmaps mix
 * those, and a fit over the whole palette missed the haze rows' grey); row r's a at texel (0, r),
 * b at (1, r), RGBA floats */
static void make_fit(float *d, const uint8_t *lt, const uint32_t *pal, const double *wt)
{
    int r, c, k;
    for (r = 0; r < 24; r++)
        for (k = 0; k < 3; k++) {
            int sh = 16 - 8 * k;
            double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, a, b;
            for (c = 0; c < 256; c++) {
                double x = ((pal[c] >> sh) & 255) / 255.0, y = ((pal[lt[r * 256 + c]] >> sh) & 255) / 255.0, w = wt[c];
                sw += w;
                sx += w * x;
                sy += w * y;
                sxx += w * x * x;
                sxy += w * x * y;
            }
            a = sxx * sw - sx * sx > 1e-9 ? (sxy * sw - sx * sy) / (sxx * sw - sx * sx) : 0;
            b = sw > 0 ? (sy - a * sx) / sw : 0;
            d[(r * 2 + 0) * 4 + k] = (float)a;
            d[(r * 2 + 1) * 4 + k] = (float)b;
        }
    for (r = 0; r < 24; r++)
        d[(r * 2 + 0) * 4 + 3] = d[(r * 2 + 1) * 4 + 3] = 0;
}

/* the mipmaps and the fits made before (they were made again every picture: a third of the
 * display's work, its light tables' least squares in doubles): by a hash of what they are made
 * from (the texture or light table, the palette, for a fit the textures' colour weights) */
#define MADE_N 512
static struct {
    uint32_t key;
    int fit;
    void *d;
} made[MADE_N];
static unsigned made_next;

static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--)
        h = (h ^ *b++) * 16777619u;
    return h;
}

/* the made one of key (fit: a fit's, else a mipmap's), else NULL (then *slot: where to keep it) */
static void *made_get(uint32_t key, int fit, int *slot)
{
    uint32_t h = (key * 2654435761u) % MADE_N, k;
    for (k = 0; k < 8; k++, h = (h + 1) % MADE_N)
        if (made[h].d && made[h].key == key && made[h].fit == fit)
            return made[h].d;
    *slot = -1;                         /* (the round's next place, taken by made_put: advanced on
                                         * each miss, it went round all 512 in a fifth of a second in
                                         * the rain and nothing stayed) */
    return NULL;
}

static void *made_put(int slot, uint32_t key, int fit, size_t n)
{
    uint32_t h = (key * 2654435761u) % MADE_N, k;
    for (k = 0; k < 8 && made[h].d && made[h].key != key; k++, h = (h + 1) % MADE_N)
        ;
    if (k == 8)                         /* (all 8 places taken: the round's next one) */
        h = slot >= 0 ? (uint32_t)slot : (uint32_t)(made_next++ % MADE_N);
    if (!made[h].d || made[h].fit != fit) {
        free(made[h].d);
        made[h].d = malloc(n);
    }
    made[h].key = key;
    made[h].fit = fit;
    return made[h].d;
}

/* the weather (gpuwx shaders): its layer cleared, and the particles drawn into it under the
 * ground's depth.  A square of the map is about 8 m (a unit 2 m tall stands a quarter of one): the
 * rain falls at about 9 m a second, the snow at about 1 */
static void weather_pass(SDL_GPUCommandBuffer *cmd, const Capture *c, const float *cam, const uint32_t *pal)
{
    SDL_GPUColorTargetInfo wti;
    SDL_GPUDepthStencilTargetInfo wdi;
    SDL_GPURenderPass *wp;
    /* (not in a side screen: a target's camera is a strong telephoto, and the drops a step from its
     * lens, magnified to the whole screen, thousands of them at the sharp 3D's size, took the card
     * seconds a picture; Windows reset it (DXGI_ERROR_DEVICE_HUNG) and the game crashed in SDL's
     * next call (mission 5, the rain, the target camera back after the F4 orders).  The owner: the
     * target camera kept simple, no rain nor effects; the game's own drops are not drawn there
     * either while the card draws the weather, sharp3d.c port_s3d_drop) */
    static int side_wx = -1;            /* testing: FREEFALL_GL_SIDE_WX=1, as before (the weather and
                                         * Special FX in the side screens too) */
    int draw, sfx;
    if (side_wx < 0)
        side_wx = SDL_getenv("FREEFALL_GL_SIDE_WX") != NULL;
    draw = wx_pipe && (c->wx_kind == 0 || c->wx_kind == 1) && (!c->view || side_wx);
    sfx = sfx_pipe && sbuf && c->snv && (!c->view || side_wx);  /* "Special FX", after the weather in its layer */
    SDL_GPUColorTargetInfo sti;
    SDL_zero(wti);
    wti.texture = wx_tex;
    wti.load_op = SDL_GPU_LOADOP_CLEAR;
    wti.store_op = SDL_GPU_STOREOP_STORE;
    SDL_zero(wdi);
    wdi.texture = depth;
    wdi.load_op = SDL_GPU_LOADOP_LOAD;
    wdi.store_op = SDL_GPU_STOREOP_DONT_CARE;
    wdi.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    wdi.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    wdi.store_op = sfx ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;  /* (read by Special FX) */
    wp = SDL_BeginGPURenderPass(cmd, &wti, 1, draw ? &wdi : NULL);
    if (draw) {
        const float *a = c->m;
        float u[52], f[8], c1 = a[1] * a[1] + a[4] * a[4] + a[7] * a[7];
        float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) +
                    a[2] * (a[3] * a[7] - a[4] * a[6]);
        float rx = 0, ry = 0, rl, fall, snow = (float)c->wx_kind;
        uint32_t col = pal[c->wx_colour & 0xFF];
        Uint32 n;
        int i;
        if (det != 0) {                 /* the view's right on the map (its inverse's first column) */
            ry = (a[4] * a[8] - a[5] * a[7]) / det;     /* ey */
            rx = (a[3] * a[7] - a[4] * a[6]) / det;     /* ex */
        }
        rl = sqrtf(rx * rx + ry * ry);
        if (rl > 0) {
            rx /= rl;
            ry /= rl;
        }
        fall = snow ? 0.13f : 1.6f;
        memset(u, 0, sizeof u);
        for (i = 0; i < 4; i++)
            u[i] = cam[i];
        u[4] = cam[4];
        u[5] = cam[5];
        for (i = 0; i < 3; i++) {
            u[8 + i] = a[i];
            u[12 + i] = a[3 + i];
            u[16 + i] = a[6 + i];
            u[20 + i] = c->mz[i];
        }
        u[24] = c->cam_x;
        u[25] = c->cam_y;
        u[26] = c1 > 0 ? -(c->mz[0] * a[1] + c->mz[1] * a[4] + c->mz[2] * a[7]) / c1 : 0;    /* the viewer's height */
        u[27] = c->wx_time;
        u[28] = snow;
        u[29] = snow ? 10.0f : 14.0f;   /* the box across, its height (squares) */
        u[30] = snow ? 3.0f : 4.0f;
        u[32] = rx * c->wx_wind * fall; /* the game's drift: across the view */
        u[33] = ry * c->wx_wind * fall;
        u[34] = fall;
        u[35] = 0.12f;                  /* the streak: where the drop was 120 ms ago (the eye's blur) */
        u[36] = 0.014f;                 /* a flake (squares) */
        u[37] = 1.3f + c->GW / 1200.0f; /* a streak's width (pixels) */
        u[38] = (float)c->GW;
        u[39] = (float)c->GH;
        f[0] = (((col >> 16) & 255) / 255.0f) * 0.5f + 0.5f;    /* the game's drop colour, lighter */
        f[1] = (((col >> 8) & 255) / 255.0f) * 0.5f + 0.5f;
        f[2] = ((col & 255) / 255.0f) * 0.5f + 0.5f;
        f[3] = snow ? 1.0f : 0.5f;
        f[4] = snow;
        f[5] = f[6] = f[7] = 0;
        n = (Uint32)((snow ? 14000 : 8000) * c->wx_density);
        SDL_BindGPUGraphicsPipeline(wp, wx_pipe);
        SDL_PushGPUVertexUniformData(cmd, 0, u, sizeof u);
        SDL_PushGPUFragmentUniformData(cmd, 0, f, sizeof f);
        { PORT_DRED_MARK(cmd, "weather"); SDL_DrawGPUPrimitives(wp, 6, n, 0, 0); }
    }
    SDL_EndGPURenderPass(wp);
    if (sfx) {                          /* a pass of their own: the depth read, not a target */
        SDL_GPUBufferBinding bb = { sbuf, 0 };
        SDL_GPUTextureSamplerBinding db = { depth, point };
        float t[8] = { c->sfx_time, cam[4], cam[5], 0, (float)c->GW, (float)c->GH, 0, 0 };
        SDL_zero(sti);
        sti.texture = wx_tex;
        sti.load_op = SDL_GPU_LOADOP_LOAD;
        sti.store_op = SDL_GPU_STOREOP_STORE;
        wp = SDL_BeginGPURenderPass(cmd, &sti, 1, NULL);
        SDL_BindGPUGraphicsPipeline(wp, sfx_pipe);
        SDL_BindGPUVertexBuffers(wp, 0, &bb, 1);
        SDL_BindGPUFragmentSamplers(wp, 0, &db, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, cam, 8 * sizeof(float));
        SDL_PushGPUFragmentUniformData(cmd, 0, t, sizeof t);
        { PORT_DRED_MARK(cmd, "special fx"); SDL_DrawGPUPrimitives(wp, (Uint32)c->snv, 1, 0, 0); }
        SDL_EndGPURenderPass(wp);
    }
}

/* the effects (port_gl_fx): each picture's slot on the card, uploading the ones it lacks (the
 * slot used longest ago makes room; not one this picture uses: then the effect is left out) */
static int fx_slot[FXS_MAX];
static int fx_new[FXS_MAX], fx_nnew, fx_lost;    /* (fx_lost: left out, no slot) */

static Uint32 fx_prepare(const Capture *c)
{
    Uint32 bytes = 0;
    int i, k;
    fx_clock++;
    fx_nnew = fx_lost = 0;
    for (i = 0; i < c->nfx; i++) {
        const FxSprite *f = &c->fx[i];
        int best = -1;
        for (k = 0; k < FX_MAX; k++)
            if (fx_key[k] == f->key)
                break;
        if (k == FX_MAX) {
            for (k = 0; k < FX_MAX; k++)
                if (fx_age[k] != fx_clock && (best < 0 || !fx_key[k] || fx_age[k] < fx_age[best]))
                    best = k;
            k = best;
            if (k >= 0) {
                fx_key[k] = f->key;
                fx_new[fx_nnew++] = i;
                bytes += FX_DIM * FX_DIM * 4;
            }
        }
        fx_slot[i] = k;
        if (k >= 0)
            fx_age[k] = fx_clock;
        else
            fx_lost++;
    }
    return bytes + (Uint32)c->nfx * 6 * (64 + 32);
}

/* their new pictures and their rectangles into the transfer buffer at m */
static void fx_fill(const Capture *c, uint8_t *m)
{
    int i, j;
    float *v;
    for (i = 0; i < fx_nnew; i++) {      /* (each in its whole slot: see-through beyond it) */
        const FxSprite *f = &c->fx[fx_new[i]];
        memset(m, 0, (size_t)FX_DIM * FX_DIM * 4);
        for (j = 0; j < f->h; j++)
            memcpy(m + (size_t)j * FX_DIM * 4, f->rgba + (size_t)j * f->w * 4, (size_t)f->w * 4);
        m += (size_t)FX_DIM * FX_DIM * 4;
    }
    v = (float *)m;
    for (i = 0; i < c->nfx; i++) {
        const FxSprite *f = &c->fx[i];
        static const float q[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        float us = (float)f->w / FX_DIM, vs = (float)f->h / FX_DIM;
        for (j = 0; j < 6; j++, v += 16) {
            float qx = q[j][0], qy = q[j][1];
            memset(v, 0, 16 * sizeof *v);
            if (fx_slot[i] < 0)         /* (no slot: left out, off the canvas) */
                continue;
            v[0] = f->x0 + (f->x1 - f->x0) * qx;
            v[1] = f->y0 + (f->y1 - f->y0) * qy;
            v[2] = (float)fx_slot[i];
            v[4] = (f->mirror ? 1 - qx : qx) * us;
            v[5] = qy * vs;
            v[8] = f->fit[0];
            v[9] = f->fit[1];
            v[10] = f->fit[2];
            v[11] = f->op;
            v[12] = f->fit[3];
            v[13] = f->fit[4];
            v[14] = f->fit[5];
            v[15] = (float)f->lit;
        }
    }
    for (i = 0; i < c->nfx; i++) {      /* the shadows' casters (degenerate where none): x, y, z; u, v, slot */
        const FxSprite *f = &c->fx[i];
        static const int q[6] = { 0, 1, 2, 0, 2, 3 };
        static const float qu[4] = { 0, 1, 1, 0 }, qv[4] = { 1, 1, 0, 0 };
        float us = (float)f->w / FX_DIM, vs = (float)f->h / FX_DIM;
        float cq[4][3];
        if (f->cast) {                  /* the picture stood upright at its place, side-on to the sun */
            const float *m = c->m, *a = f->cw;
            float ps = -c->sun_h[1], pe = c->sun_h[0];
            int k2;
            for (k2 = 0; k2 < 4; k2++) {
                float across = (k2 == 0 || k2 == 3 ? -a[5] : 1 - a[5]) * a[3];
                float up = (k2 < 2 ? -(1 - a[6]) : a[6]) * a[4];
                float s_ = a[1] - c->view_y + ps * across, e_ = a[0] - c->view_x + pe * across, h_ = (a[2] + up) * 24;
                cq[k2][0] = s_ * m[0] + h_ * m[1] + e_ * m[2] + c->mz[0];
                cq[k2][1] = s_ * m[3] + h_ * m[4] + e_ * m[5] + c->mz[1];
                cq[k2][2] = s_ * m[6] + h_ * m[7] + e_ * m[8] + c->mz[2];
            }
        }
        for (j = 0; j < 6; j++, v += 8) {
            int k = q[j];
            memset(v, 0, 8 * sizeof *v);
            if (fx_slot[i] < 0 || !f->cast || !c->sun_on)
                continue;
            v[0] = cq[k][0];
            v[1] = cq[k][1];
            v[2] = cq[k][2];
            v[4] = (f->mirror ? 1 - qu[k] : qu[k]) * us;
            v[5] = qv[k] * vs;
            v[6] = (float)fx_slot[i];
        }
    }
}

static void fx_upload(const Capture *c, SDL_GPUCopyPass *cp, Uint32 off)
{
    int i;
    for (i = 0; i < fx_nnew; i++) {
        SDL_GPUTextureTransferInfo src = { tbuf, off, FX_DIM, FX_DIM };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = fx_pics;
        dst.layer = (Uint32)fx_slot[fx_new[i]];
        dst.w = FX_DIM;
        dst.h = FX_DIM;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        off += FX_DIM * FX_DIM * 4;
    }
    if (c->nfx) {
        SDL_GPUTransferBufferLocation src = { tbuf, off };
        SDL_GPUBufferRegion dst = { fxbuf, 0, (Uint32)c->nfx * 6 * (64 + 32) };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
}

static void fx_pass(SDL_GPUCommandBuffer *cmd, const Capture *c)
{
    SDL_GPUColorTargetInfo ti;
    SDL_GPURenderPass *rp;
    SDL_zero(ti);
    ti.texture = fx_tex;
    ti.load_op = SDL_GPU_LOADOP_CLEAR;
    ti.store_op = SDL_GPU_STOREOP_STORE;
    rp = SDL_BeginGPURenderPass(cmd, &ti, 1, NULL);
    if (fx_pipe && fx_pics && linclamp && c->nfx) {
        SDL_GPUTextureSamplerBinding sb = { fx_pics, linclamp };
        SDL_GPUBufferBinding bb = { fxbuf, 0 };
        float size[4] = { (float)c->W, (float)c->H, 0, 0 };
        SDL_BindGPUGraphicsPipeline(rp, fx_pipe);
        SDL_BindGPUVertexBuffers(rp, 0, &bb, 1);
        SDL_BindGPUFragmentSamplers(rp, 0, &sb, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, size, sizeof size);
        { PORT_DRED_MARK(cmd, "fx pass"); SDL_DrawGPUPrimitives(rp, (Uint32)c->nfx * 6, 1, 0, 0); }
    }
    SDL_EndGPURenderPass(rp);
}

/* ------------------------------------------------------------------ the shadows
 * The sun's depth map: an orthographic view along the sun, fixed to the map, not to the camera
 * (fitted to the camera's view it turned and changed size whenever the view moved, even with the
 * walk's bob, so its texels crawled over the ground and walls the sun grazes flickered).  On the
 * map (squares east, south and up: the view's inverse, a height of a square 24 of its units, plus
 * the viewer's place) its axes come from the sun alone, it is SH_HALF * 2 squares across, and its
 * middle, SH_AHEAD squares ahead of the camera, moves by whole texels; its depth spans SH_DEEP
 * squares either side of the camera's height.  A projection along a direction keeps its meaning
 * through the view's turn and scaling, so the rows are the map's composed with the view's inverse.
 * rows: the sun's view for drawing (clip x, y, depth 0..1, each of view space (x, y, z, 1)); recv:
 * the same for the receivers (the map's u, v, depth); shp: on, the shade's strength, a texel, the
 * depth's bias */
static float sh_lift;                   /* the land's casters' push away from the sun (depth units) */
#define SH_HALF 32.0f
#define SH_AHEAD 14.0f
#define SH_DEEP 60.0f
#define SH_LIFT 2.0f                    /* the land's casters drawn this many squares away from the sun:
                                         * the land as cast never quite matches the land as drawn (the
                                         * game's near squares are split by how they are drawn, the far
                                         * land is coarser, and both change as the viewer moves), so a
                                         * hill shading its own slopes flickered; the game's light shades
                                         * them already.  Hills still shade what lies well below them */
static int shadow_fit(const Capture *c, float rows[12], float recv[12], float shp[4])
{
    const float *m = c->m;
    float det, inv[9], A[9], w[3], u[3], v[3], n, cam[3], f[2], ctr[3], bq[3], cu, cv, cw, wr, texel, whi;
    float au[3], av[3], aw[3];
    int i;
    det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (det == 0)
        return 0;
    inv[0] = (m[4] * m[8] - m[5] * m[7]) / det;     /* view to (south, height units, east) */
    inv[1] = (m[2] * m[7] - m[1] * m[8]) / det;
    inv[2] = (m[1] * m[5] - m[2] * m[4]) / det;
    inv[3] = (m[5] * m[6] - m[3] * m[8]) / det;
    inv[4] = (m[0] * m[8] - m[2] * m[6]) / det;
    inv[5] = (m[2] * m[3] - m[0] * m[5]) / det;
    inv[6] = (m[3] * m[7] - m[4] * m[6]) / det;
    inv[7] = (m[1] * m[6] - m[0] * m[7]) / det;
    inv[8] = (m[0] * m[4] - m[1] * m[3]) / det;
    for (i = 0; i < 9; i++)             /* A: view to the map in squares (south, up, east) */
        A[i] = i / 3 == 1 ? inv[i] / 24.0f : inv[i];
    for (i = 0; i < 3; i++)             /* the sun on the map */
        w[i] = A[3 * i] * c->sun[0] + A[3 * i + 1] * c->sun[1] + A[3 * i + 2] * c->sun[2];
    n = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    if (n < 1e-6f)
        return 0;
    for (i = 0; i < 3; i++)
        w[i] /= n;
    /* across the sun: horizontal (up x sun), then the third */
    u[0] = w[2], u[1] = 0, u[2] = -w[0];
    n = sqrtf(u[0] * u[0] + u[2] * u[2]);
    if (n < 1e-4f)                      /* (the sun straight overhead) */
        u[0] = 1, u[2] = 0, n = 1;
    u[0] /= n, u[2] /= n;
    v[0] = w[1] * u[2] - w[2] * u[1];
    v[1] = w[2] * u[0] - w[0] * u[2];
    v[2] = w[0] * u[1] - w[1] * u[0];
    /* a view point p on the map: A (p - mz) + the viewer's place, = A p + bq */
    for (i = 0; i < 3; i++)
        bq[i] = -(A[3 * i] * c->mz[0] + A[3 * i + 1] * c->mz[1] + A[3 * i + 2] * c->mz[2]);
    bq[0] += c->view_y;
    bq[2] += c->view_x;
    for (i = 0; i < 3; i++)
        cam[i] = bq[i];                 /* (the camera: view point 0) */
    f[0] = A[2], f[1] = A[8];           /* its forward on the map (south, east) */
    n = sqrtf(f[0] * f[0] + f[1] * f[1]);
    if (n > 1e-6f)
        f[0] /= n, f[1] /= n;
    ctr[0] = cam[0] + f[0] * SH_AHEAD;
    ctr[1] = cam[1];
    ctr[2] = cam[2] + f[1] * SH_AHEAD;
    texel = 2 * SH_HALF / SH_DIM;
    cu = floorf((u[0] * ctr[0] + u[1] * ctr[1] + u[2] * ctr[2]) / texel + 0.5f) * texel;
    cv = floorf((v[0] * ctr[0] + v[1] * ctr[1] + v[2] * ctr[2]) / texel + 0.5f) * texel;
    cw = w[0] * ctr[0] + w[1] * ctr[1] + w[2] * ctr[2];
    whi = cw + SH_DEEP;
    wr = 2 * SH_DEEP;
    for (i = 0; i < 3; i++) {           /* the map's axes composed with A: rows on view space */
        au[i] = u[0] * A[i] + u[1] * A[3 + i] + u[2] * A[6 + i];
        av[i] = v[0] * A[i] + v[1] * A[3 + i] + v[2] * A[6 + i];
        aw[i] = w[0] * A[i] + w[1] * A[3 + i] + w[2] * A[6 + i];
    }
    {
        float ub = u[0] * bq[0] + u[1] * bq[1] + u[2] * bq[2], vb = v[0] * bq[0] + v[1] * bq[1] + v[2] * bq[2];
        float wb = w[0] * bq[0] + w[1] * bq[1] + w[2] * bq[2];
        for (i = 0; i < 3; i++) {
            rows[i] = au[i] / SH_HALF;
            rows[4 + i] = av[i] / SH_HALF;
            rows[8 + i] = -aw[i] / wr;
            recv[i] = au[i] / (2 * SH_HALF);
            recv[4 + i] = -av[i] / (2 * SH_HALF);
            recv[8 + i] = -aw[i] / wr;
        }
        rows[3] = (ub - cu) / SH_HALF;
        rows[7] = (vb - cv) / SH_HALF;
        rows[11] = (whi - wb) / wr;
        recv[3] = 0.5f + (ub - cu) / (2 * SH_HALF);
        recv[7] = 0.5f - (vb - cv) / (2 * SH_HALF);
        recv[11] = rows[11];
    }
    shp[0] = 1;
    shp[1] = c->sun_k < 0.5f ? c->sun_k : 0.5f;    /* (the ambient light's share, at most half taken: the
                                                     * game's own shading darkens the sides away from the
                                                     * sun already, and a black shade hid what was in it) */
    shp[2] = 1.0f / SH_DIM;
    shp[3] = 0.04f / wr;                /* (a twenty-fifth of a square) */
    sh_lift = SH_LIFT / wr;
    {
        static int told;
        if (!told++)
            port_log("Shadows: the sun's map %d texels across %.0f squares (%.1f texels a square), %.0f deep, "
                     "fixed to the map\n", SH_DIM, 2 * SH_HALF, SH_DIM / (2 * SH_HALF), wr);
    }
    return 1;
}

/* the casters into the sun's map (after the copy pass: the ground's and objects' vertices there) */
static void shadow_pass(SDL_GPUCommandBuffer *cmd, const Capture *c, const float rows[12], int far_on)
{
    SDL_GPUDepthStencilTargetInfo sdt;
    SDL_GPURenderPass *sp;
    SDL_GPUBufferBinding bb;
    float su[36];
    int i;
    SDL_zero(sdt);
    sdt.texture = shmap;
    sdt.clear_depth = 1.0f;
    sdt.load_op = SDL_GPU_LOADOP_CLEAR;
    sdt.store_op = SDL_GPU_STOREOP_STORE;
    sdt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    sdt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    sp = SDL_BeginGPURenderPass(cmd, NULL, 0, &sdt);
    if (!sp)
        return;
    memset(su, 0, sizeof su);
    memcpy(su, rows, 12 * sizeof(float));
    for (i = 0; i < 3; i++) {
        su[16 + 4 * i] = c->m[3 * i];
        su[17 + 4 * i] = c->m[3 * i + 1];
        su[18 + 4 * i] = c->m[3 * i + 2];
    }
    memcpy(su + 28, c->mz, sizeof c->mz);
    su[32] = c->far_d[0];
    su[33] = c->far_d[1];
    su[11] += sh_lift;                  /* (the land's casters pushed away from the sun: shadow_fit) */
    SDL_BindGPUGraphicsPipeline(sp, sh_pipe);
    bb.offset = 0;
    if (c->nv && !c->slm) {             /* (the land: with the sun's light on it, its shadows are baked there) */
        bb.buffer = vbuf;
        SDL_BindGPUVertexBuffers(sp, 0, &bb, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, su, sizeof su);
        { PORT_DRED_MARK(cmd, "shadow land"); SDL_DrawGPUPrimitives(sp, (Uint32)c->nv, 1, 0, 0); }
    }
    if (far_on && far_gpu_n && !c->slm) {
        su[12] = 1;
        bb.buffer = far_vbuf;
        SDL_BindGPUVertexBuffers(sp, 0, &bb, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, su, sizeof su);
        { PORT_DRED_MARK(cmd, "shadow far land"); SDL_DrawGPUPrimitives(sp, (Uint32)far_gpu_n, 1, 0, 0); }
    }
    if (c->onv && otex) {
        SDL_GPUTextureSamplerBinding os;
        os.texture = otex;
        os.sampler = point;
        SDL_BindGPUGraphicsPipeline(sp, sho_pipe);
        bb.buffer = obuf;
        SDL_BindGPUVertexBuffers(sp, 0, &bb, 1);
        SDL_BindGPUFragmentSamplers(sp, 0, &os, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, rows, 12 * sizeof(float));
        { PORT_DRED_MARK(cmd, "shadow objects"); SDL_DrawGPUPrimitives(sp, (Uint32)c->onv, 1, 0, 0); }
    }
    if (c->nfx && shf_pipe && fx_pics && linclamp && fxbuf) {  /* the plants' and rocks' pictures (fx_fill) */
        SDL_GPUTextureSamplerBinding fs = { fx_pics, linclamp };
        SDL_BindGPUGraphicsPipeline(sp, shf_pipe);
        bb.buffer = fxbuf;
        bb.offset = (Uint32)c->nfx * 6 * 64;
        SDL_BindGPUVertexBuffers(sp, 0, &bb, 1);
        SDL_BindGPUFragmentSamplers(sp, 0, &fs, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, rows, 12 * sizeof(float));
        { PORT_DRED_MARK(cmd, "shadow fx"); SDL_DrawGPUPrimitives(sp, (Uint32)c->nfx * 6, 1, 0, 0); }
    }
    SDL_EndGPURenderPass(sp);
}

static SDL_Texture *gl_render_view(SDL_Renderer *r, void *capture, const uint32_t *pal)
{
    Capture *c = capture;
    Uint32 vbytes, tbytes, off, obytes, ooff, fxbytes, sbytes, skyoff, rfoff, rfbytes = 0, csoff, csbytes = 0, cboff,
           cbbytes = 0, faroff, farbytes = 0, wsoff, wsbytes = 0, gdoff, gdbytes = 0, sloff, slbytes = 0, mmoff, mmbytes = 0;
    int far_on = 0;                     /* the far land kept on the card is drawn */
    float vu[112];
    int sky_new = 0;
    uint8_t *m;
    SDL_GPUCommandBuffer *cmd;
    SDL_GPUCopyPass *cp;
    SDL_GPURenderPass *rp;
    SDL_GPUColorTargetInfo cti;
    SDL_GPUDepthStencilTargetInfo dti;
    SDL_GPUTextureSamplerBinding sb[11];
    SDL_GPUBufferBinding bb;
    float cam[8], look[28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16 + 8 + 12 + 4 + 4 + 8 + 4];
    float sh_rows[12], sh_recv[16];     /* the shadows: the sun's view, the receivers' and their values */
    int sh_on = 0;
    static uint8_t hd_up[HD_UP][2 * PORT_HD_BYTES]; /* "Ground pack": the textures loaded for this picture,
                                                     * each its picture then its normals */
    int hd[TEX_MAX], hd_layer[HD_UP], nup = 0;
    int i;

    if (!port_gl || broken || !c || c->W <= 0 || c->H <= 0)
        return NULL;
    gv = &gl_views[c->view];
    if (r != g_r) {                     /* a new renderer: its device's things are gone with the old */
        forget();
        if (!setup(r)) {
            gl_off();
            return NULL;
        }
    }
    if (!targets(c->GW, c->GH))
        return NULL;
    {
        /* drawn again when the palette changed since (the display follows the game's later
         * colours: a hit's flash, the fade at the end): the picture had the colours of whenever the
         * display first came to it, which went by the threads' timing (tools/baseline.py) */
        uint32_t pk = fnv(2166136261u, pal, 256 * sizeof *pal);
        if (c->serial == drawn_serial && pk == drawn_pal)
            return shown;
        drawn_serial = c->serial;
        drawn_pal = pk;
    }
    shim_n = c->nshim;                  /* its shimmering discs, for the mixing (port_gl_state) */
    shim_w = c->W;
    shim_h = c->H;
    memcpy(shim_v, c->shim, sizeof shim_v);

    port_hd_frame();                    /* "Ground pack" (hdground.c): each texture's layer, if any */
    for (i = 0; i < c->ntex; i++) {
        int loaded;
        /* (a blast mark's copy: the layer of the planet texture under it, the mark drawn over it) */
        hd[i] = port_hd_slot(c->base_ptr[i] ? c->base_ptr[i] : c->tex_ptr[i], hdtex && nup < HD_UP ? hd_up[nup] : NULL,
                             &loaded);
        if (!hdtex)
            hd[i] = -1;
        else if (loaded)
            hd_layer[nup++] = hd[i];
    }

    vbytes = (Uint32)(c->nv * sizeof(GpuVert));
    obytes = (Uint32)(c->onv * sizeof(GpuObjVert));
    fxbytes = fx_prepare(c);
    sbytes = (Uint32)(c->snv * sizeof(PortGlSfxVert));
    tbytes = (Uint32)c->ntex * (TEX_SIZE + MIP_BYTES) + (Uint32)c->nlt * (LT_SIZE + FIT_BYTES) + 1024 + vbytes +
             (Uint32)c->opool_used + obytes + fxbytes + sbytes + (Uint32)nup * 2 * PORT_HD_BYTES;
    if ((c->water || c->wg_on) && c->sky.clouds) {  /* the water's sky: made again when its clouds or colours
                                                     * change */
        uint32_t h = 2166136261u;
        size_t j;
        for (j = 0; j < sizeof c->sky.cloud; j++)
            h = (h ^ c->sky.cloud[j]) * 16777619u;
        for (j = 0; j < sizeof c->sky.shade; j++)
            h = (h ^ pal[((const uint8_t *)c->sky.shade)[j]]) * 16777619u;
        sky_new = (h | 1) != sky_key;
        if (sky_new) {
            sky_key = h | 1;
            tbytes += SKY_BYTES;
        }
    }
    if (c->far_gen && far_lock) {       /* the far land kept on the card: its mesh sent when new */
        int k;
        SDL_LockMutex(far_lock);
        for (k = 0; k < FAR_SLOTS && far_slot[k].gen != c->far_gen; k++)
            ;
        if (k < FAR_SLOTS && c->far_gen != far_gpu_gen && far_slot[k].n)
            farbytes = (Uint32)(far_slot[k].n * sizeof(PortGlFarVert));
        far_on = k < FAR_SLOTS || c->far_gen == far_gpu_gen;
        SDL_UnlockMutex(far_lock);
        if (farbytes > far_vbuf_size) {
            SDL_GPUBufferCreateInfo bi;
            if (far_vbuf)
                SDL_ReleaseGPUBuffer(dev, far_vbuf);
            SDL_zero(bi);
            bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
            bi.size = farbytes + farbytes / 4;
            far_vbuf = SDL_CreateGPUBuffer(dev, &bi);
            far_vbuf_size = far_vbuf ? bi.size : 0;
            far_gpu_gen = 0;
            if (!far_vbuf)
                farbytes = 0, far_on = 0;
        }
        tbytes += farbytes;
    }
    memset(wg_u, 0, sizeof wg_u);       /* the water on the card: its values for the mixing shader */
    if (c->wg_on) {
        uint32_t fl = pal[c->sky.flat & 0xFF], fc = pal[c->fog_colour & 0xFF];
        int k;
        for (k = 0; k < 3; k++)         /* the ray (a float4 each: on), the camera, */
            memcpy(wg_u + 4 * k, c->wg + 3 * k, 3 * sizeof(float));
        wg_u[3] = 1;
        memcpy(wg_u + 12, c->wg + 9, 4 * sizeof(float));
        wg_u[16] = c->wg[13];           /* the eye above the water, the viewer (south, east, mod 256), the time */
        wg_u[17] = fmodf(c->wg[15], 256.0f);
        wg_u[18] = fmodf(c->wg[14], 256.0f);
        wg_u[19] = fmodf(c->wg[16], 3600.0f);
        wg_u[43] = c->wg[17];           /* the ripples */
        /* the shallows (a new field is sent below, before the drawing: not left out of the picture
         * that brings it, which flickered and went by which pictures the display drew), the viewer (x, y) */
        wg_u[52] = c->ws_on && c->ws ? 1.0f : 0.0f;
        wg_u[53] = c->wg[14];
        wg_u[54] = c->wg[15];
        wg_u[55] = (float)c->nrings;    /* the rings */
        wg_u[56] = c->grid_nx ? 1.0f : 0.0f;    /* High's traced places: on, their step, the fade's rows */
        wg_u[57] = (float)c->grid_st[0];
        wg_u[58] = (float)c->grid_st[1];
        wg_u[59] = (float)c->grid_st[2];
        memcpy(wg_u + 60, c->rings, (size_t)c->nrings * 8 * sizeof(float));
        if (c->wg[18] >= 0) {           /* the water's colour (the game's), else its colours' mean */
            uint32_t wc = pal[(int)c->wg[18] & 0xFF];
            wg_u[48] = ((wc >> 16) & 255) / 255.0f;
            wg_u[49] = ((wc >> 8) & 255) / 255.0f;
            wg_u[50] = (wc & 255) / 255.0f;
        } else
            for (k = 0xA2; k <= 0xAF; k++) {
                wg_u[48] += ((pal[k] >> 16) & 255) / (255.0f * 14);
                wg_u[49] += ((pal[k] >> 8) & 255) / (255.0f * 14);
                wg_u[50] += (pal[k] & 255) / (255.0f * 14);
            }
        wg_u[20] = c->sky.height;       /* the sky */
        wg_u[21] = c->sky.u0;
        wg_u[22] = c->sky.v0;
        wg_u[23] = c->sky.span;
        wg_u[24] = ((fl >> 16) & 255) / 255.0f;
        wg_u[25] = ((fl >> 8) & 255) / 255.0f;
        wg_u[26] = (fl & 255) / 255.0f;
        wg_u[27] = (float)c->sky.clouds;
        memcpy(wg_u + 28, c->sky.dist, sizeof c->sky.dist);
        wg_u[40] = c->fog_start;        /* the fog */
        wg_u[41] = c->fog_end;
        wg_u[42] = c->fog ? 1.0f : 0.0f;
        wg_u[44] = ((fc >> 16) & 255) / 255.0f;
        wg_u[45] = ((fc >> 8) & 255) / 255.0f;
        wg_u[46] = (fc & 255) / 255.0f;
    }
    if (c->wg_on && c->grid_nx) {       /* High's traced places */
        gdbytes = (Uint32)(c->grid_nx * c->grid_ny * 4);
        tbytes += gdbytes;
    }
    if (c->mtm && mtm_tex && c->mtm_gen != mtm_tex_gen) {   /* the ground's materials' map, when new */
        mmbytes = 0x200 * 0x200 * 4;
        tbytes += mmbytes;
    }
    if (c->slm && slm_tex && c->slm_gen != slm_tex_gen) {   /* the sun's light on the land, when new */
        slbytes = (Uint32)SLM_TEX * SLM_TEX * 4;
        tbytes += slbytes;
    }
    if (c->ws_on && c->ws && c->ws_gen != ws_tex_gen) {     /* the shallows' field when new */
        wsbytes = (Uint32)(PORT_WS_N + 1) * (PORT_WS_N + 1) * 2;
        tbytes += wsbytes;
    }
    sky_on = 0;                         /* "True colour"'s clouds (port_gl_sky) */
    if (c->sky_h > 0 && c->sky_h <= SKY_ROWS && c->sky_rows) {
        csbytes = (Uint32)c->sky_h * 3 * 16;
        tbytes += csbytes;
        if (c->sky_key != sky_soft_key && c->sky_soft) {
            cbbytes = 256 * 256 * 4;
            tbytes += cbbytes;
        }
    }
    rf_r0 = rf_r1 = 0;                  /* the water's reflections (port_gl_refl) */
    if (refl_tex && c->refl_r1 > c->refl_r0 && c->W <= RF_W && c->refl_r1 <= RF_H) {
        rfbytes = (Uint32)(c->refl_r1 - c->refl_r0) * (Uint32)c->W * 4;
        tbytes += rfbytes;
    }
    if (sbytes > sbuf_size) {           /* "Special FX"'s vertices */
        SDL_GPUBufferCreateInfo bi;
        if (sbuf)
            SDL_ReleaseGPUBuffer(dev, sbuf);
        SDL_zero(bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = sbytes + sbytes / 2;
        sbuf = SDL_CreateGPUBuffer(dev, &bi);
        sbuf_size = sbuf ? bi.size : 0;
        if (!sbuf)
            return NULL;
    }
    if ((Uint32)c->nfx * 6 * (64 + 32) > fxbuf_size) {  /* the effects' rectangles, the shadows' casters */
        SDL_GPUBufferCreateInfo bi;
        if (fxbuf)
            SDL_ReleaseGPUBuffer(dev, fxbuf);
        SDL_zero(bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = (Uint32)FXS_MAX * 6 * (64 + 32);
        fxbuf = SDL_CreateGPUBuffer(dev, &bi);
        fxbuf_size = fxbuf ? bi.size : 0;
        if (!fxbuf)
            return NULL;
    }
    if (obytes > obuf_size) {           /* the objects' vertices */
        SDL_GPUBufferCreateInfo bi;
        if (obuf)
            SDL_ReleaseGPUBuffer(dev, obuf);
        SDL_zero(bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = obytes + obytes / 2;
        obuf = SDL_CreateGPUBuffer(dev, &bi);
        obuf_size = obuf ? bi.size : 0;
        if (!obuf)
            return NULL;
    }
    if (!buffers(vbytes ? vbytes : 64, tbytes))
        return NULL;
    m = SDL_MapGPUTransferBuffer(dev, tbuf, true);
    if (!m)
        return NULL;
    off = 0;
    memcpy(m, c->tex, (size_t)c->ntex * TEX_SIZE);
    off += (Uint32)c->ntex * TEX_SIZE;
    memcpy(m + off, c->lt, (size_t)c->nlt * LT_SIZE);
    off += (Uint32)c->nlt * LT_SIZE;
    for (i = 0; i < 256; i++) {         /* 0xAARRGGBB to R, G, B, A */
        m[off + i * 4 + 0] = (uint8_t)(pal[i] >> 16);
        m[off + i * 4 + 1] = (uint8_t)(pal[i] >> 8);
        m[off + i * 4 + 2] = (uint8_t)pal[i];
        m[off + i * 4 + 3] = 255;
    }
    off += 1024;
    memcpy(m + off, c->v, vbytes);
    off += vbytes;
    {
        /* (the rain: the game marks a few wet texels on every texture each 50 to 70 ms, and each
         * time every texture's mipmaps and every light table's fit were made again, about 1000 of
         * each a second on the window's thread; under the same palette a texture's mipmaps and a
         * view's fits' weights are made again at most each 250 ms, the last ones meanwhile) */
        static struct {
            const void *t, *b;
            uint32_t key, pk;
            uint64_t at;
            uint8_t *mips;              /* (its last ones, its own copy) */
        } tl[256];
        static struct {
            uint32_t wk, pk;
            uint64_t at;
            double wt[256];
        } wl[4];
        uint64_t now = gl_blk_t0 = SDL_GetTicksNS();
        uint32_t pk = fnv(2166136261u, pal, 256 * sizeof *pal);    /* (the palette's part of the keys) */
        {
            static uint32_t pk_was;
            if (pk != pk_was)
                pk_was = pk, gl_made_n[2]++;
        }
        for (i = 0; i < c->ntex; i++) { /* the colours and their mipmaps, the rows' fits (below) */
            /* (made apart and copied: each mip is made from the one before, and the transfer buffer
             * is memory the card reads, slow to read back: 6 ms a picture made in it) */
            const uint8_t *base = c->base_ptr[i] ? c->base[i] : NULL;
            uint32_t key = fnv(pk, c->tex[i], TEX_SIZE);
            int slot;
            uint8_t *mips;
            if (base)
                key = fnv(key ^ 0x5BD1E995u, base, TEX_SIZE);
            mips = made_get(key, 0, &slot);
            {
                unsigned h = (unsigned)(((uintptr_t)c->tex_ptr[i] >> 4) * 2654435761u) >> 24;
                if (!mips && tl[h].mips && tl[h].t == c->tex_ptr[i] && tl[h].b == c->base_ptr[i] && tl[h].pk == pk &&
                    now - tl[h].at < 250000000ull)
                    mips = tl[h].mips;  /* (its last ones, made a moment ago) */
                if (!mips && (mips = made_put(slot, key, 0, MIP_BYTES))) {
                    make_mips(mips, c->tex[i], base, pal), gl_made_n[0]++;
                    if (tl[h].mips || (tl[h].mips = malloc(MIP_BYTES))) {
                        memcpy(tl[h].mips, mips, MIP_BYTES);
                        tl[h].t = c->tex_ptr[i];
                        tl[h].b = c->base_ptr[i];
                        tl[h].key = key;
                        tl[h].pk = pk;
                        tl[h].at = now;
                    }
                }
            }
            if (mips)
                memcpy(m + off + (size_t)i * MIP_BYTES, mips, MIP_BYTES);
        }
        off += (Uint32)c->ntex * MIP_BYTES;
        gl_made_report();
        {
            double wt[256];
            size_t j;
            uint32_t wk;
            for (i = 0; i < 256; i++)
                wt[i] = 0.25;           /* (every colour a little: a fit for colours no texture has) */
            for (i = 0; i < c->ntex; i++)
                for (j = 0; j < TEX_SIZE; j++)
                    wt[c->tex[i][j]] += 1;
            wk = fnv(pk, wt, sizeof wt);
            {
                int v = c->view >= 0 && c->view < 4 ? c->view : 0;
                if (wk != wl[v].wk) {
                    if (wl[v].pk == pk && wl[v].at && now - wl[v].at < 250000000ull) {
                        wk = wl[v].wk;  /* (the weights a moment ago: their fits kept) */
                        memcpy(wt, wl[v].wt, sizeof wt);
                    } else {
                        wl[v].wk = wk;
                        wl[v].pk = pk;
                        wl[v].at = now;
                        memcpy(wl[v].wt, wt, sizeof wt);
                    }
                }
            }
            for (i = 0; i < c->nlt; i++) {
                uint32_t key = fnv(wk, c->lt[i], LT_SIZE);
                int slot;
                float *fit = made_get(key, 1, &slot);
                if (!fit && (fit = made_put(slot, key, 1, FIT_BYTES)))
                    make_fit(fit, c->lt[i], pal, wt), gl_made_n[1]++;
                if (fit)
                    memcpy(m + off + (size_t)i * FIT_BYTES, fit, FIT_BYTES);
            }
        }
    }
    gl_made_n[6] += (unsigned long)((SDL_GetTicksNS() - gl_blk_t0) / 1000);    /* (FREEFALL_FRAME_TIMES) */
    gl_made_n[7]++;
    ooff = off + (Uint32)c->nlt * FIT_BYTES;    /* the objects' texels, then their vertices */
    memcpy(m + ooff, c->opool, c->opool_used);
    memcpy(m + ooff + c->opool_used, c->ov, obytes);
    fx_fill(c, m + ooff + c->opool_used + obytes);
    memcpy(m + ooff + c->opool_used + obytes + fxbytes, c->sv, sbytes);
    for (i = 0; i < nup; i++)           /* the ground pack's textures loaded */
        memcpy(m + ooff + c->opool_used + obytes + fxbytes + sbytes + (size_t)i * 2 * PORT_HD_BYTES, hd_up[i],
               2 * PORT_HD_BYTES);
    skyoff = ooff + (Uint32)c->opool_used + obytes + fxbytes + sbytes + (Uint32)nup * 2 * PORT_HD_BYTES;
    if (sky_new)                        /* the water's sky: each shade's clouds in colour, mipmapped */
        make_sky(m + skyoff, &c->sky, pal);
    rfoff = skyoff + (sky_new ? SKY_BYTES : 0);
    if (rfbytes)
        memcpy(m + rfoff, c->refl + (size_t)c->refl_r0 * c->W, rfbytes);
    csoff = rfoff + rfbytes;
    cboff = csoff + csbytes;
    faroff = cboff + cbbytes;
    wsoff = faroff + farbytes;
    if (wsbytes)
        memcpy(m + wsoff, c->ws, wsbytes);
    gdoff = wsoff + wsbytes;
    if (gdbytes)
        memcpy(m + gdoff, c->grid, gdbytes);
    sloff = gdoff + gdbytes;
    if (slbytes)
        memcpy(m + sloff, c->slm, slbytes);
    mmoff = sloff + slbytes;
    if (mmbytes)
        memcpy(m + mmoff, c->mtm, mmbytes);
    if (farbytes) {                     /* (the mesh again under the lock: it may have gone since) */
        int k;
        SDL_LockMutex(far_lock);
        for (k = 0; k < FAR_SLOTS && far_slot[k].gen != c->far_gen; k++)
            ;
        if (k < FAR_SLOTS && far_slot[k].n * sizeof(PortGlFarVert) == farbytes)
            memcpy(m + faroff, far_slot[k].v, farbytes);
        else
            farbytes = 0, far_on = 0;
        SDL_UnlockMutex(far_lock);
    }
    if (csbytes) {                      /* (a row's 12 values: 3 texels of 4) */
        memcpy(m + csoff, c->sky_rows, csbytes);
        if (cbbytes)
            memcpy(m + cboff, c->sky_soft, cbbytes);
    }
    SDL_UnmapGPUTransferBuffer(dev, tbuf);

    port_dred_check();
    cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!cmd)
        return NULL;
    pic_no++;
    if (port_dred_on > 1) {
        char s[48];
        SDL_snprintf(s, sizeof s, "picture %u, view %d: uploads", pic_no, c->view);
        SDL_InsertGPUDebugLabel(cmd, s);
    }
    cp = SDL_BeginGPUCopyPass(cmd);
    off = 0;
    for (i = 0; i < c->ntex; i++, off += TEX_SIZE) {
        SDL_GPUTextureTransferInfo src = { tbuf, off, 64, 64 };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = texels;
        dst.layer = (Uint32)i;
        dst.w = dst.h = 64;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
    }
    for (i = 0; i < c->nlt; i++, off += LT_SIZE) {
        SDL_GPUTextureTransferInfo src = { tbuf, off, 256, 24 };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = ltabs;
        dst.layer = (Uint32)i;
        dst.w = 256;
        dst.h = 24;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
    }
    {
        SDL_GPUTextureTransferInfo src = { tbuf, off, 256, 1 };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = paltex;
        dst.w = 256;
        dst.h = 1;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        off += 1024;
    }
    if (vbytes) {
        SDL_GPUTransferBufferLocation src = { tbuf, off };
        SDL_GPUBufferRegion dst = { vbuf, 0, vbytes };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    off += vbytes;
    for (i = 0; i < c->ntex; i++) {
        Uint32 o = off + (Uint32)i * MIP_BYTES;
        int lv, n;
        for (lv = 0, n = 64; lv < MIPS; lv++, n /= 2) {
            SDL_GPUTextureTransferInfo src = { tbuf, o, (Uint32)n, (Uint32)n };
            SDL_GPUTextureRegion dst;
            SDL_zero(dst);
            dst.texture = colours;
            dst.mip_level = (Uint32)lv;
            dst.layer = (Uint32)i;
            dst.w = dst.h = (Uint32)n;
            dst.d = 1;
            SDL_UploadToGPUTexture(cp, &src, &dst, false);
            o += (Uint32)n * n * 4;
        }
    }
    off += (Uint32)c->ntex * MIP_BYTES;
    for (i = 0; i < c->notex; i++) {
        SDL_GPUTextureTransferInfo src = { tbuf, ooff + (Uint32)c->otex_at[i], (Uint32)c->otex_w[i], (Uint32)c->otex_h[i] };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = otex;
        dst.layer = (Uint32)i;
        dst.w = (Uint32)c->otex_w[i];
        dst.h = (Uint32)c->otex_h[i];
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
    }
    if (obytes) {
        SDL_GPUTransferBufferLocation src = { tbuf, ooff + (Uint32)c->opool_used };
        SDL_GPUBufferRegion dst = { obuf, 0, obytes };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    fx_upload(c, cp, ooff + (Uint32)c->opool_used + obytes);
    if (sbytes) {
        SDL_GPUTransferBufferLocation src = { tbuf, ooff + (Uint32)c->opool_used + obytes + fxbytes };
        SDL_GPUBufferRegion dst = { sbuf, 0, sbytes };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    for (i = 0; i < c->nlt; i++) {
        SDL_GPUTextureTransferInfo src = { tbuf, off + (Uint32)i * FIT_BYTES, 2, 24 };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = fits;
        dst.layer = (Uint32)i;
        dst.w = 2;
        dst.h = 24;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
    }
    for (i = 0; i < nup; i++) {         /* the ground pack's textures loaded, their mipmaps */
        Uint32 o = ooff + (Uint32)c->opool_used + obytes + fxbytes + sbytes + (Uint32)i * 2 * PORT_HD_BYTES;
        int lv, n, k;
        for (k = 0; k < 2; k++)         /* (its picture, then its normals) */
            for (lv = 0, n = PORT_HD_DIM; lv < PORT_HD_MIPS; lv++, n /= 2) {
                SDL_GPUTextureTransferInfo src = { tbuf, o, (Uint32)n, (Uint32)n };
                SDL_GPUTextureRegion dst;
                SDL_zero(dst);
                dst.texture = k ? hdntex : hdtex;
                dst.mip_level = (Uint32)lv;
                dst.layer = (Uint32)hd_layer[i];
                dst.w = dst.h = (Uint32)n;
                dst.d = 1;
                if (dst.texture)
                    SDL_UploadToGPUTexture(cp, &src, &dst, false);
                o += (Uint32)n * n * 4;
            }
    }
    if (sky_new) {
        Uint32 o = skyoff;
        int k, lv, n;
        for (k = 0; k < 12; k++)
            for (lv = 0, n = 256; lv < SKY_MIPS; lv++, n /= 2) {
                SDL_GPUTextureTransferInfo src = { tbuf, o, (Uint32)n, (Uint32)n };
                SDL_GPUTextureRegion dst;
                SDL_zero(dst);
                dst.texture = skytex;
                dst.mip_level = (Uint32)lv;
                dst.layer = (Uint32)k;
                dst.w = dst.h = (Uint32)n;
                dst.d = 1;
                SDL_UploadToGPUTexture(cp, &src, &dst, false);
                o += (Uint32)n * n * 4;
            }
    }
    if (rfbytes) {
        SDL_GPUTextureTransferInfo src = { tbuf, rfoff, (Uint32)c->W, (Uint32)(c->refl_r1 - c->refl_r0) };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = refl_tex;
        dst.y = (Uint32)c->refl_r0;
        dst.w = (Uint32)c->W;
        dst.h = (Uint32)(c->refl_r1 - c->refl_r0);
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        rf_w = c->W;
        rf_h = c->H;
        rf_r0 = c->refl_r0;
        rf_r1 = c->refl_r1;
        memcpy(rf_sky, c->rsky, sizeof rf_sky);
    }
    if (mmbytes) {
        SDL_GPUTextureTransferInfo src = { tbuf, mmoff, 0x200, 0x200 };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = mtm_tex;
        dst.w = dst.h = 0x200;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        mtm_tex_gen = c->mtm_gen;
    }
    if (slbytes) {
        SDL_GPUTextureTransferInfo src = { tbuf, sloff, SLM_TEX, SLM_TEX };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = slm_tex;
        dst.w = dst.h = SLM_TEX;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        slm_tex_gen = c->slm_gen;
    }
    if (gdbytes) {
        SDL_GPUTextureTransferInfo src = { tbuf, gdoff, (Uint32)c->grid_nx, (Uint32)c->grid_ny };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = grid_tex;
        dst.w = (Uint32)c->grid_nx;
        dst.h = (Uint32)c->grid_ny;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
    }
    if (wsbytes) {
        SDL_GPUTextureTransferInfo src = { tbuf, wsoff, PORT_WS_N + 1, PORT_WS_N + 1 };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = ws_tex;
        dst.w = dst.h = PORT_WS_N + 1;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        ws_tex_gen = c->ws_gen;
    }
    if (farbytes) {
        SDL_GPUTransferBufferLocation src = { tbuf, faroff };
        SDL_GPUBufferRegion dst = { far_vbuf, 0, farbytes };
        SDL_UploadToGPUBuffer(cp, &src, &dst, false);
        far_gpu_gen = c->far_gen;
        far_gpu_n = farbytes / sizeof(PortGlFarVert);
    }
    if (far_on && far_gpu_gen != c->far_gen)
        far_on = 0;                     /* (not sent: the game's far land shows) */
    if (csbytes) {
        SDL_GPUTextureTransferInfo src = { tbuf, csoff, 3, (Uint32)c->sky_h };
        SDL_GPUTextureRegion dst;
        SDL_zero(dst);
        dst.texture = sky_rows_tex;
        dst.w = 3;
        dst.h = (Uint32)c->sky_h;
        dst.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &dst, false);
        if (cbbytes) {
            SDL_GPUTextureTransferInfo s2 = { tbuf, cboff, 256, 256 };
            SDL_zero(dst);
            dst.texture = sky_soft_tex;
            dst.w = dst.h = 256;
            dst.d = 1;
            SDL_UploadToGPUTexture(cp, &s2, &dst, false);
            sky_soft_key = c->sky_key;
        }
        sky_on = sky_soft_key == c->sky_key;
        sky_w = c->W;
        sky_h = c->H;
        memcpy(sky_glow, c->glow, sizeof sky_glow);
    }
    SDL_EndGPUCopyPass(cp);
    if (fx_nnew && fx_pics)             /* the effects' new pictures: their mipmaps */
        SDL_GenerateMipmapsForGPUTexture(cmd, fx_pics);

    SDL_zero(cti);
    cti.texture = color;
    cti.clear_color.r = 0.10f;          /* where no ground is drawn (alpha 0: the picture keeps its own) */
    cti.clear_color.g = 0.12f;
    cti.clear_color.b = 0.16f;
    cti.clear_color.a = 0.0f;
    cti.load_op = SDL_GPU_LOADOP_CLEAR;
    cti.store_op = SDL_GPU_STOREOP_STORE;
    SDL_zero(dti);
    dti.texture = depth;
    dti.clear_depth = 1.0f;
    dti.load_op = SDL_GPU_LOADOP_CLEAR;
    dti.store_op = SDL_GPU_STOREOP_STORE;   /* (the weather's pass tests against it) */
    dti.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    dti.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    {   /* the game's projection, sx = hw * (x / z + 1) on a canvas W wide (sy alike, down), as
         * clip coordinates over w = z */
        float ax = 2 * c->hw / c->W, ay = 2 * c->hh / c->H;
        cam[0] = ax;
        cam[1] = ax - 1;
        cam[2] = -ay;
        cam[3] = 1 - ay;
        cam[4] = FAR_Z / (FAR_Z - NEAR_Z);
        cam[5] = -NEAR_Z * FAR_Z / (FAR_Z - NEAR_Z);
        cam[6] = cam[7] = 0;
    }
    memset(sh_recv, 0, sizeof sh_recv);
    if (c->sun_on && !c->view && sh_pipe && sho_pipe && shmap && shcmp && (vbytes || far_on) &&
        shadow_fit(c, sh_rows, sh_recv, sh_recv + 12)) {
        shadow_pass(cmd, c, sh_rows, far_on);
        sh_on = 1;
    }
    rp = SDL_BeginGPURenderPass(cmd, &cti, 1, &dti);
    memset(vu, 0, sizeof vu);           /* the vertex shader's: the projection, and for the far land kept on
                                         * the card its view, square and layers (mode 1) */
    memcpy(vu, cam, sizeof cam);
    if (far_on) {
        for (i = 0; i < 3; i++) {
            vu[12 + 4 * i] = c->m[3 * i];
            vu[13 + 4 * i] = c->m[3 * i + 1];
            vu[14 + 4 * i] = c->m[3 * i + 2];
        }
        memcpy(vu + 24, c->mz, sizeof c->mz);
        vu[28] = c->far_d[0];
        vu[29] = c->far_d[1];
        memcpy(vu + 32, c->far_tex, sizeof c->far_tex);
        memcpy(vu + 96, c->far_lt, sizeof c->far_lt);
    }
    if (vbytes || far_on) {
        memset(look, 0, sizeof look);
        look[0] = (float)filter;
        look[1] = c->sfx_time;
        look[2] = fmodf(c->view_y, 256.0f);    /* the viewer (south, east), for the blast marks' burns */
        look[3] = fmodf(c->view_x, 256.0f);
        {                               /* the view's inverse (the fog, the burnt patches); the fog: start, end, its colour */
            const float *a = c->m;
            float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) +
                        a[2] * (a[3] * a[7] - a[4] * a[6]);
            uint32_t fc = pal[c->fog_colour & 0xFF];
            if (det != 0) {
                float k = 1 / det;
                if (c->fog) {
                    look[4] = c->fog_start;
                    look[5] = c->fog_end;
                    look[6] = 1;
                    look[8] = ((fc >> 16) & 255) / 255.0f;
                    look[9] = ((fc >> 8) & 255) / 255.0f;
                    look[10] = (fc & 255) / 255.0f;
                }
                look[12] = (a[4] * a[8] - a[5] * a[7]) * k;     /* rows of the inverse */
                look[13] = (a[2] * a[7] - a[1] * a[8]) * k;
                look[14] = (a[1] * a[5] - a[2] * a[4]) * k;
                look[16] = (a[5] * a[6] - a[3] * a[8]) * k;
                look[17] = (a[0] * a[8] - a[2] * a[6]) * k;
                look[18] = (a[2] * a[3] - a[0] * a[5]) * k;
                look[20] = (a[3] * a[7] - a[4] * a[6]) * k;
                look[21] = (a[1] * a[6] - a[0] * a[7]) * k;
                look[22] = (a[0] * a[4] - a[1] * a[3]) * k;
                look[24] = c->mz[0];
                look[25] = c->mz[1];
                look[26] = c->mz[2];
            }
        }
        for (i = 0; i < c->nlights; i++) {  /* "Special FX"'s lights on the ground */
            memcpy(look + 28 + 4 * i, c->lights[i], 4 * sizeof(float));
            memcpy(look + 28 + 4 * PORT_GL_LIGHTS + 4 * i, c->lights[i] + 4, 4 * sizeof(float));
        }
        for (i = 0; i < c->nscorch; i++) {  /* ... and its burnt patches */
            memcpy(look + 28 + 8 * PORT_GL_LIGHTS + 4 * i, c->scorch[i], 4 * sizeof(float));
            memcpy(look + 28 + 8 * PORT_GL_LIGHTS + 4 * PORT_GL_SCORCH + 4 * i, c->scorch[i] + 4, 4 * sizeof(float));
        }
        for (i = 0; i < c->ntex; i++)   /* each texture's ground pack layer + 1 (0: none); a blast
                                         * mark's copy: -(1 + the clean texture's layer + 256 x (its
                                         * pack layer + 1)), the card burning that (gpuland.frag.hlsl) */
            look[28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + i] =
                c->base_ptr[i] && c->base_layer[i] >= 0 ? -(float)(1 + c->base_layer[i] + 256 * (hd[i] + 1))
                                                        : (float)(hd[i] + 1);
        if (c->slm && slm_tex && slm_tex_gen == c->slm_gen) {  /* the sun's light on the land: on, the rows'
                                                                 * fit, the viewer on the map (south, east) */
            float *q = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16;
            q[0] = 1;
            q[1] = c->slm_c0;
            q[2] = c->slm_c1;
            q[3] = (float)SLM_TEX;
            q[4] = fmodf(c->view_y, 4096.0f);
            q[5] = fmodf(c->view_x, 4096.0f);
        }
        {                               /* the viewer on the map (the sun's light, the ground's variety) */
            float *q = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16;
            q[4] = fmodf(c->view_y, 4096.0f);
            q[5] = fmodf(c->view_x, 4096.0f);
        }
        {                               /* the ground's variety: the textures the same all over, its parts */
            static int bits = -1;
            float *q = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16 + 8;
            if (bits < 0) {
                const char *e = SDL_getenv("FREEFALL_GROUND_VARIETY");
                bits = e ? SDL_atoi(e) : 15;   /* (8: the ground pack's relief, its normal maps) */
            }
            if (port_ground_variety && bits) {
                uint32_t *u = (uint32_t *)q;
                static uint32_t ukey[512];      /* (kept by the texture's texels and the palette) */
                static uint8_t uval[512];
                uint32_t pk = fnv(2166136261u, pal, 256 * sizeof *pal);
                for (i = 0; i < c->ntex; i++) {
                    uint32_t k = fnv(pk, c->tex[i], TEX_SIZE) | 1;
                    int slot = (int)(k % 512);
                    if (ukey[slot] != k) {
                        ukey[slot] = k;
                        uval[slot] = (uint8_t)tex_uniform(c->tex[i], pal);
                    }
                    if (uval[slot])
                        u[i >> 5] |= 1u << (i & 31);
                }
                if (bits & 8 && c->sun_on && hdntex) {  /* the ground pack's relief: the sun on the map
                                                         * (east, up, south: the view's inverse, a height
                                                         * of a square 24 of its units) */
                    float w[3], n;
                    w[0] = look[20] * c->sun[0] + look[21] * c->sun[1] + look[22] * c->sun[2];        /* east */
                    w[1] = (look[16] * c->sun[0] + look[17] * c->sun[1] + look[18] * c->sun[2]) / 24;  /* up */
                    w[2] = look[12] * c->sun[0] + look[13] * c->sun[1] + look[14] * c->sun[2];        /* south */
                    n = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                    if (n > 1e-6f && w[1] > 0) {
                        q[12] = w[0] / n;
                        q[13] = w[1] / n;
                        q[14] = w[2] / n;
                        q[15] = 0.7f;   /* (its strength) */
                    }
                }
                q[8] = 1;
                q[9] = bits & 1 ? 1.0f : 0.0f;
                q[10] = bits & 2 ? 1.0f : 0.0f;
                q[11] = bits & 4 ? 1.0f : 0.0f;
            }
        }
        {
            static int env = -1;
            if (env < 0) {
                const char *e = SDL_getenv("FREEFALL_WET");
                env = !e || *e != '0';
            }
            port_wet_ground = env;
        }
        if (c->wx_kind == 0 && port_wet_ground) {   /* the rain on the land (gpuland.frag.hlsl rained) */
            float *q = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16 + 8 + 12 + 4;
            q[0] = 1;
            q[1] = c->wx_density;
            q[2] = fmodf(c->wx_time, 3600.0f);
        }
        {
            static int env = -1;
            if (env < 0) {
                const char *e = SDL_getenv("FREEFALL_MATERIALS");
                env = !e || *e != '0';
            }
            port_materials = env;
        }
        if (port_materials && c->mtm && mtm_tex && mtm_tex_gen == c->mtm_gen) {  /* the ground's materials (their map),
                                                                               * the sun on the map */
            float *q = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16 + 8 + 12 + 4 + 4;
            q[4] = 1;
            if (c->sun_on) {            /* (south, up, east: the view's inverse, a height of a square 24 of its units) */
                float w[3], n;
                w[0] = look[12] * c->sun[0] + look[13] * c->sun[1] + look[14] * c->sun[2];
                w[1] = (look[16] * c->sun[0] + look[17] * c->sun[1] + look[18] * c->sun[2]) / 24;
                w[2] = look[20] * c->sun[0] + look[21] * c->sun[1] + look[22] * c->sun[2];
                n = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                if (n > 1e-6f && w[1] > 0) {
                    q[0] = w[0] / n;
                    q[1] = w[1] / n;
                    q[2] = w[2] / n;
                    q[3] = c->sun_k;
                }
            }
        }
        if (port_daylight && c->sun_on && c->wx_kind != 0) {   /* "Daylight": its parts (bits), the sun on the map */
            static int bits = -1;
            float *q = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16 + 8 + 12 + 4 + 4;
            if (bits < 0) {
                const char *e = SDL_getenv("FREEFALL_DAYLIGHT");
                bits = e ? SDL_atoi(e) : 11;   /* (not 4, the distance's blue: on the game's fog it
                                                 * hazed the distance twice over, too much) */
            }
            if (bits) {
                float w[3], n;          /* (south, up, east) */
                w[0] = look[12] * c->sun[0] + look[13] * c->sun[1] + look[14] * c->sun[2];
                w[1] = (look[16] * c->sun[0] + look[17] * c->sun[1] + look[18] * c->sun[2]) / 24;
                w[2] = look[20] * c->sun[0] + look[21] * c->sun[1] + look[22] * c->sun[2];
                n = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                if (n > 1e-6f && w[1] > 0 && q[3] == 0) {
                    q[0] = w[0] / n;
                    q[1] = w[1] / n;
                    q[2] = w[2] / n;
                    q[3] = c->sun_k;
                }
                q[8] = (float)bits;
            }
        }
        if (sh_on)                      /* the shadows: the receivers' view of the sun's map, its values */
            memcpy(look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4, sh_recv,
                   sizeof sh_recv);
        if (c->sky_h > 0 && c->glow[0] > 0.5f) {    /* "True colour"'s sun glow, on the fog */
            float *g = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56;
            memcpy(g, c->glow, sizeof c->glow);
            g[PORT_GL_GLOW] = c->GW > 0 ? (float)c->W / c->GW : 1.0f;
            g[PORT_GL_GLOW + 1] = c->GH > 0 ? (float)c->H / c->GH : 1.0f;
        }
        if (c->water) {                 /* the card's water: on, the viewer (south, east), the time; the sky; the water
                                         * colours; the layers' states */
            float *w = look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX;
            uint32_t fc = pal[c->sky.flat & 0xFF];
            w[0] = 1;
            w[1] = fmodf(c->water_y, 256.0f);
            w[2] = fmodf(c->water_x, 256.0f);
            w[3] = fmodf(c->water_t, 3600.0f);
            w[4] = c->sky.height;
            w[5] = c->sky.u0;
            w[6] = c->sky.v0;
            w[7] = c->sky.span;
            w[8] = ((fc >> 16) & 255) / 255.0f;
            w[9] = ((fc >> 8) & 255) / 255.0f;
            w[10] = (fc & 255) / 255.0f;
            w[11] = (float)c->sky.clouds;
            memcpy(w + 12, c->sky.dist, sizeof c->sky.dist);
            memcpy(w + 24, c->water_bits, sizeof c->water_bits);
            for (i = 0; i < c->ntex; i++) {     /* each layer's water state, 2 bits */
                int k;
                for (k = 0; k < c->nwater && c->water_tex[k] != c->tex_ptr[i]; k++)
                    ;
                if (k < c->nwater)
                    ((uint32_t *)(w + 32))[i >> 4] |= (uint32_t)c->water_state[k] << ((i & 15) * 2);
            }
            {                           /* the lake's one colour: its texels' mean in this palette */
                double s[3] = { 0, 0, 0 }, n = 0;
                for (i = 0; i < 256; i++)
                    if (c->water_hist[i]) {
                        uint32_t p = pal[i];
                        s[0] += c->water_hist[i] * (double)((p >> 16) & 255);
                        s[1] += c->water_hist[i] * (double)((p >> 8) & 255);
                        s[2] += c->water_hist[i] * (double)(p & 255);
                        n += c->water_hist[i];
                    }
                if (n > 0) {
                    w[48] = (float)(s[0] / n / 255.0);
                    w[49] = (float)(s[1] / n / 255.0);
                    w[50] = (float)(s[2] / n / 255.0);
                    w[51] = 1;
                }
            }
            {                           /* ... and its one light: the mean of its points' (it is flat; the
                                         * game's light differs a little point to point: stripes) */
                const uint32_t *ws = (const uint32_t *)(w + 32);
                double sum = 0;
                size_t k, n = 0;
                for (k = 0; k < c->nv; k++) {
                    int l = (int)c->v[k].b[2];
                    if (l >= 0 && l < c->ntex && ((ws[l >> 4] >> ((l & 15) * 2)) & 3) == 1)
                        sum += c->v[k].a[3], n++;
                }
                if (n) {
                    w[52] = (float)(sum / n);
                    w[53] = 1;
                }
            }
        }
        if (c->view) {                  /* a side screen: kept simple, none of the main view's extras (the
                                         * shadows, the sun's light, Daylight, the ground's variety and
                                         * relief, the rain on the land, the materials) */
            size_t b0 = 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4;
            memset(look + b0, 0, sizeof look - b0 * sizeof *look);
        }
        SDL_BindGPUGraphicsPipeline(rp, pipe);
        bb.buffer = vbuf;
        bb.offset = 0;
        SDL_BindGPUVertexBuffers(rp, 0, &bb, 1);
        sb[0].texture = texels;
        sb[0].sampler = point;
        sb[1].texture = ltabs;
        sb[1].sampler = point;
        sb[2].texture = paltex;
        sb[2].sampler = point;
        sb[3].texture = colours;
        sb[3].sampler = trilin;
        sb[4].texture = fits;
        sb[4].sampler = point;
        sb[5].texture = hdtex ? hdtex : colours;
        sb[5].sampler = trilin;
        sb[6].texture = skytex;
        sb[6].sampler = trilin;
        sb[7].texture = shmap ? shmap : texels;
        sb[7].sampler = shcmp ? shcmp : point;
        sb[8].texture = slm_tex ? slm_tex : paltex;    /* the sun's light on the land */
        sb[8].sampler = linclamp ? linclamp : point;
        sb[9].texture = hdntex ? hdntex : (hdtex ? hdtex : colours);    /* the ground pack's normals */
        sb[9].sampler = trilin;
        sb[10].texture = mtm_tex ? mtm_tex : paltex;   /* the ground's materials' map */
        sb[10].sampler = linclamp ? linclamp : point;
        SDL_BindGPUFragmentSamplers(rp, 0, sb, 11);
        SDL_PushGPUVertexUniformData(cmd, 0, vu, sizeof vu);
        SDL_PushGPUFragmentUniformData(cmd, 0, look, sizeof look);
        if (c->nv)
            { PORT_DRED_MARK(cmd, "land"); SDL_DrawGPUPrimitives(rp, (Uint32)c->nv, 1, 0, 0); }
        if (far_on && far_gpu_n) {      /* the far land kept on the card */
            vu[8] = 1;
            bb.buffer = far_vbuf;
            SDL_BindGPUVertexBuffers(rp, 0, &bb, 1);
            SDL_PushGPUVertexUniformData(cmd, 0, vu, sizeof vu);
            { PORT_DRED_MARK(cmd, "far land"); SDL_DrawGPUPrimitives(rp, (Uint32)far_gpu_n, 1, 0, 0); }
        }
    }
    SDL_EndGPURenderPass(rp);
    {   /* the objects (gpuobj shaders): their layer cleared, their polygons in the game's order */
        SDL_GPUColorTargetInfo oti;
        SDL_GPURenderPass *op;
        SDL_zero(oti);
        oti.texture = obj_tex;
        oti.load_op = SDL_GPU_LOADOP_CLEAR;
        oti.store_op = SDL_GPU_STOREOP_STORE;
        op = SDL_BeginGPURenderPass(cmd, &oti, 1, NULL);
        if (obj_pipe && otex && c->onv) {
            SDL_GPUTextureSamplerBinding os[5];
            float ou[32];
            SDL_GPUBufferBinding ob;
            os[0].texture = otex;
            os[0].sampler = point;
            os[1].texture = ltabs;
            os[1].sampler = point;
            os[2].texture = paltex;
            os[2].sampler = point;
            os[3].texture = shmap ? shmap : texels;     /* the shadows */
            os[3].sampler = shcmp ? shcmp : point;
            os[4].texture = slm_tex ? slm_tex : paltex; /* ... the hills' (the sun's light on the land) */
            os[4].sampler = linclamp ? linclamp : point;
            ob.buffer = obuf;
            ob.offset = 0;
            SDL_BindGPUGraphicsPipeline(op, obj_pipe);
            SDL_BindGPUVertexBuffers(op, 0, &ob, 1);
            SDL_BindGPUFragmentSamplers(op, 0, os, 5);
            SDL_PushGPUVertexUniformData(cmd, 0, cam, 8 * sizeof(float));
            memcpy(ou, sh_recv, sizeof sh_recv);     /* the shadows; the view's inverse rows 0 and 2, its
                                                     * offset, and the sun's light on the land (look's) */
            memcpy(ou + 16, look + 12, 4 * sizeof(float));
            memcpy(ou + 20, look + 20, 4 * sizeof(float));
            memcpy(ou + 24, look + 24, 4 * sizeof(float));
            memcpy(ou + 28, look + 28 + 8 * PORT_GL_LIGHTS + 8 * PORT_GL_SCORCH + TEX_MAX + 56 + PORT_GL_GLOW + 4 + 16,
                   4 * sizeof(float));
            ou[28 + 3] = c->view_y;             /* (slp.w: the viewer south; ou[28 + 1]: c0 unused here) */
            ou[28 + 1] = c->view_x;
            if (!(vbytes || far_on))            /* (look not filled: no ground drawn) */
                memset(ou + 16, 0, 16 * sizeof(float));
            SDL_PushGPUFragmentUniformData(cmd, 0, ou, sizeof ou);
            { PORT_DRED_MARK(cmd, "objects"); SDL_DrawGPUPrimitives(op, (Uint32)c->onv, 1, 0, 0); }
        }
        SDL_EndGPURenderPass(op);
    }
    fx_pass(cmd, c);
    weather_pass(cmd, c, cam, pal);
    if (gpu_sync_ms < 0) {
        /* FREEFALL_GPU_SYNC=0 submits without waiting, <ms> logs the pictures that took that long */
        const char *e = SDL_getenv("FREEFALL_GPU_SYNC");
        gpu_sync_ms = e ? SDL_atoi(e) : 500;
        gpu_sync_off = e && !SDL_atoi(e);
    }
    if (!gpu_sync_off) {
        /* The card finishes each picture before the next one starts: with the game's drawing and
         * SDL's screen composition (which reads its pictures) allowed to overlap on the card, a
         * long fight of explosions and destroyed buildings hung the card now and then (the
         * trail's last list stuck on the composition's first clear; 2 hangs in 3.5 hours of a
         * test battle, none in 2.4 hours with this wait).  Pictures that took gpu_sync_ms or more
         * are logged (the queue's earlier work included), with their number (the trail's
         * "picture N" label) */
        SDL_GPUFence *fe = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        Uint64 t0 = SDL_GetTicksNS();
        double ms;
        if (!fe)
            return NULL;
        SDL_WaitForGPUFences(dev, true, &fe, 1);
        SDL_ReleaseGPUFence(dev, fe);
        ms = (SDL_GetTicksNS() - t0) / 1e6;
        if (ms >= gpu_sync_ms)
            port_log("GPU picture %u (view %d) took %.1f ms to finish: ground %lu, objects %lu, effects %d, special fx %lu vertices\n",
                     pic_no, c->view, ms, (unsigned long)(c->nv / 3), (unsigned long)(c->onv / 3), c->nfx, (unsigned long)c->snv);
    } else if (!SDL_SubmitGPUCommandBuffer(cmd))
        return NULL;
    port_gl_ok = 1;
    {
        static int told;                /* (the first picture, then the first with objects, with effects) */
        int now = (c->nv ? 1 : 0) | (c->onv ? 2 : 0) | (c->nfx ? 4 : 0);
        if ((now & ~told) && c->nv) {
            told |= now;
            port_log("GPU rendering: picture %dx%d, ground %lu triangles, %d textures; objects %lu triangles, "
                     "%d textures; effects %d (%d new, %d left out); %d light tables, %lu dropped; fog %s (%.0f to %.0f squares, "
                     "colour %d = %06X)\n",
                     c->GW, c->GH, (unsigned long)(c->nv / 3), c->ntex, (unsigned long)(c->onv / 3), c->notex, c->nfx,
                     fx_nnew, fx_lost, c->nlt, c->dropped, c->fog ? "on" : "off", c->fog_start, c->fog_end, c->fog_colour,
                     (unsigned)(pal[c->fog_colour & 0xFF] & 0xFFFFFF));
        }
    }
    return shown;
}

/* A side screen's picture (a target's camera, a drone's) has none of the main view's clouds,
 * water or reflections, and drawing it cleared what the mixing state takes of them (shared, the
 * main view's): with a side screen on, the main view's sky was the game's own blocky clouds and
 * its water the game's.  A side screen's drawing leaves them as the main view's picture set them */
SDL_Texture *port_gl_render(SDL_Renderer *r, void *capture, const uint32_t *pal)
{
    const Capture *c = capture;
    SDL_Texture *t;
    int k_on, k_w, k_h, k_rf[4];
    float k_glow[PORT_GL_GLOW], k_rsky[3];
    static float k_wg[sizeof wg_u / sizeof wg_u[0]];
    if (!c || !c->view)
        return gl_render_view(r, capture, pal);
    k_on = sky_on, k_w = sky_w, k_h = sky_h;
    k_rf[0] = rf_w, k_rf[1] = rf_h, k_rf[2] = rf_r0, k_rf[3] = rf_r1;
    memcpy(k_glow, sky_glow, sizeof k_glow);
    memcpy(k_rsky, rf_sky, sizeof k_rsky);
    memcpy(k_wg, wg_u, sizeof k_wg);
    t = gl_render_view(r, capture, pal);
    sky_on = k_on, sky_w = k_w, sky_h = k_h;
    rf_w = k_rf[0], rf_h = k_rf[1], rf_r0 = k_rf[2], rf_r1 = k_rf[3];
    memcpy(sky_glow, k_glow, sizeof k_glow);
    memcpy(rf_sky, k_rsky, sizeof k_rsky);
    memcpy(wg_u, k_wg, sizeof k_wg);
    return t;
}

const uint16_t *port_gl_mask(void *capture, int row)
{
    const Capture *c = capture;
    if (!c)
        return NULL;
    gv = &gl_views[c->view];            /* (its own view's picture) */
    if (!port_gl || broken || !c->mask || !shown || c->serial != drawn_serial || row < 0 || row >= c->H)
        return NULL;
    return c->mask + (size_t)row * c->W;
}

const uint16_t *port_gl_mask_any(void *capture, int row)
{
    const Capture *c = capture;
    if (!port_gl || broken || !c || !c->mask || row < 0 || row >= c->H)
        return NULL;
    return c->mask + (size_t)row * c->W;
}

SDL_GPURenderState *port_gl_state(SDL_Renderer *r, float sx, float sy, float oy, float a)
{
    return port_gl_state_view(r, 0, sx, sy, oy, a);
}

SDL_GPURenderState *port_gl_state_view(SDL_Renderer *r, int view, float sx, float sy, float oy, float a)
{
    float map[32 + 260 + 60 + PORT_GL_RINGS * 8 + 4 + PORT_GL_SHIMMERS * 8];
    if (view < 0 || view >= GL_VIEWS)
        return NULL;
    gv = &gl_views[view];
    if (!port_gl || broken || r != g_r || !color || !wx_tex || !obj_tex || !fx_tex || !refl_tex || !sky_rows_tex)
        return NULL;
    /* a new picture size: made again with the new targets (by their generation, not the colour
     * target's address: a new one can get the old one's, and the state went on sampling the old
     * textures, freed: a crash when mouselook's margin changed the size, platform.c ml_late) */
    if (mix && mix_gen != targets_gen) {
        SDL_FlushRenderer(r);           /* (the draws queued with it first) */
        SDL_DestroyGPURenderState(mix);
        mix = NULL;
    }
    if (!mix) {
        SDL_GPURenderStateCreateInfo ri;
        SDL_GPUTextureSamplerBinding sb[10];
        if (!mix_sh) {
            SDL_GPUShaderCreateInfo si;
            SDL_zero(si);
            si.format = SDL_GPU_SHADERFORMAT_DXIL;
            si.entrypoint = "main";
            si.code = gpuland_mix_dxil;
            si.code_size = gpuland_mix_dxil_len;
            si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
            si.num_samplers = 11;
            si.num_uniform_buffers = 1;
            mix_sh = SDL_CreateGPUShader(dev, &si);
            if (!mix_sh) {
                port_log("GPU ground: the mixing shader not made (%s), off\n", SDL_GetError());
                gl_off();
                return NULL;
            }
        }
        sb[0].texture = color;
        sb[0].sampler = point;
        sb[1].texture = wx_tex;
        sb[1].sampler = point;
        sb[2].texture = obj_tex;
        sb[2].sampler = point;
        sb[3].texture = fx_tex;
        sb[3].sampler = point;
        sb[4].texture = refl_tex;
        sb[4].sampler = point;
        sb[5].texture = sky_rows_tex;
        sb[5].sampler = point;
        sb[6].texture = sky_soft_tex;
        sb[6].sampler = trilin;         /* (linear, wrapping) */
        sb[7].texture = skytex;         /* the water's sky (the water on the card) */
        sb[7].sampler = trilin;
        sb[8].texture = ws_tex;         /* ... its shallows */
        sb[8].sampler = linclamp ? linclamp : point;
        sb[9].texture = grid_tex;       /* ... High's traced places */
        sb[9].sampler = point;
        SDL_zero(ri);
        ri.fragment_shader = mix_sh;
        ri.num_sampler_bindings = 10;
        ri.sampler_bindings = sb;
        mix = SDL_CreateGPURenderState(r, &ri);
        if (!mix) {
            port_log("GPU ground: the mixing state not made (%s), off\n", SDL_GetError());
            gl_off();
            return NULL;
        }
        mix_for = color;
        mix_gen = targets_gen;
        port_gl_refl_ok = 1;
        port_gl_sky_ok = 1;
    }
    map[0] = sx;
    map[1] = sy;
    map[2] = oy;
    map[3] = a;
    map[4] = (float)rf_w;               /* the water's reflections: the canvas, the rows marked */
    map[5] = (float)rf_h;
    map[6] = (float)rf_r0;
    map[7] = (float)rf_r1;
    map[8] = rf_sky[0];
    map[9] = rf_sky[1];
    map[10] = rf_sky[2];
    map[11] = 0;
    /* "True colour"'s clouds: on, the canvas; the glow (truecol.c), the colour settings */
    map[12] = sky_on ? 1.0f : 0.0f;
    map[13] = (float)sky_w;
    map[14] = (float)sky_h;
    map[15] = 0;
    memcpy(map + 16, sky_glow, sizeof sky_glow);
    memcpy(map + 32, grade, sizeof grade);
    memcpy(map + 32 + 260, wg_u, sizeof wg_u);
    {   /* the shimmering discs (port_gl_shimmer): how many, the canvas; each one's values */
        float *sh = map + 32 + 260 + 60 + PORT_GL_RINGS * 8;
        sh[0] = (float)shim_n;
        sh[1] = (float)shim_w;
        sh[2] = (float)shim_h;
        sh[3] = 0;
        memcpy(sh + 4, shim_v, sizeof shim_v);
    }
    if (view) {                         /* a side screen: none of the main view's water, clouds, reflections */
        memset(map + 4, 0, 12 * sizeof(float));
        memset(map + 32 + 260, 0, 60 * sizeof(float) + PORT_GL_RINGS * 8 * sizeof(float));
    }
    SDL_SetGPURenderStateFragmentUniforms(mix, 0, map, sizeof map);
    return mix;
}
