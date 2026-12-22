"""UAE reskin, part 1: buildings, camp, monument and wildlife for KOH, drawn as SVG and
rendered to PNG (transparent). Same 3/4 isometric viewpoint as the existing building
dioramas; animals face RIGHT (the renderer mirrors them when they walk left).

Outputs (in art/), all drop-in replacements for the existing file names:
  building_towncenter.png  fort in the style of the Gulf coral-stone forts (Qasr Al Hosn)
  building_house.png       barasti (palm-frond) house with a cloth wind-catcher
  farm.png                 walled date garden with an irrigation channel
  enemy_camp.png           raiders' black goat-hair tent and campfire
  monument_eiffel_tower.png  the Great Wind Tower (barjeel) -- file name kept for the code
  sheep.png                goat
  elephant.png             camel bull (160 px)
  bear.png                 striped hyena (160 px)
  label_eiffel.png         "Wind Tower" label in the existing label style
"""
import math, os, random
import cairosvg
from PIL import Image, ImageDraw, ImageFont, ImageFilter

OUT = 'art/'
os.makedirs(OUT, exist_ok=True)
R = 1024  # render size before downscaling

def _alpha_fix(svg):
    # cairosvg ignores #RRGGBBAA; turn them into colour + opacity attributes
    import re
    def rep(m):
        attr, rgb, aa = m.group(1), m.group(2), m.group(3)
        return f'{attr}="#{rgb}" {attr}-opacity="{int(aa, 16) / 255:.3f}"'
    return re.sub(r'(fill|stroke)="#([0-9a-fA-F]{6})([0-9a-fA-F]{2})"', rep, svg)

def render(svg_body, name, size, w=R, h=R):
    svg_body = _alpha_fix(svg_body)
    svg = f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">{svg_body}</svg>'
    cairosvg.svg2png(bytestring=svg.encode(), write_to='/tmp/_r.png', output_width=w, output_height=h)
    im = Image.open('/tmp/_r.png').convert('RGBA').resize((size, size), Image.LANCZOS)
    im.save(OUT + name)
    return im

# ----------------------------------------------------------------- isometric helpers
class Iso:
    def __init__(self, cx, cy, k):
        self.cx, self.cy, self.k = cx, cy, k
    def p(self, x, y, z=0.0):
        return (self.cx + (x - y) * self.k, self.cy + (x + y) * self.k * 0.5 - z * self.k)
    def poly(self, pts, fill, stroke='none', sw=0, extra=''):
        d = ' '.join(f'{a:.1f},{b:.1f}' for a, b in (self.p(*q) for q in pts))
        return f'<polygon points="{d}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}" stroke-linejoin="round" {extra}/>'
    def box(self, x, y, z, w, d, h, top, left, right, stroke='#00000022'):
        s = ''
        s += self.poly([(x, y + d, z), (x + w, y + d, z), (x + w, y + d, z + h), (x, y + d, z + h)], left, stroke, 2)   # front-left face (y = y+d)
        s += self.poly([(x + w, y, z), (x + w, y + d, z), (x + w, y + d, z + h), (x + w, y, z + h)], right, stroke, 2)  # front-right face (x = x+w)
        s += self.poly([(x, y, z + h), (x + w, y, z + h), (x + w, y + d, z + h), (x, y + d, z + h)], top, stroke, 2)
        return s
    def cylinder(self, x, y, z, r, h, top, body_grad_id, stroke='#00000022', n=40):
        # body as polygon between the two front half-ellipses
        cxs, cys = self.p(x, y, z)
        rx = r * self.k * math.sqrt(2)
        ry = rx * 0.5
        hh = h * self.k
        s = f'<path d="M {cxs - rx:.1f},{cys:.1f} A {rx:.1f},{ry:.1f} 0 0 0 {cxs + rx:.1f},{cys:.1f} L {cxs + rx:.1f},{cys - hh:.1f} A {rx:.1f},{ry:.1f} 0 0 1 {cxs - rx:.1f},{cys - hh:.1f} Z" fill="url(#{body_grad_id})" stroke="{stroke}" stroke-width="2"/>'
        s += f'<ellipse cx="{cxs:.1f}" cy="{cys - hh:.1f}" rx="{rx:.1f}" ry="{ry:.1f}" fill="{top}" stroke="{stroke}" stroke-width="2"/>'
        return s, (cxs, cys - hh, rx, ry)

def diamond_base(iso, x0, y0, w, d, thick, top_fill, side_l, side_r, extra_top=''):
    s = iso.poly([(x0, y0 + d, 0), (x0 + w, y0 + d, 0), (x0 + w, y0 + d, -thick), (x0, y0 + d, -thick)], side_l)
    s += iso.poly([(x0 + w, y0, 0), (x0 + w, y0 + d, 0), (x0 + w, y0 + d, -thick), (x0 + w, y0, -thick)], side_r)
    s += iso.poly([(x0, y0, 0), (x0 + w, y0, 0), (x0 + w, y0 + d, 0), (x0, y0 + d, 0)], top_fill, extra=extra_top)
    return s

