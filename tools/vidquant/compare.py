"""Compare vq's variants with the first version's look (videotool, every frame a key frame) on the
frames in out/quant/frames: the error against the original for each, and a sheet of crops.

    python compare.py OUT_QUANT_DIR VARIANT...      (VARIANT: a vq option number, run by vq_test)
"""
import sys, os
import numpy as np
from PIL import Image

W, H = 320, 240
BAYER = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]])
GREYS = np.repeat(np.linspace(0, 255, 8).round().astype(np.int32)[:, None], 3, 1)


def first_version(rgb):
    """videotool's Encoder.new_palette() and map() for one key frame."""
    d = ((BAYER + 0.5) / 16 - 0.5) * 8
    dither = np.tile(d, (H // 4 + 1, W // 4 + 1))[:H, :W, None].astype(np.int16)
    g = np.arange(32) * 8 + 4
    grid = np.stack(np.meshgrid(g, g, g, indexing='ij'), -1).reshape(-1, 3).astype(np.int32)
    q = Image.fromarray(rgb).quantize(247, method=Image.Quantize.MEDIANCUT)
    p = np.array(q.getpalette()[:741], dtype=np.int32).reshape(-1, 3)
    if len(p) < 247:
        p = np.concatenate([p, np.repeat(p[-1:], 247 - len(p), 0)])
    pal = np.concatenate([np.zeros((1, 3), np.int32), GREYS, p[:247]])
    dist = ((grid[:, None, :] - pal[None, 1:, :]) ** 2).sum(-1)
    lut = (np.argmin(dist, 1) + 1).astype(np.uint8)
    c = np.clip(rgb.astype(np.int16) + dither, 0, 255) >> 3
    idx = lut[(c[..., 0].astype(np.int32) << 10) | (c[..., 1] << 5) | c[..., 2]]
    return pal[idx].astype(np.uint8)


def load(path):
    return np.frombuffer(open(path, 'rb').read(), np.uint8).reshape(H, W, 3)


def main():
    base, variants = sys.argv[1], sys.argv[2:]
    names = sorted(f for f in os.listdir(os.path.join(base, 'frames')) if f.endswith('.rgb'))
    results = {}
    print('%-8s %8s' % ('frame', 'first') + ''.join('%8s' % ('v' + v) for v in variants))
    for n in names:
        orig = load(os.path.join(base, 'frames', n))
        imgs = [first_version(orig)] + [load(os.path.join(base, 'v' + v, n)) for v in variants]
        errs = [np.abs(i.astype(int) - orig).mean() for i in imgs]
        results[n] = (orig, imgs)
        print('%-8s' % n + ''.join('%8.2f' % e for e in errs))
    # a sheet: for the given frames, original | first version | variants, 2x, one row each
    rows = []
    for n in names:
        orig, imgs = results[n]
        row = np.concatenate([orig] + imgs, 1)
        rows.append(row)
    sheet = np.concatenate(rows, 0)
    Image.fromarray(sheet).save(os.path.join(base, 'sheet_all.png'))
    return results


if __name__ == '__main__':
    main()
