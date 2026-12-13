#!/usr/bin/env python3
"""Writes the test voxel models as MagicaVoxel .vox files (into build/test-models).

The engine ships them converted to its own format, assets/models/*.fvm
(the repository keeps .vox files in Git LFS). To change one: run this,
edit the .vox in MagicaVoxel if you like, then convert it:

    fve --model-check build/test-models/hound.vox --model-save assets/models/hound.fvm


Each model is a set of named parts (one MagicaVoxel shape per part), built
here in engine axes (x right, y up, the model facing +z), one voxel = 6.7 cm.
The engine finds bones from the part names and from which parts touch (see
src/voxel_model.h). Open the files in MagicaVoxel to edit them."""
import os
import struct
import random

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "test-models")


class Model:
    def __init__(self, palette):
        self.palette = palette          # list of (r, g, b, emissive 0..1)
        self.parts = {}                 # name -> {(x, y, z): colour index}
        self.order = []
        self.rng = random.Random(7)

    def box(self, part, x0, y0, z0, x1, y1, z1, colour):
        if part not in self.parts:
            self.parts[part] = {}
            self.order.append(part)
        for x in range(x0, x1 + 1):
            for y in range(y0, y1 + 1):
                for z in range(z0, z1 + 1):
                    c = colour(x, y, z) if callable(colour) else colour
                    if c:
                        self.parts[part][(x, y, z)] = c

    def remove(self, part, cells):
        for c in cells:
            self.parts[part].pop(c, None)


def chunk(cid, content, children=b""):
    return cid + struct.pack("<ii", len(content), len(children)) + content + children


def vstr(s):
    b = s.encode()
    return struct.pack("<i", len(b)) + b


def vdict(d):
    out = struct.pack("<i", len(d))
    for k, v in d.items():
        out += vstr(k) + vstr(v)
    return out


