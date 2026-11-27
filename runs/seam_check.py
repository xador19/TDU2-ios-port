# Seam-patch detector for native_v2_tile_prefix_once runs: the patch is a dark, dithered (checkered)
# area on the road just below the tile seam (game rows ~375-430 of 720). Counts burst frames whose
# seam band has much more pixel-to-pixel alternation than the rows above it.
import glob, sys
from PIL import Image
import numpy as np

def score(path):
    a = np.asarray(Image.open(path).convert("L"), dtype=np.float32)[:360, :640]
    def checker(y0, y1):
        b = a[y0:y1, 60:340]
        # Alternation: second differences along both axes.
        return (np.abs(b[:, 2:] - 2 * b[:, 1:-1] + b[:, :-2]).mean() +
                np.abs(b[2:, :] - 2 * b[1:-1, :] + b[:-2, :]).mean())
    return checker(187, 215) / max(checker(160, 180), 1.0)

for run in sys.argv[1:]:
    scores = [score(p) for p in sorted(glob.glob(f"{run}/burst_*.png"))]
    s = np.array(scores)
    print(f"{run}: {len(s)} frames, median {np.median(s):.2f}, p90 {np.percentile(s, 90):.2f}, "
          f"max {s.max():.2f}, over 1.5: {(s > 1.5).sum()}, over 2: {(s > 2).sum()}")
