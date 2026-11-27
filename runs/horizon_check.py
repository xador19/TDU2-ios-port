# Usage: python horizon_check.py <shot.png> - mean brightness of the horizon area (black ~<25).
import sys
from PIL import Image, ImageStat
im = Image.open(sys.argv[1]).convert('L').crop((0, 0, 3840, 2160))
print(round(ImageStat.Stat(im.crop((1700, 1030, 2150, 1090))).mean[0], 1))
