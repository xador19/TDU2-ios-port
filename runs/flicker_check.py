# Usage (in a run folder with burst_NNN.png): python ../flicker_check.py
# Flags flashes: a frame that differs a lot from both neighbours while the neighbours are alike.
import glob
from PIL import Image, ImageChops, ImageStat
files = sorted(glob.glob("burst_*.png"))
# The game image is the top-left 2/3 of the capture (window DPI scaling).
frames = [Image.open(f).convert("L").crop((0, 0, 640, 360)).resize((160, 90)) for f in files]
def diff(a, b):
    return ImageStat.Stat(ImageChops.difference(a, b)).mean[0]
flashes = []
for i in range(1, len(frames) - 1):
    before, after, around = diff(frames[i], frames[i - 1]), diff(frames[i], frames[i + 1]), \
        diff(frames[i - 1], frames[i + 1])
    if before > 12 and after > 12 and around < max(before, after) / 2:
        flashes.append((files[i], round(before, 1), round(after, 1), round(around, 1)))
duplicates = sum(1 for i in range(1, len(frames)) if diff(frames[i], frames[i - 1]) < 0.3)
big = sum(1 for f in flashes if max(f[1], f[2]) > 20)
print(f"{len(files)} frames, {len(flashes)} flashes ({big} big, {len(flashes) - big} small), "
      f"{duplicates} repeats of the previous frame")
for f in flashes[:20]:
    print("  flash", *f)
