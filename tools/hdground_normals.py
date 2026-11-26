"""hdground_normals.py -- normal maps for a ground pack (docs/modding/GROUND-PACKS.md): each
picture of its Ground folder tiled 3 x 3, DeepBump color_to_normals, the middle cropped (seamless),
written to its Normals folder as the same <key>.png.  Pictures already done are skipped.
usage: python hdground_normals.py <Ground folder> <Normals folder> [first N]
Needs Pillow and DeepBump (github.com/HugoTini/DeepBump) in its own venv: DEEPBUMP=<its folder>."""
import os, subprocess, sys, tempfile, time
from PIL import Image

DB = os.environ.get('DEEPBUMP', r'C:\development\deepbump')
P = os.path.join(DB, '.venv', 'Scripts', 'python.exe')
if not os.path.exists(P):
    P = os.path.join(DB, '.venv', 'bin', 'python')
D = os.path.join(DB, 'cli.py')
src, dst = sys.argv[1], sys.argv[2]
n = int(sys.argv[3]) if len(sys.argv) > 3 else 1 << 30
os.makedirs(dst, exist_ok=True)
tmp = tempfile.mkdtemp()
names = sorted(f for f in os.listdir(src) if f.endswith('.png'))[:n]
t0 = time.time()
for k, f in enumerate(names):
    out = os.path.join(dst, f)
    if os.path.exists(out):
        continue
    im = Image.open(os.path.join(src, f)).convert('RGB')
    w, h = im.size
    big = Image.new('RGB', (w * 3, h * 3))
    for y in range(3):
        for x in range(3):
            big.paste(im, (x * w, y * h))
    a, b = os.path.join(tmp, 'in.png'), os.path.join(tmp, 'out.png')
    big.save(a)
    r = subprocess.run([P, D, a, b, 'color_to_normals', '--color_to_normals-overlap', 'SMALL'],
                       capture_output=True, text=True, encoding='utf-8', errors='replace', env=dict(os.environ, PYTHONIOENCODING='utf-8'))
    if r.returncode or not os.path.exists(b):
        print('FAILED', f, r.stderr[-400:], flush=True)
        continue
    Image.open(b).convert('RGB').crop((w, h, 2 * w, 2 * h)).save(out)
    os.remove(b)
    print('%d/%d %s %.0f s' % (k + 1, len(names), f, time.time() - t0), flush=True)
print('done %.0f s' % (time.time() - t0))
