/* hdground.c -- Freefall: "Ground mod" (with GPU rendering): the ground's textures in high
 * definition.  A ground pack is the Ground folder of a mod (Mods/<mod>/Ground or
 * Mods/<mod>.zip/Ground, as the other packs: fxpack.c port_pack_dir) holding one picture for each
 * of the planets' ground textures it replaces: <key>.png, any size (made 256 x 256 here), in full
 * colour, the texture as it looks at full light (its colour numbers through the planet's
 * palette); the GPU ground (gpuland.c, gpuland.frag.hlsl) then draws it in place of the game's
 * 64 x 64, lit and fogged as the game's (the light table's rows as colour * a + b, the far land's
 * fits).  docs/modding/GROUND-PACKS.md.
 *
 *  - The key: a planet texture's 64 x 64 colours through the planet's palette, as it was loaded
 *    (RGB, FNV-1a 64, as 16 hex digits): the same picture is the same key on every map that has
 *    it, and a texture under another palette (another planet) is another.  Worked out once when
 *    the planet's palette is set (port_hd_planet_pal), from a copy made when its textures were
 *    loaded (port_hd_planet): the textures can't be keyed as drawn, the game marks wet texels on
 *    them in the rain as it goes (weather.c weather_2B0358, a few every frame) and the palette on
 *    the screen fades in and flashes with lightning.  A texture drawn is the planet's by its
 *    place (the game's pointer); others (the blast marks' copies, blasttm.c) stay the game's, and
 *    so do those with the palette's cycling colours (0xF8..0xFF: they change every few frames).
 *  - FREEFALL_GROUND_DUMP=<folder> (making a pack): every planet's textures are written there as
 *    <key>.png (64 x 64) when its palette is set, the pictures a pack's are made from
 *    (tools/hdground.py).
 *  - The pictures are loaded when first drawn (the display's thread, up to HD_UP a picture:
 *    gpuland.c), with their mipmaps, into the card's PORT_HD_SLOTS layers; the least lately used
 *    is given up for a new one.
 *  - The pack: screen_groundpack in tnfree.ini (screen.c), FREEFALL_GROUND_PACK=<mod> overrides it. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port.h"
#include "gpuland.h"
#include "stb/stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"

const char *port_pack_dir(const char *kind, const char *name, char *out, size_t n);  /* fxpack.c */
void *port_mod_load(const char *path, size_t *len);                                 /* modzip.c */

char port_ground_pack[64];              /* "Ground mod": a mod's name (its Ground), "" = off (screen.c) */

/* the planet's textures (the game's thread writes them as a planet is loaded, between missions) */
static uint8_t clean[0x40][64 * 64];    /* as loaded (port_hd_planet) */
static const void *clean_of[0x40];      /* ... the game's copies of them */
static uint64_t key_of[0x40];           /* ... their keys (port_hd_planet_pal) */
static uint8_t keyed[0x40];             /* ... 1 keyed, 0 not (yet, or cycling colours) */
static volatile int nclean, planet_gen;

/* the display's thread: the card's layers */
static struct {
    int slot;                           /* the texture's layer (-1 none yet, -2 the pack has none) */
    unsigned used;                      /* the picture it was drawn last */
} tex[0x40];
static int slot_of[PORT_HD_SLOTS];      /* each layer's texture (-1 free) */
static uint64_t slot_key[PORT_HD_SLOTS];
static unsigned frame;
static char loaded_pack[64];
static int seen_gen = -1, started;

/* a folder made (effects.c's dump: the game's headers there have no SDL) */
void port_make_dir(const char *path)
{
    SDL_CreateDirectory(path);
}

static const char *dump_dir(void)
{
    const char *e = SDL_getenv("FREEFALL_GROUND_DUMP");
    return e && *e ? e : NULL;
}

/* planet.c, the game's thread: a planet's n textures loaded (tex: the game's; the rain marks them
 * later): kept as they are now */
