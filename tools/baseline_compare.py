"""Compares two baseline runs (tools/baseline.py --out) shot by shot.

usage: python3 baseline_compare.py REF NEW [--tiny N] [--out DIR]

For every shot in both: the pixels that differ.  A shot is the same (0 pixels), tiny (at most
--tiny pixels, default 200: a tracer's or a spark's edge, which can still differ between two runs
of the same build) or changed.  --out writes, for each changed or tiny shot, a picture of REF, NEW
and their difference (x4) side by side.  Also the missions that ended at another frame or exited
otherwise, and each mission's time a frame against REF's.

Exit code 0 when no shot changed (tiny ones allowed), 1 otherwise.  Needs Pillow."""
import argparse, json, os, sys
from PIL import Image, ImageChops


def results(d):
    try:
        return {r['mission']: r for r in json.load(open(os.path.join(d, 'results.json')))}
    except (OSError, ValueError):
        return {}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('ref')
    ap.add_argument('new')
    ap.add_argument('--tiny', type=int, default=200)
    ap.add_argument('--out')
    a = ap.parse_args()
    shots = sorted(set(f for f in os.listdir(a.ref) if f.endswith('.png')) &
                   set(f for f in os.listdir(a.new) if f.endswith('.png')))
    only = sorted(set(f for f in os.listdir(a.ref) if f.endswith('.png')) ^
                  set(f for f in os.listdir(a.new) if f.endswith('.png')))
    same = tiny = changed = 0
    if a.out:
        os.makedirs(a.out, exist_ok=True)
    for f in shots:
        r = Image.open(os.path.join(a.ref, f)).convert('RGB')
        n = Image.open(os.path.join(a.new, f)).convert('RGB')
        if r.size != n.size:
            print('%s  other size %dx%d / %dx%d' % (f, *r.size, *n.size))
            changed += 1
            continue
        d = ImageChops.difference(r, n)
        box = d.getbbox()
        if not box:
            same += 1
            continue
        m = d.convert('L').point(lambda v: 255 if v else 0)
        px = m.histogram()[255]
        kind = 'tiny' if px <= a.tiny else 'CHANGED'
        if kind == 'tiny':
            tiny += 1
        else:
            changed += 1
        print('%s  %s  %d pixels in %s' % (f, kind, px, box))
        if a.out:
            w, h = r.size
            o = Image.new('RGB', (w * 3, h))
            o.paste(r, (0, 0))
            o.paste(n, (w, 0))
            o.paste(d.point(lambda v: min(255, v * 4)), (w * 2, 0))
            o.save(os.path.join(a.out, f))
    for f in only:
        print('%s  only in %s' % (f, a.ref if os.path.exists(os.path.join(a.ref, f)) else a.new))
    rr, nr = results(a.ref), results(a.new)
    for m in sorted(set(rr) & set(nr)):
        x, y = rr[m], nr[m]
        if x.get('exit') != y.get('exit') or x.get('ended_at') != y.get('ended_at'):
            print('mission %d (%s): exit %s / %s, ended at %s / %s' % (m, x.get('name'), x.get('exit'), y.get('exit'),
                                                                     x.get('ended_at'), y.get('ended_at')))
    t = [(nr[m]['ms_per_frame'], rr[m]['ms_per_frame']) for m in set(rr) & set(nr)
         if 'ms_per_frame' in rr[m] and 'ms_per_frame' in nr[m]]
    if t:
        print('time a frame: %.2f ms against %.2f (%+.1f%%)' % (sum(x for x, _ in t) / len(t), sum(y for _, y in t) / len(t),
                                                           100 * (sum(x for x, _ in t) / sum(y for _, y in t) - 1)))
    print('%d shots: %d the same, %d tiny, %d changed%s' % (len(shots), same, tiny, changed,
                                                        ', %d in one only' % len(only) if only else ''))
    sys.exit(1 if changed or only else 0)


if __name__ == '__main__':
    main()
