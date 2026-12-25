# -*- coding: utf-8 -*-
# 圣诞五款电池图标设计预览：先在 PIL 里调坐标，定稿后再移植成 JBIconCore.c 数组。
import io
from PIL import Image, ImageDraw

# 画布 34 x 20，原点左上，y 向下。op: M/L/C/Z；C 为 6 个控制点/终点坐标。
SHAPES = [
    ("圣诞树", [
        [('M', (17.0, 4.2)), ('L', (12.4, 9.4)), ('L', (14.8, 9.4)), ('L', (10.6, 13.0)),
         ('L', (14.2, 13.0)), ('L', (8.8, 16.6)), ('L', (14.6, 16.6)), ('L', (14.6, 19.2)),
         ('L', (19.4, 19.2)), ('L', (19.4, 16.6)), ('L', (25.2, 16.6)), ('L', (19.8, 13.0)),
         ('L', (23.4, 13.0)), ('L', (19.2, 9.4)), ('L', (21.6, 9.4)), ('Z', (0,))],
        [('M', (17.0, 0.9)), ('L', (17.7, 2.6)), ('L', (17.0, 4.3)), ('L', (16.3, 2.6)), ('Z', (0,))],
    ]),
    ("圣诞帽", [
        [('M', (5.5, 13.8)), ('L', (8.8, 5.2)),
         ('C', (11.5, 3.4, 15.5, 3.6, 18.6, 5.6)),
         ('C', (21.4, 7.4, 23.2, 8.8, 25.0, 9.6)),
         ('L', (23.2, 12.6)), ('L', (18.5, 13.8)), ('Z', (0,))],
        [('M', (4.0, 14.6)), ('C', (4.0, 13.8, 4.8, 13.4, 5.6, 13.4)),
         ('L', (17.2, 13.4)), ('C', (18.0, 13.4, 18.5, 14.0, 18.5, 14.8)),
         ('L', (18.5, 16.8)), ('C', (18.5, 17.6, 17.8, 18.0, 17.0, 18.0)),
         ('L', (5.6, 18.0)), ('C', (4.6, 18.0, 4.0, 17.4, 4.0, 16.6)), ('Z', (0,))],
        [('M', (24.3, 10.0)), ('C', (24.3, 9.0, 25.1, 8.2, 26.2, 8.2)),
         ('C', (27.3, 8.2, 28.1, 9.0, 28.1, 10.0)),
         ('C', (28.1, 11.0, 27.3, 11.8, 26.2, 11.8)),
         ('C', (25.1, 11.8, 24.3, 11.0, 24.3, 10.0)), ('Z', (0,))],
    ]),
    ("铃铛", [
        [('M', (8.0, 13.6)), ('C', (8.0, 7.2, 11.6, 4.2, 17.0, 4.2)),
         ('C', (22.4, 4.2, 26.0, 7.2, 26.0, 13.6)), ('L', (23.6, 13.6)),
         ('C', (23.0, 15.4, 11.0, 15.4, 10.4, 13.6)), ('Z', (0,))],
        [('M', (15.3, 16.8)), ('C', (15.3, 15.9, 16.1, 15.1, 17.0, 15.1)),
         ('C', (17.9, 15.1, 18.7, 15.9, 18.7, 16.8)),
         ('C', (18.7, 17.7, 17.9, 18.5, 17.0, 18.5)),
         ('C', (16.1, 18.5, 15.3, 17.7, 15.3, 16.8)), ('Z', (0,))],
        [('M', (15.5, 2.6)), ('C', (15.5, 1.7, 16.2, 1.1, 17.0, 1.1)),
         ('C', (17.8, 1.1, 18.5, 1.7, 18.5, 2.6)),
         ('C', (18.5, 3.5, 17.8, 4.1, 17.0, 4.1)),
         ('C', (16.2, 4.1, 15.5, 3.5, 15.5, 2.6)), ('Z', (0,))],
    ]),
    ("礼物", [
        [('M', (4.6, 7.2)), ('L', (29.4, 7.2)), ('L', (29.4, 10.6)), ('L', (4.6, 10.6)), ('Z', (0,))],
        [('M', (6.2, 10.6)), ('L', (27.8, 10.6)), ('L', (27.8, 18.0)), ('L', (6.2, 18.0)), ('Z', (0,))],
        [('M', (15.4, 7.2)), ('L', (18.6, 7.2)), ('L', (18.6, 18.0)), ('L', (15.4, 18.0)), ('Z', (0,))],
        [('M', (11.7, 6.0)), ('C', (11.7, 5.0, 12.5, 4.3, 13.4, 4.3)),
         ('C', (14.3, 4.3, 15.1, 5.0, 15.1, 6.0)),
         ('C', (15.1, 7.0, 14.3, 7.7, 13.4, 7.7)),
         ('C', (12.5, 7.7, 11.7, 7.0, 11.7, 6.0)), ('Z', (0,))],
        [('M', (18.9, 6.0)), ('C', (18.9, 5.0, 19.7, 4.3, 20.6, 4.3)),
         ('C', (21.5, 4.3, 22.3, 5.0, 22.3, 6.0)),
         ('C', (22.3, 7.0, 21.5, 7.7, 20.6, 7.7)),
         ('C', (19.7, 7.7, 18.9, 7.0, 18.9, 6.0)), ('Z', (0,))],
        [('M', (15.9, 6.2)), ('C', (15.9, 5.5, 16.4, 5.0, 17.0, 5.0)),
         ('C', (17.6, 5.0, 18.1, 5.5, 18.1, 6.2)),
         ('C', (18.1, 6.9, 17.6, 7.4, 17.0, 7.4)),
         ('C', (16.4, 7.4, 15.9, 6.9, 15.9, 6.2)), ('Z', (0,))],
    ]),
    ("袜子", [
        [('M', (6.4, 2.2)), ('L', (16.6, 2.2)), ('L', (16.6, 5.4)), ('L', (6.4, 5.4)), ('Z', (0,))],
        [('M', (8.4, 5.4)), ('L', (14.6, 5.4)), ('L', (14.6, 11.8)),
         ('C', (14.6, 13.8, 21.6, 13.6, 24.6, 15.4)),
         ('C', (27.0, 16.8, 26.4, 18.6, 23.8, 18.6)), ('L', (8.6, 18.6)), ('Z', (0,))],
    ]),
]

