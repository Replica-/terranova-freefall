"""Makes an effects pack's pictures (port/mods/effects.c): the game's effect animations frame for frame
in high definition, redrawn by Fooocus (Stable Diffusion XL) as its own "Upscale" does it, faithful to the
original.

usage (Fooocus's own Python, which has its torch and models):
  C:/development/fooocus/Fooocus_win64_2-5-0/python_embeded/python.exe -s tools/hdeffects.py
      --fooocus C:/development/fooocus/Fooocus_win64_2-5-0/Fooocus --in DUMP --out Mods/HDEffects/Effects
      --res 1190,1191,1193,1180 [--scale 2] [--denoise 0.3] [--force]

DUMP is the game's animations, written by FREEFALL_FX_DUMP=DUMP (<res>/NN.png, the palette's colours,
see-through where 0; <res>/anchor.txt).  For each animation:
  1. its frames laid out on one sheet (so the redraw draws them all alike: no flicker from frame to
     frame), on black, upscaled 4x by Fooocus's ESRGAN and made SCALE times the game's size;
  2. redrawn by the base model from that sheet (img2img, denoise 0.3), prompted by what it looks
     like (fire, smoke, blue energy ... by its colours);
  3. each frame's colours at large scale put back to the original's (the redraw keeps only its fine
     detail), so the animation grows, burns and fades exactly as the game's;
  4. its see-through edge: the original's, smoothed at the new size.
Writes OUT/<res>/NN.png (SCALE times each frame's size: the pack draws it in the frame's place, its
anchor scaled); animations already there are kept unless --force."""
import argparse, colorsys, math, os, sys, time

ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
ap.add_argument('--fooocus', required=True)
ap.add_argument('--in', dest='src', required=True)
ap.add_argument('--out', required=True)
ap.add_argument('--res', required=True, help='the animations, comma separated (1190,1191,...)')
ap.add_argument('--scale', type=int, default=2)
ap.add_argument('--denoise', type=float, default=0.3)
ap.add_argument('--steps', type=int, default=30)
ap.add_argument('--lock', type=float, default=1.5, help="the colour lock's radius, in the original's pixels")
ap.add_argument('--force', action='store_true')
args = ap.parse_args()
args.src, args.out = os.path.abspath(args.src), os.path.abspath(args.out)

sys.argv = [sys.argv[0]]                # (Fooocus reads its own arguments)
sys.path.insert(0, args.fooocus)
os.chdir(args.fooocus)
import numpy as np
from PIL import Image, ImageFilter
from modules import config
config.update_files()
from modules.patch import PatchSettings, patch_settings, patch_all
patch_all()
import modules.default_pipeline as pipeline     # (loads the base model)
import modules.core as core
from modules.upscaler import perform_upscale

NEG = ('text, watermark, logo, frame, border, grid lines, people, buildings, ground, sky, landscape, '
       'blurry, cartoon, flat colours, lens flare')
PAD = 6                                 # between the frames on the sheet (the original's pixels)


def material(rgb, a):
    """what the animation looks like, by its colours (a prompt's words)"""
    px = rgb.reshape(-1, 3)[a.reshape(-1) > 0] / 255.0
    r, g, b = px.mean(0) if len(px) else (0.5, 0.3, 0.1)
    h, s, v = colorsys.rgb_to_hsv(r, g, b)
    if 0.45 < h < 0.75:
        return 'crackling blue electric energy sparks and spray'
    if s < 0.2:
        return 'billowing grey smoke and dust'
    return 'a fiery explosion, fireball of flame and glowing embers with dark smoke'


def blur(a, r):
    out = np.empty_like(a)
    for c in range(a.shape[2]):
        img = Image.fromarray(np.clip(a[..., c], 0, 255).astype(np.uint8))
        out[..., c] = np.asarray(img.filter(ImageFilter.GaussianBlur(r)), dtype=np.float32)
    return out


