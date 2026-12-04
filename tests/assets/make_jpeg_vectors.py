#!/usr/bin/env python3
"""Writes the JPEG test vectors of JpegTests.cpp (see JpegVectors.inc)."""
import io, math, sys
from PIL import Image
def scene(w,h,mode):
    im = Image.new('RGB',(w,h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            r = int(255*x/(w-1)); g = int(255*y/(h-1)); b = int(128+100*math.sin(x*0.5+y*0.3))
            if (x//6 + y//5) % 2 == 0 and x > w//2: r, g, b = 240, 40, 60
            px[x,y]=(r,g,b)
    return im if mode=='RGB' else im.convert('L')
cases = [
  ('kColor420', scene(24,20,'RGB'), dict(quality=90, subsampling=2)),
  ('kColor422', scene(16,8,'RGB'), dict(quality=90, subsampling=1)),
  ('kColor444Restarts', scene(17,11,'RGB'), dict(quality=95, subsampling=0, restart_marker_blocks=2)),
  ('kGray', scene(13,9,'L'), dict(quality=95)),
]
out = []
def arr(name, data):
    s = ', '.join(f'0x{b:02x}' for b in data)
    return f'const std::vector<u8> {name} = {{{s}}};\n'
for name, im, opts in cases:
    buf = io.BytesIO(); im.save(buf, 'JPEG', **opts); data = buf.getvalue()
    dec = Image.open(io.BytesIO(data)).convert('RGB')
    out.append(f'// {im.size[0]} x {im.size[1]}, {opts}\n')
    out.append(arr(name, data))
    out.append(arr(name + 'Pixels', dec.tobytes()))
    if b'\xff\xdd' in data: out.append(f'// {name}: has a restart interval\n')
buf = io.BytesIO(); scene(16,16,'RGB').save(buf,'JPEG',quality=80,progressive=True)
out.append(arr('kProgressive', buf.getvalue()))
sys.stdout.write(''.join(out))
