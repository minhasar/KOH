"""Shore overlays for KOH's UAE map: drawn on SEA tiles next to land to round off the square
coastline, plus a separate foam line (animated by the renderer) and a water glint.

Orientation: the land side is at the TOP of each image (north). The renderer rotates them.
  shore_edge.png        beach bulge + shallow water along the top edge (wavy, tiles seamlessly)
  shore_edge_foam.png   just the surf line of shore_edge
  shore_corner.png      rounded beach in the top-left corner (land only diagonally)
  shore_corner_foam.png just its surf line
  sea_glint.png         a few soft highlights for shimmering open water
"""
import math, os
import numpy as np
from PIL import Image, ImageFilter

S = 256
OUT = 'shore/'
os.makedirs(OUT, exist_ok=True)
yy, xx = np.mgrid[0:S, 0:S].astype(float)
rng = np.random.default_rng(5)

beach_hi = np.array([246, 234, 202])
beach_lo = np.array([214, 196, 152])     # wet sand at the waterline
shallow = np.array([118, 196, 196])

def to_img(rgb, a):
    arr = np.dstack([np.clip(rgb, 0, 255), np.clip(a, 0, 1) * 255]).astype(np.uint8)
    return Image.fromarray(arr, 'RGBA')

def noise1d(n, cycles, seed):
    r = np.random.default_rng(seed)
    t = np.arange(n) / n
    v = np.zeros(n)
    for k in cycles:
        v += r.uniform(.4, 1.0) * np.sin(2 * math.pi * (k * t + r.uniform()))
    return v

def compose(dist):
    """dist = signed distance (px) from the beach boundary; negative inside the beach."""
    grain = (rng.random((S, S)) - .5) * 14
    rgb = np.zeros((S, S, 3))
    a = np.zeros((S, S))
    inside = dist < 0
    t = np.clip(-dist / 26.0, 0, 1)[..., None]            # 0 at the waterline -> 1 deeper into the beach
    rgb[inside] = (beach_lo * (1 - t) + beach_hi * t)[inside] + grain[inside][..., None]
    a[inside] = np.clip(-dist / 3.0, 0, 1)[inside]
    sh = (dist >= 0) & (dist < 60)
    st = (dist / 60.0)[..., None]
    rgb[sh] = (shallow * (1 - st) + np.array([60, 150, 172]) * st)[sh]
    a[sh] = (0.55 * (1 - dist / 60.0) ** 1.4)[sh]
    return to_img(rgb, a)

def foam(dist):
    band = np.exp(-((dist - 5.0) / 4.5) ** 2) + 0.45 * np.exp(-((dist - 17.0) / 3.0) ** 2)
    speck = rng.random((S, S))
    a = np.clip(band * (0.65 + 0.35 * speck), 0, 1)
    rgb = np.ones((S, S, 3)) * 255
    return to_img(rgb, a).filter(ImageFilter.GaussianBlur(0.8))

# --- edge: wavy boundary with whole-number wave cycles so neighbouring tiles line up
boundary = 26 + 7 * noise1d(S, (1, 2, 3), 11)
boundary[0] = boundary[-1] = boundary.mean()  # (sine sum already wraps; just make the seam exact)
dist_edge = yy - boundary[None, :]
compose(dist_edge).save(OUT + 'shore_edge.png')
foam(dist_edge).save(OUT + 'shore_edge_foam.png')

# --- rounded corners. Arc of radius R centred at (R, R): the top-left corner region
# outside the arc is the part that gets reshaped.
R = 120.0
d_arc = np.hypot(xx - R, yy - R) - R          # >0 beyond the arc (towards the very corner)
in_corner = (xx < R) & (yy < R)
outer = in_corner & (d_arc > 0)
sea_tex = np.asarray(Image.open('tiles/tile_sea.png').convert('RGB')).astype(float)
sand_tex = np.asarray(Image.open('tiles/tile_coast.png').convert('RGB')).astype(float)

