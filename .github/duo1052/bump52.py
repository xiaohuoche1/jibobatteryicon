#!/usr/bin/env python3
"""1.0.51 -> 1.0.52 版本号升级（幂等）。只改版本串，不动逻辑。"""
import io, os, re, sys, plistlib

T = sys.argv[1] if len(sys.argv) > 1 else '.'
VER = '1.0.52'

ctl = os.path.join(T, 'control')
t = io.open(ctl, encoding='utf-8').read()
t2 = re.sub(r'^Version:\s*\S+$', 'Version: ' + VER, t, flags=re.M)
if t2 != t:
    io.open(ctl, 'w', encoding='utf-8').write(t2)
    print('control ->', VER)

bt = os.path.join(T, 'src/JBTweak.m')
s = io.open(bt, encoding='utf-8').read()
s = re.sub(r'季伯状态栏 1\.0\.\d+ 已注入 SpringBoard',
           '季伯状态栏 %s 已注入 SpringBoard' % VER, s)
s = re.sub(r'ver=1\.0\.\d+ ====', 'ver=%s ====' % VER, s)
io.open(bt, 'w', encoding='utf-8').write(s)

for rel in ('layout/Library/PreferenceBundles/JiboBatteryIcon.bundle/Root.plist',
            'layout/Library/PreferenceBundles/JiboBatteryIcon.bundle/Info.plist'):
    p = os.path.join(T, rel)
    if not os.path.exists(p):
        continue
    raw = open(p, 'rb').read()
    fmt = plistlib.FMT_BINARY if raw.startswith(b'bplist') else plistlib.FMT_XML
    d = plistlib.load(open(p, 'rb'))
    changed = False
    if isinstance(d.get('items'), list) and d['items']:
        lab = '季伯状态栏 ' + VER
        if d['items'][0].get('label') != lab:
            d['items'][0]['label'] = lab
            changed = True
    for k in ('CFBundleShortVersionString', 'CFBundleVersion'):
        if k in d and d[k] != VER:
            d[k] = VER
            changed = True
    if changed:
        plistlib.dump(d, open(p, 'wb'), fmt=fmt)
        print(rel, '->', VER)

print('version =', VER)