/* gpuland.h -- the GPU ground (port/video/gpuland.c): the main sharp view's terrain polygons
 * caught while the game draws them, drawn again on the graphics card. */
#ifndef GPULAND_H
#define GPULAND_H

#include <stdint.h>

/* a polygon's point as the terrain's polygon routines get it: view space (x right, y down, z
 * ahead, the game's units / 65536), the texture's texel (0..64) and the light (the light table's
 * row, 0..23) */
typedef struct {
    float x, y, z, u, v, shade;
} PortGlVert;

extern int port_gl;                     /* FREEFALL_GPU_LAND: 1 in the view, 2 alone (testing) */
extern int port_gl_capturing;           /* the main view's sharp drawing is being caught */
extern unsigned port_gl_gen;            /* ... captures begun */
extern volatile int port_gl_ok;         /* the card has drawn the ground (its pictures are shown) */

/* while a terrain polygon is drawn into the sharp canvas: each pixel the lit mappers write is
 * noted at port_gl_sh[pixel - port_gl_sh_base] as 0x100 | its colour (src/2d/perloop.c,
 * fl8lin.c); NULL otherwise.  A pixel still holding that colour at the end shows the ground */
extern uint16_t *port_gl_sh;
extern uint16_t port_gl_sh_val;         /* ... noted as this | the colour: 0x100 the ground, 0x200 an object */
extern uint16_t *port_gl_shc;          /* ... the far land's (colras.c, haze.c): the whole drawing */
extern const uint8_t *port_gl_sh_base;
void port_gl_shadow(int on);            /* weather.c: around a terrain polygon routine */

/* the game's thread (sharp3d.c): around the main view's sharp drawing; *slot is the frame's own
 * capture (made on the first use), canvas its pixels, W x H, half_w / half_h its camera's; the
 * card draws its picture up times the canvas across and down (the 3D resolution setting above
 * what the canvas is drawn at: port_gl_working) */
void port_gl_begin(void **slot, const uint8_t *canvas, int W, int H, long half_w, long half_h, float up);
int port_gl_working(void);              /* GPU rendering on and not given up */
void port_gl_end(void);

/* the game's thread (sharp3d.c), before port_gl_end: the far land beyond the polygons, from the
 * map (port/video/gpufar.c) */
void port_gl_far(void);

/* ... with the view: the game's view matrix (cell offsets ey, height, ex to view space, rows)
 * and offset, and its fog (start, end in squares, its colour; fog 0: none) for each pixel */
void port_gl_view(const float m[9], const float mz[3], int fog, float start, float end, int colour);

/* ... and its weather (kind -1 none, 0 rain, 1 snow; the game's drop colour, how many drops
 * (1 the game's usual), the drift across the view a step of the fall, the time in seconds, the
 * viewer on the map), which the card draws in place of the game's drops */
void port_gl_weather(int kind, int colour, float density, float wind, float time, float cam_x, float cam_y);

/* the sky the water reflects, as the game's water reflection has it (rndsky.c port_water_sky) */
typedef struct {
    uint8_t cloud[256 * 256];           /* the cloud layer's colour numbers (when clouds) */
    uint8_t shade[12][256];             /* ... a colour by its distance step: 0 near .. 11 the haze */
    float dist[11];                     /* ... the steps' distances (squares) */
    float height;                       /* ... the layer above the eye (the view's height units: 1/24 square) */
    float u0, v0;                       /* ... its texel under the eye (south, east; mod 256) */
    int clouds;                         /* 1: clouds, 0: a plain sky of colour flat */
    int flat;
    float span;                         /* the angle from the view's middle to its bottom (radians) */
} PortGlSky;
int port_water_sky(PortGlSky *s);       /* 0: no sky to reflect */

/* ... and its water, on the planets where the game draws its water as land (no reflection):
 * the n textures that are water (state 1: all over, 2: a shore, water where its colour numbers
 * are among bits' 256), the sky it reflects, the viewer on the map (squares), the time in
 * seconds; the card draws water there, in the water's own colour with the sky mirrored in it */
void port_gl_water(const uint32_t bits[8], const uint8_t *const *tex, const uint8_t *state, int n, const PortGlSky *sky,
                   float cam_x, float cam_y, float time);
extern int port_gl_wx_on;              /* the card draws the weather (sharp3d.c leaves the drops out) */

