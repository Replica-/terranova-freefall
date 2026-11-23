"""Makes a ground pack (port/mods/hdground.c): each of the game's ground textures in high definition,
redrawn by Fooocus (Stable Diffusion XL) as its own "Upscale" does it, faithful to the original.

usage (Fooocus's own Python, which has its torch and models):
  C:/development/fooocus/Fooocus_win64_2-5-0/python_embeded/python.exe -s tools/hdground.py
      --fooocus C:/development/fooocus/Fooocus_win64_2-5-0/Fooocus --in DUMP --out Mods/HDGround/Ground
      [--denoise 0.38] [--limit N] [--keys k1,k2] [--force]

DUMP is the game's textures, written by FREEFALL_GROUND_DUMP=DUMP (64 x 64 <key>.png).  For each one:
  1. laid out 3 x 3 (so the redraw sees how it repeats), upscaled 4x by Fooocus's ESRGAN and made
     1152 x 1152 (SDXL's size);
  2. redrawn by the base model from that picture (img2img, denoise 0.38 as Fooocus's Upscale),
     prompted by what it looks like (grass, dirt, rock, snow ... by its colours);
  3. its middle taken and blended into what follows it on the right and below, so it repeats
     without seams, and made 256 x 256;
  4. its colours at large scale put back to the original's (the redraw keeps only its fine detail),
     so roads, shores and the edges between textures stay where they were and the pack's textures
     meet the game's.
Writes OUT/<key>.png (256 x 256); textures already there are kept unless --force."""
import argparse, colorsys, os, sys, time

ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
ap.add_argument('--fooocus', required=True)
ap.add_argument('--in', dest='src', required=True)
ap.add_argument('--out', required=True)
ap.add_argument('--denoise', type=float, default=0.38)
ap.add_argument('--steps', type=int, default=30)
ap.add_argument('--lock', type=float, default=3.0, help="the colour lock's radius, in the original's texels")
ap.add_argument('--limit', type=int, default=0)
ap.add_argument('--keys', default='')
ap.add_argument('--force', action='store_true')
args = ap.parse_args()
args.src, args.out = os.path.abspath(args.src), os.path.abspath(args.out)
os.makedirs(args.out, exist_ok=True)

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

NEG = ('perspective, horizon, sky, buildings, vehicles, people, animals, text, watermark, logo, frame, border, '
       'blurry, painting, cartoon, vignette, strong shadows, lens blur')
TILE, OUT, GEN = 64, 256, 1152


def material(rgb):
    """what the texture looks like, by its colours (a prompt's words)"""
    r, g, b = (rgb.reshape(-1, 3).mean(0) / 255.0)
    h, s, v = colorsys.rgb_to_hsv(r, g, b)
    if v > 0.82 and s < 0.15:
        return 'fresh snow with small drifts and ice crystals'
    if s < 0.12:
        return 'dark asphalt and concrete' if v < 0.3 else 'grey rocky ground, gravel and stone'
    if 0.5 < h < 0.72:
        return 'shallow water over pebbles' if v > 0.3 else 'deep dark water'
    if 0.17 < h <= 0.5:
        return 'lush short grass meadow with small plants and clover' if s > 0.35 else 'sparse grass on dry soil'
    if 0.09 < h <= 0.17:
        return 'dry golden grass and straw over soil' if s > 0.4 else 'sandy dirt with pebbles'
    return 'brown earth, dirt and small rocks' if v < 0.6 else 'red sand and clay'


def seamless(big, t):
    """the middle t x t of big (3t x 3t, made from a texture repeated 3 x 3) blended into what
    follows it, so it repeats without a seam"""
    c = big[t:2 * t, t:2 * t].astype(np.float32)
    b = t // 4
    w = (np.arange(b, dtype=np.float32) + 0.5) / b
    right = big[t:2 * t, 2 * t:2 * t + b].astype(np.float32)        # what follows its right edge
    c[:, :b] = c[:, :b] * w[None, :, None] + right * (1 - w[None, :, None])
    below = big[2 * t:2 * t + b, t:2 * t].astype(np.float32)        # what follows its bottom edge
    below[:, :b] = below[:, :b] * w[None, :, None] + big[2 * t:2 * t + b, 2 * t:2 * t + b].astype(np.float32) * (1 - w[None, :, None])
    c[:b] = c[:b] * w[:, None, None] + below * (1 - w[:, None, None])
    return c


def blur_wrap(a, r):
    """a (float, repeating) blurred by a Gaussian of radius r, wrapping round its edges"""
    n = a.shape[0]
    big = np.tile(a, (3, 3, 1))
    img = Image.fromarray(np.clip(big, 0, 255).astype(np.uint8))
    out = np.asarray(img.filter(ImageFilter.GaussianBlur(r)), dtype=np.float32)
    return out[n:2 * n, n:2 * n]


def make(src, dst, seed):
    orig = np.asarray(Image.open(src).convert('RGB'))
    tiled = np.tile(orig, (3, 3, 1))                                # 192 x 192
    up = perform_upscale(tiled)                                     # 768 x 768
    up = np.asarray(Image.fromarray(up).resize((GEN, GEN), Image.LANCZOS))
    prompt = ('top-down orthographic photograph of %s, ground texture, natural daylight, highly detailed, '
              'sharp focus, photorealistic' % material(orig))
    pos = pipeline.clip_encode(texts=[prompt], pool_top_k=1)
    neg = pipeline.clip_encode(texts=[NEG], pool_top_k=1)
    latent = core.encode_vae(vae=pipeline.final_vae, pixels=core.numpy_to_pytorch(up))
    img = pipeline.process_diffusion(positive_cond=pos, negative_cond=neg, steps=args.steps, switch=args.steps,
                                     width=GEN, height=GEN, image_seed=seed, callback=None,
                                     sampler_name='dpmpp_2m_sde_gpu', scheduler_name='karras', latent=latent,
                                     denoise=args.denoise, tiled=False, cfg_scale=4.0, disable_preview=True)[0]
    t = GEN // 3
    hd = seamless(img, t)                                           # 384 x 384, repeating
    hd = np.asarray(Image.fromarray(np.clip(hd, 0, 255).astype(np.uint8)).resize((OUT, OUT), Image.LANCZOS),
                    dtype=np.float32)
    base = np.asarray(Image.fromarray(orig).resize((OUT, OUT), Image.BICUBIC), dtype=np.float32)
    r = OUT / TILE * args.lock                                      # (in the original's texels)
    hd = hd + blur_wrap(base, r) - blur_wrap(hd, r)                 # the original's colours, the redraw's detail
    Image.fromarray(np.clip(hd, 0, 255).astype(np.uint8)).save(dst)
    return prompt


patch_settings[os.getpid()] = PatchSettings(sharpness=2.0, adaptive_cfg=7.0)
keys = sorted(f[:-4] for f in os.listdir(args.src) if f.endswith('.png'))
if args.keys:
    keys = [k for k in keys if k in args.keys.split(',')]
todo = [k for k in keys if args.force or not os.path.exists(os.path.join(args.out, k + '.png'))]
if args.limit:
    todo = todo[:args.limit]
print('hdground: %d textures, %d to make' % (len(keys), len(todo)), flush=True)
t0 = time.time()
for i, k in enumerate(todo):
    p = make(os.path.join(args.src, k + '.png'), os.path.join(args.out, k + '.png'), int(k[:8], 16))
    el = time.time() - t0
    print('hdground: %d/%d %s (%s) %.0f s, %.0f s left' % (i + 1, len(todo), k, p.split(' of ')[1].split(',')[0], el,
                                                          el / (i + 1) * (len(todo) - i - 1)), flush=True)
