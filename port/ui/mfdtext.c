/* mfdtext.c -- smooth text for the cockpit's screens ("System status screen: One page",
 * src/game/hud/mfdsyspg.c).  The game has no small text font, so this draws Liberation Sans Bold
 * (the help screen's font, built into tnfree) with stb_truetype into the game's 8 bit canvas:
 * each pixel of a letter blends its colour with what is under it, and the result is the nearest
 * colour of the screen's palette, so the edges of the letters are smooth at whatever size the
 * view is drawn.  The canvas is passed in (the game's 2d.h and SDL's headers do not share a
 * file). */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include <stdlib.h>

#include "platform.h"
#include "hdtext.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb/stb_truetype.h"

extern const unsigned char port_font_sans[];       /* (Regular: the Bold one was too heavy and wide) */

static stbtt_fontinfo font;
static int font_ok, font_tried;

static int ready(void)
{
    if (!font_tried) {
        font_tried = 1;
        font_ok = stbtt_InitFont(&font, port_font_sans, 0);
    }
    return font_ok;
}

/* the screen's colour number n as 0..255 red, green, blue */
static void rgb_of(int n, int *r, int *g, int *b)
{
    int sh = port_video.dac_bits == 8 ? 0 : 2;
    int c[3], i;
    for (i = 0; i < 3; i++) {
        c[i] = port_video.dac[n * 3 + i] << sh;
        if (sh)
            c[i] |= c[i] >> 6;
    }
    *r = c[0];
    *g = c[1];
    *b = c[2];
}

static uint8_t pal_rgb[256][3];
static int pal_stamp = -1;

static void load_palette(void)
{
    int i;
    for (i = 0; i < 256; i++) {
        int r, g, b;
        rgb_of(i, &r, &g, &b);
        pal_rgb[i][0] = (uint8_t)r;
        pal_rgb[i][1] = (uint8_t)g;
        pal_rgb[i][2] = (uint8_t)b;
    }
    pal_stamp = 0;
}

static int nearest(int r, int g, int b)
{
    int best = 0, bd = 1 << 30, i;
    for (i = 0; i < 256; i++) {
        int dr = pal_rgb[i][0] - r, dg = pal_rgb[i][1] - g, db = pal_rgb[i][2] - b;
        int d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;     /* (the eye's weights, roughly) */
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

/* the width of s in canvas pixels at the em size `size` */
float port_mfd_text_w(const char *s, float size)
{
    float sc, w = 0;
    int prev = 0;

    if (!ready())
        return 0;
    sc = stbtt_ScaleForPixelHeight(&font, size);
    for (; *s; s++) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&font, (unsigned char)*s, &adv, &lsb);
        if (prev)
            w += sc * stbtt_GetCodepointKernAdvance(&font, prev, (unsigned char)*s);
        w += sc * adv;
        prev = (unsigned char)*s;
    }
    return w;
}


/* ---- the lines for the window's own resolution (hdtext.h) ---- */
volatile int port_hd_text_ok;
extern unsigned char game_in_mission;
/* tngfx.c: the game's back canvas */
int port_back_canvas(const uint8_t **bits, int *row, int *h);

#define HD_MAX 128
static port_hd_item hd_items[HD_MAX];
static int hd_n, hd_next;
static volatile int hd_lock;

static void hd_take(void)
{
    while (__sync_lock_test_and_set(&hd_lock, 1))
        ;
}

static void hd_give(void)
{
    __sync_lock_release(&hd_lock);
}

/* the canvas at bits (row bytes a row): its top left on the screen, and the canvas the markers go
 * in (the back canvas; NULL: the screen itself).  0: not a canvas of the screen */
static int hd_origin(const uint8_t *bits, int row, int *x, int *y, const uint8_t **base, int *bpitch)
{
    const uint8_t *bb, *vr = port_video.vram + port_video.start;
    int brow, bh, vp = port_video.pitch;

    if (port_back_canvas(&bb, &brow, &bh) && row == brow && bits >= bb && bits < bb + (size_t)brow * bh) {
        long off = (long)(bits - bb);
        *x = (int)(off % brow);
        *y = (int)(off / brow);
        *base = bb;
        *bpitch = brow;
        return 1;
    }
    if (vp > 0 && row == vp && bits >= vr && bits < vr + (size_t)vp * port_video.h) {
        long off = (long)(bits - vr);
        *x = (int)(off % vp);
        *y = (int)(off / vp);
        *base = NULL;
        *bpitch = vp;
        return 1;
    }
    return 0;
}