/* the water's reflections of the land (rndsky.c, Medium and High), the game's thread after the
 * water is drawn: the game mirrors its own pixels, and its ground is plain with GPU rendering
 * (weather.c), so each water pixel that shows the land notes which pixel it mirrors (tx, ty) and
 * how much of that shows through the water's tint and fog (gain, 0..255 of the tint's own
 * colour rsky's per channel); the card adds its ground's detail there (the difference between
 * its ground and the game's plain colour, times that).  port_gl_refl gives the drawing's plane
 * (W x H, rows r0 .. r1 - 1: each row cleared by its writer) and a note of each marked pixel's
 * colour then (a pixel drawn over since: unmarked by port_gl_end); NULL: none */
#define PORT_GL_REFL(tx, ty, gain) (0x80000000u | (uint32_t)(tx) << 19 | (uint32_t)(ty) << 8 | (uint32_t)(gain))
/* The water on the card (port_gl_water_gpu given for the drawing): the plane's marks are then
 * the water's pixels the card works out whole (the sky mirrored by the waves, the water's tint
 * by the angle, the fog), PORT_GL_WLAND where the land shows in them at the marked pixel instead
 * of the sky; the game's water pass leaves those pixels as drawn.  The values (PORT_GL_WGPU
 * floats): the view ray's middle, per pixel across and down (rndsky.c water_ray: the map's x, y,
 * the height), the camera's middle and focal lengths (half_w, half_h, zx, zy in pixels), the eye
 * above the water, the viewer on the map (x, y squares), the time (s), the ripples (0 / 1), the
 * water's colour number (-1: none yet); the sky as port_water_sky has it */
#define PORT_GL_WATER(tx, ty, land) PORT_GL_REFL(tx, ty, (land) ? 1 : 0)
#define PORT_GL_WLAND 1u
/* ... an object's reflection there (rndsky.c wo_rc): its colour (0xRRGGBB; the blue's 7 bits) */
#define PORT_GL_WOBJ(rgb) (0x80000000u | ((uint32_t)(rgb) >> 16 & 0xFF) << 23 | ((uint32_t)(rgb) >> 8 & 0xFF) << 15 |                            ((uint32_t)(rgb) >> 1 & 0x7F) << 8 | 2u)
#define PORT_GL_WGPU 19
void port_gl_water_gpu(const float *v, const PortGlSky *sky);
/* ... and its shallows ("Water effects", rndsky.c ws_part): each map corner's distance to the land
 * (1/32 squares) and the shallows' strength there (0..255), (PORT_WS_N + 1)^2 each, made anew
 * when gen changes */
#define PORT_WS_N 512
/* ... and its rings (rndsky.c wr_rings): n of PORT_GL_RINGS at most, each its middle (the map's x,
 * y), radius, strength, wavelength, 1 for a splash's (its foam), its start's strength, its age (s) */
#define PORT_GL_RINGS 32
void port_gl_water_rings(const float *r, int n);
/* ... and High's traced places (rndsky.c wt_grid): nx x ny samples, a row stride apart, each the
 * view's pixel (x, y in 1/4 pixels; y PORT_GL_WT_NONE the sky, PORT_GL_WT_BAD not traced) of the
 * land the reflected ray meets, every stx x sty pixels; fade: the rows over which land cut by the
 * view's top fades into the sky.  The card interpolates them as wt_row does: then the marks of
 * High's water name no land */
#define PORT_GL_WT_W 1100
#define PORT_GL_WT_H 520
#define PORT_GL_WT_NONE (-0x8000)
#define PORT_GL_WT_BAD (-0x7FFF)
void port_gl_water_grid(const short *gx, const short *gy, int stride, int nx, int ny, int stx, int sty, int fade);
void port_gl_shallows(const uint8_t *dist, const uint8_t *amp, unsigned gen);
uint32_t *port_gl_refl(int W, int r0, int r1, const float rsky[3], uint8_t **note);
extern volatile int port_gl_refl_ok;    /* the card can (the display's thread: its mixing state made) */

/* "True colour"'s clouds on the card (truecol.c, rndsky.c), the game's thread after the main
 * view's drawing: the sky's pixels the card colours itself (the display marks them,
 * PORT_TC_GPU) from each row's values (PORT_GL_SKYROW floats: the texel under column 0 (u, v,
 * texels), its step a column, the haze's mix (w: 1 - the clouds' share; h[3]: the haze's colour
 * times w, 0..255), the finer layer's strength (fine units a texel), the row's kind (0 none, 1
 * the haze alone, 2 clouds)), the softened clouds (256 x 256, 0xRRGGBB; fine: the finer layer,
 * made again when key changes) and the sun's glow (truecol.c's values: PORT_GL_GLOW floats, glow
 * [0] 0: none) */
