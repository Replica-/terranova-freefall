/* gpufar.c -- Freefall: the GPU ground's far land (gpuland.c).
 *
 * Beyond the terrain's polygons (the smooth bands, at most 48 squares out: the ring patterns end
 * there) the game draws the land with its ray caster (haze.c, colras.c), column by column in
 * screen space: nothing there is a polygon the GPU ground could catch.  So the far land is made
 * here from the map, in the main view's sharp drawing after the game drew it: for each of the
 * camera's column bands, the squares of its rings at its step (1, 2, 4, 8 squares), each turned
 * into the game's view space the way terrrast.c turns the near ground's corners (the ff_view
 * matrix, a cell 1.0, the height times its height column), lit by its corners' shade as the near
 * ground is, through the light table of its haze level and fog as weather.c's squares are, with
 * its square's texture.  The caster's pixels are noted as the ground's (colras.c, haze.c), so the
 * card's far land shows where the game's does; where the card has none (water, a crack between
 * two steps) the game's pixel stays (gpuland_mix).
 * Left out for now: water (the game's), the textures' turn by the square's variant, the infrared. */
#include <math.h>
#include <stdint.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include "g5_a.h"
#include "g5_c.h"
#include "g6_b.h"
#include "mapedge.h"
#include "gpuland.h"

void port_log(const char *fmt, ...);

extern ushort port_poly_have[PF_W][PF_W], port_poly_gen;   /* terrstrp.c: squares with polygons */
int port_hz_water(uchar *c);                                /* haze.c */
int port_fog_gpu(float *start, float *end, int *colour);    /* fog.c */
extern unsigned long tn_ticks;                              /* the game's 250 Hz clock */
extern uchar sky_water[0x100];                              /* rndsky.c: the water colours */
extern uchar game_41DE34;                                   /* the planet's kind (g1_c.h) */

#define NEAR_Z 0.05f
#define SIDE 1.15f                      /* x / z and y / z past the view's edge still kept */
static const float hmax = 512.0f;      /* a square's height around its middle's, at most (map units;
                                         * the quick test's room: generous) */
#define BLK 8                           /* a block of 8 x 8 steps is tested first, as a whole: the
                                         * squares behind or beside the view (half the rings) skip
                                         * their own tests */

static uchar *far_cell(long x, long y)
{
    x = x < -PF_M ? -PF_M : x > 0x200 + PF_M ? 0x200 + PF_M : x;
    y = y < -PF_M ? -PF_M : y > 0x200 + PF_M ? 0x200 + PF_M : y;
    return PF_CELL(x, y);
}

/* the haze level of a square d squares away (weather.c bin_haze) */
static long far_haze(long d, long bv)
{
    long v;
    d = d < 0 ? 0 : d > 0x3FF ? 0x3FF : d;
    v = (long)((ulong)hviewdiv_2AB3CC(d, bv) << 4) >> 16;
    return v > 15 ? 15 : v < 0 ? 0 : v;
}

/* the drawing's values (port_gl_far) */
static struct {
    float M[9], mz[3], vx, vy, rz, rx;
    long cx, cy, bv, haze_r[512];
    int storm, gpu_fog;
} fs;

/* the haze level of ring r (once a drawing) */
static long far_ring_haze(long r)
{
    if (r >= 0 && r < 512) {            /* (about the square's distance; once a ring) */
        if (fs.haze_r[r] < 0)
            fs.haze_r[r] = far_haze(r * 1414 / 1000, fs.bv);
        return fs.haze_r[r];
    }
    return far_haze(r * 1414 / 1000, fs.bv);
}

/* the square (gx, gy), s squares a side, on ring r: to the card when the view sees it */
static void far_square(long gx, long gy, long s, long r)
{
    static const long cor[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    const float *M = fs.M, *mz = fs.mz;
    PortGlVert v[4];
    uchar *cell = far_cell(gx, gy), *tex;
    const uchar *lt;
    int out_l = 0, out_r = 0, out_t = 0, out_b = 0, behind = 0, j;
    long lv, t;
    {   /* the square's middle at its height, with room for its size: off the view (behind, or
         * well past a side), before its corners are worked out */
        float ex = gx + s * 0.5f - fs.vx, ey = gy + s * 0.5f - fs.vy;
        float h = (float)((short)*(ushort *)(cell + 1) >> 4);
        float zc = ey * M[6] + ex * M[8] + h * M[7] + mz[2];
        float xc = ey * M[0] + ex * M[2] + h * M[1] + mz[0];
        if (zc + fs.rz < NEAR_Z || xc - fs.rx > SIDE * (zc + fs.rz) || xc + fs.rx < -SIDE * (zc + fs.rz))
            return;
    }
    if (s == 1 && PF_IN(gx, gy) && port_poly_have[gy + PF_M][gx + PF_M] == port_poly_gen)
        return;                         /* the near ground's polygons are there */
    if (port_hz_water(cell))
        return;                         /* the game's water */
    for (j = 0; j < 4; j++) {
        long col = gx + cor[j][0] * s, row = gy + cor[j][1] * s;
        uchar *c = far_cell(col, row);
        float ex = col - fs.vx, ey = row - fs.vy, h = (float)((short)*(ushort *)(c + 1) >> 4);
        float x = ey * M[0] + ex * M[2] + h * M[1] + mz[0];
        float y = ey * M[3] + ex * M[5] + h * M[4] + mz[1];
        float z = ey * M[6] + ex * M[8] + h * M[7] + mz[2];
        v[j].x = x;
        v[j].y = y;
        v[j].z = z;
        v[j].u = (float)(cor[j][0] * 64 * s);
        v[j].v = (float)(cor[j][1] * 64 * s);
        v[j].shade = fs.storm ? 15.5f : (float)(15 - ((*(ushort *)c >> 6) & 0xE)) + 0.5f;
        behind += z < NEAR_Z;
        out_l += x < -SIDE * z;
        out_r += x > SIDE * z;
        out_t += y < -SIDE * z;
        out_b += y > SIDE * z;
    }
    if (behind || out_l == 4 || out_r == 4 || out_t == 4 || out_b == 4)
        return;
    t = *cell & 0x7F;
    tex = s == 1 && (t & 0x40) ? BlastFindTmap(t & 0x3F) : planet_tex[t & 0x3F];
    if (!tex)
        return;
    lv = far_ring_haze(r);
    lt = port_s3d_haze_ltab ? port_s3d_haze_ltab + lv * 0x1800 : grd_screen->ltab;
    if (port_fog_on && !fs.gpu_fog) {
        long f = (port_fog_at(((gx << 16) + (s << 15)) - ff_view.x, ((gy << 16) + (s << 15)) - ff_view.y) + 0x80) >> 8;
        lt = port_fog_ltab((int)lv, lt, (int)f);
    }
    if (s == 1 && (t & 0x40))           /* a blast mark's copy: the clean texture under it (gpuland.h) */
        port_gl_blast_base(planet_tex[t & 0x3F]);
    port_gl_poly(v, 4, tex, 0, lt);
}

/* The column bands kept on the card (gpuland.h port_gl_far_mesh): their squares all round in map
 * space around the viewer's square, made again when the viewer moves to another square or what
 * they are made of changes (the bands, the haze, the textures, the light tables, the storm), and
 * every 120 pictures (the blasts change the map).  The card turns them by each picture's view and
 * cuts them at its edges, so nothing is tested here a picture.  A square with a blast's texture
 * (it comes and goes) is listed and drawn each picture as before. */
#define FAR_BLASTS 4096
#define FAR_SUB 4                       /* the land rounded: each far quad in 4 x 4 pieces */
#define FAR_SKIRT 8.0f                  /* the skirts' depth a square of the step (height units; 48 hung
                                         * walls over the water past every coast, mission 38) */
