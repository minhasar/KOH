"""Builds the UAE terrain grid for KOH from Natural Earth 10m boundaries (public domain).

Output:
  uae_map.bin      raw W*H bytes, row 0 = southernmost row (game Y grows north)
  UaeMapData.h     RLE-compressed copy for the C++ build
  uae_map_preview.png
Terrain codes (must match TerrainType in GameLogic.h):
  0 SEA, 1 DESERT, 2 COAST (beach / pearl coast), 3 MOUNTAIN, 4 OASIS,
  5 MANGROVE, 6 BORDER (neighbouring country, not walkable), 7 SABKHA (salt flat)
"""
import json, math
import numpy as np
from matplotlib.path import Path
from PIL import Image

LON0, LON1 = 51.45, 56.45
LAT0, LAT1 = 22.60, 26.15
KM_PER_DEG_LON = 101.7   # at ~24.3 N
KM_PER_DEG_LAT = 110.8
DLON = 1.0 / KM_PER_DEG_LON   # 1 tile = 1 km
DLAT = 1.0 / KM_PER_DEG_LAT
W = int(round((LON1 - LON0) / DLON))
H = int(round((LAT1 - LAT0) / DLAT))

SEA, DESERT, COAST, MOUNTAIN, OASIS, MANGROVE, BORDER, SABKHA = range(8)

geo = json.load(open('countries.json'))
lons = LON0 + (np.arange(W) + 0.5) * DLON
lats = LAT0 + (np.arange(H) + 0.5) * DLAT          # row 0 = south
LON, LAT = np.meshgrid(lons, lats)
pts = np.column_stack([LON.ravel(), LAT.ravel()])

def inside(geom):
    polys = geom['coordinates'] if geom['type'] == 'MultiPolygon' else [geom['coordinates']]
    m = np.zeros(len(pts), bool)
    for poly in polys:
        outer = Path(poly[0]).contains_points(pts)
        for hole in poly[1:]:
            outer &= ~Path(hole).contains_points(pts)
        m |= outer
    return m.reshape(H, W)

uae = inside(geo['UAE'])
foreign = inside(geo['OMAN']) | inside(geo['SAUDI']) | inside(geo['QATAR'])
grid = np.full((H, W), SEA, np.uint8)
grid[foreign] = BORDER
grid[uae & ~foreign] = DESERT

# Abu Dhabi island at its true size (the 10m outline reduces it to a few tiles):
# ~17 km long from the Corniche (NW) to Al Maqta (SE), ~6 km wide.
_cx_lat, _cx_lon = 24.455, 54.425
_ang = math.radians(-35)   # long axis runs NW-SE
for _r in range(H):
    for _c in range(W):
        dx = (lons[_c] - _cx_lon) * KM_PER_DEG_LON
        dy = (lats[_r] - _cx_lat) * KM_PER_DEG_LAT
        u = dx * math.cos(_ang) + dy * math.sin(_ang)
        v = -dx * math.sin(_ang) + dy * math.cos(_ang)
        if (u / 8.8) ** 2 + (v / 3.3) ** 2 <= 1.0 and grid[_r, _c] == SEA:
            grid[_r, _c] = DESERT

def tile_of(lat, lon):
    return int((lat - LAT0) / DLAT), int((lon - LON0) / DLON)

def km(lat1, lon1, lat2, lon2):
    return math.hypot((lon1 - lon2) * KM_PER_DEG_LON, (lat1 - lat2) * KM_PER_DEG_LAT)

land = grid == DESERT
# distance (in tiles) from sea, via repeated dilation (cheap at this size)
sea = grid == SEA
dist_sea = np.full((H, W), 99, np.int16)
frontier = sea.copy()
for d in range(0, 12):
    dist_sea[frontier & (dist_sea == 99)] = d
    grown = frontier.copy()
    grown[1:, :] |= frontier[:-1, :]; grown[:-1, :] |= frontier[1:, :]
    grown[:, 1:] |= frontier[:, :-1]; grown[:, :-1] |= frontier[:, 1:]
    frontier = grown

