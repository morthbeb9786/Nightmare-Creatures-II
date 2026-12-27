import math, random, os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from lib import vgrad, glow, fog as fog_blobs, poly, grain_vignette

W, H = 1920, 1080          # painted at 1920x1080, saved at half size (960x540) for the launcher
OUT = 'assets'
os.makedirs(OUT, exist_ok=True)


def pnoise(h, w, sx, sy, seed):
    """periodic (tileable in x and y) smooth noise in 0..1, gaussian filtered in the Fourier domain"""
    rng = np.random.default_rng(seed)
    f = np.fft.fft2(rng.standard_normal((h, w)))
    fy = np.fft.fftfreq(h)[:, None]; fx = np.fft.fftfreq(w)[None, :]
    g = np.exp(-2 * (math.pi ** 2) * ((fx * sx) ** 2 + (fy * sy) ** 2))
    a = np.real(np.fft.ifft2(f * g))
    lo, hi = np.percentile(a, 2), np.percentile(a, 98)
    return np.clip((a - lo) / (hi - lo), 0, 1)


def smooth(x, a, b):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def clouds(seed, h=280, w=1920, dark=(14, 10, 26), warm=(96, 30, 40), top_bias=0.9):
    d = 0.50 * pnoise(h, w, 46, 20, seed) + 0.32 * pnoise(h, w, 20, 10, seed + 1) + 0.18 * pnoise(h, w, 9, 5, seed + 2)
    prof = (1 - np.linspace(0, 1, h))[:, None] ** 0.55
    d = d * (0.45 + 0.75 * prof * top_bias)
    alpha = smooth(d, 0.34, 0.58) * 0.97
    rim = smooth(d, 0.34, 0.5) * (1 - smooth(d, 0.5, 0.72))          # thin lit edge
    lowlit = np.linspace(0, 1, h)[:, None] ** 1.5
    c = np.array(dark, float)[None, None, :] + (np.array(warm, float) - np.array(dark, float))[None, None, :] * (0.5 * rim * (0.4 + lowlit))[..., None]
    img = np.dstack([c, alpha * 255]).astype(np.uint8)
    return Image.fromarray(img, 'RGBA')


def fogstrip(seed, h=240, w=1920, color=(120, 86, 104), amax=110):
    d = 0.6 * pnoise(h, w, 150, 16, seed) + 0.4 * pnoise(h, w, 60, 9, seed + 1)
    prof = np.sin(np.linspace(0, math.pi, h))[:, None] ** 1.2
    a = smooth(d, 0.35, 0.8) * prof * amax
    img = np.dstack([np.ones((h, w, 3)) * np.array(color, float), a]).astype(np.uint8)
    return Image.fromarray(img, 'RGBA')