typedef struct {
    struct {
        long cx, cy, band0, band_end, band[6][3], bv, storm, ntex;
        const void *tex0, *haze, *ltab, *map;
    } key;
    unsigned gen;
    unsigned long age;                  /* pictures since it was made */
    uchar tused[64], lused[16];
    long blast[FAR_BLASTS][2];
    int nblast;
} FarKept;
static FarKept fks[4];                  /* each view's (gpuland.c: the main view, the side screens) */
int port_gl_cur_view(void);
#define fk (fks[port_gl_cur_view() & 3])

static float round_h(float e, float s);   /* (below) */

static int far_kept(void)
{
    static const long cor[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    PortGlFarVert *o;
    size_t n = 0, most = 0;
    long k;
    {
        typeof(fk.key) key;             /* (cleared whole: compared with its padding) */
        memset(&key, 0, sizeof key);
        key.cx = fs.cx;
        key.cy = fs.cy;
        key.band0 = ff_cam.band0;
        key.band_end = ff_cam.band_end;
        for (k = ff_cam.band0; k < ff_cam.band_end && k < 6; k++) {
            key.band[k][0] = ff_cam.band[k].a;
            key.band[k][1] = ff_cam.band[k].b;
            key.band[k][2] = ff_cam.band[k].step;
        }
        key.bv = fs.bv;
        key.storm = fs.storm;
        key.ntex = planet_tex_count;
        key.tex0 = planet_tex[0];
        key.haze = port_s3d_haze_ltab;
        key.ltab = grd_screen->ltab;
        key.map = GMAP;
        if (fk.gen && !memcmp(&key, &fk.key, sizeof key) && ++fk.age < 120)
            return 1;
        fk.key = key;
    }
    fk.gen = 0;
    fk.age = 0;
    fk.nblast = 0;
    memset(fk.tused, 0, sizeof fk.tused);
    memset(fk.lused, 0, sizeof fk.lused);
    for (k = ff_cam.band0; k < ff_cam.band_end && k < 6; k++) {    /* (the squares at most) */
        long s = ff_cam.band[k].step < 1 ? 1 : ff_cam.band[k].step, w = 2 * ff_cam.band[k].b / s + 3;
        most += (size_t)w * w * (6 * FAR_SUB * FAR_SUB + 4 * 6 * FAR_SUB);  /* (its triangles, its skirts') */
    }
    if (!most || !(o = port_gl_far_mesh(most)))
        return 0;
    for (k = ff_cam.band0; k < ff_cam.band_end && k < 6; k++) {
        long a = ff_cam.band[k].a, b = ff_cam.band[k].b, s = ff_cam.band[k].step, gx, gy, x0, y0;
        if (s < 1)
            s = 1;
        if (b <= a)
            continue;
        x0 = (fs.cx - b) & ~(s - 1);
        y0 = (fs.cy - b) & ~(s - 1);
        for (gy = y0; gy <= fs.cy + b; gy += s)
            for (gx = x0; gx <= fs.cx + b; gx += s) {
                long dx = gx + s / 2 - fs.cx, dy = gy + s / 2 - fs.cy, t, lv, j;
                long r = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
                static const int fan[6] = { 0, 1, 2, 0, 2, 3 };
                uchar *cell;
                if (r < a || r >= b)
                    continue;
                cell = far_cell(gx, gy);
                if (port_hz_water(cell))
                    continue;           /* the game's water */
                t = *cell & 0x7F;
                if (s == 1 && (t & 0x40)) { /* a blast's texture: each picture (far_square) */
                    if (fk.nblast < FAR_BLASTS) {
                        fk.blast[fk.nblast][0] = gx;
                        fk.blast[fk.nblast++][1] = gy;
                    }
                    continue;
                }
                t &= 0x3F;
                if (t >= planet_tex_count || !planet_tex[t])
                    continue;
                lv = far_ring_haze(r);
                fk.tused[t] = 1;
                fk.lused[lv] = 1;
                {
                    PortGlFarVert cv[4];        /* its corners */
                    for (j = 0; j < 4; j++) {
                        long col = gx + cor[j][0] * s, row = gy + cor[j][1] * s;
                        const uchar *c = far_cell(col, row);
                        PortGlFarVert *p = &cv[j];
                        p->a[0] = (float)(col - fs.cx);
                        p->a[1] = (float)(row - fs.cy);
                        p->a[2] = (float)((short)*(ushort *)(c + 1) >> 4);
                        p->a[3] = fs.storm ? 15.5f : (float)(15 - ((*(ushort *)c >> 6) & 0xE)) + 0.5f;
                        p->b[0] = (float)(cor[j][0] * 64 * s);
                        p->b[1] = (float)(cor[j][1] * 64 * s);
                        p->b[2] = (float)t;
                        p->b[3] = (float)lv;
                    }
                    PortGlFarVert gp[FAR_SUB + 1][FAR_SUB + 1];
                    int rounded = port_gl_round_k() > 0;
                    int ns = s * 2 < FAR_SUB ? (int)s * 2 : FAR_SUB;  /* (pieces a half square, as the near
                                                     * ground's edges: no cracks where they meet) */
                    if (rounded) {                  /* the land rounded: FAR_SUB x FAR_SUB pieces on the
                                                     * smooth surface (round_h) */
                        int a, b2, kk;
                        for (a = 0; a <= ns; a++)
                            for (b2 = 0; b2 <= ns; b2++) {
                                float fu = (float)a / ns, fv = (float)b2 / ns;
                                PortGlFarVert *q = &gp[b2][a];
                                for (kk = 0; kk < 4; kk++)
                                    q->a[kk] = (cv[0].a[kk] * (1 - fu) + cv[1].a[kk] * fu) * (1 - fv) +
                                               (cv[3].a[kk] * (1 - fu) + cv[2].a[kk] * fu) * fv;
                                q->b[0] = cv[0].b[0] + (cv[1].b[0] - cv[0].b[0]) * fu;
                                q->b[1] = cv[0].b[1] + (cv[3].b[1] - cv[0].b[1]) * fv;
                                q->b[2] = cv[0].b[2];
                                q->b[3] = cv[0].b[3];
                                if ((a % ns) || (b2 % ns)) {   /* (the corners the map's) */
                                    float h = round_h(fs.cx + q->a[0], fs.cy + q->a[1]);
                                    q->a[2] += port_gl_round_k() * (h - q->a[2]);
                                }
                            }
                        for (a = 0; a < ns; a++)
                            for (b2 = 0; b2 < ns; b2++) {
                                o[n++] = gp[b2][a], o[n++] = gp[b2][a + 1], o[n++] = gp[b2 + 1][a + 1];
                                o[n++] = gp[b2][a], o[n++] = gp[b2 + 1][a + 1], o[n++] = gp[b2 + 1][a];
                            }
                    } else
                        for (j = 0; j < 6; j++)
                            o[n++] = cv[fan[j]];
                    /* a skirt down from each edge (FAR_SKIRT x its size): where a ring of finer
                     * squares meets a coarser one, the finer edge's corners at the map's heights
                     * and the coarser square's straight edge leave a crack on a ridge, the haze
                     * showing through as a bright line (Ivanhoe's hillside); under an edge is the
                     * land's inside, so the skirt shows only through such a crack */
                    for (j = 0; j < 4; j++) {
                        static const int nb[4][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
                        PortGlFarVert t0 = cv[j], t1 = cv[(j + 1) & 3], b0 = t0, b1 = t1;
                        /* (not toward the game's water: no land there to crack against, and the wall
                         * hung in the open along every coast, a stretched curtain down to the sea) */
                        {               /* (the squares just outside the edge: its two ends and middle) */
                            long ex0 = gx + cor[j][0] * s, ey0 = gy + cor[j][1] * s;
                            long ex1 = gx + cor[(j + 1) & 3][0] * s, ey1 = gy + cor[(j + 1) & 3][1] * s;
                            long ox = nb[j][0] < 0 ? -1 : 0, oy = nb[j][1] < 0 ? -1 : 0, q, wet = 0;
                            for (q = 0; q <= 2 && !wet; q++) {
                                long px = ex0 + (ex1 - ex0) * q / 2, py = ey0 + (ey1 - ey0) * q / 2;
                                px += ox, py += oy;                 /* (the square on the outside) */
                                if (q == 2 && nb[j][0] == 0)
                                    px -= 1;                        /* (the last corner's square: its own) */
                                if (q == 2 && nb[j][1] == 0)
                                    py -= 1;
                                wet = port_hz_water(far_cell(px, py));
                            }
                            if (wet)
                                continue;
                        }
                        if (rounded) {          /* (along the rounded edge: a straight skirt poked up
                                                 * through the land where it dips, a bright sliver) */
                            int q2;
                            for (q2 = 0; q2 < ns; q2++) {
                                int a0 = cor[j][0] * ns + (cor[(j + 1) & 3][0] - cor[j][0]) * q2;
                                int c0 = cor[j][1] * ns + (cor[(j + 1) & 3][1] - cor[j][1]) * q2;
                                int a1 = a0 + (cor[(j + 1) & 3][0] - cor[j][0]);
                                int c1 = c0 + (cor[(j + 1) & 3][1] - cor[j][1]);
                                PortGlFarVert u0 = gp[c0][a0], u1 = gp[c1][a1], d0 = u0, d1 = u1;
                                d0.a[2] -= FAR_SKIRT * s;
                                d1.a[2] -= FAR_SKIRT * s;
                                o[n++] = u0, o[n++] = u1, o[n++] = d1;
                                o[n++] = u0, o[n++] = d1, o[n++] = d0;
                            }
                            continue;
                        }
                        b0.a[2] -= FAR_SKIRT * s;
                        b1.a[2] -= FAR_SKIRT * s;
                        o[n++] = t0;
                        o[n++] = t1;
                        o[n++] = b1;
                        o[n++] = t0;
                        o[n++] = b1;
                        o[n++] = b0;
                    }
                }
            }
    }
    fk.gen = port_gl_far_publish(n);
    return fk.gen != 0;
}

/* The sun for the shadows (gpuland.c): the map's sun (ffpipe.c ffpipe_29E5FC: its heading and
 * elevation, as the sky draws it, rndsky.c; its diffuse and ambient light) as a direction toward
 * it in view space.  On the map a square is 24 of the heights' units (the view's height column is
 * scaled by 1/24, g5_b.h FfView); the sun's heading is turned from the camera's (its forward and
 * right on the map: the view's inverse) by the sun's heading less the camera's, as the sky places
 * it.  No shadows in the infrared, with no sun light, or with the sun at or below the horizon.
 * FREEFALL_SUN_AT=a[,e] (testing): the sun a degrees round from the camera's way (90: on its right),
 * e above the horizon */
float port_gl_sun_h[2];

/* The land rounded (gpuland.c port_gl_poly splits the ground's triangles): the game's land is flat
 * between the map's corners (two triangles a square, map.c), so hills were faceted.  A point of a
 * ground polygon in view space (the game's view, ff_view, as the polygons are drawn) is taken to the
 * map, its height there put on a Catmull-Rom surface through the corners (the same heights at the
 * corners: it only curves between them) and brought back.  FREEFALL_ROUND=0..1 its strength */
static float round_k = -1;

extern int port_far_smooth;             /* "Terrain smoothing" (screen.c): the rounding comes with it */

float port_gl_round_k(void)
{
    if (round_k < 0) {
        const char *e = getenv("FREEFALL_ROUND");
        round_k = e ? (float)atof(e) : 1.0f;
    }
    return port_far_smooth ? round_k : 0;
}

static float cr(float p0, float p1, float p2, float p3, float t)
{
    return p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0)));
}