#define PORT_GL_SKYROW 12
#define PORT_GL_GLOW 16
#define PORT_TC_GPU 0xFC000000u         /* a plane's value: the card's sky there (| the fallback
                                         * colour, 0xRRGGBB) */
extern volatile int port_gl_sky_ok;     /* the card can (its mixing state made) */
void port_gl_sky(void *capture, const float *rows, int h, const unsigned long *soft, const short *fine,
                 unsigned long key, const float *glow);
/* the display's thread: the colour settings for full colours (platform.c tc_px: per channel, and
 * the colour's strength in %) */
void port_gl_grade(const uint8_t lut[256], int sat);

/* the far land kept on the card (gpufar.c, the game's thread): made again only when the viewer
 * moves to another square or what it is made of changes, in map space around a square (a point:
 * east and south of the square, squares; the height in the view's units; the light; the texel u,
 * v; the planet's texture number; the haze level), turned by each picture's view on the card.
 * port_gl_far_mesh: room for n points of a new one (NULL: none), not in the slots of the nkeep
 * meshes keep names (the views' own, still drawn); one made at a time (gpufar.c's background
 * thread); port_gl_far_publish: it is done,
 * its number; port_gl_far_draw: the picture being caught draws mesh gen, the square less the
 * viewer (dx east, dy south), with the planet's textures and the haze levels' light tables it
 * names (NULL: none) */
typedef struct {
    float a[4], b[4];
} PortGlFarVert;
PortGlFarVert *port_gl_far_mesh(size_t n, const unsigned *keep, int nkeep);
unsigned port_gl_far_publish(size_t n);
void port_gl_far_draw(unsigned gen, float dx, float dy, const uint8_t *const *tex, int ntex, const uint8_t *const *lt,
                      int nlt);

/* the game's thread (weather.c): a terrain polygon of n points, textured (tex: 64 x 64 colour
 * numbers) or flat (tex NULL, colour), through the light table ltab (24 x 256; NULL: unlit) */
void port_gl_poly(const PortGlVert *v, int n, const uint8_t *tex, int colour, const uint8_t *ltab);

/* ... before it: its tex is a blast mark's copy (blasttm.c) of the planet texture base: the card
 * draws base (the ground pack's, if it has it) burnt where the mark is (NULL: not a copy) */
void port_gl_blast_base(const uint8_t *base);

/* the shadows: the sun as a direction toward it in view space (gpufar.c, after port_gl_view), and
 * how much of the light it gives (0..1: in the shade the colour keeps 1 - that); NULL: no sun,
 * no shadows */
void port_gl_sun(const float d[3], float k);
extern int port_shadows;
extern int port_daylight;              /* "Daylight" (screen_daylight=on) */
extern int port_ground_variety;         /* "Ground variety" (screen_variety=on): the textures' repetition broken up */                /* the setting (screen_shadows=on; FREEFALL_SHADOWS=0 turns them off) */
/* ... the sun's way on the map (gpufar.c: south, east, a unit; 0, 0 none), for the sprites' casters */
extern float port_gl_sun_h[2];
/* ... the game's thread (drawobj.c), just before a plant's or rock's sprite is drawn: where it
 * stands on the map (east, south, its foot's height, squares), its picture's width and height
 * (squares) and anchor (0..1 across, down), 1 when it never moves (a plant's or rock's); the card
 * stands the picture upright there, side-on to the sun, and draws it into the sun's map with its
 * alpha.  gpuland.c remembers one that never moves, so it keeps casting while out of view (a tree
 * beside or behind the player); NULL: none */
void port_gl_caster(const float *at);
/* ... and the sun seen where it stands (port_gl_sun_seen), so a tree in a hill's shade is shaded too */
void port_gl_caster_seen(float seen);
/* the game's thread: the sun seen at (east, south) on the map, from the hills' shadows baked with the
 * sun's light on the land (gpufar.c; 1: in the sun, or none baked) */
float port_gl_sun_seen(float east, float south);

/* ... and the sun's light on the land, smooth, with the hills' shadows (gpufar.c sun_lightmap): the
 * whole map's dim x dim texels (east across, south down) of two bytes, the sun's angle on the slope
 * and the sun seen (0..255); the light row c0 + c1 x angle (0..1) for the ground's light in
 * place of its corners' stepped one; made again when gen changes.  The land then casts nothing into
 * the per-picture shadow map.  NULL: the corners' own light.  Each picture, after port_gl_view */