void port_hd_planet(uint8_t *const *t, long n)
{
    int i;
    nclean = 0;
    for (i = 0; i < n && i < 0x40; i++) {
        memcpy(clean[i], t[i], sizeof clean[i]);
        clean_of[i] = t[i];
        keyed[i] = 0;
    }
    nclean = i;
}

/* planet.c, the game's thread: the planet's palette set (pal: the whole palette, 256 RGB): its
 * textures' keys; their pictures written out with FREEFALL_GROUND_DUMP */
static uint8_t planet_rgb[256][3];      /* the planet's colours (port_hd_planet_pal), for gpufar.c's materials */
static int planet_rgb_ok;

const uint8_t *port_planet_rgb(void)
{
    return planet_rgb_ok ? &planet_rgb[0][0] : NULL;
}

void port_hd_planet_pal(const uint8_t *pal)
{
    uint8_t (*rgb)[3] = planet_rgb;
    int i, j, k, big = 0, nd = 0;
    const char *dir = dump_dir();
    for (i = 0; i < 768; i++)
        big |= pal[i] > 63;
    for (i = 0; i < 256; i++)           /* (the palette's 6 bits a colour, or 8) */
        for (k = 0; k < 3; k++)
            rgb[i][k] = big ? pal[i * 3 + k] : (uint8_t)(pal[i * 3 + k] * 255 / 63);
    planet_rgb_ok = 1;
    for (i = 0; i < nclean; i++) {
        uint64_t h = 1469598103934665603ull;
        int cycling = 0;
        for (j = 0; j < 64 * 64; j++) {
            cycling |= clean[i][j] >= 0xF8;
            for (k = 0; k < 3; k++)
                h = (h ^ rgb[clean[i][j]][k]) * 1099511628211ull;
        }
        key_of[i] = h;
        keyed[i] = !cycling;
        if (dir && !cycling) {
            char path[1300];
            uint8_t px[64 * 64 * 3];
            for (j = 0; j < 64 * 64; j++)
                memcpy(px + j * 3, rgb[clean[i][j]], 3);
            snprintf(path, sizeof path, "%s/%016llx.png", dir, (unsigned long long)h);
            if (stbi_write_png(path, 64, 64, 3, px, 64 * 3))
                nd++;
            else
                port_log("Ground mod: could not write %s\n", path);
        }
    }
    planet_gen++;
    if (dir)
        port_log("Ground mod: %d of the planet's %d textures written to %s\n", nd, nclean, dir);
}

/* a picture of the pack's (its folder kind: "Ground", "Normals") of key, 256 x 256 RGBA (each box
 * of its pixels' mean) and its mipmaps down to 1 x 1 into d (PORT_HD_BYTES): 0 when it has none */