def make(res, seed):
    folder = os.path.join(args.src, res)
    names = sorted(f for f in os.listdir(folder) if f.endswith('.png'))
    frames = [np.asarray(Image.open(os.path.join(folder, n)).convert('RGBA')) for n in names]
    w = max(f.shape[1] for f in frames)
    h = max(f.shape[0] for f in frames)
    cols = max(1, round(math.sqrt(len(frames) * h / w)))
    rows = (len(frames) + cols - 1) // cols
    cw, ch = w + 2 * PAD, h + 2 * PAD
    sheet = np.zeros((rows * ch, cols * cw, 4), np.uint8)
    at = []
    for i, f in enumerate(frames):
        x, y = (i % cols) * cw + PAD, (i // cols) * ch + PAD
        sheet[y:y + f.shape[0], x:x + f.shape[1]] = f
        at.append((x, y, f.shape[1], f.shape[0]))
    S = args.scale
    base = sheet[..., :3] * (sheet[..., 3:] > 0)                    # on black
    up = perform_upscale(np.ascontiguousarray(base))                 # 4x
    W, H = sheet.shape[1] * S, sheet.shape[0] * S
    GW, GH = (W + 63) // 64 * 64, (H + 63) // 64 * 64                # (the model's sizes)
    up = np.asarray(Image.fromarray(up).resize((W, H), Image.LANCZOS))
    gen = np.zeros((GH, GW, 3), np.uint8)
    gen[:H, :W] = up
    prompt = ('%s, isolated on a pure black background, video game visual effect sprite, highly detailed, '
              'sharp focus, photorealistic' % material(sheet[..., :3], sheet[..., 3]))
    pos = pipeline.clip_encode(texts=[prompt], pool_top_k=1)
    neg = pipeline.clip_encode(texts=[NEG], pool_top_k=1)
    latent = core.encode_vae(vae=pipeline.final_vae, pixels=core.numpy_to_pytorch(gen), tiled=True)
    img = pipeline.process_diffusion(positive_cond=pos, negative_cond=neg, steps=args.steps, switch=args.steps,
                                     width=GW, height=GH, image_seed=seed, callback=None,
                                     sampler_name='dpmpp_2m_sde_gpu', scheduler_name='karras', latent=latent,
                                     denoise=args.denoise, tiled=True, cfg_scale=4.0, disable_preview=True)[0]
    hd = np.asarray(img, dtype=np.float32)[:H, :W]
    big = np.asarray(Image.fromarray(np.ascontiguousarray(base)).resize((W, H), Image.BICUBIC), dtype=np.float32)
    r = S * args.lock
    hd = hd + blur(big, r) - blur(hd, r)                             # the original's colours, the redraw's detail
    alpha = np.asarray(Image.fromarray(sheet[..., 3]).resize((W, H), Image.BILINEAR)
                       .filter(ImageFilter.GaussianBlur(S * 0.35)), dtype=np.float32)
    alpha = np.clip((alpha - 64) * 255.0 / 128, 0, 255)              # a clean edge, the original's place
    out = os.path.join(args.out, res)
    os.makedirs(out, exist_ok=True)
    for n, (x, y, fw, fh) in zip(names, at):
        rgb = np.clip(hd[y * S:(y + fh) * S, x * S:(x + fw) * S], 0, 255)
        a = alpha[y * S:(y + fh) * S, x * S:(x + fw) * S]
        Image.fromarray(np.dstack([rgb, a]).astype(np.uint8), 'RGBA').save(os.path.join(out, n))
    return prompt, len(names)


patch_settings[os.getpid()] = PatchSettings(sharpness=2.0, adaptive_cfg=7.0)
todo = [r for r in args.res.split(',') if args.force or not os.path.isdir(os.path.join(args.out, r))]
print('hdeffects: %d animations to make' % len(todo), flush=True)
t0 = time.time()
for i, r in enumerate(todo):
    p, n = make(r, 1000 + int(r))
    print('hdeffects: %d/%d %s (%d frames, %s) %.0f s' % (i + 1, len(todo), r, n, p.split(',')[0], time.time() - t0),
          flush=True)
