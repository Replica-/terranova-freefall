/* hdtext.h -- the cockpit's text at the window's resolution ("HUD text: Smooth", mfdtext.c).
 *
 * The game draws the HUD into its 320 x 400 back canvas and copies it to the screen, which the
 * display stretches to the window: any text drawn there is blurred or blocky.  So a line of the
 * game's own font is drawn twice: into the canvas only a few "marker" pixels of it (the game's own
 * picture then shows the line as a few dots, which the letters hide), and into a list (this
 * header) as the mask of the line's letters.  The display (platform.c) draws that list over the
 * window with the same mapping as the screen's, the letters smoothed to the window's pixels.  A
 * line stays in the list while its marker pixels are still in the canvas or the screen: when the
 * game paints over the place, they are gone, and so is the line. */
#ifndef PORT_HDTEXT_H
#define PORT_HDTEXT_H

#include <stdint.h>

#define PORT_HD_MARKS 24
#define PORT_HD_MW 256                  /* a line's mask at most this wide ... */
#define PORT_HD_MH 20                   /* ... and this tall */

typedef struct {
    uint8_t mask[PORT_HD_MW * PORT_HD_MH];  /* mw x mh: non-zero where the font has a pixel of the line */
    int mw, mh;
    char text[64];                      /* not empty: the line is this text in a vector font (the mask is only for its markers) */
    float tsize, sxm;                   /* ... its em size and width factor, in the canvas' pixels */
    float x, y, rel;                    /* the screen's pixels: the line's top left; its size a mask pixel */
    float w, size;                      /* ... its width and height (mw, mh times rel) */
    int colour;                         /* the game's colour number */
    int cx, cy, cw, ch;                 /* the canvas on the screen (what it clips to) */
    int nm;
    short mx[PORT_HD_MARKS], my[PORT_HD_MARKS];     /* the marker pixels on the screen */
    uint8_t mv[PORT_HD_MARKS];                      /* ... and their colours */
    uint8_t mo[PORT_HD_MARKS];                      /* ... and what the canvas had there before */
    const uint8_t *base;                /* the canvas they were written into (back canvas) or NULL (the screen) */
    int bpitch;
    int dead;                           /* drawn over by a newer line: goes when that is in the list */
    uint64_t seen;                      /* when it was last on the screen (a popup over it hides it; it is back when the popup goes) */
} port_hd_item;

extern volatile int port_hd_text_ok;    /* display -> game: the window can lay the lines (platform.c) */

/* game thread: the line mask (mw x mh) of the font's letters, to go at (x, y) of the canvas at bits
 * (row bytes a row, w x h), in colour number `colour`, rel times the font's size.  1: the canvas has
 * its markers and the window will draw the line; 0: not possible (draw the letters as the game does) */
int port_hd_mask_line(uint8_t *bits, int row, int w, int h, const uint8_t *mask, int mw, int mh, int x, int y,
                      int colour, float rel);

/* ... the same for a line of text in the vector font (upper case, em size `size` of the canvas'
 * pixels, its top left at (x, y)): `width` its width.  For the status page, where the game's font
 * is too big. */
float port_hd_vec_width(const char *s, float size);
int port_hd_vec_label(uint8_t *bits, int row, int w, int h, const char *s, int x, int y, float size, int colour,
                      const short *wx, const short *wy, int nw);

/* display: the lines still on the screen (checked, the rest kept a while); returns how many (at most max) */
int port_hd_snapshot(port_hd_item *out, int max);
/* display: the line's letters as an alpha bitmap kx x ky window pixels a game pixel */
uint8_t *port_hd_bitmap(const port_hd_item *it, float kx, float ky, int *w, int *h);
void port_hd_free(uint8_t *p);

#endif