def palm(cx, cy, height, scale=1.0, lean=0.0, seed=0):
    """Date palm in screen space: (cx, cy) = foot of the trunk."""
    rnd = random.Random(seed)
    s = f'<ellipse cx="{cx + 10 * scale:.1f}" cy="{cy + 4 * scale:.1f}" rx="{38 * scale:.1f}" ry="{10 * scale:.1f}" fill="#00000030"/>'
    tx, ty = cx + lean * height, cy - height
    # trunk with ring segments
    segs = 14
    for i in range(segs):
        t0, t1 = i / segs, (i + 1) / segs
        x0 = cx + lean * height * t0 + math.sin(t0 * 2.4) * 6 * scale
        x1 = cx + lean * height * t1 + math.sin(t1 * 2.4) * 6 * scale
        y0, y1 = cy - height * t0, cy - height * t1
        w0, w1 = (11 - 4 * t0) * scale, (11 - 4 * t1) * scale
        col = '#8a5f37' if i % 2 else '#7a5230'
        s += f'<polygon points="{x0 - w0:.1f},{y0:.1f} {x0 + w0:.1f},{y0:.1f} {x1 + w1:.1f},{y1:.1f} {x1 - w1:.1f},{y1:.1f}" fill="{col}"/>'
    tx = cx + lean * height + math.sin(2.4) * 6 * scale
    # date clusters
    for dx in (-14, 12):
        for j in range(7):
            x = tx + dx * scale + rnd.uniform(-6, 6) * scale
            y = ty + 12 * scale + rnd.uniform(0, 14) * scale
            s += f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{4.2 * scale:.1f}" fill="#c8741e" stroke="#8a4a10" stroke-width="1"/>'
    # fronds
    for k in range(12):
        a = -math.pi / 2 + (k - 5.5) * 0.52 + rnd.uniform(-.08, .08)
        length = (88 + rnd.uniform(-10, 10)) * scale
        droop = 0.9 if math.cos(a) > 0 else -0.9
        pts = []
        for i in range(12):
            t = i / 11
            ang = a + droop * t * t * (1 if math.sin(a) > -0.95 else 0.2)
            pts.append((tx + math.cos(ang) * length * t, ty + math.sin(ang) * length * t + 30 * scale * t * t))
        dark, light = ('#2f6b2a', '#4d8f3a') if k % 2 else ('#3b7a30', '#5fa046')
        leaflets = ''
        for i in range(1, 12):
            (x0, y0), (x1, y1) = pts[i - 1], pts[i]
            ang = math.atan2(y1 - y0, x1 - x0)
            w = (14 * math.sin(math.pi * i / 12) + 2) * scale
            for side, col in ((1, dark), (-1, light)):
                la = ang + side * 1.15
                leaflets += f'<polygon points="{x0:.1f},{y0:.1f} {x1:.1f},{y1:.1f} {x1 + math.cos(la) * w:.1f},{y1 + math.sin(la) * w:.1f}" fill="{col}"/>'
        s += leaflets
        s += '<polyline points="' + ' '.join(f'{x:.1f},{y:.1f}' for x, y in pts) + f'" fill="none" stroke="#4a6a25" stroke-width="{2.5 * scale:.1f}"/>'
    return s

def grads():
    return '''<defs>
 <linearGradient id="towerA" x1="0" x2="1"><stop offset="0" stop-color="#e9dfca"/><stop offset=".55" stop-color="#f6efe0"/><stop offset="1" stop-color="#c9b896"/></linearGradient>
 <linearGradient id="towerB" x1="0" x2="1"><stop offset="0" stop-color="#e2d6bd"/><stop offset=".5" stop-color="#f1e8d6"/><stop offset="1" stop-color="#bfac89"/></linearGradient>
 <radialGradient id="sandTop" cx=".5" cy=".45" r=".6"><stop offset="0" stop-color="#f0d9a8"/><stop offset="1" stop-color="#d9b77c"/></radialGradient>
 <radialGradient id="soilTop" cx=".5" cy=".5" r=".6"><stop offset="0" stop-color="#8a6a44"/><stop offset="1" stop-color="#6e5234"/></radialGradient>
 <linearGradient id="water" x1="0" x2="1"><stop offset="0" stop-color="#3fa7c4"/><stop offset="1" stop-color="#7fd0e0"/></linearGradient>
 <linearGradient id="fire" x1="0" y1="1" x2="0" y2="0"><stop offset="0" stop-color="#ff5a1f"/><stop offset=".6" stop-color="#ffb12a"/><stop offset="1" stop-color="#fff2a0"/></linearGradient>
 <linearGradient id="windTower" x1="0" x2="1"><stop offset="0" stop-color="#e6dbc3"/><stop offset=".6" stop-color="#f4ecdb"/><stop offset="1" stop-color="#c7b590"/></linearGradient>
</defs>'''

def merlons_edge(iso, a, b, z, n, size, fill, stroke='#00000030'):
    """Stepped triangular crenellations (sharafat) along edge a->b at height z."""
    s = ''
    for i in range(n):
        t0, t1 = i / n, (i + 0.62) / n
        x0, y0 = a[0] + (b[0] - a[0]) * t0, a[1] + (b[1] - a[1]) * t0
        x1, y1 = a[0] + (b[0] - a[0]) * t1, a[1] + (b[1] - a[1]) * t1
        xm, ym = (x0 + x1) / 2, (y0 + y1) / 2
        s += iso.poly([(x0, y0, z), (x1, y1, z), (x1, y1, z + size * .45), (xm, ym, z + size), (x0, y0, z + size * .45)], fill, stroke, 1.5)
    return s