static int load_pic(const char *kind, uint64_t key, uint8_t *d)
{
    char dir[1100], path[1300];
    unsigned char *file, *px;
    size_t len;
    int w, h, n, x, y, k, s;

    port_pack_dir(kind, port_ground_pack, dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%016llx.png", dir, (unsigned long long)key);
    if (!(file = port_mod_load(path, &len)))
        return 0;
    px = stbi_load_from_memory(file, (int)len, &w, &h, &n, 4);
    free(file);
    if (!px) {
        port_log("Ground mod: %s is not a picture it can read\n", path);
        return 0;
    }
    for (y = 0; y < PORT_HD_DIM; y++)   /* to 256 x 256: the mean of each box of its pixels */
        for (x = 0; x < PORT_HD_DIM; x++) {
            int x0 = x * w / PORT_HD_DIM, x1 = (x + 1) * w / PORT_HD_DIM, y0 = y * h / PORT_HD_DIM, y1 = (y + 1) * h / PORT_HD_DIM;
            unsigned sum[3] = { 0, 0, 0 }, cnt = 0;
            int i, j;
            if (x1 <= x0)
                x1 = x0 + 1;
            if (y1 <= y0)
                y1 = y0 + 1;
            for (j = y0; j < y1; j++)
                for (i = x0; i < x1; i++, cnt++)
                    for (k = 0; k < 3; k++)
                        sum[k] += px[((size_t)j * w + i) * 4 + k];
            for (k = 0; k < 3; k++)
                d[((size_t)y * PORT_HD_DIM + x) * 4 + k] = (uint8_t)(sum[k] / cnt);
            d[((size_t)y * PORT_HD_DIM + x) * 4 + 3] = 255;
        }
    stbi_image_free(px);
    for (s = PORT_HD_DIM; s > 1; s /= 2) {  /* the mipmaps */
        uint8_t *o = d + (size_t)s * s * 4;
        int hs = s / 2;
        for (y = 0; y < hs; y++)
            for (x = 0; x < hs; x++)
                for (k = 0; k < 4; k++) {
                    const uint8_t *a = d + ((size_t)(2 * y) * s + 2 * x) * 4 + k;
                    o[((size_t)y * hs + x) * 4 + k] = (uint8_t)((a[0] + a[4] + a[s * 4] + a[s * 4 + 4] + 2) / 4);
                }
        d = o;
    }
    return 1;
}

/* the pack's picture of key into d, and its normal map (Normals/<key>.png, OpenGL's: green up the
 * picture; DeepBump's, tools/hdground.py) after it at d + PORT_HD_BYTES, flat when it has none:
 * 0 when it has no picture */
static int load(uint64_t key, uint8_t *d)
{
    uint8_t *dn = d + PORT_HD_BYTES;
    if (!load_pic("Ground", key, d))
        return 0;
    if (!load_pic("Normals", key, dn)) {
        size_t i;
        for (i = 0; i < PORT_HD_BYTES; i += 4)
            dn[i] = 128, dn[i + 1] = 128, dn[i + 2] = 255, dn[i + 3] = 255;
    }
    return 1;
}

/* The planet's pictures read ahead, on the background thread (workers.c) while the loading screen
 * is up (platform.c port_loading_set_up), not by the display's thread the first time it draws
 * each one (two PNGs read, made 256 x 256 and their mipmaps: a hitch whenever a new kind of ground
 * came into view).  Each kept until it is drawn, under the background lock */
int port_background(void (*fn)(void *), void *arg);
void port_background_lock(void);
void port_background_unlock(void);
static uint8_t *pre[0x40];              /* its picture and normals (2 x PORT_HD_BYTES) */
static uint64_t pre_key[0x40];
static volatile int pre_state[0x40];    /* 0 not read, 1 read, -1 the pack has none */
static volatile int pre_busy;
static int pre_gen = -1;

static void preload_job(void *u)
{
    int t, g = planet_gen;
    (void)u;
    for (t = 0; t < nclean && g == planet_gen; t++) {
        uint8_t *b;
        int st;
        if (!keyed[t] || pre_state[t])
            continue;
        if (!(b = malloc(2 * (size_t)PORT_HD_BYTES)))
            break;
        st = load(key_of[t], b) ? 1 : -1;
        port_background_lock();
        if (st > 0) {
            pre[t] = b;
            pre_key[t] = key_of[t];
            b = NULL;
        }
        pre_state[t] = st;
        port_background_unlock();
        free(b);
    }
    pre_busy = 0;
}

/* the game's thread, a mission set up: the planet's pictures read on the background thread */
void port_hd_preload(void)
{
    int t;
    if (!port_ground_pack[0] || pre_busy)
        return;
    if (pre_gen != planet_gen) {        /* another planet's: the last one's go */
        port_background_lock();
        for (t = 0; t < 0x40; t++) {
            free(pre[t]);
            pre[t] = NULL;
            pre_state[t] = 0;
        }
        port_background_unlock();
        pre_gen = planet_gen;
    }
    pre_busy = 1;
    if (!port_background(preload_job, NULL))
        pre_busy = 0;
}

/* the planet's pictures still being read (the loading screen waits for them) */
int port_hd_preloading(void)
{
    return pre_busy;
}

/* texture t's picture read ahead into buf: 1, else 0; -1 when the pack has none */
static int pre_take(int t, uint8_t *buf)
{
    int r = 0;
    port_background_lock();
    if (pre_state[t] == 1 && pre[t] && pre_key[t] == key_of[t]) {
        memcpy(buf, pre[t], 2 * (size_t)PORT_HD_BYTES);
        free(pre[t]);
        pre[t] = NULL;
        pre_state[t] = 0;
        r = 1;
    } else if (pre_state[t] == -1 && pre_gen == planet_gen)
        r = -1;
    port_background_unlock();
    return r;
}

static void forget_all(void)
{
    int i;
    for (i = 0; i < 0x40; i++)
        tex[i].slot = -1;
    for (i = 0; i < PORT_HD_SLOTS; i++)
        slot_of[i] = -1;
}

/* the display's thread: the card's layers are gone (a new device): all loaded again */
void port_hd_forget(void)
{
    forget_all();
}

/* the display's thread, a new picture drawn */
void port_hd_frame(void)
{
    frame++;
    if (!started) {
        const char *e = SDL_getenv("FREEFALL_GROUND_PACK");
        started = 1;
        if (e)
            snprintf(port_ground_pack, sizeof port_ground_pack, "%s", e);
    }
    if (strcmp(loaded_pack, port_ground_pack)) {    /* another pack (or none): all again */
        snprintf(loaded_pack, sizeof loaded_pack, "%s", port_ground_pack);
        forget_all();
        if (port_ground_pack[0])
            port_log("Ground mod %s\n", port_ground_pack);
    }
    if (seen_gen != planet_gen) {       /* another planet: its textures' layers found again */
        int i;
        seen_gen = planet_gen;
        for (i = 0; i < 0x40; i++)
            tex[i].slot = -1;
    }
}

/* the display's thread: the card's layer of the texture taken from the game's copy from in high
 * definition, -1 none (or not yet); one not on the card yet is loaded into buf (PORT_HD_BYTES, the
 * pixels to put on its layer: *loaded 1), or with buf NULL left for a later picture */
int port_hd_slot(const void *from, uint8_t *buf, int *loaded)
{
    int t, i, best = -1;
    *loaded = 0;
    if (!port_ground_pack[0])
        return -1;
    for (t = 0; t < nclean && clean_of[t] != from; t++)
        ;
    if (t == nclean || !keyed[t] || tex[t].slot == -2)
        return -1;
    if (tex[t].slot >= 0 && slot_key[tex[t].slot] == key_of[t] && slot_of[tex[t].slot] == t) {
        tex[t].used = frame;
        return tex[t].slot;
    }
    for (i = 0; i < PORT_HD_SLOTS; i++)     /* already on the card (from a planet before) */
        if (slot_of[i] >= 0 && slot_key[i] == key_of[t]) {
            slot_of[i] = t;
            tex[t].slot = i;
            tex[t].used = frame;
            return i;
        }
    if (!buf)
        return -1;
    i = pre_take(t, buf);
    if (i < 0 || (i == 0 && !load(key_of[t], buf))) {
        tex[t].slot = -2;
        return -1;
    }
    for (i = 0; i < PORT_HD_SLOTS; i++) {   /* a free layer, or the least lately used */
        if (slot_of[i] < 0) {
            best = i;
            break;
        }
        if (tex[slot_of[i]].used != frame && (best < 0 || tex[slot_of[i]].used < tex[slot_of[best]].used))
            best = i;
    }
    if (best < 0)
        return -1;                      /* (all of them in this picture) */
    if (slot_of[best] >= 0 && tex[slot_of[best]].slot == best)
        tex[slot_of[best]].slot = -1;
    slot_of[best] = t;
    slot_key[best] = key_of[t];
    tex[t].slot = best;
    tex[t].used = frame;
    *loaded = 1;
    return best;
}