static float hunits(long x, long y)     /* a corner's height, the view's height units */
{
    return (float)((short)*(ushort *)(far_cell(x, y) + 1) >> 4);
}

/* the smooth surface's height at (east, south) on the map, the view's height units */
static float round_h(float e, float s)
{
    long xi = (long)floorf(e), yi = (long)floorf(s), j;
    float fx = e - xi, fy = s - yi, row[4];
    for (j = 0; j < 4; j++)
        row[j] = cr(hunits(xi - 1, yi - 1 + j), hunits(xi, yi - 1 + j), hunits(xi + 1, yi - 1 + j), hunits(xi + 2, yi - 1 + j), fx);
    return cr(row[0], row[1], row[2], row[3], fy);
}

/* the view's matrix as floats and its inverse, made again when the game's view changes */
static float rv_M[9], rv_mz[3], rv_inv[9];
static fix rv_key[12];
static int rv_ok;

static int round_view(void)
{
    const fix *m = ff_view.m;
    float *M = rv_M, det;
    long i;
    if (rv_ok && !memcmp(rv_key, m, 9 * sizeof(fix)) && !memcmp(rv_key + 9, ff_view.mz, 3 * sizeof(fix)))
        return rv_ok > 0;
    memcpy(rv_key, m, 9 * sizeof(fix));
    memcpy(rv_key + 9, ff_view.mz, 3 * sizeof(fix));
    for (i = 0; i < 9; i++)
        M[i] = m[i] / 65536.0f;
    for (i = 0; i < 3; i++)
        rv_mz[i] = ff_view.mz[i] / 65536.0f;
    det = M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6]);
    rv_ok = det != 0 ? 1 : -1;
    if (det == 0)
        return 0;
    rv_inv[0] = (M[4] * M[8] - M[5] * M[7]) / det, rv_inv[1] = (M[2] * M[7] - M[1] * M[8]) / det, rv_inv[2] = (M[1] * M[5] - M[2] * M[4]) / det;
    rv_inv[3] = (M[5] * M[6] - M[3] * M[8]) / det, rv_inv[4] = (M[0] * M[8] - M[2] * M[6]) / det, rv_inv[5] = (M[2] * M[3] - M[0] * M[5]) / det;
    rv_inv[6] = (M[3] * M[7] - M[4] * M[6]) / det, rv_inv[7] = (M[1] * M[6] - M[0] * M[7]) / det, rv_inv[8] = (M[0] * M[4] - M[1] * M[3]) / det;
    return 1;
}

