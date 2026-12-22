"""Outpost (claimed emirate) sprite, same style as make_art.py's fort. Output: art/outpost.png"""
from make_art import *

def outpost():
    iso = Iso(500, 540, 41)
    s = grads()
    s += diamond_base(iso, -1.5, -1.5, 11, 11, 0.8, 'url(#sandTop)', '#b8945c', '#a47f4a')
    s += palm(*iso.p(-0.6, 6.8), 230, .85, -.05, 41)
    # low wall ring (front two sides) with crenellations
    W, H = 7.0, 1.6
    s += iso.box(0, 0, 0, W, W, H, '#efe6d2', '#dccdb0', '#c6b48f')
    s += iso.poly([(0.6, 0.6, H), (W - .6, 0.6, H), (W - .6, W - .6, H), (0.6, W - .6, H)], '#dfc797')
    s += merlons_edge(iso, (0, W), (W, W), H, 8, .7, '#e6dbc4')
    s += merlons_edge(iso, (W, 0), (W, W), H, 8, .7, '#d2c19d')
    # gate
    gx, gy = iso.p(W, 3.5, 0)
    s += f'<path d="M {gx - 18},{gy + 4} L {gx - 18},{gy - 52} L {gx + 18},{gy - 68} L {gx + 18},{gy - 12} Z" fill="#8b5a2b" stroke="#4a2e12" stroke-width="4"/>'
    # round watchtower in the middle with the flag
    body, (tx, ty, rx, ry) = iso.cylinder(3.4, 3.4, 0, 1.7, 6.4, '#efe6d2', 'towerA')
    s += body + ring_merlons(tx, ty, rx, ry, 8, 24, '#e6dbc4')
    for k in range(3):
        sx, sy = iso.p(3.4, 5.1, 1.5 + k * 1.6)
        s += f'<rect x="{sx - 4}" y="{sy - 14}" width="8" height="18" rx="3" fill="#5a4630"/>'
    s += f'<rect x="{tx - 4}" y="{ty - 140}" width="7" height="140" fill="#6b4a2a"/>'
    s += uae_flag(tx + 3, ty - 138, 96, 56)
    s += palm(*iso.p(7.6, 2.2), 200, .8, .06, 42)
    return render(s, 'outpost.png', 256)

if __name__ == '__main__':
    im = outpost()
    sheet = Image.new('RGBA', (280, 280), (222, 196, 150, 255)); sheet.alpha_composite(im, (12, 12)); sheet.save('outpost_view.png')
    print('ok', im.split()[-1].getbbox())
