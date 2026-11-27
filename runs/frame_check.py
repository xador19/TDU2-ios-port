# Usage (in a run folder): python ../frame_check.py - flags shots with large black areas or blank frames.
import glob
from PIL import Image
bad=0; shots=sorted(glob.glob("shot_*.png"))
for f in shots:
    im=Image.open(f).convert("RGB").crop((0,0,3840,2160)).resize((320,180))
    px=list(im.getdata())
    top=px[:320*90]; bottom=px[320*90:]
    black_top=sum(1 for p in top if sum(p)<20)/len(top)
    black_bottom=sum(1 for p in bottom if sum(p)<20)/len(bottom)
    colors=len(set(px))
    flag = black_top>0.3 or black_bottom>0.3 or colors<200
    bad+=flag
    print(f, "black top %.2f bottom %.2f colors %d %s" % (black_top, black_bottom, colors, "BAD" if flag else ""))
print("bad", bad, "of", len(shots))