def gnarled_tree(img, x, y, height, seed, lean=0.0, thick=1.0, col=(0, 0, 0)):
    """a leafless, twisted tree: thick line segments with round joints that taper, drawn 2x and scaled down"""
    rnd = random.Random(seed)
    S = 2
    layer = Image.new('RGBA', (img.size[0] * S, img.size[1] * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)

    def seg(x0, y0, x1, y1, r):
        d.line([(x0 * S, y0 * S), (x1 * S, y1 * S)], fill=col + (255,), width=max(2, int(2 * r * S)))
        d.ellipse([(x1 - r) * S, (y1 - r) * S, (x1 + r) * S, (y1 + r) * S], fill=col + (255,))

    def branch(px, py, ang, length, wid, depth):
        steps = max(8, int(length / 7))
        for i in range(steps):
            t = i / steps
            na = ang + rnd.uniform(-0.22, 0.22) + 0.05 * math.sin(t * 6 + seed)
            nx = px + math.cos(na) * length / steps; ny = py + math.sin(na) * length / steps
            r = max(1.6, wid * (1 - 0.75 * t))
            seg(px, py, nx, ny, r)
            px, py, ang = nx, ny, na
            if depth < 5 and t > 0.3 and rnd.random() < 0.06:
                branch(px, py, ang + rnd.choice([-1, 1]) * rnd.uniform(0.5, 1.2), length * rnd.uniform(0.40, 0.65), wid * 0.6, depth + 1)
        if depth < 5 and length > 30:
            for k in range(rnd.choice([1, 2, 2])):
                branch(px, py, ang + rnd.uniform(-0.95, 0.95), length * rnd.uniform(0.55, 0.78), max(1.6, wid * 0.55), depth + 1)

    branch(x, y, -math.pi / 2 + lean, height * 0.46, 26 * thick * (height / 700), 0)
    for k in range(5):      # roots flaring at the base
        a = math.pi / 2 + rnd.uniform(-1.2, 1.2) * 0.85
        px, py = x, y
        for i in range(10):
            nx = px + math.cos(a) * 14; ny = py + abs(math.sin(a)) * 5 + 1
            seg(px, py, nx, ny, max(2, 24 * thick * (height / 700) * (1 - i / 10))); px, py = nx, ny
    layer = layer.resize(img.size, Image.LANCZOS)
    return Image.alpha_composite(img, layer)


def make_sky():
    rnd = random.Random(3)
    img = vgrad((34, 30, 58), (104, 38, 48))
    for i in range(30):                       # faint stars
        d = ImageDraw.Draw(img); x = rnd.randint(0, W); y = rnd.randint(30, 420); r = rnd.choice([1, 1, 2])
        d.ellipse([x - r, y - r, x + r, y + r], fill=(200, 190, 190, rnd.randint(60, 150)))
    img = glow(img, 1330, 300, 470, (170, 24, 24), 0.60, 240)
    d = ImageDraw.Draw(img)
    d.ellipse([1330 - 160, 300 - 160, 1330 + 160, 300 + 160], fill=(168, 40, 34, 255))
    d.ellipse([1330 - 130, 300 - 160, 1330 + 160, 300 + 138], fill=(206, 66, 48, 255))
    for cx, cy, r in [(1275, 255, 28), (1370, 355, 36), (1340, 240, 15), (1255, 345, 20), (1395, 270, 12)]:
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(150, 34, 32, 255))
    return img