# --- Hajar mountains: the eastern spine from Ras Al Khaimah to Hatta, plus Jebel Hafeet.
def hajar_west_edge(lat):
    # longitude where the mountains begin, by latitude (hand-fitted to the range)
    table = [(24.60, 56.10), (24.80, 56.04), (25.20, 56.02), (25.60, 56.00), (26.10, 55.98)]
    for (la0, lo0), (la1, lo1) in zip(table, table[1:]):
        if la0 <= lat <= la1:
            return lo0 + (lo1 - lo0) * (lat - la0) / (la1 - la0)
    return None

east_coast = (LON > 56.15)  # Gulf of Oman side
for r in range(H):
    lat = lats[r]
    edge = hajar_west_edge(lat)
    if edge is None:
        continue
    row = land[r] & (lons >= edge)
    # leave the narrow east-coast plain (Fujairah, Khor Fakkan, Kalba) and the RAK coast as lowland
    row &= ~((dist_sea[r] <= 4) & east_coast[r])
    row &= ~((dist_sea[r] <= 3) & ~east_coast[r])
    grid[r][row] = MOUNTAIN
for r in range(H):
    for c in range(W):
        if land[r, c]:
            dx = (lons[c] - 55.78) * KM_PER_DEG_LON
            dy = (lats[r] - 24.06) * KM_PER_DEG_LAT
            if (dx / 4.0) ** 2 + (dy / 13.0) ** 2 <= 1.0:   # Jebel Hafeet, a N-S ridge
                grid[r, c] = MOUNTAIN

# --- Coast: land within 1 tile of the sea
coast = land & (dist_sea <= 1) & (grid == DESERT)
grid[coast] = COAST

# --- Sabkha: the great coastal salt flats of western Abu Dhabi
for r in range(H):
    for c in range(W):
        if grid[r, c] == DESERT and 52.0 <= lons[c] <= 53.9 and 2 <= dist_sea[r, c] <= 9 and lats[r] > 23.75:
            grid[r, c] = SABKHA

# --- Oases (date-palm country)
def paint_disc(lat, lon, radius_km, code, only=(DESERT, COAST)):
    r0, c0 = tile_of(lat, lon)
    rr = int(radius_km) + 2
    for r in range(max(0, r0 - rr), min(H, r0 + rr + 1)):
        for c in range(max(0, c0 - rr), min(W, c0 + rr + 1)):
            if grid[r, c] in only and km(lats[r], lons[c], lat, lon) <= radius_km:
                grid[r, c] = code

# Liwa crescent: a chain of oases curving across ~23.0-23.2 N
for i in range(0, 41):
    t = i / 40.0
    lon = 53.35 + t * 0.85
    lat = 22.98 + 0.16 * math.sin(math.pi * t)   # arches north: Mezaira'a in the middle, Karima/Hamim at the ends
    paint_disc(lat, lon, 3.2, OASIS)
paint_disc(24.452, 54.428, 1.6, OASIS)   # palm grove on Abu Dhabi island, near the starting fort
paint_disc(24.22, 55.75, 9.0, OASIS, only=(DESERT, COAST, MOUNTAIN))   # Al Ain (UAE side of the oasis)
paint_disc(25.29, 55.88, 4.0, OASIS)   # Al Dhaid
paint_disc(24.80, 56.12, 2.5, OASIS, only=(DESERT, COAST, MOUNTAIN))   # Hatta
paint_disc(24.83, 55.47, 3.0, OASIS)   # inland Dubai (Al Lisaili / Margham farms)

# --- Mangroves along sheltered Gulf shores
for lat, lon, rad in [(24.425, 54.465, 2.2), (24.53, 54.62, 3.0), (24.37, 54.58, 2.5),   # Abu Dhabi
                       (25.55, 55.62, 4.0), (25.80, 55.93, 3.0), (24.98, 56.36, 2.0)]: # UAQ, RAK, Kalba
    paint_disc(lat, lon, rad, MANGROVE, only=(COAST, DESERT, SEA))

