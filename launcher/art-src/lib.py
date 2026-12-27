import math, random
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 1920, 1080


def vgrad(top, bot, w=W, h=H):
    t = np.linspace(0, 1, h)[:, None, None]
    a = np.array(top, float)[None, None, :]
    b = np.array(bot, float)[None, None, :]
    img = (a * (1 - t) + b * t) * np.ones((h, w, 1))
    return Image.fromarray(img.astype(np.uint8), 'RGB').convert('RGBA')


def glow(base, x, y, r, color, strength=1.0, blur=None):
    layer = Image.new('RGBA', base.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    d.ellipse([x - r, y - r, x + r, y + r], fill=color + (int(255 * strength),))
    layer = layer.filter(ImageFilter.GaussianBlur(blur or r * 0.8))
    return Image.alpha_composite(base, layer)


def fog(base, y0, y1, color, alpha, seed, scale=300):
    rnd = random.Random(seed)
    layer = Image.new('RGBA', base.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    for _ in range(26):
        cx = rnd.randint(-200, base.size[0] + 200)
        cy = rnd.randint(y0, y1)
        rx = rnd.randint(scale, scale * 3)
        ry = rnd.randint(scale // 6, scale // 2)
        d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry], fill=color + (alpha,))
    layer = layer.filter(ImageFilter.GaussianBlur(scale // 3))
    return Image.alpha_composite(base, layer)


def poly(base, pts, color, alpha=255, blur=0):
    layer = Image.new('RGBA', base.size, (0, 0, 0, 0))
    ImageDraw.Draw(layer).polygon(pts, fill=color + (alpha,))
    if blur:
        layer = layer.filter(ImageFilter.GaussianBlur(blur))
    return Image.alpha_composite(base, layer)


def grain_vignette(img, grain=9, vig=0.62, tint=None):
    a = np.asarray(img.convert('RGB'), float)
    h, w, _ = a.shape
    yy, xx = np.mgrid[0:h, 0:w]
    d = np.sqrt(((xx - w / 2) / (w / 2)) ** 2 + ((yy - h / 2) / (h / 2)) ** 2)
    v = 1 - vig * np.clip(d - 0.35, 0, 1) ** 1.6
    a *= v[..., None]
    rng = np.random.default_rng(7)
    a += rng.normal(0, grain, (h, w, 1))
    if tint:
        a = a * (1 - 0.12) + np.array(tint, float) * 0.12
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), 'RGB')


def bat(base, x, y, s, color=(6, 6, 10)):
    pts = [(x, y), (x - 30 * s, y - 14 * s), (x - 62 * s, y - 4 * s), (x - 48 * s, y + 8 * s), (x - 32 * s, y + 2 * s),
           (x - 14 * s, y + 12 * s), (x, y + 6 * s), (x + 14 * s, y + 12 * s), (x + 32 * s, y + 2 * s), (x + 48 * s, y + 8 * s),
           (x + 62 * s, y - 4 * s), (x + 30 * s, y - 14 * s)]
    return poly(base, pts, color)


def eyes(base, x, y, gap, color=(255, 190, 70), r=7):
    for dx in (-gap, gap):
        base = glow(base, x + dx, y, r * 3, color, 0.55)
        d = ImageDraw.Draw(base)
        d.ellipse([x + dx - r, y - r // 2, x + dx + r, y + r // 2], fill=color + (255,))
    return base


def ui_overlay(img, accent=(150, 30, 30)):
    img = img.convert('RGBA')
    d = ImageDraw.Draw(img, 'RGBA')
    f = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf', 34)
    s = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', 26)
    d.rectangle([0, 0, W, 56], fill=(0, 0, 0, 150))
    d.text((24, 12), 'NC2 launcher', font=s, fill=(216, 205, 176, 255))
    d.rounded_rectangle([60, 930, 1520, 1030], 10, fill=(0, 0, 0, 160))
    d.text((90, 962), 'Game folder', font=s, fill=(216, 205, 176, 255))
    d.rounded_rectangle([290, 950, 1130, 1010], 8, outline=(216, 205, 176, 200), width=2)
    d.text((310, 962), r'D:\Games\NC2\disc', font=s, fill=(168, 158, 134, 255))
    d.rounded_rectangle([1150, 950, 1330, 1010], 8, outline=(216, 205, 176, 200), width=2)
    d.text((1190, 962), 'Browse', font=s, fill=(216, 205, 176, 255))
    d.rounded_rectangle([1360, 950, 1500, 1010], 8, fill=accent + (255,))
    d.text((1403, 958), 'Play', font=f, fill=(241, 230, 207, 255))
    return img