def ring_merlons(cx, cy, rx, ry, n, size, fill):
    s = ''
    for i in range(n):
        a = math.pi * (i + .5) / n          # front half only (back half hidden)
        x, y = cx - math.cos(a) * rx, cy + math.sin(a) * ry
        w = size * .55
        s += f'<polygon points="{x - w:.1f},{y:.1f} {x + w:.1f},{y:.1f} {x + w:.1f},{y - size * .5:.1f} {x:.1f},{y - size:.1f} {x - w:.1f},{y - size * .5:.1f}" fill="{fill}" stroke="#00000030" stroke-width="1.5"/>'
    return s

def uae_flag(x, y, w, h, wave=6):
    """UAE flag at (x, y) = top of the pole side; red vertical band at the hoist."""
    def band(y0, y1, x0, x1, col):
        return (f'<path d="M {x0},{y + y0} C {x0 + (x1 - x0) * .33},{y + y0 - wave} {x0 + (x1 - x0) * .66},{y + y0 + wave} {x1},{y + y0} '
                f'L {x1},{y + y1} C {x0 + (x1 - x0) * .66},{y + y1 + wave} {x0 + (x1 - x0) * .33},{y + y1 - wave} {x0},{y + y1} Z" fill="{col}"/>')
    rw = w * .25
    s = band(0, h / 3, x + rw, x + w, '#00843D')
    s += band(h / 3, 2 * h / 3, x + rw, x + w, '#FFFFFF')
    s += band(2 * h / 3, h, x + rw, x + w, '#000000')
    s += f'<rect x="{x}" y="{y}" width="{rw + 1}" height="{h}" fill="#FF0000"/>'
    return s

# =============================================================== 1. FORT (palace)
def fort():
    iso = Iso(500, 440, 35)
    s = grads()
    s += diamond_base(iso, -2, -2, 14, 14, 1.0, 'url(#sandTop)', '#b8945c', '#a47f4a')
    s += palm(*iso.p(-1.2, 9.5), 210, .9, -0.05, 1)
    s += palm(*iso.p(10.5, -1.8), 190, .85, 0.08, 2)
    # back round tower (tallest, the original watchtower)
    body, (tx, ty, rx, ry) = iso.cylinder(0.3, 0.3, 0, 2.0, 7.2, '#efe6d2', 'towerA')
    s += body + ring_merlons(tx, ty, rx, ry, 9, 26, '#e6dbc4')
    s += f'<rect x="{tx - 4}" y="{ty - 150}" width="7" height="150" fill="#6b4a2a"/>'
    s += uae_flag(tx + 3, ty - 148, 92, 54)
    for k in range(3):
        sx, sy = iso.p(0.3, 2.3, 2 + k * 1.7)
        s += f'<rect x="{sx - 4}" y="{sy - 14}" width="8" height="18" rx="3" fill="#5a4630"/>'
    # back-right square tower
    s += iso.box(9.0, -0.4, 0, 2.6, 2.6, 6.0, '#efe6d2', '#d8c9aa', '#c3b08b')
    s += merlons_edge(iso, (9.0, 2.2), (11.6, 2.2), 6.0, 4, .9, '#e2d6bd')
    s += merlons_edge(iso, (11.6, -0.4), (11.6, 2.2), 6.0, 4, .9, '#cfbe9a')
    # main compound: a block of walls with a courtyard
    W, Hh = 10.0, 3.2
    s += iso.box(0, 0, 0, W, W, Hh, '#efe6d2', '#dccdb0', '#c6b48f')
    s += iso.poly([(0.8, 0.8, Hh), (W - 0.8, 0.8, Hh), (W - 0.8, W - 0.8, Hh), (0.8, W - 0.8, Hh)], '#dfc797')   # courtyard
    s += iso.poly([(0.8, 0.8, Hh), (W - 0.8, 0.8, Hh), (W - 0.8, 0.8, Hh - 0.0), (W - 0.8, 0.8, Hh - 2.2), (0.8, 0.8, Hh - 2.2)], '#c9b48e')
    s += iso.poly([(0.8, 0.8, Hh), (0.8, W - 0.8, Hh), (0.8, W - 0.8, Hh - 2.2), (0.8, 0.8, Hh - 2.2)], '#b9a47c')
    s += iso.poly([(0.8, 0.8, Hh - 2.2), (W - 0.8, 0.8, Hh - 2.2), (W - 0.8, W - 0.8, Hh - 2.2), (0.8, W - 0.8, Hh - 2.2)], '#d8bf8c')
    # a small majlis building and a palm inside the courtyard
    s += iso.box(1.4, 1.4, Hh - 2.2, 4.0, 2.4, 2.0, '#efe6d2', '#d8c9aa', '#c3b08b')
    for i in range(4):
        ax, ay = iso.p(1.4 + 0.6 + i * 0.9, 3.8, Hh - 2.2 + 0.4)
        s += f'<path d="M {ax - 9},{ay} L {ax - 9},{ay - 22} A 9 9 0 0 1 {ax + 9},{ay - 22} L {ax + 9},{ay} Z" fill="#7a5a36"/>'
    s += palm(*iso.p(6.8, 5.8, Hh - 2.2), 120, .55, 0.0, 3)
    # crenellations on the front edges
    s += merlons_edge(iso, (0, W), (W, W), Hh, 12, .8, '#e6dbc4')
    s += merlons_edge(iso, (W, 0), (W, W), Hh, 12, .8, '#d2c19d')
    # gate on the front-right wall with a wooden studded door
    gx, gy = iso.p(W, 5.0, 0)
    gw, gh = 46, 96
    s += f'<path d="M {gx - gw / 2},{gy + 4} L {gx - gw / 2},{gy - gh} L {gx + gw / 2},{gy - gh - 22} L {gx + gw / 2},{gy - 18} Z" fill="#8b5a2b" stroke="#4a2e12" stroke-width="4"/>'
    for r in range(4):
        for c in range(2):
            px = gx - gw / 2 + 12 + c * 22
            py = gy - gh + 18 + r * 22 - (px - (gx - gw / 2)) * 0.44
            s += f'<circle cx="{px:.1f}" cy="{py:.1f}" r="3.2" fill="#d8b35a"/>'
    for k, (xx, zz) in enumerate([(2.2, 1.6), (7.8, 1.6)]):
        wx, wy = iso.p(W, xx, zz)
        s += f'<polygon points="{wx - 5},{wy} {wx + 5},{wy - 5} {wx + 5},{wy - 25} {wx - 5},{wy - 20}" fill="#5a4630"/>'
    # front-left round tower and front square tower
    body, (tx, ty, rx, ry) = iso.cylinder(0.2, W - 0.2, 0, 1.6, 4.8, '#efe6d2', 'towerB')
    s += body + ring_merlons(tx, ty, rx, ry, 8, 22, '#e6dbc4')
    s += iso.box(W - 1.4, W - 1.4, 0, 2.8, 2.8, 4.6, '#efe6d2', '#dccdb0', '#c6b48f')
    s += merlons_edge(iso, (W - 1.4, W + 1.4), (W + 1.4, W + 1.4), 4.6, 4, .85, '#e6dbc4')
    s += merlons_edge(iso, (W + 1.4, W - 1.4), (W + 1.4, W + 1.4), 4.6, 4, .85, '#d2c19d')
    for zz in (1.4, 3.0):
        wx, wy = iso.p(W + 1.4, W, zz)
        s += f'<polygon points="{wx - 4},{wy} {wx + 4},{wy - 4} {wx + 4},{wy - 22} {wx - 4},{wy - 18}" fill="#5a4630"/>'
    # wooden waterspouts (merzam) under the parapet
    for xx in (2.5, 5.0, 7.5):
        sx, sy = iso.p(xx, W, Hh - 0.4)
        s += f'<rect x="{sx - 3}" y="{sy - 2}" width="6" height="14" fill="#6b4a2a"/>'
    s += palm(*iso.p(11.4, 6.4), 170, .75, 0.06, 4)
    s += palm(*iso.p(4.0, 11.5), 160, .75, -0.05, 5)
    return render(s, 'building_towncenter.png', 256)