/* a line is going to be drawn at n's place: the lines there are gone (a line drawn over a line, or
 * the same one again): their marker pixels back to what they were, the lines marked dead (they
 * stay in the list, as the screen still shows them, until the new one is in: hd_record) */
static void hd_cover(const port_hd_item *n)
{
    const uint8_t *bb;
    int brow = 0, bh = 0, i, m;
    float nm = n->y + n->size * 0.5f;

    if (!port_back_canvas(&bb, &brow, &bh))
        bb = NULL;
    hd_take();
    for (i = 0; i < hd_n; i++) {
        port_hd_item *o = &hd_items[i];
        if (fabsf(o->y + o->size * 0.5f - nm) >= 0.5f * (o->size < n->size ? o->size : n->size) ||
            o->x >= n->x + n->w || n->x >= o->x + o->w)
            continue;
        if (o->base && o->base == bb && o->bpitch == brow)
            for (m = 0; m < o->nm; m++) {
                uint8_t *p = (uint8_t *)o->base + (size_t)o->my[m] * brow + o->mx[m];
                if (*p == o->mv[m])
                    *p = o->mo[m];
            }
        o->dead = 1;
    }
    hd_give();
}

static void hd_sweep(void)              /* (locked) the dead lines out */
{
    int i;
    for (i = 0; i < hd_n;)
        if (hd_items[i].dead)
            hd_items[i] = hd_items[--hd_n];
        else
            i++;
    if (hd_next >= hd_n)
        hd_next = 0;
}

static void hd_record(const port_hd_item *it)
{
    hd_take();
    hd_sweep();
    if (hd_n < HD_MAX)
        hd_items[hd_n++] = *it;
    else {
        hd_items[hd_next] = *it;
        hd_next = (hd_next + 1) % HD_MAX;
    }
    hd_give();
}

int port_hd_snapshot(port_hd_item *out, int max)
{
    const uint8_t *vr = port_video.vram + port_video.start, *bb;
    int vp = port_video.pitch, vw = port_video.w, vh = port_video.h, i, k = 0, brow = 0, bh = 0;
    uint64_t now = port_now_us();

    if (!port_back_canvas(&bb, &brow, &bh))
        bb = NULL;
    hd_take();
    for (i = 0; i < hd_n;) {
        const port_hd_item *it = &hd_items[i];
        int m, ok_back = it->base != NULL && it->base == bb && it->bpitch == brow, ok_scr = vp > 0;
        for (m = 0; m < it->nm; m++) {
            int mx = it->mx[m], my = it->my[m];
            if (ok_back && (my >= bh || it->base[(size_t)my * brow + mx] != it->mv[m]))
                ok_back = 0;
            if (ok_scr && (mx >= vw || my >= vh || vr[(size_t)my * vp + mx] != it->mv[m]))
                ok_scr = 0;
        }
        if (!ok_back && !ok_scr) {
            /* covered (a popup over it) or gone (painted over): not drawn.  It stays a while: when
             * the game puts the picture under a popup back, its markers are back too */
            if (now - it->seen > 20000000ull) {
                hd_items[i] = hd_items[--hd_n];
                if (hd_next >= hd_n)
                    hd_next = 0;
                continue;
            }
            i++;
            continue;
        }
        hd_items[i].seen = now;
        if (k < max)
            out[k++] = *it;
        i++;
    }
    hd_give();
    return k;
}

