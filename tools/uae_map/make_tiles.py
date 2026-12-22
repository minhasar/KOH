"""Procedural UAE terrain tiles + resource overlays for KOH (placeholders until the art reskin).
Base tiles are seamless (periodic noise) 256x256 opaque; overlays are transparent RGBA."""
import math, random
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

S = 256
OUT = 'tiles/'
rng = np.random.default_rng(7)

def periodic_noise(size, scale, seed):
    """Seamless noise: random spectrum low-pass filtered, inverse FFT (wraps by construction)."""
    r = np.random.default_rng(seed)
    f = np.fft.fftfreq(size)
    fx, fy = np.meshgrid(f, f)
    k = np.sqrt(fx ** 2 + fy ** 2)
    spec = (r.normal(size=(size, size)) + 1j * r.normal(size=(size, size))) * np.exp(-(k * size / scale) ** 2)
    n = np.real(np.fft.ifft2(spec))
    n -= n.min(); n /= n.max()
    return n

def fbm(size, seed, octaves=((6, .55), (18, .3), (60, .15))):
    return sum(w * periodic_noise(size, sc, seed + i) for i, (sc, w) in enumerate(octaves))

def colorize(n, c0, c1):
    c0, c1 = np.array(c0, float), np.array(c1, float)
    img = c0[None, None, :] * (1 - n[..., None]) + c1[None, None, :] * n[..., None]
    return img

def save_rgb(arr, name):
    Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8)).convert('RGBA').save(OUT + name)

def ripples(size, freq, angle, seed, amp=1.0):
    y, x = np.mgrid[0:size, 0:size] / size
    warp = periodic_noise(size, 4, seed) * 2 - 1
    # integer frequencies along both axes keep it seamless
    fx, fy = round(freq * math.cos(angle)), round(freq * math.sin(angle))
    return np.sin(2 * math.pi * (fx * x + fy * y) + warp * 2.5 * amp)

import os
os.makedirs(OUT, exist_ok=True)

# ---------- SAND (open desert): warm dune colour with wind ripples
n = fbm(S, 10)
rip = ripples(S, 9, 0.5, 11)
sand = colorize(n, (214, 176, 118), (236, 206, 150))
sand += (rip[..., None] * 9)
sand += (periodic_noise(S, 120, 12)[..., None] - .5) * 22     # grain
save_rgb(sand, 'tile_sand.png')

# ---------- COAST (beach): pale sand with damp patches
n = fbm(S, 20)
coast = colorize(n, (226, 208, 166), (246, 234, 202))
wet = periodic_noise(S, 3, 21)
coast -= (np.clip(wet - .55, 0, 1)[..., None] * 2.2) * np.array([40, 34, 18])
coast += (periodic_noise(S, 120, 22)[..., None] - .5) * 18
save_rgb(coast, 'tile_coast.png')

# ---------- SEA: Gulf turquoise with soft wave highlights
n = fbm(S, 30)
sea = colorize(n, (28, 118, 150), (52, 160, 178))
waves = ripples(S, 6, 0.3, 31, amp=1.6)
sea += (np.clip(waves - .75, 0, 1)[..., None] * 4) * np.array([40, 50, 45])
save_rgb(sea, 'tile_sea.png')

# ---------- MOUNTAIN (Hajar): rugged brown-grey rock with shaded ridges
n = fbm(S, 40, ((4, .5), (12, .3), (40, .2)))
ridge = 1 - np.abs(periodic_noise(S, 5, 41) * 2 - 1)
mtn = colorize(n * .6 + ridge * .4, (104, 74, 54), (176, 140, 108))
gx = np.roll(n, 1, axis=1) - np.roll(n, -1, axis=1)
gy = np.roll(n, 1, axis=0) - np.roll(n, -1, axis=0)
mtn += ((gx + gy) * 260)[..., None]
save_rgb(mtn, 'tile_mountain.png')

# ---------- OASIS ground: irrigated earth, sand with green patches
n = fbm(S, 50)
oasis = colorize(n, (176, 160, 104), (206, 186, 128))
green = np.clip(periodic_noise(S, 5, 51) - .45, 0, 1) * 1.8
oasis = oasis * (1 - green[..., None]) + colorize(fbm(S, 52), (86, 120, 52), (124, 156, 70)) * green[..., None]
save_rgb(oasis, 'tile_oasis.png')

# ---------- MANGROVE shore: grey-brown mud with shallow tidal pools
n = fbm(S, 60)
mud = colorize(n, (104, 96, 72), (140, 128, 94))
pool = np.clip(periodic_noise(S, 4, 61) - .55, 0, 1) * 3
mud = mud * (1 - np.clip(pool, 0, 1)[..., None]) + np.array([60, 132, 140]) * np.clip(pool, 0, 1)[..., None]
save_rgb(mud, 'tile_mangrove.png')

