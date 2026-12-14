"""Writes the flyover frames (o_fN.ppm from fve --snap-every) as raw RGB to
stdout: frames 216..1099, then 1100..1115 blended into 200..215, so the last
frame leads straight back into the first (see make_loading_video.sh)."""
import sys, numpy as np
d=sys.argv[1]
def rd(f):
    with open(f"{d}/o_f{f}.ppm",'rb') as fh:
        data=fh.read()
    # P6\nW H\n255\n
    parts=data.split(b'\n',3)
    w,h=map(int,parts[1].split())
    return np.frombuffer(parts[3],np.uint8).reshape(h,w,3)
out=sys.stdout.buffer
for f in range(216,1100):
    out.write(rd(f).tobytes())
for i in range(16):
    a=rd(1100+i).astype(np.float32); b=rd(200+i).astype(np.float32)
    t=(i+1)/16
    out.write(((1-t)*a+t*b+0.5).astype(np.uint8).tobytes())