# =============================================================== 2. BARASTI HOUSE
def barasti():
    iso = Iso(470, 560, 40)
    s = grads()
    s += diamond_base(iso, -3.2, -3.2, 13, 11, 0.8, 'url(#sandTop)', '#b8945c', '#a47f4a')
    s += palm(*iso.p(-1.6, -1.0), 300, 1.05, 0.05, 11)
    W, D, H = 7.0, 4.6, 3.4
    # frond walls with vertical stripes
    s += iso.box(0, 0, 0, W, D, H, '#c8a467', '#c9a66b', '#b08d54')
    for i in range(1, 28):
        x = W * i / 28
        a, b = iso.p(x, D, 0), iso.p(x, D, H)
        s += f'<line x1="{a[0]:.1f}" y1="{a[1]:.1f}" x2="{b[0]:.1f}" y2="{b[1]:.1f}" stroke="#8f6c3a" stroke-width="2.2"/>'
    for i in range(1, 18):
        y = D * i / 18
        a, b = iso.p(W, y, 0), iso.p(W, y, H)
        s += f'<line x1="{a[0]:.1f}" y1="{a[1]:.1f}" x2="{b[0]:.1f}" y2="{b[1]:.1f}" stroke="#7d5c30" stroke-width="2.2"/>'
    for z in (0.9, 2.3):  # horizontal binding ropes
        s += f'<polyline points="{" ".join("%.1f,%.1f" % iso.p(x, D, z) for x in (0, W))} {" ".join("%.1f,%.1f" % iso.p(W, y, z) for y in (D, 0))}" fill="none" stroke="#6b4a24" stroke-width="3"/>'
    # pitched roof along x
    rz = H + 2.2
    s += iso.poly([(-.3, D + .3, H), (W + .3, D + .3, H), (W + .3, D / 2, rz), (-.3, D / 2, rz)], '#b38a4f', '#00000030', 2)
    s += iso.poly([(W + .3, -.3, H), (W + .3, D + .3, H), (W + .3, D / 2, rz)], '#9c7642', '#00000030', 2)
    for i in range(1, 30):
        x = -.3 + (W + .6) * i / 30
        a, b = iso.p(x, D + .3, H), iso.p(x, D / 2, rz)
        s += f'<line x1="{a[0]:.1f}" y1="{a[1]:.1f}" x2="{b[0]:.1f}" y2="{b[1]:.1f}" stroke="#8a6534" stroke-width="2"/>'
    a, b = iso.p(-.3, D / 2, rz), iso.p(W + .3, D / 2, rz)
    s += f'<line x1="{a[0]:.1f}" y1="{a[1]:.1f}" x2="{b[0]:.1f}" y2="{b[1]:.1f}" stroke="#6b4a24" stroke-width="5"/>'
    # cloth wind-catcher (barjeel) on the roof
    s += iso.box(1.2, 1.3, rz - .9, 1.6, 1.6, 2.6, '#efe6d2', '#e4dac4', '#cbbd9f')
    for (x0, y0, x1, y1) in [(1.4, 2.9, 2.6, 2.9)]:
        p0, p1, p2, p3 = iso.p(x0, y0, rz + .3), iso.p(x1, y1, rz + .3), iso.p(x1, y1, rz + 1.4), iso.p(x0, y0, rz + 1.4)
        s += f'<polygon points="{p0[0]:.1f},{p0[1]:.1f} {p1[0]:.1f},{p1[1]:.1f} {p2[0]:.1f},{p2[1]:.1f} {p3[0]:.1f},{p3[1]:.1f}" fill="#7a6a55"/>'
    # door on the front-left wall
    d0, d1, d2, d3 = iso.p(2.4, D, 0), iso.p(3.9, D, 0), iso.p(3.9, D, 2.3), iso.p(2.4, D, 2.3)
    s += f'<polygon points="{d0[0]:.1f},{d0[1]:.1f} {d1[0]:.1f},{d1[1]:.1f} {d2[0]:.1f},{d2[1]:.1f} {d3[0]:.1f},{d3[1]:.1f}" fill="#4a3018" stroke="#2e1d0c" stroke-width="5"/>'
    # clay water jar and a coffee pot (dallah) by the door
    jx, jy = iso.p(5.0, D + 1.1, 0)
    s += f'<ellipse cx="{jx}" cy="{jy}" rx="26" ry="9" fill="#00000030"/><path d="M {jx - 20},{jy - 4} C {jx - 30},{jy - 40} {jx - 14},{jy - 62} {jx - 8},{jy - 64} L {jx + 8},{jy - 64} C {jx + 14},{jy - 62} {jx + 30},{jy - 40} {jx + 20},{jy - 4} Z" fill="#b86a3c" stroke="#7a3e1c" stroke-width="3"/>'
    s += f'<rect x="{jx - 10}" y="{jy - 72}" width="20" height="9" rx="3" fill="#9a522a"/>'
    return render(s, 'building_house.png', 256)