def cubic(p0, p1, p2, p3, n=16):
    out = []
    for i in range(1, n + 1):
        t = i / n; mt = 1 - t
        out.append((mt**3*p0[0]+3*mt*mt*t*p1[0]+3*mt*t*t*p2[0]+t**3*p3[0],
                    mt**3*p0[1]+3*mt*mt*t*p1[1]+3*mt*t*t*p2[1]+t**3*p3[1]))
    return out

def sample(subs):
    out = []
    for sub in subs:
        cur = []; last = None; start = None
        for op, v in sub:
            if op == 'M':
                if cur: out.append(cur)
                cur = [(v[0], v[1])]; last = (v[0], v[1]); start = last
            elif op == 'L':
                cur.append((v[0], v[1])); last = (v[0], v[1])
            elif op == 'C':
                p0 = last; p1 = (v[0], v[1]); p2 = (v[2], v[3]); p3 = (v[4], v[5])
                cur += cubic(p0, p1, p2, p3); last = p3
            elif op == 'Z':
                if start: cur.append(start)
                if cur: out.append(cur); cur = []
        if cur: out.append(cur)
    return out

def bounds(subs):
    xs = [p[0] for s in subs for p in s]; ys = [p[1] for s in subs for p in s]
    return min(xs), min(ys), max(xs), max(ys)

GREEN = (0.180, 0.810, 0.340)
SLOT = (107, 122, 153)
INK = (22, 22, 28)

def render(subs, scale, level=0.6, fill=(236, 108, 150)):
    W, H = int(36*scale), int(20*scale)
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0)); d = ImageDraw.Draw(img)
    polys = sample(subs)
    for s in polys:
        d.polygon([(x*scale, y*scale) for x, y in s], fill=SLOT+(255,))
    mask = Image.new("L", (W, H), 0); md = ImageDraw.Draw(mask)
    for s in polys:
        md.polygon([(x*scale, y*scale) for x, y in s], fill=255)
    clip = Image.new("L", (W, H), 0); cd = ImageDraw.Draw(clip)
    cd.rectangle([0, 0, int(34*level*scale), H], fill=255)
    mask = Image.composite(mask, Image.new("L", (W, H), 0), clip)
    img = Image.composite(Image.new("RGBA", (W, H), fill+(255,)), img, mask)
    d = ImageDraw.Draw(img)
    for s in polys:
        d.line([(x*scale, y*scale) for x, y in s], fill=INK+(255,),
               width=max(2, int(0.55*scale)), joint="curve")
    return img

big = 30; pad = 24; labelh = 34
tilew, tileh = int(36*big), int(20*big)
W = 5*tilew + 6*pad; H = tileh + labelh + pad
out = Image.new("RGB", (W, H), (245, 245, 247)); od = ImageDraw.Draw(out)
from PIL import ImageFont
try:
    fnt = ImageFont.truetype("/usr/share/fonts/opentype/noto/NotoSansCJK-Black.ttc", 26)
except Exception:
    fnt = ImageFont.load_default()

for i, (nm, subs) in enumerate(SHAPES):
    x = pad + i*(tilew+pad)
    bb = bounds(sample(subs))
    print(f"{nm}: bbox x {bb[0]:.1f}-{bb[2]:.1f} y {bb[1]:.1f}-{bb[3]:.1f}  "
          f"w {bb[2]-bb[0]:.1f} h {bb[3]-bb[1]:.1f}")
    t = render(subs, big)
    out.paste(t, (x, labelh), t)
    od.text((x+6, 6), nm, font=fnt, fill=(30, 30, 36))

small = 2.2; sw, sh = int(36*small), int(20*small)
rowH = sh + 18
out2 = Image.new("RGB", (W, H+rowH+10), (245, 245, 247)); out2.paste(out, (0, 0))
d2 = ImageDraw.Draw(out2)
for i, (nm, subs) in enumerate(SHAPES):
    x = pad + i*(tilew+pad)
    t = render(subs, small)
    out2.paste(t, (x, labelh+tileh+10), t)

out2.save("/home/user/Doubao/chats/38458233331562498/预览/圣诞五款_预览.png")
print("saved 预览/圣诞五款_预览.png", out2.size)