# land_cut: drawn on a LAND tile whose two neighbours at this corner are sea -> corner becomes water
a = np.where(outer, np.clip(d_arc / 2.5, 0, 1), 0.0)
rgb = sea_tex.copy()
wet = in_corner & (d_arc > -14) & (d_arc <= 0)                 # darker wet sand just inside the arc
rgb[wet] = sand_tex[wet] * 0.86
a = np.where(wet, np.clip((d_arc[...] + 14) / 14, 0, 1) * 0.55, a)
rgb[wet] = (np.array([214, 196, 152]))
to_img(rgb, a).save(OUT + 'land_cut.png')
foam(np.where(in_corner, d_arc, 99.0)).save(OUT + 'land_cut_foam.png')

# sea_fill: drawn on a SEA tile whose two neighbours at this corner are land -> corner becomes beach
a2 = np.where(outer, np.clip(d_arc / 2.5, 0, 1), 0.0)
rgb2 = sand_tex.copy()
near = outer & (d_arc < 16)
t = np.clip(d_arc / 16, 0, 1)[..., None]
rgb2[near] = (np.array([214, 196, 152]) * (1 - t) + sand_tex * t)[near]
to_img(rgb2, a2).save(OUT + 'sea_fill.png')
foam(np.where(in_corner, -d_arc, 99.0)).save(OUT + 'sea_fill_foam.png')

# --- glint: a few soft wave highlights
g = np.zeros((S, S))
for _ in range(5):
    cx, cy = rng.uniform(30, 226, 2)
    L = rng.uniform(30, 70)
    g += np.exp(-(((xx - cx) / L) ** 2 + ((yy - cy) / 3.5) ** 2))
a = np.clip(g, 0, 1) * 0.8
to_img(np.ones((S, S, 3)) * 255, a).filter(ImageFilter.GaussianBlur(1.2)).save(OUT + 'sea_glint.png')

# --- preview: a small island assembled the way the renderer will draw it
sea_t = Image.open('tiles/tile_sea.png').convert('RGBA').resize((64, 64))
land_t = Image.open('tiles/tile_coast.png').convert('RGBA').resize((64, 64))
grid = ["0000000000", "0001100000", "0011111000", "0111111100", "0011111110", "0001111100", "0000110000", "0000000000"]
H, W = len(grid), len(grid[0])
def land(r, c):
    return 0 <= r < H and 0 <= c < W and grid[r][c] == '1'
im = Image.new('RGBA', (W * 64, H * 64))
def L(n): return Image.open(OUT + n).resize((64, 64))
edge, efoam = L('shore_edge.png'), L('shore_edge_foam.png')
cut, cutf, fill, fillf = L('land_cut.png'), L('land_cut_foam.png'), L('sea_fill.png'), L('sea_fill_foam.png')
for r in range(H):
    for c in range(W):
        im.paste(land_t if land(r, c) else sea_t, (c * 64, r * 64))
for r in range(H):
    for c in range(W):
        corners = [(-1, -1, 0), (1, -1, 90), (1, 1, 180), (-1, 1, 270)]  # NW, SW, SE, NE with PIL CCW rotation
        if land(r, c):
            for dr, dc, rot in corners:
                if not land(r + dr, c) and not land(r, c + dc):
                    im.alpha_composite(cut.rotate(rot), (c * 64, r * 64)); im.alpha_composite(cutf.rotate(rot), (c * 64, r * 64))
        else:
            for dr, dc, rot in [(-1, 0, 0), (0, -1, 90), (1, 0, 180), (0, 1, 270)]:
                if land(r + dr, c + dc):
                    im.alpha_composite(edge.rotate(rot), (c * 64, r * 64)); im.alpha_composite(efoam.rotate(rot), (c * 64, r * 64))
            for dr, dc, rot in corners:
                if land(r + dr, c) and land(r, c + dc):
                    im.alpha_composite(fill.rotate(rot), (c * 64, r * 64)); im.alpha_composite(fillf.rotate(rot), (c * 64, r * 64))
im.save('shore_preview.png')
print('ok')
