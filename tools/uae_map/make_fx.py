"""Effect sprites for the 'juice' pass: matching the existing digit_*.png / resource_food.png style.
  digit_plus.png  64x96   white '+' with thick black outline (like digit_*.png)
  fx_wood.png     128     two logs, flat with dark outline
  fx_gold.png     128     gold coin
  fx_dot.png      64      soft round blob (white; tinted at draw time)
  fx_spark.png    64      four-point sparkle (white)
  fx_puff.png     128     soft dust cloud (white)
"""
import math, os
from PIL import Image, ImageDraw, ImageFilter

OUT = 'fx/'
os.makedirs(OUT, exist_ok=True)
K = 4

def big(w, h):
    return Image.new('RGBA', (w * K, h * K), (0, 0, 0, 0))

def save(im, w, h, name):
    im.resize((w, h), Image.LANCZOS).save(OUT + name)

# '+' glyph
im = big(64, 96); d = ImageDraw.Draw(im)
cx, cy, L, T = 32 * K, 52 * K, 22 * K, 7 * K
for col, pad in (((20, 20, 20, 255), 7 * K), ((255, 255, 255, 255), 0)):
    d.rounded_rectangle([cx - L - pad, cy - T - pad, cx + L + pad, cy + T + pad], radius=5 * K, fill=col)
    d.rounded_rectangle([cx - T - pad, cy - L - pad, cx + T + pad, cy + L + pad], radius=5 * K, fill=col)
save(im, 64, 96, 'digit_plus.png')

# logs
im = big(128, 128); d = ImageDraw.Draw(im)
def log(x0, y0, x1, y1, w):
    ang = math.atan2(y1 - y0, x1 - x0); nx, ny = -math.sin(ang) * w, math.cos(ang) * w
    d.polygon([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny), (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)], fill=(150, 98, 52, 255), outline=(50, 30, 14, 255), width=4 * K)
    d.ellipse([x1 - w, y1 - w, x1 + w, y1 + w], fill=(222, 178, 120, 255), outline=(50, 30, 14, 255), width=4 * K)
    d.ellipse([x1 - w * .45, y1 - w * .45, x1 + w * .45, y1 + w * .45], outline=(160, 110, 60, 255), width=2 * K)
log(14 * K, 92 * K, 96 * K, 52 * K, 17 * K)
log(30 * K, 104 * K, 112 * K, 78 * K, 15 * K)
save(im, 128, 128, 'fx_wood.png')

# coin
im = big(128, 128); d = ImageDraw.Draw(im)
d.ellipse([14 * K, 14 * K, 114 * K, 114 * K], fill=(240, 190, 40, 255), outline=(70, 45, 5, 255), width=6 * K)
d.ellipse([30 * K, 30 * K, 98 * K, 98 * K], outline=(196, 140, 20, 255), width=5 * K)
d.ellipse([38 * K, 30 * K, 60 * K, 48 * K], fill=(255, 236, 150, 255))
save(im, 128, 128, 'fx_gold.png')

# particles (white, tinted at draw time)
im = big(64, 64); d = ImageDraw.Draw(im)
d.ellipse([12 * K, 12 * K, 52 * K, 52 * K], fill=(255, 255, 255, 255))
save(im.filter(ImageFilter.GaussianBlur(3 * K)), 64, 64, 'fx_dot.png')

im = big(64, 64); d = ImageDraw.Draw(im)
c = 32 * K
for a in range(4):
    t = a * math.pi / 2
    tip = (c + math.cos(t) * 30 * K, c + math.sin(t) * 30 * K)
    s1 = (c + math.cos(t + .5) * 6 * K, c + math.sin(t + .5) * 6 * K)
    s2 = (c + math.cos(t - .5) * 6 * K, c + math.sin(t - .5) * 6 * K)
    d.polygon([s1, tip, s2, (c, c)], fill=(255, 255, 255, 255))
d.ellipse([c - 7 * K, c - 7 * K, c + 7 * K, c + 7 * K], fill=(255, 255, 255, 255))
save(im.filter(ImageFilter.GaussianBlur(.6 * K)), 64, 64, 'fx_spark.png')

im = big(128, 128); d = ImageDraw.Draw(im)
for (x, y, r) in [(64, 70, 34), (40, 74, 24), (88, 76, 26), (58, 50, 24), (78, 56, 20)]:
    d.ellipse([(x - r) * K, (y - r) * K, (x + r) * K, (y + r) * K], fill=(255, 255, 255, 200))
save(im.filter(ImageFilter.GaussianBlur(5 * K)), 128, 128, 'fx_puff.png')

sheet = Image.new('RGBA', (6 * 140, 150), (90, 120, 150, 255))
for i, n in enumerate(['digit_plus', 'fx_wood', 'fx_gold', 'fx_dot', 'fx_spark', 'fx_puff']):
    sheet.alpha_composite(Image.open(OUT + n + '.png').convert('RGBA'), (i * 140 + 6, 10))
sheet.save('fx_sheet.png')
print('ok')