# ---------- SABKHA: white salt crust with polygonal cracks
n = fbm(S, 70)
salt = colorize(n, (222, 216, 200), (246, 244, 236))
pts = rng.uniform(0, S, size=(28, 2))
yy, xx = np.mgrid[0:S, 0:S]
d1 = np.full((S, S), 1e9); d2 = np.full((S, S), 1e9)
for px, py in pts:
    for ox in (-S, 0, S):
        for oy in (-S, 0, S):
            d = np.hypot(xx - px - ox, yy - py - oy)
            d2 = np.where(d < d1, d1, np.minimum(d2, d)); d1 = np.minimum(d1, d)
crack = np.clip(1 - (d2 - d1) / 3.0, 0, 1)
salt -= crack[..., None] * np.array([70, 66, 56])
save_rgb(salt, 'tile_sabkha.png')

# ---------- BORDER (neighbouring country): muted, hatched so it reads as "not ours"
n = fbm(S, 80)
border = colorize(n, (150, 140, 124), (172, 162, 146))
hatch = ((xx + yy) % 32 < 3)
border[hatch] -= 28
save_rgb(border, 'tile_border.png')

# ================= overlays (drawn 4x then downsampled for smooth edges)
SS = 4
def canvas():
    return Image.new('RGBA', (S * SS, S * SS), (0, 0, 0, 0))
def finish(im, name):
    im.resize((S, S), Image.LANCZOS).save(OUT + name)
def P(x, y):  # 0..1 coordinates -> supersampled pixels
    return (x * S * SS, y * S * SS)

def shadow(d, cx, cy, rx, ry, alpha=90):
    d.ellipse([*P(cx - rx, cy - ry), *P(cx + rx, cy + ry)], fill=(40, 30, 10, alpha))

def frond(d, base, angle, length, width, droop, col_dark, col_light):
    """One palm frond: a curved spine with leaflets."""
    bx, by = base
    pts = []
    for i in range(13):
        t = i / 12
        a = angle + droop * t * t
        pts.append((bx + math.cos(a) * length * t, by - math.sin(a) * length * t))
    for i in range(1, 13):
        x0, y0 = pts[i - 1]; x1, y1 = pts[i]
        ang = math.atan2(-(y1 - y0), x1 - x0)
        w = width * math.sin(math.pi * i / 13) + 0.004
        for side in (1, -1):
            la = ang + side * 1.1
            tip = (x1 + math.cos(la) * w, y1 - math.sin(la) * w)
            d.polygon([P(x0, y0), P(x1, y1), P(*tip)], fill=col_dark if side > 0 else col_light)
    d.line([P(*p) for p in pts], fill=(70, 90, 30, 255), width=int(2.2 * SS))

# --- date palm (oasis/coast wood)
im = canvas(); d = ImageDraw.Draw(im)
shadow(d, .55, .9, .2, .05)
top = (.47, .3)
trunk = [(.52 + .05 * math.sin(t * 2.2) * (1 - t), .9 - .6 * t) for t in np.linspace(0, 1, 30)]
for i in range(len(trunk) - 1):
    w = .045 - .015 * i / len(trunk)
    (x0, y0), (x1, y1) = trunk[i], trunk[i + 1]
    d.polygon([P(x0 - w, y0), P(x0 + w, y0), P(x1 + w, y1), P(x1 - w, y1)],
              fill=(122, 86, 52, 255) if i % 2 else (100, 70, 42, 255))
top = trunk[-1]
greens = [((40, 104, 40, 255), (70, 140, 52, 255)), ((52, 120, 44, 255), (88, 156, 60, 255))]
for k, a in enumerate(np.linspace(0, 2 * math.pi, 11, endpoint=False)):
    cd, cl = greens[k % 2]
    frond(d, top, a + .2, .34, .07, -0.9 if math.cos(a) >= 0 else 0.9, cd, cl)
for dx in (-.05, .03):  # date clusters
    for j in range(7):
        x = top[0] + dx + random.uniform(-.02, .02); y = top[1] + .05 + random.uniform(0, .05)
        d.ellipse([*P(x - .011, y - .011), *P(x + .011, y + .011)], fill=(196, 110, 30, 255))
finish(im, 'res_palm.png')

# --- ghaf tree (desert wood): broad, drooping grey-green crown
im = canvas(); d = ImageDraw.Draw(im)
shadow(d, .52, .88, .3, .07)
d.polygon([P(.47, .9), P(.55, .9), P(.53, .55), P(.49, .55)], fill=(96, 72, 50, 255))
d.line([P(.51, .62), P(.36, .48)], fill=(96, 72, 50, 255), width=5 * SS)
d.line([P(.51, .6), P(.67, .47)], fill=(96, 72, 50, 255), width=5 * SS)
random.seed(3)
for _ in range(260):
    a = random.uniform(0, 2 * math.pi); r = random.uniform(0, 1) ** .6
    x = .51 + math.cos(a) * .3 * r; y = .44 + math.sin(a) * .2 * r + .05 * r
    c = random.choice([(110, 140, 90, 255), (128, 158, 104, 255), (92, 122, 76, 255)])
    rr = random.uniform(.018, .035)
    d.ellipse([*P(x - rr, y - rr * .8), *P(x + rr, y + rr * 1.3)], fill=c)