# =============================================================== 3. DATE GARDEN (farm)
def farm():
    iso = Iso(512, 380, 40)
    s = grads()
    s += diamond_base(iso, 0, 0, 12, 12, 0.8, 'url(#soilTop)', '#6a4e30', '#5a4026')
    # crop furrows (green rows)
    for i in range(1, 11):
        y = 1.0 + i * 0.95
        a, b = iso.p(1.3, y, 0.02), iso.p(10.7, y, 0.02)
        s += f'<line x1="{a[0]:.1f}" y1="{a[1]:.1f}" x2="{b[0]:.1f}" y2="{b[1]:.1f}" stroke="{"#7fa83c" if i % 2 else "#5e8a2c"}" stroke-width="9" stroke-linecap="round"/>'
    # irrigation channel along the back-right side
    s += iso.poly([(0.8, 0.5, 0.02), (11.6, 0.5, 0.02), (11.6, 1.1, 0.02), (0.8, 1.1, 0.02)], 'url(#water)')
    # low mud walls around the edges
    mud_t, mud_l, mud_r = '#c39a64', '#a8804e', '#93703f'
    s += iso.box(0, 0, 0, 12, .4, .7, mud_t, mud_l, mud_r)
    s += iso.box(0, 0, 0, .4, 12, .7, mud_t, mud_l, mud_r)
    # palms at the back
    s += palm(*iso.p(1.4, 1.6, 0), 230, .85, -.04, 21)
    s += palm(*iso.p(6.0, 1.5, 0), 250, .9, .03, 22)
    s += palm(*iso.p(10.4, 2.0, 0), 220, .82, .05, 23)
    s += palm(*iso.p(1.8, 6.2, 0), 200, .78, -.06, 24)
    s += iso.box(0, 11.6, 0, 12, .4, .7, mud_t, mud_l, mud_r)
    s += iso.box(11.6, 0, 0, .4, 12, .7, mud_t, mud_l, mud_r)
    # opening (gate) in the front-right wall
    s += iso.poly([(12.0, 5.2, 0), (12.0, 6.8, 0), (12.0, 6.8, .72), (12.0, 5.2, .72)], '#6e5234')
    return render(s, 'farm.png', 256)

