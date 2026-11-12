import sys
from PIL import Image

im = Image.open(r'E:\cpp\work\bred4\temp\bug.png').convert('L')
w, h = im.size
px = im.load()
TH = 128

# columns with any dark pixel
dark_cols = []
for x in range(w):
    col = [y for y in range(h) if px[x, y] < TH]
    if col:
        dark_cols.append((x, min(col), max(col)))

# group into runs separated by >=3 light columns
runs = []
cur = None
for x, y0, y1 in dark_cols:
    if cur and x - cur[1] <= 2:
        cur[1] = x
        cur[2] = min(cur[2], y0)
        cur[3] = max(cur[3], y1)
    else:
        if cur:
            runs.append(cur)
        cur = [x, x, y0, y1]
if cur:
    runs.append(cur)

print('size', w, h)
for r in runs:
    print('x %5d..%5d  y %4d..%4d' % (r[0], r[1], r[2], r[3]))