/* the view space's way down the map, h height units long (the near ground's skirts) */
void port_gl_down(float h, float *d)
{
    long i;
    d[0] = d[1] = d[2] = 0;
    if (!round_view())
        return;
    for (i = 0; i < 3; i++)
        d[i] = -h * rv_M[3 * i + 1];
}

/* a view-space point's place on the map (east, south, squares) */
int port_gl_map_at(const float *p, float *east, float *south)
{
    float d[3];
    long i;
    if (!round_view())
        return 0;
    for (i = 0; i < 3; i++)
        d[i] = p[i] - rv_mz[i];
    *south = ff_view.y / 65536.0f + rv_inv[0] * d[0] + rv_inv[1] * d[1] + rv_inv[2] * d[2];
    *east = ff_view.x / 65536.0f + rv_inv[6] * d[0] + rv_inv[7] * d[1] + rv_inv[8] * d[2];
    return 1;
}

void port_gl_round(float *p)
{
    const float *M = rv_M, *inv = rv_inv, *mz = rv_mz;
    float d[3], ey, h, ex, e, s, fx, fy, row[4], hs, k = port_gl_round_k();
    long xi, yi, i, j;
    if (k <= 0 || !round_view())
        return;
    for (i = 0; i < 3; i++)
        d[i] = p[i] - mz[i];
    ey = inv[0] * d[0] + inv[1] * d[1] + inv[2] * d[2];
    h = inv[3] * d[0] + inv[4] * d[1] + inv[5] * d[2];
    ex = inv[6] * d[0] + inv[7] * d[1] + inv[8] * d[2];
    e = ff_view.x / 65536.0f + ex;
    s = ff_view.y / 65536.0f + ey;
    xi = (long)floorf(e), yi = (long)floorf(s);
    fx = e - xi, fy = s - yi;
    for (j = 0; j < 4; j++)
        row[j] = cr(hunits(xi - 1, yi - 1 + j), hunits(xi, yi - 1 + j), hunits(xi + 1, yi - 1 + j), hunits(xi + 2, yi - 1 + j), fx);
    hs = cr(row[0], row[1], row[2], row[3], fy);
    h += k * (hs - h);
    for (i = 0; i < 3; i++)
        p[i] = ey * M[3 * i] + h * M[3 * i + 1] + ex * M[3 * i + 2] + mz[i];
}

/* The sun's light on the land, smooth, and the hills' shadows on it (gpuland.c, the ground's and
 * the objects' shaders), made once a map: the sun and the land don't move.
 *  - The light: the map's corners carry the game's own light, the sun's angle on the slope baked in
 *    8 steps (map.c MAP_CELL_S; it follows the map's sun: fitted over the map, r 0.83 .. 0.96, its
 *    best direction within 5 degrees of the sun's).  Here the same from the heights, smooth: each
 *    corner's slope (the heights' differences to its neighbours, a square 24 of their units),
 *    n . sun (0 facing away), blended across the squares.  The game's light rows are fitted to it
 *    over the map (row = c0 + c1 * that, least squares against the corners' own), so the land keeps
 *    its light and contrast, without the steps.
 *  - The hills' shadows: from each corner a ray toward the sun over the heights (half a square a
 *    step, the land between corners by its two triangles' plane as map.c's height, until the ray is
 *    above the map's highest point or off the map); where the land rises above it the corner is in
 *    the shade.  Blended across the squares, so the shadows' edges are soft over about a square.
 *    The land then casts nothing into the per-picture shadow map: its shadows there changed as the
 *    viewer walked (the near squares are the ones in view, the far land is coarser and made again
 *    a square at a time), so they came and went.
 * Two bytes a texel, SLM_K a square over the whole map: the light's angle, the sun seen (0..255).
 * The ground's light row is the angle's (fitted, below); the hills' shade then takes the same share
 * of the colour as the objects' shadows do (through the game's light rows it was hardly seen with a
 * low sun: the lit flat land's row is close to the shade's then)
 * Made again for a new map (port_map_gen) or another sun */
#define SLM_K 4
#define SLM_DIM (0x200 * SLM_K)
static uint8_t slm[SLM_DIM * SLM_DIM * 4];   /* the angle, the sun seen, the sky seen (occlusion), - */
static float slm_c0, slm_c1;
static unsigned slm_gen;
static unsigned long slm_key;
unsigned port_map_gen(void);            /* marks.c: the maps loaded */

static float hraw(long x, long y)       /* a corner's height, squares */
{
    return (float)((short)*(ushort *)(far_cell(x, y) + 1) >> 4) / 24.0f;
}