void port_gl_sunlight(const uint8_t *map, int dim, float c0, float c1, unsigned gen);
int port_gl_sunlight_on(void);
/* ... and the ground's materials' map (gpufar.c ground_materials): 512 x 512 squares (east across,
 * south down) of RGBA, each square's material: wet its colour times R, its gloss G, puddles on it B,
 * dry its sun glint A (0..255 of 0..1), made again when gen changes; NULL: none */
void port_gl_matmap(const uint8_t *map, unsigned gen);          /* with "Shadows" (FREEFALL_SUNLIGHT=0 turns it off) */

/* the viewer on the map (squares east, south), set before port_gl_view (gpufar.c) */
extern float port_gl_vx, port_gl_vy;

/* the game's thread (src/3d/tmap.c): a textured polygon of an object (a unit, a building...) as
 * the 3D library draws it into the sharp canvas: its points on the canvas (sx, sy in pixels) and
 * their depth (z), texels (u, v) and light; its texture w x h colour numbers (key: the same
 * texture's), see-through where 0 (trans), through the light table ltab (NULL: unlit).  The card
 * draws the objects in the order they come, as the game does (far to near) */
typedef struct {
    float sx, sy, z, u, v, shade;
} PortGlObjVert;
void port_gl_obj(const PortGlObjVert *v, int n, const uint8_t *bits, int w, int h, int trans,
                 const uint8_t *ltab, const void *key);
/* ... drawing into the sharp canvas (not a picture of its own: the water's reflections) */
int port_gl_obj_canvas(const void *bits);

/* the game's thread (port/mods/effects.c): an effects pack's picture (w x h RGBA, key: the same
 * picture's) where the game places the sprite on the sharp canvas (x0, y0 .. x1, y1, mirrored
 * left for right), at op (0..1) of its alpha, lit by its light row's fit (colour * a + b: fit[0..2]
 * a, fit[3..5] b; NULL unlit).  1: the card draws it (the caller notes the pixels it would cover
 * in port_gl_fxsh, as 0x100 | the canvas's colour there, and draws nothing); 0: the game's */
int port_gl_fx(const uint8_t *rgba, int w, int h, const void *key, float x0, float y0, float x1, float y1,
               int mirror, float op, const float *fit);
extern uint16_t *port_gl_fxsh;

/* the game's thread (rndsky.c s3d_shimmer), the main view caught: a shimmering disc (the air bent
 * over heat): the w x h ellipse whose top left corner is at on the sharp canvas, each of its pixels
 * shown from (dx, dy) pixels away.  1: the card does it, on the whole picture (the game's ground,
 * objects and effects there; gpuland_mix.frag.hlsl), and the caller leaves the canvas as it is;
 * 0: the game's (it moves the canvas's pixels) */
#define PORT_GL_SHIMMERS 16
int port_gl_shimmer(const uint8_t *at, int w, int h, int dx, int dy);

/* "Special FX" (port/mods/specialfx.c), the game's thread while the main view is caught: the frame's
 * explosions and beams as quads in view space, drawn premultiplied into the weather's layer
 * faded against the ground's depth (gpusfx shaders); a[0..2] the point, a[3] its kind (SFX_K_ below)
 * plus 16 times its fade (1/64 squares: how far in front of the ground it is gone; 0: a little),
 * b[0..1] its place in the quad (-1..1; a streak's or beam's: across, along 0..1), b[2] a seed,
 * b[3] how far through its life (0..1; a beam's: its length in pixels), c[0..3] its colour and
 * alpha (premultiplied by the shader; alpha 0: light added) */
typedef struct {
    float a[4], b[4], c[4];
} PortGlSfxVert;
enum { SFX_K_GLOW, SFX_K_FIRE, SFX_K_SMOKE, SFX_K_SPARK, SFX_K_RING, SFX_K_BEAM, SFX_K_CHUNK, SFX_K_HALO, SFX_K_FLARE,
       SFX_K_DOT, SFX_K_SOLID, SFX_K_PUFF };
#define PORT_GL_LIGHTS 8                /* lights on the ground in a picture */
#define PORT_GL_SCORCH 16               /* burnt patches on the ground in a picture */

/* "Ground pack" (port/mods/hdground.c), the display's thread: the ground's textures in high
 * definition, on the card's PORT_HD_SLOTS layers of PORT_HD_DIM x PORT_HD_DIM (with mipmaps) */