# =============================================================== 4. RAIDERS' CAMP
def camp():
    s = grads()
    s += '<ellipse cx="512" cy="760" rx="470" ry="120" fill="#c9a66b"/><ellipse cx="512" cy="760" rx="470" ry="120" fill="none" stroke="#a88650" stroke-width="6"/>'
    # black goat-hair tent (beit al sha'ar): long low ridge on poles
    s += '<path d="M 150,690 L 230,470 L 520,420 L 820,470 L 880,690 Z" fill="#2b2420"/>'
    for i in range(12):
        x = 180 + i * 58
        s += f'<line x1="{x}" y1="{690}" x2="{x + 20}" y2="{450 + abs(i - 5.5) * 6}" stroke="#3d342e" stroke-width="10"/>'
    s += '<path d="M 300,690 L 330,520 L 700,520 L 730,690 Z" fill="#6e1f1f"/>'          # opened front with a red woven wall
    for i in range(6):
        y = 540 + i * 26
        s += f'<line x1="{318 - i * 3}" y1="{y}" x2="{712 + i * 3}" y2="{y}" stroke="{"#d8a33a" if i % 2 else "#e9e0cf"}" stroke-width="6"/>'
    s += '<path d="M 230,470 L 520,420 L 820,470 L 700,520 L 330,520 Z" fill="#1d1815"/>'
    for x0, x1 in [(230, 120), (820, 940), (520, 520)]:
        s += f'<line x1="{x0}" y1="{470 if x0 != 520 else 420}" x2="{x1}" y2="{760 if x0 != 520 else 300}" stroke="#7a5a36" stroke-width="{4 if x0 != 520 else 12}"/>'
    # raider banner
    s += '<path d="M 526,300 C 600,280 640,330 720,300 L 700,350 C 640,370 600,330 526,350 Z" fill="#8b1a1a" stroke="#4a0d0d" stroke-width="4"/>'
    # campfire
    s += '<ellipse cx="560" cy="790" rx="70" ry="22" fill="#4a3a2a"/>'
    for i, (dx, h) in enumerate([(-28, 90), (0, 130), (26, 100)]):
        s += f'<path d="M {560 + dx - 24},{786} C {560 + dx - 30},{786 - h * .5} {560 + dx},{786 - h * .7} {560 + dx},{786 - h} C {560 + dx + 8},{786 - h * .6} {560 + dx + 30},{786 - h * .5} {560 + dx + 24},{786} Z" fill="url(#fire)"/>'
    for a in (-0.5, 0.5):
        s += f'<line x1="{560 - 60 * math.cos(a)}" y1="{798 + 10 * math.sin(a)}" x2="{560 + 60 * math.cos(a)}" y2="{798 - 10 * math.sin(a)}" stroke="#5a3a1e" stroke-width="12" stroke-linecap="round"/>'
    # spears stuck in the sand
    for x in (850, 880):
        s += f'<line x1="{x}" y1="800" x2="{x + 20}" y2="520" stroke="#6b4a2a" stroke-width="8"/><polygon points="{x + 20},{500} {x + 30},{540} {x + 12},{540}" fill="#b0b0b0"/>'
    return render(s, 'enemy_camp.png', 256)

# =============================================================== 5. GREAT WIND TOWER (monument)
def wind_tower():
    iso = Iso(512, 600, 33)
    s = grads()
    s += diamond_base(iso, -3, -3, 14, 14, 0.8, 'url(#sandTop)', '#b8945c', '#a47f4a')
    s += palm(*iso.p(-1.2, 7.5), 240, .9, -.05, 31)
    s += palm(*iso.p(8.5, -1.5), 220, .85, .05, 32)
    # base house with arcade
    s += iso.box(0, 0, 0, 8, 8, 4.0, '#f1e8d6', '#dccdb0', '#c6b48f')
    for i in range(4):
        for face in ('L', 'R'):
            if face == 'L':
                a, b = iso.p(0.8 + i * 1.9, 8, 0), iso.p(2.0 + i * 1.9, 8, 2.6)
            else:
                a, b = iso.p(8, 0.8 + i * 1.9, 0), iso.p(8, 2.0 + i * 1.9, 2.6)
            x0, y0, x1, y1 = a[0], a[1], b[0], b[1]
            mx = (x0 + x1) / 2
            s += f'<path d="M {x0:.1f},{y0:.1f} L {x0:.1f},{y1 + (y0 - a[1]) + 20:.1f} Q {mx:.1f},{y1 - 14:.1f} {x1:.1f},{y1 + 20:.1f} L {x1:.1f},{b[1] + (a[1] - b[1]):.1f} Z" fill="#6a5238"/>'
    s += merlons_edge(iso, (0, 8), (8, 8), 4.0, 10, .7, '#e6dbc4')
    s += merlons_edge(iso, (8, 0), (8, 8), 4.0, 10, .7, '#d2c19d')
    # the tall wind tower
    tx0, ty0, tw = 2.4, 2.4, 3.2
    s += iso.box(tx0, ty0, 4.0, tw, tw, 9.5, '#f4ecdb', '#e2d6bd', '#c9b791')
    # open wind-catching slots at the top (four per face)
    for i in range(4):
        for face in ('L', 'R'):
            u0, u1 = 0.25 + i * 0.75, 0.25 + i * 0.75 + 0.42
            if face == 'L':
                pts = [iso.p(tx0 + u0, ty0 + tw, 9.3), iso.p(tx0 + u1, ty0 + tw, 9.3), iso.p(tx0 + u1, ty0 + tw, 13.0), iso.p(tx0 + u0, ty0 + tw, 13.0)]
            else:
                pts = [iso.p(tx0 + tw, ty0 + u0, 9.3), iso.p(tx0 + tw, ty0 + u1, 9.3), iso.p(tx0 + tw, ty0 + u1, 13.0), iso.p(tx0 + tw, ty0 + u0, 13.0)]
            s += '<polygon points="' + ' '.join(f'{x:.1f},{y:.1f}' for x, y in pts) + '" fill="#4a3a2a"/>'
    # wooden beams sticking out (danjal) and the crown
    for z in (8.6, 13.6):
        for k in range(5):
            a = iso.p(tx0 + tw, ty0 + 0.3 + k * 0.65, z)
            s += f'<rect x="{a[0] - 2:.1f}" y="{a[1] - 3:.1f}" width="16" height="6" fill="#6b4a2a"/>'
            b = iso.p(tx0 + 0.3 + k * 0.65, ty0 + tw, z)
            s += f'<rect x="{b[0] - 14:.1f}" y="{b[1] - 3:.1f}" width="16" height="6" fill="#6b4a2a"/>'
    s += merlons_edge(iso, (tx0, ty0 + tw), (tx0 + tw, ty0 + tw), 13.5, 4, .9, '#efe6d2')
    s += merlons_edge(iso, (tx0 + tw, ty0), (tx0 + tw, ty0 + tw), 13.5, 4, .9, '#d8c8a6')
    # a carved plaque with a star on the base
    px, py = iso.p(4.0, 8, 3.2)
    s += f'<circle cx="{px:.1f}" cy="{py:.1f}" r="16" fill="#c9a227" stroke="#7a5a10" stroke-width="3"/>'
    return render(s, 'monument_eiffel_tower.png', 256)

