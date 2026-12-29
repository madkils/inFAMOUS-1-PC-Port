# -*- coding: utf-8 -*-
"""Ícone próprio do port do inFamous 1 (desenho nosso, nada tirado do jogo): anel de energia metade azul (herói), metade vermelho
(infame), com um raio claro no meio, sobre fundo escuro."""
from PIL import Image, ImageDraw, ImageFilter, ImageChops
import os
H = os.path.dirname(os.path.abspath(__file__)); S = 1024
BOLT = [(590, 96), (300, 560), (478, 560), (392, 930), (736, 430), (540, 430), (664, 96)]
def draw(simple=False):
    bg = Image.new("RGB", (S, S)); px = ImageDraw.Draw(bg)
    for y in range(S): t = y / S; px.line([(0, y), (S, y)], fill=(int(30 - 18 * t), int(32 - 19 * t), int(40 - 22 * t)))
    split = Image.new("L", (S, S), 0); ImageDraw.Draw(split).polygon([(0, 0), (664, 0), (360, S), (0, S)], fill=255); split = split.filter(ImageFilter.GaussianBlur(3))
    col = Image.composite(Image.new("RGB", (S, S), (38, 176, 255)), Image.new("RGB", (S, S), (240, 44, 36)), split)
    ring = Image.new("L", (S, S), 0); w = 84 if simple else 56; ImageDraw.Draw(ring).ellipse([126, 126, S - 126, S - 126], outline=255, width=w)
    cut = Image.new("L", (S, S), 0); ImageDraw.Draw(cut).line(BOLT + [BOLT[0], BOLT[1]], fill=255, width=110 if simple else 84, joint="curve"); ImageDraw.Draw(cut).polygon(BOLT, fill=255)
    ring = ImageChops.subtract(ring, cut)
    if not simple:                                                     # sparks along the ring
        d = ImageDraw.Draw(ring)
        for p in ([(150, 380), (92, 330), (112, 300), (50, 236)], [(196, 760), (128, 800), (140, 838), (76, 880)], [(874, 640), (934, 690), (914, 722), (974, 790)], [(832, 262), (892, 214), (878, 180), (944, 130)]):
            d.line(p, fill=255, width=17, joint="curve")
    glow = ring.filter(ImageFilter.GaussianBlur(44)); im = bg
    im = Image.composite(col, im, glow.point(lambda v: min(255, int(v * 1.1)))); im = Image.composite(col, im, ring)
    b = Image.new("L", (S, S), 0); ImageDraw.Draw(b).polygon(BOLT, fill=255); g = b.filter(ImageFilter.GaussianBlur(30))
    im = Image.composite(Image.new("RGB", (S, S), (255, 214, 120)), im, g.point(lambda v: int(v * .55))); im = Image.composite(Image.new("RGB", (S, S), (255, 250, 232)), im, b)
    m = Image.new("L", (S, S), 0); ImageDraw.Draw(m).rounded_rectangle([20, 20, S - 20, S - 20], 210, fill=255); im = im.convert("RGBA"); im.putalpha(m); return im
a, s = draw(), draw(True); sizes = [256, 128, 64, 48, 32, 24, 16]
fr = [(a if n >= 64 else s).resize((n, n), Image.LANCZOS) for n in sizes]
fr[0].save(os.path.join(H, "infamous1.ico"), format="ICO", sizes=[(n, n) for n in sizes], append_images=fr[1:]); fr[0].save(os.path.join(H, "infamous1.png"))
sh = Image.new("RGB", (640, 280), (200, 200, 205)); x = 10
for f in fr: sh.paste(f, (x, 10), f); x += f.width + 10
import sys; sh.save(sys.argv[1])