def write_vox(path, model):
    body = b""
    shapes = []
    for name in model.order:
        cells = model.parts[name]
        # Engine (x, y, z) -> MagicaVoxel (x, -z - 1, y): z up, front towards -y.
        vox = {(x, -z - 1, y): c for (x, y, z), c in cells.items()}
        lo = [min(p[k] for p in vox) for k in range(3)]
        hi = [max(p[k] for p in vox) for k in range(3)]
        size = [hi[k] - lo[k] + 1 for k in range(3)]
        xyzi = struct.pack("<i", len(vox))
        for (x, y, z), c in sorted(vox.items()):
            xyzi += bytes((x - lo[0], y - lo[1], z - lo[2], c))
        body += chunk(b"SIZE", struct.pack("<iii", *size)) + chunk(b"XYZI", xyzi)
        t = [lo[k] + size[k] // 2 for k in range(3)]
        shapes.append((name, t))
    # Scene: root transform 0 -> group 1 -> (transform, shape) per part.
    n = len(shapes)
    body += chunk(b"nTRN", struct.pack("<i", 0) + vdict({}) + struct.pack("<iiii", 1, -1, -1, 1) + vdict({}))
    children = [2 + 2 * i for i in range(n)]
    body += chunk(b"nGRP", struct.pack("<i", 1) + vdict({}) + struct.pack("<i", n) + b"".join(struct.pack("<i", c) for c in children))
    for i, (name, t) in enumerate(shapes):
        tid, sid = 2 + 2 * i, 3 + 2 * i
        body += chunk(b"nTRN", struct.pack("<i", tid) + vdict({"_name": name}) + struct.pack("<iiii", sid, -1, 0, 1) +
                      vdict({"_t": "%d %d %d" % tuple(t)}))
        body += chunk(b"nSHP", struct.pack("<i", sid) + vdict({}) + struct.pack("<i", 1) + struct.pack("<i", i) + vdict({}))
    rgba = b""
    for i in range(256):
        r, g, b, _ = model.palette[i] if i < len(model.palette) else (0, 0, 0, 0)
        rgba += bytes((r, g, b, 255))
    body += chunk(b"RGBA", rgba)
    for i, (_, _, _, e) in enumerate(model.palette):
        if e > 0:
            body += chunk(b"MATL", struct.pack("<i", i + 1) + vdict({"_type": "_emit", "_emit": "%.2f" % e}))
    data = b"VOX " + struct.pack("<i", 150) + chunk(b"MAIN", b"", body)
    with open(path, "wb") as f:
        f.write(data)
    count = sum(len(p) for p in model.parts.values())
    print("wrote %s: %d parts, %d voxels" % (os.path.relpath(path), n, count))


def vary(rng, a, b):
    return lambda x, y, z: a if rng.random() < 0.75 else b


def miner():
    # Palette (index = position + 1).
    pal = [(43, 45, 49, 0), (58, 61, 66, 0), (91, 96, 104, 0), (154, 161, 168, 0), (200, 100, 30, 0),
           (176, 84, 22, 0), (217, 162, 27, 0), (184, 134, 18, 0), (22, 34, 43, 0), (255, 233, 168, 1.0),
           (92, 225, 255, 0.8), (160, 116, 90, 0)]
    DARK, STRAP, GREY, PLATE, SUIT, SUIT2, HELM, BRIM, VISOR, LAMP, LIGHT, SKIN = range(1, 13)
    m = Model(pal)
    r = m.rng
    suit = vary(r, SUIT, SUIT2)
    # Legs (boots, suit, knee pads); the character's left is -x.
    for name, x0 in (("leg.L", -4), ("leg.R", 1)):
        m.box(name, x0, 0, -2, x0 + 2, 2, 2, DARK)
        m.box(name, x0, 3, -1, x0 + 2, 11, 1, suit)
        m.box(name, x0, 6, 1, x0 + 2, 7, 2, GREY)
    m.box("pelvis", -4, 12, -2, 3, 13, 1, STRAP)
    m.box("torso", -4, 14, -2, 3, 21, 2, suit)
    m.box("torso", -3, 15, 3, 2, 20, 3, PLATE)
    m.box("torso", -1, 17, 4, 0, 18, 4, LIGHT)
    m.box("tank@torso", -3, 13, -5, 2, 21, -3, GREY)
    m.box("tank@torso", -2, 15, -6, 1, 20, -6, STRAP)
    for name, x0 in (("arm.L", -7), ("arm.R", 4)):
        m.box(name, x0, 15, -1, x0 + 2, 21, 1, suit)
        m.box(name, x0, 12, -1, x0 + 2, 14, 1, DARK)
    m.box("head", -2, 22, -1, 1, 22, 1, SKIN)
    m.box("head", -3, 23, -3, 2, 28, 3, vary(r, HELM, BRIM))
    m.box("head", -2, 24, 4, 1, 26, 4, VISOR)
    m.box("head", -4, 27, -3, 3, 27, 4, BRIM)
    m.box("head", -1, 27, 5, 0, 28, 5, LAMP)
    return m


def hound():
    pal = [(95, 101, 110, 0), (74, 79, 87, 0), (54, 58, 65, 0), (40, 42, 47, 0), (255, 90, 60, 1.0),
           (150, 140, 128, 0)]
    FUR, FUR2, DARK, DEEP, EYE, TOOTH = range(1, 7)
    m = Model(pal)
    r = m.rng
    fur = vary(r, FUR, FUR2)
    m.box("body", -3, 7, -7, 3, 12, 8, fur)
    m.box("body", -2, 12, -5, 2, 13, 6, DARK)  # ridge of the back
    m.box("neck", -2, 10, 9, 2, 13, 11, fur)
    m.box("head", -3, 11, 12, 3, 16, 17, fur)
    m.box("head", -2, 11, 18, 2, 13, 21, DARK)  # snout
    m.box("head", -2, 10, 19, 2, 10, 20, TOOTH)
    m.box("head", -3, 15, 16, -3, 15, 16, EYE)
    m.box("head", 3, 15, 16, 3, 15, 16, EYE)
    m.box("head", -3, 17, 12, -2, 18, 13, DARK)  # ears
    m.box("head", 2, 17, 12, 3, 18, 13, DARK)
    for name, x0, z0 in (("leg.front.L", -3, 5), ("leg.front.R", 2, 5), ("leg.back.L", -3, -6), ("leg.back.R", 2, -6)):
        m.box(name, x0, 0, z0, x0 + 1, 6, z0 + 1, DARK)
        m.box(name, x0, 0, z0 + 2, x0 + 1, 0, z0 + 2, DEEP)  # paw
    m.box("tail", 0, 11, -12, 0, 12, -8, DARK)
    return m


def fungus():
    pal = [(140, 138, 122, 0), (59, 111, 120, 0), (39, 212, 200, 0.7), (110, 106, 92, 0)]
    STALK, CAP, GLOW, STALK2 = range(1, 5)
    m = Model(pal)
    r = m.rng
    m.box("stalk", -1, 0, -1, 1, 11, 1, vary(r, STALK, STALK2))
    def cap(x, y, z):
        d = x * x + z * z
        top = 12 + (2 if d < 12 else 1 if d < 26 else 0)
        if d > 40 or y > top:
            return 0
        return GLOW if d > 28 else CAP
    m.box("cap@stalk", -6, 12, -6, 6, 14, 6, cap)
    m.box("small", 4, 0, 3, 4, 5, 3, STALK)
    m.box("small", 3, 6, 2, 5, 6, 4, GLOW)
    return m


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    write_vox(os.path.join(OUT, "miner.vox"), miner())
    write_vox(os.path.join(OUT, "hound.vox"), hound())
    write_vox(os.path.join(OUT, "fungus.vox"), fungus())