/* the land's height at (x east, y south) in squares, between the corners as map.c map_2949C4 */
static float land_at(float x, float y, float (*hc)[0x201])
{
    long xi = (long)floorf(x), yi = (long)floorf(y);
    float fx = x - xi, fy = y - yi, h00, h10, h01, h11;
    if (xi < 0 || yi < 0 || xi >= 0x200 || yi >= 0x200)
        return -1e9f;
    h00 = hc[yi][xi], h01 = hc[yi][xi + 1], h10 = hc[yi + 1][xi], h11 = hc[yi + 1][xi + 1];
    if ((xi + yi) % 2 == 0) {           /* (h01: east, h10: south, as map.c names them) */
        if (fx > fy)
            h10 = h11 + h00 - h01;
        else
            h01 = h11 + h00 - h10;
    } else if (fx + fy >= 1)
        h00 = h10 + h01 - h11;
    return h00 + fx * (h01 - h00) + fy * (h10 - h00);
}

static void sun_lightmap(const float L[3])
{
    static float lamc[0x201][0x201];    /* each corner's n . sun */
    static float hc[0x201][0x201];      /* ... its height (squares) */
    static uint8_t vis[0x201][0x201];   /* ... the sun seen from it (0 / 255) */
    static float occ[0x201][0x201];     /* ... the sky seen from it (1 open, less in a valley) */
    static float bmax[0x40][0x40];      /* the highest corner of each 8 x 8 squares (and its edges) */
    unsigned long key = port_map_gen() * 2654435761u;
    double sx = 0, sy = 0, sxx = 0, sxy = 0, nn = 0;
    float hmax = -1e9f, hl, tanE, de, ds;
    long x, y, nshade = 0;
    int k;
    clock_t t0 = clock();
    for (k = 0; k < 3; k++)
        key = key * 31 + (unsigned long)(long)(L[k] * 4096);
    if (key == slm_key && slm_gen)
        return;
    slm_key = key;
    for (y = 0; y <= 0x200; y++)
        for (x = 0; x <= 0x200; x++) {
            hc[y][x] = hraw(x, y);
            hmax = hc[y][x] > hmax ? hc[y][x] : hmax;
        }
    for (y = 0; y <= 0x200; y++)
        for (x = 0; x <= 0x200; x++) {
            float n0 = -(hraw(x + 1, y) - hraw(x - 1, y)) / 2, n2 = -(hraw(x, y + 1) - hraw(x, y - 1)) / 2;
            float l = sqrtf(n0 * n0 + 1 + n2 * n2), lam;
            lam = (n0 * L[0] + L[1] + n2 * L[2]) / l;
            lam = lam > 0 ? lam : 0;
            lamc[y][x] = lam;
            if (x < 0x200 && y < 0x200) {   /* (the fit: against the corner's own light row) */
                float row = (float)(15 - ((*(ushort *)far_cell(x, y) >> 6) & 0xE));
                sx += lam, sy += row, sxx += lam * lam, sxy += lam * row, nn++;
            }
        }
    /* the sky seen from each corner: in 8 directions the land's highest rise over it within 12
     * squares (its slope's angle), the sky's share above it (an open plain 1, a valley less) */
    for (y = 0; y <= 0x200; y++)
        for (x = 0; x <= 0x200; x++) {
            static const int dir[8][2] = { { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 } };
            static const int rad[5] = { 1, 2, 4, 7, 12 };
            float sum = 0;
            int dd, r;
            for (dd = 0; dd < 8; dd++) {
                float best = 0, len = dd & 1 ? 1.41421f : 1.0f;
                for (r = 0; r < 5; r++) {
                    long px = x + dir[dd][0] * rad[r], py = y + dir[dd][1] * rad[r];
                    float s;
                    px = px < 0 ? 0 : px > 0x200 ? 0x200 : px;
                    py = py < 0 ? 0 : py > 0x200 ? 0x200 : py;
                    s = (hc[py][px] - hc[y][x]) / (rad[r] * len);
                    best = s > best ? s : best;
                }
                sum += atanf(best) / 1.5707963f;
            }
            occ[y][x] = 1 - sum / 8;
        }
    for (y = 0; y < 0x40; y++)
        for (x = 0; x < 0x40; x++) {
            long i, j;
            float m = -1e9f;
            for (j = y * 8; j <= y * 8 + 8; j++)
                for (i = x * 8; i <= x * 8 + 8; i++)
                    m = hc[j][i] > m ? hc[j][i] : m;
            bmax[y][x] = m;
        }
    /* the hills' shadows: a ray toward the sun from each corner (across an 8 x 8 block at once while
     * the ray is above its highest corner) */
    hl = sqrtf(L[0] * L[0] + L[2] * L[2]);
    tanE = hl > 1e-4f ? L[1] / hl : 1e4f;
    de = hl > 1e-4f ? L[0] / hl : 0;
    ds = hl > 1e-4f ? L[2] / hl : 0;
    for (y = 0; y <= 0x200; y++)
        for (x = 0; x <= 0x200; x++) {
            float h0 = hc[y][x] + 0.02f, t;
            int lit = 1;
            if (hl > 1e-4f)
                for (t = 0.5f; ; ) {
                    float rh = h0 + t * tanE, gh, px = x + de * t, py = y + ds * t;
                    long bx, by;
                    if (rh > hmax)
                        break;
                    if (px < 0 || py < 0 || px >= 0x200 || py >= 0x200)
                        break;          /* (off the map) */
                    bx = (long)px >> 3, by = (long)py >> 3;
                    if (rh > bmax[by][bx]) {    /* above the whole block: on to its far edge */
                        float tx = de > 1e-6f ? ((bx + 1) * 8 - px) / de : de < -1e-6f ? (bx * 8 - px) / de : 1e9f;
                        float ty = ds > 1e-6f ? ((by + 1) * 8 - py) / ds : ds < -1e-6f ? (by * 8 - py) / ds : 1e9f;
                        float tb = tx < ty ? tx : ty;
                        t += (tb > 0 ? tb : 0) + 0.01f;
                        continue;
                    }
                    gh = land_at(px, py, hc);
                    if (gh > rh) {
                        lit = 0;
                        break;
                    }
                    t += 0.5f;
                }
            vis[y][x] = lit ? 255 : 0;
            nshade += !lit;
        }
    for (y = 0; y < SLM_DIM; y++)
        for (x = 0; x < SLM_DIM; x++) {
            float fx = (x + 0.5f) / SLM_K, fy = (y + 0.5f) / SLM_K, lam, v;
            long cx = (long)fx, cy = (long)fy;
            float ax = fx - cx, ay = fy - cy;
            lam = (lamc[cy][cx] * (1 - ax) + lamc[cy][cx + 1] * ax) * (1 - ay) +
                  (lamc[cy + 1][cx] * (1 - ax) + lamc[cy + 1][cx + 1] * ax) * ay;
            v = (vis[cy][cx] * (1 - ax) + vis[cy][cx + 1] * ax) * (1 - ay) +
                (vis[cy + 1][cx] * (1 - ax) + vis[cy + 1][cx + 1] * ax) * ay;
            slm[(y * SLM_DIM + x) * 4] = (uint8_t)(lam * 255 + 0.5f);
            slm[(y * SLM_DIM + x) * 4 + 1] = (uint8_t)(v + 0.5f);
            slm[(y * SLM_DIM + x) * 4 + 2] = (uint8_t)(((occ[cy][cx] * (1 - ax) + occ[cy][cx + 1] * ax) * (1 - ay) +
                                                        (occ[cy + 1][cx] * (1 - ax) + occ[cy + 1][cx + 1] * ax) * ay) * 255 + 0.5f);
            slm[(y * SLM_DIM + x) * 4 + 3] = 255;
        }
    slm_c1 = nn * sxx - sx * sx > 1e-9 ? (float)((nn * sxy - sx * sy) / (nn * sxx - sx * sx)) : 0;
    slm_c0 = (float)((sy - slm_c1 * sx) / (nn > 0 ? nn : 1));
    if (++slm_gen == 0)
        slm_gen = 1;
    port_log("Sunlight: the land lit smooth by the sun, its light rows %.2f + %.2f x the sun's angle; %.1f%% of it "
             "in the hills' shade; made in %.0f ms\n", slm_c0, slm_c1, 100.0 * nshade / (0x201 * 0x201),
             (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC);
}


/* The ground's materials (gpuland.frag.hlsl: how the land takes the rain and the sun): each square's
 * by its texture's colours in the planet's palette (hdground.c port_planet_rgb): a pad's yellow and
 * black stripes; blue or teal (water); green (grass); pale grey or bluish (snow, ice); yellow to
 * orange (sand); light, grey and smooth (concrete); grey (rock); brown, busy (rock) or not (soil).
 * Sorted by eye on missions 4 and 9's 119 textures.  A map of the squares, read with its squares
 * blended (the material changes over a square, not at a texture's edge: per texture, neighbouring
 * textures of two kinds made straight edges in the wet), made once a map */
static const uint8_t MAT_PARAMS[7][4] = {      /* wet colour, gloss, puddles, dry glint (x 255) */
    { 179, 77, 255, 5 },                /* soil */
    { 219, 46, 77, 5 },                 /* grass */
    { 194, 140, 102, 18 },              /* rock */
    { 163, 56, 153, 5 },                /* sand */
    { 240, 102, 38, 77 },               /* snow, ice */
    { 209, 166, 255, 41 },              /* concrete, metal */
    { 255, 0, 0, 0 },                   /* water (the water's own) */
};
static uint8_t mtm[0x200 * 0x200 * 4];
static unsigned mtm_gen, mtm_key;
const uint8_t *port_planet_rgb(void);   /* hdground.c */

static int tex_material(const uint8_t *t, const uint8_t *rgb)
{
    double m[3] = { 0, 0, 0 }, var = 0, mx, mn, sat, lum;
    int i, yel = 0, dark = 0;
    for (i = 0; i < 4096; i++) {
        const uint8_t *c = rgb + t[i] * 3;
        m[0] += c[0], m[1] += c[1], m[2] += c[2];
        yel += c[0] > 170 && c[1] > 140 && c[2] < 90;
        dark += c[0] + c[1] + c[2] < 120;
    }
    for (i = 0; i < 3; i++)
        m[i] /= 4096;
    lum = (m[0] + m[1] + m[2]) / 3;
    for (i = 0; i < 4096; i++) {
        const uint8_t *c = rgb + t[i] * 3;
        double l = (c[0] + c[1] + c[2]) / 3.0 - lum;
        var += l * l / 4096;
    }
    mx = m[0] > m[1] ? (m[0] > m[2] ? m[0] : m[2]) : (m[1] > m[2] ? m[1] : m[2]);
    mn = m[0] < m[1] ? (m[0] < m[2] ? m[0] : m[2]) : (m[1] < m[2] ? m[1] : m[2]);
    sat = mx > 0 ? (mx - mn) / mx : 0;
    if (yel > 4096 / 25 && dark > 4096 / 25)
        return 5;
    if ((m[2] > m[0] * 1.3 && sat > 0.3) || (m[1] > m[0] * 1.3 && m[2] > m[0] * 1.3))
        return 6;
    if (m[1] > m[0] * 1.08 && m[1] > m[2] * 1.15 && sat > 0.2)
        return 1;
    if (lum > 170 && (sat < 0.2 || (m[2] >= m[0] && sat < 0.35)))
        return 4;
    if (m[0] > m[2] * 1.3 && m[1] > m[2] * 1.1 && sat > 0.3 && lum > 110)
        return 3;
    if (sat < 0.12 && lum > 120 && sqrt(var) < 14)
        return 5;
    if (sat < 0.18)
        return 2;
    return sqrt(var) > 30 ? 2 : 0;
}

static int ground_materials(void)
{
    const uint8_t *rgb = port_planet_rgb();
    int cls[0x40], t;
    long x, y;
    unsigned key;
    if (!rgb)
        return 0;
    key = port_map_gen() * 2654435761u ^ (unsigned)(uintptr_t)rgb[300] * 7919u ^ rgb[301];
    if (mtm_gen && key == mtm_key)
        return 1;
    mtm_key = key;
    for (t = 0; t < 0x40; t++)
        cls[t] = t < planet_tex_count && planet_tex[t] ? tex_material(planet_tex[t], rgb) : 0;
    for (y = 0; y < 0x200; y++)
        for (x = 0; x < 0x200; x++) {
            const uchar *c = far_cell(x, y);
            int k = cls[*c & 0x3F];
            if (port_hz_water((uchar *)c))
                k = 6;
            memcpy(mtm + (y * 0x200 + x) * 4, MAT_PARAMS[k], 4);
        }
    if (++mtm_gen == 0)
        mtm_gen = 1;
    return 1;
}

/* the sun seen at (east, south), the baked hills' shadows bilinear (1: none baked, or in the sun) */
static int slm_live;                    /* the map is the one handed to the card this picture */

float port_gl_sun_seen(float east, float south)
{
    float fx = east * SLM_K - 0.5f, fy = south * SLM_K - 0.5f, ax, ay;
    long x, y;
    if (!slm_live || fx < 0 || fy < 0 || fx >= SLM_DIM - 1 || fy >= SLM_DIM - 1)
        return 1;
    x = (long)fx, y = (long)fy;
    ax = fx - x, ay = fy - y;
    return ((slm[(y * SLM_DIM + x) * 4 + 1] * (1 - ax) + slm[(y * SLM_DIM + x + 1) * 4 + 1] * ax) * (1 - ay) +
            (slm[((y + 1) * SLM_DIM + x) * 4 + 1] * (1 - ax) + slm[((y + 1) * SLM_DIM + x + 1) * 4 + 1] * ax) * ay) /
           255.0f;
}

static void sun_view(const float *M)
{
    const uchar *sun = game_map_35BFB4 ? *(const uchar **)(game_map_35BFB4 + 0x3A) : NULL;
    float inv[9], det, f[2], r[2], n, a, e, h[2], d[3], amb, diff;
    port_gl_sunlight(NULL, 0, 0, 0, 0);
    slm_live = 0;
    if (!sun || grd_canvas->gc.fill_type) {
        port_gl_sun(NULL, 0);
        return;
    }
    diff = *(const fix *)(sun + 4) / 65536.0f;
    amb = *(const fix *)(sun + 8) / 65536.0f;
    e = (short)*(const ushort *)(sun + 2) * (6.2831853f / 65536.0f);
    a = (ushort)(*(const ushort *)sun - ff_view.heading) * (6.2831853f / 65536.0f);
    {                                   /* (testing: FREEFALL_SUN_AT) */
        const char *t = getenv("FREEFALL_SUN_AT");
        if (t) {
            a = (float)atof(t) * 3.14159265f / 180;
            if (strchr(t, ','))
                e = (float)atof(strchr(t, ',') + 1) * 3.14159265f / 180;
        }
    }
    if (diff <= 0.02f || e <= 0.02f) {
        port_gl_sun(NULL, 0);
        return;
    }
    det = M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6]);
    if (det == 0) {
        port_gl_sun(NULL, 0);
        return;
    }
    inv[0] = (M[4] * M[8] - M[5] * M[7]) / det;     /* (rows: ey, h, ex from view x, y, z) */
    inv[1] = (M[2] * M[7] - M[1] * M[8]) / det;
    inv[2] = (M[1] * M[5] - M[2] * M[4]) / det;
    inv[6] = (M[3] * M[7] - M[4] * M[6]) / det;
    inv[7] = (M[1] * M[6] - M[0] * M[7]) / det;
    inv[8] = (M[0] * M[4] - M[1] * M[3]) / det;
    f[0] = inv[2], f[1] = inv[8];                   /* the camera's forward on the map (ey, ex) */
    r[0] = inv[0], r[1] = inv[6];                   /* ... and right */
    n = sqrtf(f[0] * f[0] + f[1] * f[1]);
    if (n < 1e-6f) {
        port_gl_sun(NULL, 0);
        return;
    }
    f[0] /= n, f[1] /= n;
    n = sqrtf(r[0] * r[0] + r[1] * r[1]);
    if (n < 1e-6f) {
        port_gl_sun(NULL, 0);
        return;
    }
    r[0] /= n, r[1] /= n;
    h[0] = cosf(a) * f[0] + sinf(a) * r[0];
    h[1] = cosf(a) * f[1] + sinf(a) * r[1];
    port_gl_sun_h[0] = h[0];
    port_gl_sun_h[1] = h[1];
    if (!fs.storm && port_gl_sunlight_on()) {   /* (in a storm the game's land is lit flat) */
        float L[3] = { h[1] * cosf(e), sinf(e), h[0] * cosf(e) };    /* east, up, south */
        sun_lightmap(L);
        port_gl_sunlight(slm, SLM_DIM, slm_c0, slm_c1, slm_gen);
        slm_live = 1;
    }
    if (!grd_canvas->gc.fill_type && ground_materials()) {    /* the ground's materials, sun or none */
        port_gl_matmap(mtm, mtm_gen);
    }
    {
        float ey = h[0] * cosf(e), up = 24.0f * sinf(e), ex = h[1] * cosf(e);
        d[0] = ey * M[0] + up * M[1] + ex * M[2];
        d[1] = ey * M[3] + up * M[4] + ex * M[5];
        d[2] = ey * M[6] + up * M[7] + ex * M[8];
    }
    {
        static int told;
        if (!told++)
            port_log("Shadows: the sun at heading %u, elevation %d (light %.2f, ambient %.2f); toward it in view "
                     "space %.3f %.3f %.3f\n", *(const ushort *)sun, (short)*(const ushort *)(sun + 2), diff, amb, d[0],
                     d[1], d[2]);
    }
    /* in the shade only the ambient light: the colour kept by that share of the two */
    port_gl_sun(d, amb + diff > 0 ? diff / (amb + diff) : 0);
}