def make_front():
    rnd = random.Random(11)
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    pts = [(0, 720)]; x = 0
    while x < W:
        w = rnd.randint(70, 150); h = rnd.randint(250, 400)
        pts += [(x, 720 - h), (x + w // 2, 720 - h - rnd.randint(40, 130)), (x + w, 720 - h)]; x += w
    pts += [(W, 720)]
    img = poly(img, pts, (44, 26, 48))
    img = fog_blobs(img, 560, 720, (70, 44, 64), 80, 3, 260)
    x = -40; houses = []
    while x < W + 60:
        w = rnd.randint(150, 270); h = rnd.randint(300, 520); houses.append((x, w, h)); x += w - 14
    for (x, w, h) in houses:
        base_y = 770; top = base_y - h
        roof = [(x, top), (x + w // 2, top - rnd.randint(110, 230)), (x + w, top)]
        img = poly(img, [(x, base_y), (x, top)] + roof[1:] + [(x + w, base_y)], (16, 12, 26))
        d = ImageDraw.Draw(img)
        for wy in range(top + 40, base_y - 60, 78):
            for wx in range(x + 28, x + w - 40, 62):
                if rnd.random() < 0.20:
                    img = glow(img, wx + 14, wy + 22, 40, (230, 150, 50), 0.35, 24); d = ImageDraw.Draw(img)
                    d.rectangle([wx, wy, wx + 28, wy + 44], fill=(232, 168, 70, 255)); d.line([wx + 14, wy, wx + 14, wy + 44], fill=(20, 10, 10, 255), width=3)
                else:
                    d.rectangle([wx, wy, wx + 28, wy + 44], fill=(18, 15, 26, 255))
        if rnd.random() < 0.5:
            d.rectangle([x + w * 0.7, top - 70, x + w * 0.7 + 22, top + 10], fill=(7, 6, 12, 255))
    img = poly(img, [(0, 770), (W, 770), (W, H), (0, H)], (12, 10, 18))
    d = ImageDraw.Draw(img)
    for i in range(1, 15):
        d.line([(W / 2 + (i - 7.5) * 60, 770), (W / 2 + (i - 7.5) * 320, H)], fill=(26, 22, 34, 255), width=2)
    for k in range(1, 9):
        y = 770 + (k ** 1.7) * 6; d.line([(0, y), (W, y)], fill=(26, 22, 34, 255), width=2)
    img = poly(img, [(1230, 780), (1440, 780), (1540, 1080), (1100, 1080)], (110, 24, 24), 70, 18)
    for lx, s in [(330, 1.0), (1010, 0.75), (1560, 1.05)]:     # gas lamps with a visible post
        top = 790 - 420 * s
        d = ImageDraw.Draw(img)
        d.rectangle([lx - 7 * s, top, lx + 7 * s, 800], fill=(34, 30, 42, 255))
        d.rectangle([lx - 14 * s, 780, lx + 14 * s, 800], fill=(34, 30, 42, 255))
        d.polygon([(lx - 32 * s, top - 6), (lx, top - 42 * s), (lx + 32 * s, top - 6)], fill=(34, 30, 42, 255))
        img = glow(img, lx, top + 28 * s, 200 * s, (240, 170, 60), 0.60, 120 * s)
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([lx - 18 * s, top - 4, lx + 18 * s, top + 54 * s], 5, fill=(250, 206, 120, 255))
        img = poly(img, [(lx - 40 * s, 800), (lx + 40 * s, 800), (lx + 140 * s, H), (lx - 140 * s, H)], (230, 160, 60), 30, 20)
    # twisted trees: two big ones framing the scene, three smaller in the street
    img = gnarled_tree(img, 270, 1010, 780, 4, lean=0.04, thick=1.15)
    img = gnarled_tree(img, 1800, 1010, 740, 9, lean=-0.18, thick=1.1)
    img = gnarled_tree(img, 760, 815, 230, 21, lean=0.05, thick=0.6)
    img = gnarled_tree(img, 1230, 815, 200, 33, lean=-0.08, thick=0.55)
    return img


def make_bats():
    frames = []
    for pose in range(3):                 # wings up, level, down
        S = 6; w, h = 240, 130
        im = Image.new('RGBA', (w * S, h * S), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
        cx, cy = w / 2, h / 2
        lift = [-46, -4, 38][pose]
        for side in (-1, 1):
            tip = (cx + side * 108, cy + lift)
            mid = (cx + side * 62, cy + lift * 0.45 - 16)
            pts = [(cx + side * 8, cy - 4), (cx + side * 40, cy - 14 + lift * 0.2), mid, tip,
                   (cx + side * 86, cy + 12 + lift * 0.6), (cx + side * 70, cy + 4 + lift * 0.35),
                   (cx + side * 56, cy + 22 + lift * 0.4), (cx + side * 40, cy + 8 + lift * 0.15), (cx + side * 22, cy + 22), (cx + side * 8, cy + 12)]
            d.polygon([(px * S, py * S) for px, py in pts], fill=(5, 4, 8, 255))
        d.ellipse([(cx - 11) * S, (cy - 12) * S, (cx + 11) * S, (cy + 24) * S], fill=(5, 4, 8, 255))
        d.ellipse([(cx - 9) * S, (cy - 24) * S, (cx + 9) * S, (cy - 6) * S], fill=(5, 4, 8, 255))
        d.polygon([((cx - 9) * S, (cy - 20) * S), ((cx - 14) * S, (cy - 36) * S), ((cx - 3) * S, (cy - 22) * S)], fill=(5, 4, 8, 255))
        d.polygon([((cx + 9) * S, (cy - 20) * S), ((cx + 14) * S, (cy - 36) * S), ((cx + 3) * S, (cy - 22) * S)], fill=(5, 4, 8, 255))
        im = im.resize((w, h), Image.LANCZOS)
        frames.append(im)
    return frames


def half(im):
    return im.resize((im.size[0] // 2, im.size[1] // 2), Image.LANCZOS)


if __name__ == '__main__':
    sky = make_sky(); front = make_front()
    half(sky).convert('RGB').save(f'{OUT}/sky.png')
    # grain and the dark corners go on the scenery once; the moving layers sit between
    half(front).save(f'{OUT}/front.png')
    half(clouds(101, 280, 1920, (12, 9, 24), (110, 34, 44))).save if False else None
    c1 = clouds(101, 290, 1920, (7, 5, 14), (130, 40, 48)).resize((1920, 290), Image.LANCZOS)
    c2 = clouds(202, 220, 1920, (16, 11, 28), (110, 36, 48), 0.8)
    c1.save(f'{OUT}/clouds_near.png'); c2.save(f'{OUT}/clouds_far.png')
    fogstrip(5, 240, 1920, (126, 92, 112), 120).save(f'{OUT}/fog_near.png')
    fogstrip(8, 200, 1920, (86, 60, 86), 100).save(f'{OUT}/fog_far.png')
    for i, b in enumerate(make_bats()):
        b.save(f'{OUT}/bat{i}.png')
    print('ok', os.listdir(OUT))