# =============================================================== 6. ANIMALS (facing right)
def goat():
    s = ''
    s += '<ellipse cx="512" cy="900" rx="300" ry="40" fill="#00000035"/>'
    leg = '#3a2a1e'
    for x, ang in [(360, 4), (430, -3), (640, 3), (700, -4)]:
        s += f'<path d="M {x},620 L {x + ang - 14},880 L {x + ang + 6},888 L {x + 22},620 Z" fill="{leg}"/><rect x="{x + ang - 18}" y="878" width="30" height="16" rx="4" fill="#1a120c"/>'
    s += '<path d="M 300,560 C 290,450 380,400 520,410 C 650,400 720,430 740,520 C 760,600 700,660 600,670 L 420,670 C 340,670 305,630 300,560 Z" fill="#5b4030"/>'  # body
    s += '<path d="M 330,520 C 420,470 600,470 700,520" fill="none" stroke="#7a5a44" stroke-width="18" stroke-linecap="round" opacity=".6"/>'
    s += '<path d="M 690,480 C 720,380 770,330 820,320 C 870,310 900,350 905,400 C 910,450 880,470 850,480 C 820,520 770,560 730,560 Z" fill="#5b4030"/>'  # neck + head
    s += '<path d="M 820,330 C 800,250 760,220 720,230 C 770,250 790,290 800,335 Z" fill="#9a8a70"/>'                       # horn
    s += '<path d="M 800,360 C 760,370 740,440 760,480 C 780,470 800,420 820,380 Z" fill="#3e2b20"/>'                         # long droopy ear
    s += '<circle cx="858" cy="372" r="9" fill="#e8c35a"/><circle cx="860" cy="372" r="4" fill="#111"/>'
    s += '<path d="M 880,450 C 878,500 860,540 850,560 C 845,520 850,490 860,465 Z" fill="#2b1d14"/>'                          # beard
    s += '<path d="M 300,500 C 270,470 260,450 268,430 C 290,450 305,470 312,495 Z" fill="#4a3324"/>'                         # tail
    s += '<path d="M 420,470 C 470,520 560,520 610,470" fill="none" stroke="#e9e2d5" stroke-width="26" stroke-linecap="round" opacity=".85"/>'  # pale saddle patch
    return render(s, 'sheep.png', 256)

def camel_bull():
    s = '<ellipse cx="500" cy="930" rx="360" ry="44" fill="#00000035"/>'
    leg, legd = '#b8874e', '#9c7040'
    for x, dx, col in [(300, -10, legd), (360, 8, leg), (610, -6, legd), (680, 12, leg)]:
        s += f'<path d="M {x},600 C {x - 10},700 {x + dx},780 {x + dx},900 L {x + dx + 34},900 C {x + dx + 30},790 {x + 40},700 {x + 44},600 Z" fill="{col}"/>'
        s += f'<ellipse cx="{x + dx + 18}" cy="{904}" rx="30" ry="12" fill="#6e4e2c"/>'
        s += f'<circle cx="{x + dx + 18}" cy="760" r="14" fill="{col}" stroke="#00000025" stroke-width="3"/>'
    s += '<path d="M 250,600 C 240,520 300,470 380,460 C 420,330 560,300 610,420 C 650,440 700,470 720,520 C 740,590 700,640 620,650 L 330,650 C 280,650 255,630 250,600 Z" fill="#c8955a"/>'   # body + hump
    s += '<path d="M 400,450 C 450,360 540,350 590,420" fill="none" stroke="#e0b47a" stroke-width="22" stroke-linecap="round" opacity=".7"/>'
    s += '<path d="M 700,520 C 760,500 790,420 800,330 C 806,280 830,250 870,252 C 920,254 950,280 952,320 C 954,350 930,370 900,372 C 870,374 852,390 846,430 C 830,520 790,600 720,620 Z" fill="#c8955a"/>'   # neck + head
    s += '<path d="M 842,268 C 838,240 846,226 856,222 C 862,240 860,256 856,270 Z" fill="#a57744"/>'          # ear
    s += '<circle cx="890" cy="290" r="9" fill="#2a1a0c"/><path d="M 876,276 L 906,284" stroke="#3a2412" stroke-width="5"/>'   # angry brow
    # rutting bull: inflated pink palate (dulla) hanging from the mouth
    s += '<path d="M 930,350 C 975,355 995,395 978,430 C 960,460 920,445 918,410 C 916,385 918,362 930,350 Z" fill="#d8576b" stroke="#9e2e3e" stroke-width="4"/>'
    s += '<path d="M 250,560 C 215,575 205,620 214,660 C 226,640 236,610 256,595 Z" fill="#8a6036"/>'           # tail
    return render(s, 'elephant.png', 160)