#define PORT_HD_SLOTS 128
#define PORT_HD_DIM 256
#define PORT_HD_MIPS 9                  /* 256 .. 1 */
#define PORT_HD_BYTES (4 * (256 * 256 + 128 * 128 + 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1))
extern char port_ground_pack[64];       /* a mod's name (its Ground folder), "" = off */
void port_hd_frame(void);               /* a new picture drawn */
void port_hd_forget(void);              /* the card's layers are gone */
int port_hd_slot(const void *from, uint8_t *buf, int *loaded);     /* from: the game's texture; buf: 2 x
                                                                     * PORT_HD_BYTES, its picture then its normals */
int port_gl_sfx_ready(void);            /* the card draws them (their pipeline made, a capture on) */
PortGlSfxVert *port_gl_sfx_alloc(int n);    /* n more vertices of the frame's (NULL: no room) */
void port_gl_sfx_light(const float v[3], float radius, const float rgb[3]);    /* a light on the ground
                                                                                 * (view space, squares) */
void port_gl_sfx_scorch(float dy, float dx, float radius, float k, float seed, float glow);
                                        /* a burnt patch on the ground: its middle from the viewer
                                         * (squares south, east), how black (0..1), its embers' glow */
void port_gl_sfx_time(float t);         /* the game's time (s): the beams' flicker */
float port_gl_px(float z);              /* the view's units a pixel of the card's picture at depth z */
extern volatile int port_gl_sfx_on;     /* their pipeline is made (the display's thread) */
extern int port_sfx_on;                 /* the setting (screen_specialfx=on) */
/* gpufar.c, the main view drawn: its matrix, offset, the viewer's place and the fog (specialfx.c) */
void port_sfx_emit(const float m[9], const float mz[3], float vx, float vy, int fog, float fs, float fe, int fc);

/* the display's thread (platform.c): the frame's capture drawn on the renderer's graphics card;
 * pal the game's colours (0xAARRGGBB).  NULL when there is nothing to show (no capture, not the
 * GPU renderer, no DXIL shaders) */
struct SDL_Renderer;
struct SDL_Texture *port_gl_render(struct SDL_Renderer *r, void *capture, const uint32_t *pal);
void port_gl_shutdown(void);

/* the display's thread, after port_gl_render drew the capture: what the picture's 3D showed (W x
 * H: 1 the ground, 2 an object the card drew, 0 the game's own; 4 an effect over it) << 8 | the
 * canvas's colour then, from row `row` of the canvas on; NULL when the card has no picture of it.
 * A pixel whose colour has changed since (the target's label, a HUD picture drawn over the view
 * after the 3D) is the game's */
const uint16_t *port_gl_mask(void *capture, int row);
/* ... whether or not the card has drawn it yet (platform.c: laid out before it is drawn) */
const uint16_t *port_gl_mask_any(void *capture, int row);
#define PORT_GL_K(m, c) ((unsigned char)(m) == (c) ? (m) >> 8 : 0)     /* the mask's kind, if still c */

/* the alpha the display gives the pixels where the ground goes (their colour kept; an object's
 * one less: PORT_GL_MARK_A - 1), and the
 * render state that puts the card's ground there as a texture of the picture is drawn: its texel
 * (u, v) is the card picture's (u * sx, v * sy + oy); the pixels' alpha then a (the 3D's).  NULL:
 * none */
#define PORT_GL_MARK_A 253
struct SDL_GPURenderState *port_gl_state(struct SDL_Renderer *r, float sx, float sy, float oy, float a);
/* ... for view's picture (0 the main view, 1 .. 3 the side screens: their own, without the main
 * view's water, clouds and reflections) */
struct SDL_GPURenderState *port_gl_state_view(struct SDL_Renderer *r, int view, float sx, float sy, float oy, float a);
/* the game's thread, before port_gl_begin: the view (its screen's slot, 0 .. 3) the capture is */
extern int port_gl_next_view;
int port_gl_sides(void);                /* the side screens drawn by the card too */
/* the view of the capture being made (0 the main view, or none; 1 .. 3 a side screen's: the game
 * draws its own textured ground and whole water there, the card has no water for them) */
int port_gl_cur_view(void);

/* FREEFALL_DRED=1 (testing, gpudred.c): D3D12's trail of the GPU's finished commands, in tnfree.log
 * when the GPU hangs or the game crashes */
extern int port_dred_on;
void port_dred_enable(void);            /* before the renderer is made */
void port_dred_attach(void);            /* after */
void port_dred_dump(const char *why);
void port_dred_check(void);
#define PORT_DRED_MARK(cmd, s) do { if (port_dred_on > 1) SDL_InsertGPUDebugLabel(cmd, s); } while (0)

#endif
