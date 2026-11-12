import os
from PIL import Image

src = os.environ.get("SRC", r"E:\cpp\work\bred4\temp\render_foo3.png")
out_prefix = os.environ.get("OUT", r"E:\cpp\work\bred4\temp\png_row")
lh = float(os.environ.get("LH", "18.734"))
x0 = int(os.environ.get("X0", "55"))
x1 = int(os.environ.get("X1", "515"))
scale = int(os.environ.get("SCALE", "1"))
rows = [int(r) for r in os.environ.get("ROWS", "4,7,10,11").split(",") if r.strip()]

im = Image.open(src).convert("RGB")
w, h = im.size
print("size", im.size)

for row in rows:
    y = int(row * lh)
    band = im.crop((x0, y, min(w, x1), min(h, y + int(lh) + 1)))
    if scale > 1:
        band = band.resize((band.width * scale, band.height * scale), Image.NEAREST)
    dst = f"{out_prefix}{row}.png"
    band.save(dst)
    print("saved", dst)
print("done")