void port_gl_far(void)
{
    const fix *m = ff_view.m;
    float *M = fs.M, *mz = fs.mz, vx, vy;
    long cx = ff_view.x >> 16, cy = ff_view.y >> 16, k, i;
    int fog_c = 0, gpu_fog, kept;
    float fog_s = 0, fog_e = 1;

    if (!port_gl)
        return;
    fs.vx = vx = ff_view.x / 65536.0f;
    fs.vy = vy = ff_view.y / 65536.0f;
    fs.cx = cx;
    fs.cy = cy;
    fs.bv = *(long *)&ff_cam.g_20[0];
    fs.storm = game_35CADC >= 0x10;
    for (i = 0; i < 512; i++)
        fs.haze_r[i] = -1;
    for (i = 0; i < 9; i++)
        M[i] = m[i] / 65536.0f;
    for (i = 0; i < 3; i++)
        mz[i] = ff_view.mz[i] / 65536.0f;
    if (port_fog_on)
        port_fog_view(&ff_cam);
    /* the view and the fog, for the card to fog each pixel by its distance on the map */
    gpu_fog = fs.gpu_fog = port_fog_gpu(&fog_s, &fog_e, &fog_c);
    port_gl_vx = vx;
    port_gl_vy = vy;
    port_gl_view(M, mz, gpu_fog, fog_s, fog_e, fog_c);
    sun_view(M);
    if (game_41DE34 && !grd_canvas->gc.fill_type) {
        /* the planets whose water the game draws as land (ffpipe.c: no sky, no reflection): the
         * card draws it as water.  Water is the ground kinds of terrain_bitmask, where the units
         * wade (helmet.c helm_263410): a texture of one such kind is water all over, a shore's
         * (its kind by the point, physglue.c physics_2D637C) where its texels have the water
         * textures' colours.  It reflects the sky as the game's water reflection does (rndsky.c) */
        static const uint8_t *wtex[0x40];
        static uint8_t wstate[0x40];
        static PortGlSky sky;
        uint32_t bits[8] = { 0 };
        int t, n = 0;
        for (t = 0; t < planet_tex_count && t < 0x40; t++) {
            int w;
            if (game_41DA28[t >> 3] & (1 << (t & 7)))
                w = (terrain_bitmask >> (game_41DD58[t] & 31)) & 1 ? 1 : 0;
            else if (terrain_kindtab[t][1] > 4)
                w = terrain_bitmask & 1 ? 1 : 0;
            else {
                int lo = (terrain_bitmask >> (terrain_kindtab[t][0] & 0xF)) & 1;
                int hi = (terrain_bitmask >> (terrain_kindtab[t][0] >> 4)) & 1;
                w = lo && hi ? 1 : lo || hi ? 2 : 0;
            }
            if (!w || !planet_tex[t])
                continue;
            if (w == 1)
                for (i = 0; i < 64 * 64; i++)
                    bits[planet_tex[t][i] >> 5] |= 1u << (planet_tex[t][i] & 31);
            wtex[n] = planet_tex[t];
            wstate[n++] = (uint8_t)w;
        }
        if (n && port_water_sky(&sky))
            port_gl_water(bits, wtex, wstate, n, &sky, vx, vy, tn_ticks / 250.0f);
    }
    port_sfx_emit(M, mz, vx, vy, gpu_fog, fog_s, fog_e, fog_c);  /* "Special FX" (specialfx.c) */
    if (!grd_canvas->gc.fill_type && (game_35CADA == 0 || game_35CADA == 1)) {
        /* the weather (weather.c: rain 0, snow 1; not in the infrared, as the game's drops): its
         * drop colour, how many drops the views have against the usual, its drift across the
         * view against its fall */
        const WxType *t = &wx_types[game_35CADA];
        long most = 0, fy = t->dy0 + t->dy1;
        for (i = 0; i < 4; i++)
            if (wx_views[i].drops && wx_views[i].drops != (WxDrop *)-1 && wx_views[i].count > most)
                most = wx_views[i].count;
        port_gl_weather(game_35CADA, t->color, most > 0 ? (most < 60 ? 0.5f : most > 400 ? 2.0f : most / 200.0f) : 1.0f,
                        fy ? (float)(t->dx0 + t->dx1) / fy : 0.0f, tn_ticks / 250.0f, vx, vy);
    }
    if (ff_cam.g_5c != 1 && ff_cam.g_5c != 2)  /* (the ground textured only, as the near ground) */
        return;
    if (grd_canvas->gc.fill_type)       /* the infrared: the game's */
        return;

    /* the column bands kept on the card while they can be: their light tables the haze levels'
     * alone (no fog of the processor's per square) */
    kept = !(port_fog_on && !gpu_fog) && far_kept();
    /* k = band0 - 1: the rings nearer than the column bands, square by square where the near
     * ground has no polygons (the caster draws those: the polygons' cone leaves squares out) */
    for (k = ff_cam.band0 - 1; k < ff_cam.band_end && k < 6; k++) {
        long a, b, s, gx, gy, x0, y0, bx, by;
        if (k < ff_cam.band0) {
            a = 1;
            b = ff_cam.band0 < 6 ? ff_cam.band[ff_cam.band0].a : 0;
            s = 1;
        } else {
            if (kept)
                break;
            a = ff_cam.band[k].a;
            b = ff_cam.band[k].b;
            s = ff_cam.band[k].step;
        }
        if (s < 1)
            s = 1;
        if (b <= a)
            continue;
        x0 = (cx - b) & ~(s - 1);
        y0 = (cy - b) & ~(s - 1);
        fs.rz = s * (fabsf(M[6]) + fabsf(M[8])) + hmax * fabsf(M[7]);   /* a square's room (far_square) */
        fs.rx = s * (fabsf(M[0]) + fabsf(M[2])) + hmax * fabsf(M[1]);
        for (by = y0; by <= cy + b; by += BLK * s)
            for (bx = x0; bx <= cx + b; bx += BLK * s) {
                long bw = BLK * s, ax0 = bx + s / 2 - cx, ax1 = bx + bw - s + s / 2 - cx, ay0 = by + s / 2 - cy,
                     ay1 = by + bw - s + s / 2 - cy, nx, ny, fx, fy;
                /* its squares' rings (their middles' distance across, as below): none in a..b - 1 */
                nx = ax0 > 0 ? ax0 : ax1 < 0 ? -ax1 : 0;
                ny = ay0 > 0 ? ay0 : ay1 < 0 ? -ay1 : 0;
                fx = -ax0 > ax1 ? -ax0 : ax1;
                fy = -ay0 > ay1 ? -ay0 : ay1;
                if ((nx > ny ? nx : ny) >= b || (fx > fy ? fx : fy) < a)
                    continue;
                {   /* the block's middle at height 0, with room for its size, every height and hmax */
                    float ex = bx + bw * 0.5f - vx, ey = by + bw * 0.5f - vy;
                    float zc = ey * M[6] + ex * M[8] + mz[2], xc = ey * M[0] + ex * M[2] + mz[0];
                    float rz = bw * (fabsf(M[6]) + fabsf(M[8])) + 2560.0f * fabsf(M[7]);
                    float rx = bw * (fabsf(M[0]) + fabsf(M[2])) + 2560.0f * fabsf(M[1]);
                    if (zc + rz < NEAR_Z || xc - rx > SIDE * (zc + rz) || xc + rx < -SIDE * (zc + rz))
                        continue;
                }
                for (gy = by; gy < by + bw && gy <= cy + b; gy += s)
                    for (gx = bx; gx < bx + bw && gx <= cx + b; gx += s) {
                        long dx = gx + s / 2 - cx, dy = gy + s / 2 - cy;
                        long r = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
                        if (r >= a && r < b)
                            far_square(gx, gy, s, r);
                    }
            }
    }
    if (kept) {                         /* the kept mesh, and its squares with a blast's texture */
        const uint8_t *tex[64], *lt[16];
        for (i = 0; i < 64; i++)
            tex[i] = fk.tused[i] && i < planet_tex_count ? planet_tex[i] : NULL;
        for (i = 0; i < 16; i++)
            lt[i] = !fk.lused[i] ? NULL : port_s3d_haze_ltab ? port_s3d_haze_ltab + i * 0x1800 : grd_screen->ltab;
        port_gl_far_draw(fk.gen, fk.key.cx - vx, fk.key.cy - vy, tex, 64, lt, 16);
        fs.rz = fabsf(M[6]) + fabsf(M[8]) + hmax * fabsf(M[7]);
        fs.rx = fabsf(M[0]) + fabsf(M[2]) + hmax * fabsf(M[1]);
        for (i = 0; i < fk.nblast; i++) {
            long gx = fk.blast[i][0], gy = fk.blast[i][1], dx = gx - cx, dy = gy - cy;
            long r = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
            far_square(gx, gy, 1, r);
        }
    }
}