finish(im, 'res_ghaf.png')

# --- mangrove (mangrove wood): dense dark crown on arching prop roots
im = canvas(); d = ImageDraw.Draw(im)
d.ellipse([*P(.2, .78), *P(.82, .94)], fill=(40, 110, 120, 110))
for i in range(9):
    x = .28 + i * .055
    d.arc([*P(x - .06, .62), *P(x + .06, .92)], 180, 360, fill=(84, 64, 44, 255), width=3 * SS)
random.seed(4)
for _ in range(320):
    a = random.uniform(0, 2 * math.pi); r = random.uniform(0, 1) ** .55
    x = .51 + math.cos(a) * .28 * r; y = .45 + math.sin(a) * .2 * r
    c = random.choice([(30, 86, 46, 255), (42, 104, 54, 255), (24, 72, 40, 255), (58, 122, 62, 255)])
    rr = random.uniform(.02, .04)
    d.ellipse([*P(x - rr, y - rr), *P(x + rr, y + rr)], fill=c)
finish(im, 'res_mangrove.png')

# --- pearl oyster bed (coast gold)
im = canvas(); d = ImageDraw.Draw(im)
d.ellipse([*P(.12, .55), *P(.88, .92)], fill=(52, 150, 170, 150))  # shallow water
for (cx, cy, s, open_) in [(.36, .7, .15, True), (.62, .74, .13, False), (.52, .6, .11, False)]:
    d.ellipse([*P(cx - s, cy - s * .55), *P(cx + s, cy + s * .55)], fill=(150, 140, 120, 255), outline=(90, 80, 66, 255), width=2 * SS)
    for k in range(5):
        d.arc([*P(cx - s * (1 - k * .17), cy - s * .55 * (1 - k * .17)), *P(cx + s * (1 - k * .17), cy + s * .55 * (1 - k * .17))],
              200, 340, fill=(112, 102, 86, 255), width=SS)
    if open_:
        d.ellipse([*P(cx - s * .85, cy - s * .95), *P(cx + s * .85, cy - s * .05)], fill=(205, 196, 210, 255), outline=(120, 110, 120, 255), width=2 * SS)
        d.ellipse([*P(cx - .035, cy - .1), *P(cx + .035, cy - .03)], fill=(250, 248, 255, 255))
        d.ellipse([*P(cx - .018, cy - .09), *P(cx, cy - .072)], fill=(255, 255, 255, 255))
glow = im.filter(ImageFilter.GaussianBlur(6 * SS))
finish(Image.alpha_composite(glow, im), 'res_pearl.png')

# --- copper ore outcrop (mountain/desert gold)
im = canvas(); d = ImageDraw.Draw(im)
shadow(d, .52, .86, .32, .07)
rocks = [[(.22, .85), (.3, .52), (.48, .42), (.6, .55), (.56, .86)],
         [(.48, .86), (.56, .58), (.7, .5), (.82, .66), (.8, .87)]]
for poly, col in zip(rocks, [(126, 104, 84, 255), (110, 90, 72, 255)]):
    d.polygon([P(*p) for p in poly], fill=col, outline=(70, 56, 44, 255))
random.seed(5)
for _ in range(16):
    x = random.uniform(.3, .75); y = random.uniform(.55, .82)
    c = random.choice([(46, 170, 140, 255), (200, 110, 50, 255), (230, 150, 70, 255)])
    rr = random.uniform(.012, .025)
    d.ellipse([*P(x - rr, y - rr), *P(x + rr, y + rr)], fill=c)
finish(im, 'res_copper.png')

# contact sheet
names = ['tile_sea', 'tile_coast', 'tile_sand', 'tile_oasis', 'tile_mangrove', 'tile_sabkha', 'tile_mountain', 'tile_border']
over = [('res_palm', 'tile_oasis'), ('res_ghaf', 'tile_sand'), ('res_mangrove', 'tile_mangrove'), ('res_pearl', 'tile_coast'), ('res_copper', 'tile_mountain')]
sheet = Image.new('RGBA', (8 * 132, 2 * 140 + 10), (255, 255, 255, 255))
for i, nme in enumerate(names):
    t = Image.open(OUT + nme + '.png').resize((128, 128))
    # 2x2 to show seams
    big = Image.new('RGBA', (128, 128)); small = t.resize((64, 64))
    for a in (0, 64):
        for b in (0, 64):
            big.paste(small, (a, b))
    sheet.paste(big, (i * 132, 4))
for i, (o, base) in enumerate(over):
    b = Image.open(OUT + base + '.png').resize((128, 128))
    b.alpha_composite(Image.open(OUT + o + '.png').resize((128, 128)))
    sheet.paste(b, (i * 132, 150))
sheet.save('tiles_sheet.png')
print('ok')
