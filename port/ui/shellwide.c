/* shellwide.c -- the shell's full-screen pictures at 16:9 with "Widescreen" on: the base's rooms
 * (the quarters, the briefing hall, the armoury, the ship's window, the dropship), the terminal
 * and the rest, each with 107 columns of new picture on each side, as the main menu has
 * (menuwide.c).
 *
 * Which picture is up: the game draws each one with gri_flat8_rsd8_ubitmap / _bitmap
 * (src/2d/fl8rsd8.c) at 0, 0 on its 640 x 480 canvas; those call port_shell_backdrop, which hashes
 * the start of the picture's run-length data and finds it in shellwide-ids.h (made by
 * tools/shell-wide.py from the player's own game files: only the hashes are in tnfree, no pixel of
 * the game's).  The last one drawn is the one on the screen; the display asks port_shell_wide_up
 * (not in a mission, not over a movie).
 *
 * The sides are our own art (port/res/shell-wide.png, made by tools/shell-wide.py: an AI
 * outpainting of each picture, in the picture's own colours, its edge matched to the game's):
 * 214 x 480 grey a picture, stacked, the left 107 columns then the right 107, each pixel the
 * picture's colour number.  The display (platform.c) draws them beside the game's 640 columns as
 * it does the main menu's, through the screen's palette, so they fade and dim with it. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "stb/stb_image.h"
#include "2d.h"                         /* (not screen.h: SDL's headers clash with the game's write) */

#define E 107                           /* PORT_MENU_WIDE_E (screen.h) */
#define SW_H 480

#include "shellwide-ids.h"              /* sw_ids[]: { hash of the picture's data, atlas row block or -1 } */

extern const unsigned char port_shell_wide[];
extern const unsigned port_shell_wide_len;

static volatile int sw_pic = -1;        /* the atlas block of the picture last drawn, -1: none */
static uint8_t *atlas;
static int atlas_blocks, tried;

static uint32_t fnv(const uint8_t *p, int n)
{
    uint32_t h = 0x811C9DC5u;
    while (n-- > 0)
        h = (h ^ *p++) * 0x01000193u;
    return h;
}

/* from the 2D library (src/2d/fl8rsd8.c), on the game's thread */
void port_shell_backdrop(const grs_bitmap *bm, int x, int y)
{
    uint32_t h;
    unsigned i;
    if (bm->w != 640 || bm->h != SW_H || x != 0 || y != 0 || grd_bm.w != 640 || grd_bm.h != SW_H || !bm->bits)
        return;
    h = fnv(bm->bits, SW_HASH_BYTES);
    for (i = 0; i < sizeof sw_ids / sizeof sw_ids[0]; i++)
        if (sw_ids[i].hash == h) {
            sw_pic = sw_ids[i].block;
            return;
        }
    sw_pic = -1;                        /* a picture we do not know: no sides */
}

static int load(void)
{
    unsigned char *px;
    int w, h, n;

    if (tried)
        return atlas != NULL;
    tried = 1;
    if (port_shell_wide_len < 16)
        return 0;
    px = stbi_load_from_memory(port_shell_wide, (int)port_shell_wide_len, &w, &h, &n, 1);
    if (!px)
        return 0;
    if (w != 2 * E || h % SW_H) {
        stbi_image_free(px);
        return 0;
    }
    atlas = px;
    atlas_blocks = h / SW_H;
    return 1;
}

/* the atlas block of the picture on the screen, -1: none (the main menu is menuwide.c's) */
int port_shell_wide_up(void)
{
    int b = sw_pic;
    if (b < 0 || !load() || b >= atlas_blocks)
        return -1;
    return b;
}

void port_shell_wide_fill(void *out, int opitch, const uint8_t *scr, int pitch, const uint32_t *pal, int block)
{
    int x, y;

    for (y = 0; y < SW_H; y++) {
        uint32_t *d = (uint32_t *)((uint8_t *)out + (size_t)y * opitch);
        const uint8_t *g = atlas + ((size_t)block * SW_H + y) * 2 * E, *s = scr + (size_t)y * pitch;
        for (x = 0; x < E; x++)
            d[x] = pal[g[x]];
        for (x = 0; x < 640; x++)
            d[E + x] = pal[s[x]];
        for (x = 0; x < E; x++)
            d[E + 640 + x] = pal[g[E + x]];
    }
}
