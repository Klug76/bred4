import sys
from PIL import Image

src = r"E:\cpp\work\bred4\temp\render_foo3.png"
im = Image.open(src).convert("RGB")
w, h = im.size

LH = 18.734
# combining row 11: zoom into content area x=55..320, x6
y = int(11 * LH)
band = im.crop((55, y, 320, min(h, y + int(LH) + 1)))
band = band.resize((band.width * 6, band.height * 6), Image.LANCZOS)
band.save(r"E:\cpp\work\bred4\temp\png_row11_big.png")
print("saved row 11 x6")

# flags row 10: zoom into first flag pair
y = int(10 * LH)
band = im.crop((55, y, 220, min(h, y + int(LH) + 1)))
band = band.resize((band.width * 6, band.height * 6), Image.LANCZOS)
band.save(r"E:\cpp\work\bred4\temp\png_row10_big.png")
print("saved row 10 x6")

# halfwidth tail row 4: ｶﾞｷﾞｸﾞ + EOL marker
y = int(4 * LH)
band = im.crop((55, y, 320, min(h, y + int(LH) + 1)))
band = band.resize((band.width * 6, band.height * 6), Image.LANCZOS)
band.save(r"E:\cpp\work\bred4\temp\png_row4_big.png")
print("saved row 4 x6")