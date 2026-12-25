# -*- coding: utf-8 -*-
# 从 JBIconCore.c 真实提取圣诞五款数组，渲染成预览，核对坐标与设计稿一致。
import re, io
from PIL import Image, ImageDraw

ROOT = "/home/user/Doubao/chats/38458233331562498/JiboBatteryIcon"
src = io.open(ROOT + "/src/JBIconCore.c", encoding="utf-8").read()

SHAPES = [
    ("圣诞树", "JBTreeSteps"),
    ("圣诞帽", "JBHatSteps"),
    ("铃铛", "JBBellSteps"),
    ("礼物", "JBGiftSteps"),
    ("袜子", "JBSockSteps"),
]

def extract(name):
    m = re.search(r'static const JBPathStep %s\[\]\s*=\s*\{' % re.escape(name), src)
    if not m:
        raise SystemExit("missing array " + name)
    st = m.end(); d = 1; i = st
    while d:
        if src[i] == '{': d += 1
        elif src[i] == '}': d -= 1
        i += 1
    body = src[st:i]
    return [(mm.group(1), [float(x) for x in mm.group(2).split(',')])
            for mm in re.finditer(r"\{'([MLCZ])',\{([^}]*)\}\}", body)]

def cubic(p0, p1, p2, p3, n=16):
    out = []
    for i in range(1, n + 1):
        t = i / n; mt = 1 - t
        out.append((mt**3*p0[0]+3*mt*mt*t*p1[0]+3*mt*t*t*p2[0]+t**3*p3[0],
                    mt**3*p0[1]+3*mt*mt*t*p1[1]+3*mt*t*t*p2[1]+t**3*p3[1]))
    return out

def sample(steps):
    out = []
    cur = []; last = None; start = None
    for op, v in steps:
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

SLOT = (107, 122, 153); INK = (22, 22, 28); FILL = (236, 108, 150)

def render(polys, scale, level=0.6):
    W, H = int(36*scale), int(20*scale)
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0)); d = ImageDraw.Draw(img)
    for s in polys:
        d.polygon([(x*scale, y*scale) for x, y in s], fill=SLOT+(255,))
    mask = Image.new("L", (W, H), 0); md = ImageDraw.Draw(mask)
    for s in polys:
        md.polygon([(x*scale, y*scale) for x, y in s], fill=255)
    clip = Image.new("L", (W, H), 0); cd = ImageDraw.Draw(clip)
    cd.rectangle([0, 0, int(34*level*scale), H], fill=255)
    mask = Image.composite(mask, Image.new("L", (W, H), 0), clip)
    img = Image.composite(Image.new("RGBA", (W, H), FILL+(255,)), img, mask)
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

for i, (nm, arr) in enumerate(SHAPES):
    steps = extract(arr)
    polys = sample(steps)
    xs = [p[0] for s in polys for p in s]; ys = [p[1] for s in polys for p in s]
    print(f"{nm}: steps={len(steps)} bbox x {min(xs):.1f}-{max(xs):.1f} "
          f"y {min(ys):.1f}-{max(ys):.1f}")
    x = pad + i*(tilew+pad)
    out.paste(render(polys, big), (x, labelh), render(polys, big))
    od.text((x+6, 6), nm, font=fnt, fill=(30, 30, 36))

small = 2.2; sh = int(20*small); rowH = sh + 18
out2 = Image.new("RGB", (W, H+rowH+10), (245, 245, 247)); out2.paste(out, (0, 0))
for i, (nm, arr) in enumerate(SHAPES):
    polys = sample(extract(arr))
    x = pad + i*(tilew+pad)
    out2.paste(render(polys, small), (x, labelh+tileh+10), render(polys, small))

out2.save(ROOT + "/预览/圣诞五款_源码提取.png")
print("saved 预览/圣诞五款_源码提取.png", out2.size)