static float smooth(float a, float b, float v)
{
    float t = (v - a) / (b - a);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

static uint8_t *vec_bitmap(const port_hd_item *it, float kx, float ky, int *wo, int *ho);

/* the line's mask as a smooth shape at the window's pixels: the mask read as an image (bilinear)
 * and cut through a soft threshold, so the font's letters keep their shapes with clean edges */
uint8_t *port_hd_bitmap(const port_hd_item *it, float kx, float ky, int *wo, int *ho)
{
    int ow = (int)ceilf(it->mw * it->rel * kx), oh = (int)ceilf(it->mh * it->rel * ky), X, Y;
    float sx = 1.f / (it->rel * kx), sy = 1.f / (it->rel * ky);
    uint8_t *out;

    if (it->text[0])
        return vec_bitmap(it, kx, ky, wo, ho);

    if (ow < 1 || oh < 1 || ow > 4096 || oh > 512)
        return NULL;
    out = malloc((size_t)ow * oh);
    if (!out)
        return NULL;
    /* each output pixel is the share of it the font's pixels cover (a box filter): the letters are
     * the font's own blocks, as even as at a whole number of window pixels to a font pixel, with an
     * anti-aliased edge a window pixel wide */
    (void)smooth;
    for (Y = 0; Y < oh; Y++) {
        float ya = Y * sy, yb = (Y + 1) * sy;
        int j0 = (int)floorf(ya), j1 = (int)ceilf(yb);
        for (X = 0; X < ow; X++) {
            float xa = X * sx, xb = (X + 1) * sx, sum = 0;
            int i0 = (int)floorf(xa), i1 = (int)ceilf(xb), i, j;
            for (j = j0; j < j1 && j < it->mh; j++) {
                float wy = (j + 1 < yb ? j + 1 : yb) - (j > ya ? j : ya);
                if (j < 0)
                    continue;
                for (i = i0; i < i1 && i < it->mw; i++) {
                    float wx = (i + 1 < xb ? i + 1 : xb) - (i > xa ? i : xa);
                    if (i >= 0 && it->mask[j * it->mw + i])
                        sum += wx * wy;
                }
            }
            sum /= sx * sy;
            out[(size_t)Y * ow + X] = (uint8_t)(255.f * (sum > 1 ? 1 : sum));
        }
    }
    *wo = ow;
    *ho = oh;
    return out;
}

void port_hd_free(uint8_t *p)
{
    free(p);
}

int port_hd_mask_line(uint8_t *bits, int row, int w, int h, const uint8_t *mask, int mw, int mh, int x, int y,
                      int colour, float rel)
{
    static port_hd_item it;             /* (large: not on the stack) */
    int ox, oy, bpitch, i, j, n = 0, c = 0, pick;
    const uint8_t *base;
    short cand_x[PORT_HD_MW * PORT_HD_MH / 4], cand_y[PORT_HD_MW * PORT_HD_MH / 4];

    if (!port_hd_text_ok || !game_in_mission || mw < 1 || mh < 1 || mw > PORT_HD_MW || mh > PORT_HD_MH ||
        !hd_origin(bits, row, &ox, &oy, &base, &bpitch))
        return 0;
    memset(&it, 0, sizeof it);
    memcpy(it.mask, mask, (size_t)mw * mh);
    it.mw = mw;
    it.mh = mh;
    it.rel = rel;
    it.x = (float)(ox + x);
    it.y = (float)(oy + y);
    it.w = mw * rel;
    it.size = mh * rel;
    it.colour = colour;
    it.cx = ox;
    it.cy = oy;
    it.cw = w;
    it.ch = h;
    it.base = base;
    it.bpitch = bpitch;
    it.seen = port_now_us();
    hd_cover(&it);
    /* the markers: pixels of the letters (inside the canvas, where the colour is not already the
     * letters'), the best joined ones first (a pixel with company hides best under the smoothed
     * letter), spread along the line */
    for (j = 0; j < mh; j++)
        for (i = 0; i < mw; i++) {
            int px = x + (int)(i * rel), py = y + (int)(j * rel), a, b, nb = 0;     /* (the line's place on the canvas) */
            if (!mask[j * mw + i] || px < 0 || px >= w || py < 0 || py >= h || bits[(size_t)py * row + px] == colour)
                continue;
            for (b = -1; b <= 1; b++)
                for (a = -1; a <= 1; a++)
                    if (i + a >= 0 && i + a < mw && j + b >= 0 && j + b < mh && mask[(j + b) * mw + i + a])
                        nb++;
            if (nb >= 4 && n < (int)(sizeof cand_x / sizeof cand_x[0])) {
                cand_x[n] = (short)px;
                cand_y[n] = (short)py;
                n++;
            }
        }
    if (!n)                             /* (thin letters: any pixel) */
        for (j = 0; j < mh; j++)
            for (i = 0; i < mw; i++) {
                int px = x + (int)(i * rel), py = y + (int)(j * rel);
                if (mask[j * mw + i] && px >= 0 && px < w && py >= 0 && py < h && bits[(size_t)py * row + px] != colour &&
                    n < (int)(sizeof cand_x / sizeof cand_x[0])) {
                    cand_x[n] = (short)px;
                    cand_y[n] = (short)py;
                    n++;
                }
            }
    if (!n)
        return 0;
    pick = n < PORT_HD_MARKS ? n : PORT_HD_MARKS;
    for (i = 0; i < pick; i++) {
        int q = (int)((long)i * n / pick);
        uint8_t *d = bits + (size_t)cand_y[q] * row + cand_x[q];
        if (*d == colour)               /* (two pixels of the mask on one of the canvas) */
            continue;
        it.mo[c] = *d;
        it.mv[c] = (uint8_t)colour;
        it.mx[c] = (short)(ox + cand_x[q]);
        it.my[c] = (short)(oy + cand_y[q]);
        *d = (uint8_t)colour;
        c++;
    }
    if (!c)
        return 0;
    it.nm = c;
    hd_record(&it);
    return 1;
}

/* ---- a line in the vector font (Liberation Sans), the window's to draw at its own pixels: for text
 * smaller than the game's font has (the suit figure's percentages) ---- */
#define VEC_SXM 0.92f
#define VEC_BASE 0.82f                  /* the baseline, in em from the line's top */

float port_hd_vec_width(const char *s, float size)
{
    return port_mfd_text_w(s, size) * VEC_SXM;
}

/* A label of the vector font at (x, y) of the canvas at bits, which may be beside the canvas' own
 * pixels (the suit figure's numbers beside its picture): the window draws it over the whole screen.
 * The canvas holds no markers of it; it stays while the nw pixels (wx, wy: canvas pixels of the
 * thing it labels, as they are now) stay as they are.  1: it will be drawn */
int port_hd_vec_label(uint8_t *bits, int row, int w, int h, const char *s, int x, int y, float size, int colour,
                      const short *wx, const short *wy, int nw)
{
    static port_hd_item it;
    int ox, oy, bpitch, k;
    const uint8_t *base;

    if (!port_hd_text_ok || !game_in_mission || strlen(s) >= sizeof it.text || !ready() || nw < 1 ||
        nw > PORT_HD_MARKS || !hd_origin(bits, row, &ox, &oy, &base, &bpitch))
        return 0;
    memset(&it, 0, sizeof it);
    strcpy(it.text, s);
    it.tsize = size;
    it.sxm = VEC_SXM;
    it.rel = 1.f;
    it.x = (float)(ox + x);
    it.y = (float)(oy + y);
    it.w = port_hd_vec_width(s, size);
    it.size = size * 1.25f;
    it.colour = colour;
    it.cx = 0;                          /* (clipped to the screen) */
    it.cy = 0;
    it.cw = port_video.w;
    it.ch = port_video.h;
    it.base = base;
    it.bpitch = bpitch;
    it.seen = port_now_us();
    for (k = 0; k < nw; k++)
        if (wx[k] >= 0 && wx[k] < w && wy[k] >= 0 && wy[k] < h) {
            uint8_t v = bits[(size_t)wy[k] * row + wx[k]];
            it.mx[it.nm] = (short)(ox + wx[k]);
            it.my[it.nm] = (short)(oy + wy[k]);
            it.mv[it.nm] = v;
            it.mo[it.nm] = v;
            it.nm++;
        }
    if (!it.nm)
        return 0;
    hd_cover(&it);
    hd_record(&it);
    return 1;
}

/* the vector line's letters as an alpha bitmap (it->w x it->size of the canvas' pixels from the
 * line's top left, kx x ky window pixels each) */
static uint8_t *vec_bitmap(const port_hd_item *it, float kx, float ky, int *wo, int *ho)
{
    int ow = (int)ceilf((it->w + 2) * kx), oh = (int)ceilf(it->size * ky), prev = 0;
    float sc, sx, sy, pen = 0;
    uint8_t *out;
    const char *s;

    if (!ready() || ow < 1 || oh < 1 || ow > 4096 || oh > 512)
        return NULL;
    out = calloc((size_t)ow * oh, 1);
    if (!out)
        return NULL;
    sc = stbtt_ScaleForPixelHeight(&font, it->tsize);
    sx = sc * it->sxm * kx;
    sy = sc * ky;
    for (s = it->text; *s; s++) {
        int ch = (unsigned char)*s, adv, lsb, bw, bh, gx, gy, i, j;
        unsigned char *bm;
        float fx;

        stbtt_GetCodepointHMetrics(&font, ch, &adv, &lsb);
        if (prev)
            pen += sx * stbtt_GetCodepointKernAdvance(&font, prev, ch);
        fx = pen - floorf(pen);
        bm = stbtt_GetCodepointBitmapSubpixel(&font, sx, sy, fx, 0, ch, &bw, &bh, &gx, &gy);
        if (bm) {
            for (j = 0; j < bh; j++)
                for (i = 0; i < bw; i++) {
                    int X = (int)floorf(pen) + gx + i, Y = (int)floorf(it->tsize * VEC_BASE * ky + .5f) + gy + j, v;
                    if (X < 0 || X >= ow || Y < 0 || Y >= oh)
                        continue;
                    v = out[(size_t)Y * ow + X] + bm[j * bw + i];
                    out[(size_t)Y * ow + X] = (uint8_t)(v > 255 ? 255 : v);
                }
            stbtt_FreeBitmap(bm, NULL);
        }
        pen += sx * adv;
        prev = ch;
    }
    {   /* (small text over busy art: heavier) */
        size_t i;
        for (i = 0; i < (size_t)ow * oh; i++) {
            int v = out[i] * 7 / 4;
            out[i] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
    *wo = ow;
    *ho = oh;
    return out;
}

/* ---- s in Liberation Sans into the canvas (the status page's text where the window cannot lay
 * the game's letters over it) ---- */
static void run(uint8_t *bits, int row, int w, int h, const char *s, float x, float y, float size, float sxm, int colour)
{
    float sc, pen = x, scx;
    int prev = 0, fr, fg, fb;

    load_palette();
    rgb_of(colour, &fr, &fg, &fb);
    sc = stbtt_ScaleForPixelHeight(&font, size);
    scx = sc * sxm;
    for (; *s; s++) {
        int ch = (unsigned char)*s, adv, lsb, bw, bh, ox, oy, i, j;
        unsigned char *bm;
        float fx;

        stbtt_GetCodepointHMetrics(&font, ch, &adv, &lsb);
        if (prev)
            pen += scx * stbtt_GetCodepointKernAdvance(&font, prev, ch);
        fx = pen - floorf(pen);
        bm = stbtt_GetCodepointBitmapSubpixel(&font, scx, sc, fx, 0, ch, &bw, &bh, &ox, &oy);
        if (bm) {
            int bx = (int)floorf(pen) + ox, by = (int)floorf(y + .5f) + oy;
            for (j = 0; j < bh; j++)
                for (i = 0; i < bw; i++) {
                    int px = bx + i, py = by + j, a = bm[j * bw + i];
                    uint8_t *d;
                    int r, g, b;
                    if (!a || px < 0 || px >= w || py < 0 || py >= h)
                        continue;
                    a = (int)(255.f * powf(a / 255.f, 0.75f));      /* (a little heavier: small text) */
                    d = bits + (size_t)py * row + px;
                    r = (pal_rgb[*d][0] * (255 - a) + fr * a) / 255;
                    g = (pal_rgb[*d][1] * (255 - a) + fg * a) / 255;
                    b = (pal_rgb[*d][2] * (255 - a) + fb * a) / 255;
                    *d = (uint8_t)nearest(r, g, b);
                }
            stbtt_FreeBitmap(bm, NULL);
        }
        pen += scx * adv;
        prev = ch;
    }
}

void port_mfd_text(uint8_t *bits, int row, int w, int h, const char *s, float x, float y, float size, int colour)
{
    if (ready())
        run(bits, row, w, h, s, x, y, size, 1.f, colour);
}

/* "HUD text: Smooth" (GfxDrawText, tngfx.c) */
int port_smooth_text = 1;               /* the option */
int port_text_raw;                      /* the text is drawn for something that reads its pixels (maps, labels) */