# --- Abu Dhabi island needs a walkable link to the mainland (Al Maqta / Mussafah bridges)
for lat, lon in [(24.405, 54.50), (24.395, 54.505), (24.385, 54.51), (24.375, 54.515), (24.365, 54.52)]:
    r, c = tile_of(lat, lon)
    for dr in (-1, 0, 1):
        for dc in (-1, 0, 1):
            if grid[r + dr, c + dc] == SEA:
                grid[r + dr, c + dc] = COAST

# Start point: central Abu Dhabi island, nudged onto plain desert so the palace has room
start_r, start_c = tile_of(24.468, 54.395)

np.save('grid.npy', grid)
grid.tofile('uae_map.bin')

# ---------- C++ header (RLE pairs: run length (1..255), code)
flat = grid.ravel()
runs = []
i = 0
while i < len(flat):
    j = i
    while j < len(flat) and flat[j] == flat[i] and j - i < 255:
        j += 1
    runs += [j - i, int(flat[i])]
    i = j
named = {
    'ABU_DHABI': (24.47, 54.37), 'DUBAI': (25.26, 55.30), 'SHARJAH': (25.35, 55.39),
    'AJMAN': (25.41, 55.44), 'UMM_AL_QUWAIN': (25.56, 55.55), 'RAS_AL_KHAIMAH': (25.79, 55.94),
    'FUJAIRAH': (25.12, 56.33), 'AL_AIN': (24.22, 55.75), 'LIWA': (23.13, 53.77),
}
with open('UaeMapData.h', 'w', newline='\r\n') as f:
    f.write('// GENERATED by make_map.py from Natural Earth 10m boundaries (public domain).\n')
    f.write('// Do not edit by hand. 1 tile = 1 km. Row 0 = southernmost row; game Y grows north.\n')
    f.write('#pragma once\n#include <cstdint>\n\nnamespace UaeMap {\n')
    f.write(f'constexpr int kWidth = {W};\nconstexpr int kHeight = {H};\n')
    f.write(f'// Map tile of central Abu Dhabi, where the palace starts.\n')
    f.write(f'constexpr int kStartCol = {start_c};\nconstexpr int kStartRow = {start_r};\n')
    for name, (la, lo) in named.items():
        r, c = tile_of(la, lo)
        f.write(f'constexpr int k{"".join(p.capitalize() for p in name.split("_"))}Col = {c}, '
                f'k{"".join(p.capitalize() for p in name.split("_"))}Row = {r};\n')
    f.write(f'constexpr int kRleLength = {len(runs)};\n')
    f.write('// (run length, terrain code) pairs, row-major from the south-west corner.\n')
    f.write('constexpr uint8_t kRle[] = {\n')
    for k in range(0, len(runs), 32):
        f.write('    ' + ','.join(str(v) for v in runs[k:k + 32]) + ',\n')
    f.write('};\n}  // namespace UaeMap\n')

# ---------- Preview
pal = {SEA: (40, 110, 160), DESERT: (226, 196, 140), COAST: (245, 226, 180), MOUNTAIN: (139, 100, 70),
       OASIS: (60, 140, 60), MANGROVE: (30, 100, 70), BORDER: (190, 180, 165), SABKHA: (235, 235, 225)}
img = np.zeros((H, W, 3), np.uint8)
for code, col in pal.items():
    img[grid == code] = col
img = img[::-1]  # north up
im = Image.fromarray(img).resize((W * 2, H * 2), Image.NEAREST)
from PIL import ImageDraw
d = ImageDraw.Draw(im)
for name, (la, lo) in named.items():
    r, c = tile_of(la, lo)
    x, y = c * 2, (H - 1 - r) * 2
    d.ellipse([x - 4, y - 4, x + 4, y + 4], fill=(200, 30, 30))
    d.text((x + 6, y - 6), name.replace('_', ' ').title(), fill=(20, 20, 20))
im.save('uae_map_preview.png')
counts = {k: int((grid == v).sum()) for k, v in
          dict(SEA=SEA, DESERT=DESERT, COAST=COAST, MOUNTAIN=MOUNTAIN, OASIS=OASIS, MANGROVE=MANGROVE,
               BORDER=BORDER, SABKHA=SABKHA).items()}
print(W, H, 'runs', len(runs) // 2, counts, 'start', start_c, start_r, 'start code', grid[start_r, start_c])