def hyena():
    s = '<ellipse cx="500" cy="910" rx="330" ry="40" fill="#00000035"/>'
    base, dark = '#b9a98c', '#2a2620'
    for x, dx, h in [(300, -6, 250), (350, 8, 250), (640, -4, 330), (690, 10, 330)]:
        s += f'<path d="M {x},{900 - h} L {x + dx - 6},890 L {x + dx + 24},890 L {x + 36},{900 - h} Z" fill="{base}"/><rect x="{x + dx - 8}" y="884" width="36" height="14" rx="5" fill="{dark}"/>'
        for k in range(3):
            yy = 900 - h + 40 + k * (h - 80) / 3
            s += f'<line x1="{x + 2}" y1="{yy:.0f}" x2="{x + 32}" y2="{yy + 6:.0f}" stroke="{dark}" stroke-width="10"/>'
    # body slopes down from high shoulders to low hips
    s += f'<path d="M 270,640 C 260,600 290,560 340,555 C 450,520 600,470 700,470 C 760,470 790,520 780,600 C 770,650 720,680 650,670 L 360,670 C 300,670 275,660 270,640 Z" fill="{base}"/>'
    for i in range(7):
        x = 360 + i * 52
        s += f'<path d="M {x},{560 - i * 13} C {x + 8},{600} {x - 6},{630} {x + 4},{665}" fill="none" stroke="{dark}" stroke-width="14" stroke-linecap="round"/>'
    # mane along the back
    s += f'<path d="M 340,555 C 450,500 560,450 700,450 C 720,440 740,440 760,455 C 640,470 520,500 360,575 Z" fill="{dark}"/>'
    # head
    s += f'<path d="M 740,500 C 780,450 840,440 880,470 C 930,480 960,510 955,540 C 950,560 920,570 880,566 C 840,580 790,580 760,560 Z" fill="{base}"/>'
    s += f'<path d="M 925,520 C 945,520 962,530 958,545 C 940,552 920,548 915,535 Z" fill="{dark}"/>'                       # muzzle
    s += f'<path d="M 790,470 C 780,420 795,395 815,392 C 830,410 826,440 812,470 Z" fill="{base}" stroke="{dark}" stroke-width="5"/>'   # ear
    s += f'<circle cx="870" cy="498" r="8" fill="#1a1712"/>'
    s += f'<path d="M 880,560 L 900,575 L 915,560" fill="#ffffff" stroke="#bbb" stroke-width="2"/>'                         # bared teeth
    s += f'<path d="M 272,600 C 230,610 215,660 228,700 C 245,680 255,650 280,630 Z" fill="{dark}"/>'                       # bushy tail
    return render(s, 'bear.png', 160)

# =============================================================== 7. LABEL
def label(text, name, size=(200, 56), font_px=26):
    font = None
    for f in ['/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', '/usr/share/fonts/truetype/lato/Lato-Black.ttf']:
        if os.path.exists(f):
            font = ImageFont.truetype(f, font_px * 4)
            break
    big = Image.new('RGBA', (size[0] * 4, size[1] * 4), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    bb = d.textbbox((0, 0), text, font=font, stroke_width=10)
    x = (big.width - (bb[2] - bb[0])) // 2 - bb[0]
    y = (big.height - (bb[3] - bb[1])) // 2 - bb[1]
    d.text((x, y), text, font=font, fill=(255, 255, 255, 255), stroke_width=10, stroke_fill=(28, 20, 12, 255))
    big.resize(size, Image.LANCZOS).save(OUT + name)

if __name__ == '__main__':
    fort(); barasti(); farm(); camp(); wind_tower(); camel_bull(); hyena()   # goat dropped: the realistic sheep stays
    label('Wind Tower', 'label_eiffel.png')
    # review sheet on a sand background
    files = ['building_towncenter', 'building_house', 'farm', 'enemy_camp', 'monument_eiffel_tower', 'elephant', 'bear', 'label_eiffel']
    sheet = Image.new('RGBA', (5 * 270, 2 * 290), (222, 196, 150, 255))
    for i, f in enumerate(files):
        im = Image.open(OUT + f + '.png')
        if im.size[0] < 256 and f != 'label_eiffel':
            im = im.resize((256, 256), Image.LANCZOS)
        sheet.alpha_composite(im, ((i % 5) * 270 + 7, (i // 5) * 290 + 17))
    sheet.save('art_sheet.png')
    print('ok')
