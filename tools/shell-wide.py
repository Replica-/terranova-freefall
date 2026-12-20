#!/usr/bin/env python3
"""shell-wide.py -- the wide sides of the shell's full-screen pictures (port/ui/shellwide.c).

    python tools/shell-wide.py <game folder (TNOVA, or its DATA)> <art folder>

<art folder> holds one 1712 x 960 picture for each picture to extend, named after it
(RESBASE_202.png, RESGAME_448.png ...): the game's 640 x 480 picture at twice the size, 216
columns of new picture each side (an outpainting made with ComfyUI, tools/shell-wide-outpaint.py).
A picture with none that is listed in PLAIN gets its edge columns repeated.  Writes

    port/res/shell-wide.png       214 wide, 480 rows a picture, stacked: the left 107 columns of new
                                  picture then the right 107, each pixel the colour number of the
                                  picture's own palette (so the display shows them through the
                                  screen's palette, dimmed and faded with it)
    port/ui/shellwide-ids.h       the hash of the start of each picture's run-length data (the game's
                                  RES file, frame 0 from byte 28) and its block in the atlas, -1 for
                                  those with no sides (the main menu: menuwide.c)

Nothing of the game's picture is written: the hashes say which picture the game has drawn, and the
sides are new art.  The sides' edge is matched to the game's picture: its colour is moved to the game's
at the seam, less and less toward the outer edge.  Needs numpy and Pillow.
"""
import importlib.util
import os
import sys

import numpy as np
from PIL import Image

E = 107
HASH_BYTES = 2048
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("ck", os.path.join(ROOT, "tools", "cockpit-kit.py"))
ck = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ck)

# every 640 x 480 picture of the shell: (RES file, id).  Those in ART get new sides, those in
# PLAIN their edges repeated, the rest none.
PICTURES = [("RESBASE.RES", i) for i in (200, 201, 202, 203, 204, 205, 206, 207, 224, 226, 229)] + \
           [("RESGAME.RES", i) for i in (387, 391, 392, 448)] + [("RESCUSTM.RES", 2418)]
PLAIN = {("RESBASE.RES", 224), ("RESCUSTM.RES", 2418)}
B4 = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16 - 0.5


def fnv(data):
    h = 0x811C9DC5
    for v in data:
        h = ((h ^ v) * 0x01000193) & 0xFFFFFFFF
    return h


def palette(pal):
    P = np.zeros((256, 3), np.uint8)
    p = np.frombuffer(pal[1], np.uint8)
    p = p[: len(p) // 3 * 3].reshape(-1, 3)[: 256 - pal[0]]
    if p.max() < 64:                    # VGA's 6 bits
        p = (p.astype(np.int32) * 4 + p // 16).astype(np.uint8)
    P[pal[0]:pal[0] + len(p)] = p
    return P


def quant(rgb, P, used):
    """nearest of the picture's own colours, light ordered dither (none in near-black)"""
    cols = P[used].astype(np.float32)
    h, w, _ = rgb.shape
    t = np.tile(B4, (h // 4 + 1, w // 4 + 1))[:h, :w, None] * 10
    t = t * np.clip(rgb.astype(np.float32).sum(2, keepdims=True) / 150, 0, 1)
    x = (rgb.astype(np.float32) + t).reshape(-1, 1, 3)
    out = np.empty(h * w, np.int64)
    for i in range(0, h * w, 20000):
        d = ((x[i:i + 20000] - cols[None]) ** 2).sum(2)
        out[i:i + 20000] = d.argmin(1)
    return used[out].reshape(h, w).astype(np.uint8)


def smooth_rows(v, sigma=6):
    """v (480 x 3) smoothed along the rows"""
    k = np.exp(-0.5 * (np.arange(-3 * sigma, 3 * sigma + 1) / sigma) ** 2)
    k /= k.sum()
    pad = np.pad(v, ((3 * sigma, 3 * sigma), (0, 0)), mode="edge")
    return np.stack([np.convolve(pad[:, c], k, mode="valid") for c in range(3)], 1)


def side_from_art(art, g, P, used):
    """art: 960 x 1712 RGB; g: the game's picture, 480 x 640 x 3.  Returns the left and right sides"""
    a = np.array(art.resize((856, 480), Image.LANCZOS)).astype(np.float32)
    left, right = a[:, 1:108].copy(), a[:, 748:855].copy()          # 107 columns each, beside the game's 640
    g = g.astype(np.float32)
    # colour at the seam: the game's edge against ours, moved over, less toward the outer edge
    # (a slow change down the rows: a quick one smeared the game's edge detail into stripes)
    d_l = smooth_rows(g[:, 0:8].mean(1) - left[:, -8:].mean(1), 18)
    d_r = smooth_rows(g[:, -8:].mean(1) - right[:, :8].mean(1), 18)
    d_l = np.clip(d_l, -30, 30)
    d_r = np.clip(d_r, -30, 30)
    ramp = np.clip(1 - np.arange(E - 1, -1, -1) / 45.0, 0, 1)       # 1 at the seam, 0 from 45 columns out
    left += d_l[:, None, :] * ramp[None, :, None]
    right += d_r[:, None, :] * ramp[::-1][None, :, None]
    return quant(np.clip(left, 0, 255), P, used), quant(np.clip(right, 0, 255), P, used)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    game, art = sys.argv[1:3]
    blocks, ids = [], []
    for res, rid in PICTURES:
        path = ck.find(game, res)
        a, pal = ck.frame(path, rid, 0)
        data = ck.res_get(path, rid)
        import struct
        n = struct.unpack_from("<H", data, 0)[0]
        offs = [struct.unpack_from("<I", data, 2 + 4 * i)[0] for i in range(n + 1)]
        f = data[offs[0]:offs[1]]
        h = fnv(f[28:28 + HASH_BYTES])
        name = "%s_%d" % (res[:-4], rid)
        P = palette(pal)
        used = np.unique(a)
        pic = os.path.join(art, name + ".png")
        block = -1
        if os.path.exists(pic):
            im = Image.open(pic).convert("RGB")
            if im.size != (1712, 960):
                raise SystemExit("%s: %s, not 1712 x 960" % (pic, im.size))
            L, R = side_from_art(im, P[a], P, used)
        elif (res, rid) in PLAIN:
            L = np.repeat(a[:, :1], E, 1)
            R = np.repeat(a[:, -1:], E, 1)
        else:
            L = None
        if L is not None:
            block = len(blocks)
            blocks.append(np.concatenate([L, R], 1))
        ids.append((h, block, name))
        print("%-14s hash %08X  %s" % (name, h, "block %d" % block if block >= 0 else "no sides"))
    atlas = np.concatenate(blocks, 0)
    Image.fromarray(atlas, "L").save(os.path.join(ROOT, "port", "res", "shell-wide.png"), optimize=True)
    with open(os.path.join(ROOT, "port", "ui", "shellwide-ids.h"), "w", newline="\n") as o:
        o.write("/* generated by tools/shell-wide.py: the shell's pictures by the hash of their data's start */\n")
        o.write("#define SW_HASH_BYTES %d\n" % HASH_BYTES)
        o.write("static const struct { uint32_t hash; int block; } sw_ids[] = {\n")
        for h, b, name in ids:
            o.write("    { 0x%08Xu, %d },    /* %s */\n" % (h, b, name))
        o.write("};\n")
    print("atlas %s, %d blocks" % (atlas.shape, len(blocks)))


if __name__ == "__main__":
    main()
