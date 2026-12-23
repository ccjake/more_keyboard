# Still pictures for visitors who prefer reduced motion, and the icon sizes.
from PIL import Image
for n,f in dict(mixed=-1,modifier=.5,voice=-1,sync=.5).items():
    g=Image.open(f'images/{n}.gif'); g.seek(g.n_frames-1 if f==-1 else int(g.n_frames*f)); g.convert('RGB').save(f'images/{n}.png',optimize=True)
