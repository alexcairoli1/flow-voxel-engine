"""First map concept: the jungle sinkhole (tiankeng) and the layers under it. Blender 4.5+ / Cycles.

One shot per Blender process:
  blender -b -P sinkhole.py -- --shot garden --out <dir> --samples 256 --res 1920 1080 [--vox 0.25] [--cpu]
Shots: rim, garden, section, drowned, dry, lava
World coords in metres: x east, y north, z up, z=0 is the jungle surface, map column 96 x 96 m, 260 m deep.
"""
import bpy, math, sys, os, time, argparse
import numpy as np
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
ap = argparse.ArgumentParser()
ap.add_argument("--shot", default="garden")
ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "renders", "first_map"))
ap.add_argument("--samples", type=int, default=128)
ap.add_argument("--res", type=int, nargs=2, default=[1280, 720])
ap.add_argument("--vox", type=float, default=0.0, help="override voxel size (m)")
ap.add_argument("--cpu", action="store_true")
ap.add_argument("--save", default="")
ap.add_argument("--norender", action="store_true")
ap.add_argument("--dump", default="")
args = ap.parse_args(argv)
os.makedirs(args.out, exist_ok=True)
T0 = time.time()
def log(*a):
    print(f"[{time.time()-T0:6.1f}s]", *a, flush=True)

# ------------------------------------------------------------------ noise (world-space, deterministic)
def _hash(ix, iy, iz, seed):
    h = (ix * 73856093) ^ (iy * 19349663) ^ (iz * 83492791) ^ (seed * 2654435761 & 0x7fffffff)
    h = h & 0xffffffff
    h = ((h ^ (h >> 13)) * 1274126177) & 0xffffffff
    h = h ^ (h >> 16)
    return (h & 0xffff).astype(np.float32) / 32767.5 - 1.0

def _sm(f):
    return f * f * (3 - 2 * f)

def vn3(x, y, z, f, seed):
    """value noise at (x, y, z) world metres, feature size 1/f. Inputs broadcastable."""
    x = np.asarray(x, np.float32) * f; y = np.asarray(y, np.float32) * f; z = np.asarray(z, np.float32) * f
    ix = np.floor(x).astype(np.int64); iy = np.floor(y).astype(np.int64); iz = np.floor(z).astype(np.int64)
    fx = _sm(x - ix); fy = _sm(y - iy); fz = _sm(z - iz)
    def g(a, b, c): return _hash(ix + a, iy + b, iz + c, seed)
    x00 = g(0,0,0) + (g(1,0,0) - g(0,0,0)) * fx
    x10 = g(0,1,0) + (g(1,1,0) - g(0,1,0)) * fx
    x01 = g(0,0,1) + (g(1,0,1) - g(0,0,1)) * fx
    x11 = g(0,1,1) + (g(1,1,1) - g(0,1,1)) * fx
    y0 = x00 + (x10 - x00) * fy
    y1 = x01 + (x11 - x01) * fy
    return y0 + (y1 - y0) * fz

def vn2(x, y, f, seed):
    x = np.asarray(x, np.float32) * f; y = np.asarray(y, np.float32) * f
    ix = np.floor(x).astype(np.int64); iy = np.floor(y).astype(np.int64)
    fx = _sm(x - ix); fy = _sm(y - iy)
    z = np.zeros_like(ix)
    def g(a, b): return _hash(ix + a, iy + b, z, seed)
    a = g(0, 0) + (g(1, 0) - g(0, 0)) * fx
    b = g(0, 1) + (g(1, 1) - g(0, 1)) * fx
    return a + (b - a) * fy

def fbm2(x, y, f, seed, oct=4):
    s = 0; a = 1; t = 0
    for o in range(oct):
        s = s + a * vn2(x, y, f * 2 ** o, seed + 17 * o); t += a; a *= 0.5
    return s / t

def fbm3(x, y, z, f, seed, oct=3):
    s = 0; a = 1; t = 0
    for o in range(oct):
        s = s + a * vn3(x, y, z, f * 2 ** o, seed + 31 * o); t += a; a *= 0.5
    return s / t

def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)

# ------------------------------------------------------------------ the map
AIR, LIME, GRAN, WATER, LAVA, CRUST, VEIN, LEAF, TRUNK, FOAM, SOIL, MOSSY = range(12)
OUT = 255
LIMIT = 48.0          # half-width of the playable column
SURF = 0.0
FLOOR = -64.0         # garden floor
WT = -82.0            # water table of the drowned galleries
DROWN_BOT = -130.0
LAVA_TOP = -250.0
LIP = (0.0, 29.0)     # waterfall lip (x, y) on the north rim
POOL = (0.0, 27.0)    # plunge pool centre
SWALLET = (39.0, -12.0)

def hole_r(z):
    t = np.clip(-z / -FLOOR, 0, 1.2)
    return 30.5 - 1.5 * smoothstep(0.0, 0.3, t) + 13.0 * smoothstep(0.35, 1.0, t) ** 1.4

# stream polyline across the garden: pool -> meander -> swallet
STREAM = np.array([(0, 27), (-6, 18), (-4, 8), (6, 2), (12, -6), (22, -8), (31, -11), (SWALLET[0], SWALLET[1])], np.float32)
RIMSTREAM = np.array([(-4, 80), (2, 62), (-3, 48), (1, 38), (LIP[0], LIP[1] + 1.5)], np.float32)

def seg_dist(X, Y, poly):
    d = np.full(np.broadcast(X, Y).shape, 1e9, np.float32)
    for (ax, ay), (bx, by) in zip(poly[:-1], poly[1:]):
        vx, vy = bx - ax, by - ay
        t = np.clip(((X - ax) * vx + (Y - ay) * vy) / (vx * vx + vy * vy), 0, 1)
        d = np.minimum(d, np.hypot(X - ax - t * vx, Y - ay - t * vy))
    return d

def capsule_chain(X, Y, Z, pts, r):
    d = np.full(np.broadcast(X, Y, Z).shape, 1e9, np.float32)
    for a, b in zip(pts[:-1], pts[1:]):
        a = np.array(a, np.float32); b = np.array(b, np.float32); v = b - a
        t = np.clip(((X - a[0]) * v[0] + (Y - a[1]) * v[1] + (Z - a[2]) * v[2]) / float(v @ v), 0, 1)
        d = np.minimum(d, np.sqrt((X - a[0] - t * v[0]) ** 2 + (Y - a[1] - t * v[1]) ** 2 + (Z - a[2] - t * v[2]) ** 2))
    return d < r

def ellip(X, Y, Z, c, rad):
    return ((X - c[0]) / rad[0]) ** 2 + ((Y - c[1]) / rad[1]) ** 2 + ((Z - c[2]) / rad[2]) ** 2

# set pieces (also used to aim cameras)
DROWN_C = (-14.0, -16.0, -80.0)   # cenote gallery: water at WT, a crack up to the garden
DRY_C = (-8.0, 12.0, -154.0)      # dry hall floor centre
LAVA_C = (0.0, 0.0, -246.0)
SWALLET_PATH = [(SWALLET[0] - 3, SWALLET[1], FLOOR + 1.0), (44.0, -16.0, -70.0), (40.0, -24.0, -77.0), (20.0, -22.0, -80.0), (DROWN_C[0] + 8, DROWN_C[1], -80.0)]
PITCHES = [((-20.0, -10.0), -86.0, -152.0, 2.6), ((-8.0, 26.0), -156.0, -200.0, 2.4), ((18.0, 20.0), -128.0, -170.0, 2.2),
           ((10.0, -24.0), -170.0, -238.0, 3.0), ((-22.0, 14.0), -196.0, -240.0, 2.4)]
LEVELS = [FLOOR - 14 - 12 * k for k in range(15)]   # -78 ... -246 (cave levels, 12 m storeys)

def classify(X, Y, Z, sec=False):
    """X (nx,1,1) Y (1,ny,1) Z (1,1,nz) world metres -> int8 material array."""
    shp = np.broadcast(X, Y, Z).shape
    X2, Y2 = X[:, :, 0:1], Y[:, :, 0:1]
    surf = SURF + 1.2 * fbm2(X2, Y2, 1 / 30, 5) + 0.4 * vn2(X2, Y2, 1 / 6, 6)
    rs = seg_dist(X2, Y2, RIMSTREAM)
    surf = np.where(rs < 3.0, surf - 1.4 * (1 - (rs / 3.0) ** 2), surf)
    v = np.zeros(shp, np.int8)
    v[...] = LIME
    air = Z > surf
    # --- sinkhole
    rr = np.hypot(X, Y / 1.08)
    wall_n = 0.07 * vn3(X, Y, Z * 0.35, 1 / 14, 11) + 0.012 * vn3(X, Y, Z * 0.3, 1 / 3.0, 12)
    rr = rr * (1 + wall_n)
    gfloor = FLOOR + 0.8 * fbm2(X2, Y2, 1 / 12, 21)
    u = np.hypot(X2, Y2 / 1.08) / hole_r(FLOOR)
    gfloor = gfloor + 9.0 * smoothstep(0.72, 1.05, u) ** 2 + 1.5 * vn2(X2, Y2, 1 / 5, 22) * smoothstep(0.7, 1.0, u)
    pd = np.hypot(X2 - POOL[0], Y2 - POOL[1])
    gfloor = np.where(pd < 7, np.minimum(gfloor, FLOOR - 1.6 + 1.6 * (pd / 7) ** 2), gfloor)
    sd = seg_dist(X2, Y2, STREAM)
    gfloor = np.where(sd < 2.2, np.minimum(gfloor, FLOOR - 0.9 + 0.5 * (sd / 2.2) ** 2), gfloor)
    hole = (rr < hole_r(Z)) & (Z > gfloor)
    air |= hole
    # swallet tunnel from the garden into the drowned gallery
    air |= capsule_chain(X, Y, Z, SWALLET_PATH, 2.6 + 0.6 * vn3(X, Y, Z, 1 / 4, 31))
    # --- cave levels (noise tubes), halls in the dry series
    for k, zl in enumerate(LEVELS):
        if Z.min() > zl + 14 or Z.max() < zl - 2:
            continue
        c = fbm2(X2 + 300 * k, Y2, 1 / 38, 100 + k, 3)
        w = 0.10
        dch = np.abs(c) / w
        if -190 < zl < -128:      # dry series: halls
            hn = fbm2(X2, Y2 + 500 * k, 1 / 26, 200 + k, 3)
            hall = hn > 0.18
            hh = 3.0 + np.clip((hn - 0.18) * 30, 0, 6.0)
            air |= hall & (Z > zl) & (Z < zl + hh + 0.6 * vn2(X2, Y2, 1 / 3, 300 + k))
        prof = ((Z - (zl + 2.2)) / 2.4) ** 2 + dch ** 2
        air |= prof < 1.0
    # pitches between levels
    for (px, py), za, zb, pr in PITCHES:
        rp = np.hypot(X - px, Y - py) + 0.6 * vn3(X, Y, Z, 1 / 3, 41)
        air |= (rp < pr) & (Z < za) & (Z > zb)
    # cenote gallery (drowned set piece) + daylight crack to the garden floor
    dn = 0.12 * vn3(X, Y, Z, 1 / 6, 51)
    air |= ellip(X, Y, Z, DROWN_C, (20, 13, 7)) < 1 + dn
    crack = (np.abs((X - DROWN_C[0] - 3) * 0.8 + (Y - DROWN_C[1]) * 0.6 + 1.0 * vn3(X, Y, Z, 1 / 5, 52)) < 0.7) & \
            (np.abs((X - DROWN_C[0] - 3) * -0.6 + (Y - DROWN_C[1]) * 0.8) < 3.5) & (Z > DROWN_C[2]) & (Z < FLOOR + 2)
    air |= crack
    # dry hall set piece: flat floor and roof, rubble
    dh = np.hypot((X - DRY_C[0]) / 26, (Y - DRY_C[1]) / 18) + 0.15 * fbm2(X2, Y2, 1 / 9, 61)
    roof = DRY_C[2] + 8.5 + 0.5 * vn2(X2, Y2, 1 / 4, 62) - 3.0 * smoothstep(0.75, 1.0, dh)
    hallfloor = DRY_C[2] + 0.4 * vn2(X2, Y2, 1 / 3, 63)
    air |= (dh < 1.0) & (Z > hallfloor) & (Z < roof)
    # lava chamber
    ln = 0.1 * fbm3(X, Y, Z, 1 / 10, 71)
    lch = ellip(X, Y, Z, (LAVA_C[0], LAVA_C[1], -244.0), (40, 38, 9)) < 1 + ln
    air |= lch & (Z > LAVA_TOP - 4)
    # stalactites: one per 1.3 m cell under the gallery and hall roofs
    def stal(cell, maxlen, mask, ztop, seed):
        gx = np.floor(X2 / cell); gy = np.floor(Y2 / cell)
        hl = (_hash(gx.astype(np.int64), gy.astype(np.int64), np.zeros_like(gx, dtype=np.int64), seed) * 0.5 + 0.5)
        L = np.where(hl > 0.55, (hl - 0.55) / 0.45 * maxlen, 0.0)
        jx = _hash(gx.astype(np.int64), gy.astype(np.int64), np.ones_like(gx, dtype=np.int64), seed) * 0.25 * cell
        jy = _hash(gx.astype(np.int64), gy.astype(np.int64), np.full(gx.shape, 2, np.int64), seed) * 0.25 * cell
        dc = np.hypot(X2 - (gx + 0.5) * cell - jx, Y2 - (gy + 0.5) * cell - jy)
        t = np.clip((Z - (ztop - L)) / np.maximum(L, 1e-3), 0, 1)
        return mask & (L > 0.3) & (Z > ztop - L) & (Z < ztop + 1.0) & (dc < 0.08 + 0.42 * t)
    e2 = ((X2 - DROWN_C[0]) / 20) ** 2 + ((Y2 - DROWN_C[1]) / 13) ** 2
    ztop_d = DROWN_C[2] + 7 * np.sqrt(np.clip(1 - e2, 0, 1)) - 0.3
    air &= ~stal(1.3, 3.5, e2 < 0.9, ztop_d, 401)
    air &= ~stal(1.6, 2.5, dh < 0.9, roof - 0.1, 402)
    # breakdown boulders in the dry hall and the lava chamber (big blocks)
    bn = vn3(X, Y, Z, 1 / 2.2, 64)
    boulder = (bn > 0.55) & (dh < 0.95) & (Z < hallfloor + 1.6) & (Z > hallfloor)
    air &= ~boulder
    # --- the granite casing (horizontal map limit)
    dcase = (np.abs(X) ** 4 + np.abs(Y) ** 4) ** 0.25 + 4.0 * fbm2(X2, Y2, 1 / 25, 81)
    casing = (dcase > LIMIT + 2) & (Z < surf - 5)
    air &= ~casing
    v[casing] = GRAN
    v[air] = AIR
    # soil near the surface
    v[(v == LIME) & (Z > surf - 1.5)] = SOIL
    # --- liquids
    drown = (Z < WT) & (Z > DROWN_BOT)
    v[air & drown] = WATER
    v[(v == AIR) & (Z < LAVA_TOP) & (Z > -262)] = LAVA
    # crust islands on the lava
    cr = fbm2(X2, Y2, 1 / 9, 91)
    isl = (v == LAVA) & (Z > LAVA_TOP - 0.7) & (cr > 0.22)
    v[isl] = CRUST
    # a basalt causeway the player made (water poured from the north pitch)
    caus = (v == LAVA) & (Z > LAVA_TOP - 0.9) & (seg_dist(X2, Y2, np.array([(-26, 18), (-12, 8), (0, 4), (14, -6)], np.float32)) < 1.6 + 0.6 * vn2(X2, Y2, 1 / 2, 92))
    v[caus] = CRUST
    # garden: pool and stream water
    gw = (v == AIR) & hole & (Z < FLOOR - 0.5) & ((pd < 7) | (sd < 2.2))
    v[gw] = WATER
    rw = (v == AIR) & (rs < 3.0) & (Z < surf + 0.4 + 0.0 * rs) & (Z > SURF - 3)
    v[rw & (Z < SURF - 0.6)] = WATER
    # hot zone: glowing veins in rock, red crust near the lava
    hot = (Z < -186) & (Z > -262)
    vn = vn3(X, Y, Z * 0.5, 1 / 7, 95)
    vn2_ = vn3(X, Y, Z * 0.15, 1 / 4, 96)
    v[(v == LIME) & hot & (np.abs(vn) < 0.012 + 0.02 * smoothstep(-200, -250, Z)) & (vn2_ > 0.1)] = VEIN
    v[(v == LIME) & (Z < -238)] = CRUST
    # mossy rock in the garden band (floor and lower walls catch daylight)
    v[(v == LIME) & (Z > FLOOR - 3) & (Z < FLOOR + 14) & (rr < hole_r(Z) + 1.5)] = MOSSY
    return v

# ------------------------------------------------------------------ plants and the waterfall (written into the grid)
KEEP_CLEAR = []
def plants(v, ox, oy, oz, S, rng, garden=True, rim=True):
    nx, ny, nz = v.shape
    def W2I(x, y, z): return int((x - ox) / S), int((y - oy) / S), int((z - oz) / S)
    def put(i0, i1, j0, j1, k0, k1, mat, mask=None, only_air=True):
        i0, i1 = max(i0, 0), min(i1, nx); j0, j1 = max(j0, 0), min(j1, ny); k0, k1 = max(k0, 0), min(k1, nz)
        if i0 >= i1 or j0 >= j1 or k0 >= k1: return
        sub = v[i0:i1, j0:j1, k0:k1]
        m = (sub == AIR) if only_air else np.ones(sub.shape, bool)
        if mask is not None: m &= mask[: i1 - i0, : j1 - j0, : k1 - k0] if mask.shape != sub.shape else mask
        sub[m] = mat
    def ground_k(i, j, ktop):
        k = min(ktop, nz - 1)
        while k > 0 and v[i, j, k] == AIR: k -= 1
        return k if v[i, j, k] in (LIME, MOSSY, SOIL) else -1
    def blob(cx, cy, cz, rx, ry, rz, mat, hole=0.25, seed=0):
        i0, j0, k0 = W2I(cx - rx, cy - ry, cz - rz); i1, j1, k1 = W2I(cx + rx, cy + ry, cz + rz)
        i0, j0, k0 = max(i0, 0), max(j0, 0), max(k0, 0); i1, j1, k1 = min(i1 + 1, nx), min(j1 + 1, ny), min(k1 + 1, nz)
        if i0 >= i1 or j0 >= j1 or k0 >= k1: return
        xs = ox + (np.arange(i0, i1) + 0.5) * S; ys = oy + (np.arange(j0, j1) + 0.5) * S; zs = oz + (np.arange(k0, k1) + 0.5) * S
        Xb, Yb, Zb = xs[:, None, None], ys[None, :, None], zs[None, None, :]
        e = ((Xb - cx) / rx) ** 2 + ((Yb - cy) / ry) ** 2 + ((Zb - cz) / rz) ** 2
        nn = vn3(Xb, Yb, Zb, 1 / 0.9, 500 + seed)
        m = (e < 1 + 0.35 * nn) & (nn > -1 + 2 * hole * 0.5) & (np.random.default_rng(seed).random(e.shape) > hole * 0.4)
        sub = v[i0:i1, j0:j1, k0:k1]
        sub[m & (sub == AIR)] = mat
    def tree(x, y, zg, h, crown, seed):
        i, j, k = W2I(x, y, zg)
        tw = max(1, int(round(0.7 / S)))
        put(i, i + tw, j, j + tw, k, k + int(h / S), TRUNK)
        r = np.random.default_rng(seed)
        for b in range(3 + int(crown)):
            blob(x + r.normal(0, crown * 0.4), y + r.normal(0, crown * 0.4), zg + h + r.normal(0, crown * 0.25),
                 crown * r.uniform(0.6, 1.0), crown * r.uniform(0.6, 1.0), crown * r.uniform(0.55, 0.8), LEAF, 0.3, seed * 7 + b)
    def vine(x, y, ztop, length, seed):
        i, j, k = W2I(x, y, ztop)
        if not (0 <= i < nx and 0 <= j < ny): return
        r = np.random.default_rng(seed)
        kk = min(k, nz - 1)
        for step in range(int(length / S)):
            if kk <= 0: break
            if v[i, j, kk] == AIR: v[i, j, kk] = LEAF
            elif v[i, j, kk] not in (LEAF,): break
            kk -= 1
            if r.random() < 0.08: i = min(max(i + r.integers(-1, 2), 0), nx - 1)
            if r.random() < 0.08: j = min(max(j + r.integers(-1, 2), 0), ny - 1)
    xs0, xs1 = ox, ox + nx * S; ys0, ys1 = oy, oy + ny * S
    if garden:
        cnt = 0
        for n in range(int((xs1 - xs0) * (ys1 - ys0) / 9)):
            x, y = rng.uniform(xs0, xs1), rng.uniform(ys0, ys1)
            if np.hypot(x, y / 1.08) > hole_r(FLOOR) - 1 or np.hypot(x - POOL[0], y - POOL[1]) < 7.5: continue
            if float(seg_dist(np.float32(x), np.float32(y), STREAM)) < 2.8: continue
            if any(math.hypot(x - kx, y - ky) < kr for kx, ky, kr in KEEP_CLEAR): continue
            i, j, k = W2I(x, y, FLOOR + 14)
            if not (0 <= i < nx and 0 <= j < ny): continue
            kg = ground_k(i, j, min(k, nz - 1))
            if kg < 0: continue
            zg = oz + (kg + 1) * S
            if zg < FLOOR - 1 or zg > FLOOR + 12: continue
            p = rng.random()
            if p < 0.05:
                tree(x, y, zg, rng.uniform(4, 9), rng.uniform(2.2, 3.6), n)
            elif p < 0.45:
                blob(x, y, zg + 0.3, rng.uniform(0.6, 1.4), rng.uniform(0.6, 1.4), rng.uniform(0.4, 0.9), LEAF, 0.45, n)
            cnt += 1
        # vines from the overhang and the rim
        for n in range(140):
            a = rng.uniform(0, 2 * math.pi)
            zt = rng.uniform(-40, -2)
            rad = hole_r(zt) * 0.99
            x, y = rad * math.cos(a), rad * math.sin(a) * 1.08
            i, j, k = W2I(x, y, zt)
            if not (0 <= i < nx and 0 <= j < ny and 0 <= k < nz): continue
            # walk outward to the wall, then hang
            for t in range(40):
                x2, y2 = x * (1 + 0.005 * t), y * (1 + 0.005 * t)
                i, j, _ = W2I(x2, y2, zt)
                if not (0 <= i < nx and 0 <= j < ny) or v[i, j, min(k, nz - 1)] != AIR: break
                x, y = x2, y2
            ln = rng.uniform(3, 16)
            if any(math.hypot(x - kx, y - ky) < kr + 4 for kx, ky, kr in KEEP_CLEAR): continue
            vine(x, y, zt, ln, 900 + n)
    if rim:
        for n in range(int((xs1 - xs0) * (ys1 - ys0) / 30)):
            x, y = rng.uniform(xs0, xs1), rng.uniform(ys0, ys1)
            if np.hypot(x, y / 1.08) < hole_r(0) + 2 or float(seg_dist(np.float32(x), np.float32(y), RIMSTREAM)) < 4: continue
            if any(math.hypot(x - kx, y - ky) < kr for kx, ky, kr in KEEP_CLEAR): continue
            i, j, k = W2I(x, y, SURF + 4)
            if not (0 <= i < nx and 0 <= j < ny): continue
            kg = ground_k(i, j, min(k, nz - 1))
            if kg < 0: continue
            zg = oz + (kg + 1) * S
            if rng.random() < 0.35:
                tree(x, y, zg, rng.uniform(8, 18), rng.uniform(3, 5.5), 2000 + n)
            else:
                blob(x, y, zg + 0.5, rng.uniform(1, 2.5), rng.uniform(1, 2.5), rng.uniform(0.8, 1.6), LEAF, 0.4, 3000 + n)

def waterfall(v, ox, oy, oz, S):
    nx, ny, nz = v.shape
    xs = ox + (np.arange(nx) + 0.5) * S; ys = oy + (np.arange(ny) + 0.5) * S; zs = oz + (np.arange(nz) + 0.5) * S
    X, Y, Z = xs[:, None, None], ys[None, :, None], zs[None, None, :]
    zt = SURF - 0.8
    drop = np.clip(zt - Z, 0, None)
    yc = LIP[1] + 0.4 - 0.55 * np.sqrt(drop)               # arcs out from the lip
    hw = 1.3 + 0.03 * drop                                   # spreads as it falls
    n = vn3(X, Y, Z * 0.25, 1 / 0.8, 700)
    m = (np.abs(X - LIP[0] - 0.4 * vn3(0, 0, Z, 1 / 9, 701)) < hw) & (np.abs(Y - yc) < 0.35 + 0.012 * drop) & (Z < zt) & (Z > FLOOR - 1.5) & (n > -0.35 - 0.01 * drop)
    v[m & ((v == AIR) | (v == WATER))] = FOAM
    # foam ring on the plunge pool
    pd = np.hypot(X - LIP[0], Y - (LIP[1] - 0.55 * np.sqrt(zt - FLOOR)))
    fr = (pd < 4.5) & (np.abs(Z - (FLOOR - 0.4)) < 0.3) & (vn3(X, Y, Z, 1 / 0.7, 702) > -0.1)
    v[fr & ((v == WATER) | (v == AIR))] = FOAM
    return float(LIP[1] - 0.55 * np.sqrt(zt - FLOOR))

def build_grid(box, S, sec=False):
    x0, x1, y0, y1, z0, z1 = box
    nx, ny, nz = int(round((x1 - x0) / S)), int(round((y1 - y0) / S)), int(round((z1 - z0) / S))
    log("grid", nx, ny, nz, f"{nx*ny*nz/1e6:.1f}M voxels at {S} m")
    v = np.zeros((nx, ny, nz), np.int8)
    xs = (x0 + (np.arange(nx) + 0.5) * S).astype(np.float32)[:, None, None]
    ys = (y0 + (np.arange(ny) + 0.5) * S).astype(np.float32)[None, :, None]
    zs = (z0 + (np.arange(nz) + 0.5) * S).astype(np.float32)
    step = max(1, int(6e6 // (nx * ny)))
    for k in range(0, nz, step):
        v[:, :, k:k + step] = classify(xs, ys, zs[None, None, k:k + step], sec)
    log("classified")
    return v

# ------------------------------------------------------------------ meshing
DIRS = [
    ((1, 0, 0), [(1,0,0),(1,1,0),(1,1,1),(1,0,1)]),
    ((-1, 0, 0), [(0,0,0),(0,0,1),(0,1,1),(0,1,0)]),
    ((0, 1, 0), [(0,1,0),(0,1,1),(1,1,1),(1,1,0)]),
    ((0, -1, 0), [(0,0,0),(1,0,0),(1,0,1),(0,0,1)]),
    ((0, 0, 1), [(0,0,1),(1,0,1),(1,1,1),(0,1,1)]),
    ((0, 0, -1), [(0,0,0),(0,1,0),(1,1,0),(1,0,0)]),
]
def neighbour(vp, d):
    """vp padded by 1 with OUT; returns the neighbour type array for the interior in direction d."""
    nx, ny, nz = vp.shape[0] - 2, vp.shape[1] - 2, vp.shape[2] - 2
    return vp[1 + d[0]:1 + d[0] + nx, 1 + d[1]:1 + d[1] + ny, 1 + d[2]:1 + d[2] + nz]

def build_mesh(name, v, origin, S, types, mat_index, mats, see, open_sides=()):
    """faces of voxels whose type is in `types`, toward neighbours whose type is in `see`. OUT counts as see on open_sides."""
    vu = v.view(np.uint8)
    vp = np.pad(vu, 1, constant_values=OUT)
    src = np.isin(vu, types)
    lut = np.zeros(256, np.int32)
    for t, mi_ in mat_index.items(): lut[t] = mi_
    seeset = np.zeros(256, bool); seeset[list(see)] = True
    verts, mi, rnd, up = [], [], [], []
    for d, corners in DIRS:
        nb = neighbour(vp, d)
        vis = seeset[nb]
        if d in open_sides or "all" in open_sides:
            vis |= nb == OUT
        m = src & vis
        idx = np.argwhere(m)
        if len(idx) == 0: continue
        c = np.array(corners)
        verts.append(((idx[:, None, :] + c[None]) * S + np.array(origin)).reshape(-1, 3))
        mi.append(lut[vu[idx[:, 0], idx[:, 1], idx[:, 2]]])
        g = (idx * S + np.array(origin)) / S
        h = np.sin(g[:, 0] * 12.9898 + g[:, 1] * 78.233 + g[:, 2] * 37.719) * 43758.5453
        rnd.append((h - np.floor(h)).astype(np.float32))
        up.append(np.full(len(idx), d[2], np.float32))
    if not verts: return None
    verts = np.concatenate(verts).astype(np.float32); mi = np.concatenate(mi); rnd = np.concatenate(rnd); up = np.concatenate(up)
    nf = len(mi)
    me = bpy.data.meshes.new(name)
    me.vertices.add(len(verts)); me.vertices.foreach_set("co", verts.ravel())
    me.loops.add(nf * 4); me.loops.foreach_set("vertex_index", np.arange(nf * 4, dtype=np.int32))
    me.polygons.add(nf)
    me.polygons.foreach_set("loop_start", np.arange(0, nf * 4, 4, dtype=np.int32))
    me.polygons.foreach_set("material_index", mi.astype(np.int32))
    a = me.attributes.new("rnd", "FLOAT", "FACE"); a.data.foreach_set("value", rnd)
    a = me.attributes.new("up", "FLOAT", "FACE"); a.data.foreach_set("value", up)
    me.update()
    for m_ in mats: me.materials.append(m_)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    log(name, "faces", nf)
    return ob

# ------------------------------------------------------------------ materials
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene

def nodes_mat(name):
    m = bpy.data.materials.new(name); m.use_nodes = True
    nt = m.node_tree; nt.nodes.clear()
    return m, nt, nt.nodes, nt.links

def N(nodes, t, **kw):
    n = nodes.new(t)
    for k, val in kw.items(): setattr(n, k, val)
    return n

def inp(node, *names):
    for nm in names:
        if nm in node.inputs: return node.inputs[nm]
    raise KeyError(names)

def attr(n, name):
    a = N(n, "ShaderNodeAttribute"); a.attribute_name = name; a.attribute_type = "GEOMETRY"
    return a.outputs["Fac"]

def ramp(n, l, fac, stops):
    r = N(n, "ShaderNodeValToRGB")
    els = r.color_ramp.elements
    els[0].position, els[0].color = stops[0][0], (*stops[0][1], 1)
    els[1].position, els[1].color = stops[-1][0], (*stops[-1][1], 1)
    for p, c in stops[1:-1]:
        e = els.new(p); e.color = (*c, 1)
    l.new(fac, r.inputs["Fac"])
    return r.outputs["Color"]

def math_node(n, l, op, a, b=None):
    m = N(n, "ShaderNodeMath"); m.operation = op
    for i, x in enumerate((a, b)):
        if x is None: continue
        if isinstance(x, (int, float)): m.inputs[i].default_value = x
        else: l.new(x, m.inputs[i])
    return m.outputs[0]

def mix_col(n, l, fac, a, b):
    m = N(n, "ShaderNodeMix"); m.data_type = "RGBA"
    if isinstance(fac, (int, float)): m.inputs[0].default_value = fac
    else: l.new(fac, m.inputs[0])
    for sock, x in ((m.inputs[6], a), (m.inputs[7], b)):
        if isinstance(x, tuple): sock.default_value = (*x, 1)
        else: l.new(x, sock)
    return m.outputs[2]

def mat_rock(name, depth_tint=True, moss=False):
    """limestone: per-face jitter (micro-voxel look), darker and redder with depth, moss on lit faces in the garden."""
    m, nt, n, l = nodes_mat(name)
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    rnd = attr(n, "rnd"); up = attr(n, "up")
    geo = N(n, "ShaderNodeNewGeometry")
    sep = N(n, "ShaderNodeSeparateXYZ"); l.new(geo.outputs["Position"], sep.inputs[0])
    tex = N(n, "ShaderNodeTexNoise"); inp(tex, "Scale").default_value = 0.08; l.new(geo.outputs["Position"], tex.inputs["Vector"])
    band = N(n, "ShaderNodeTexNoise"); inp(band, "Scale").default_value = 0.5; l.new(geo.outputs["Position"], band.inputs["Vector"])
    f = math_node(n, l, "ADD", math_node(n, l, "MULTIPLY", rnd, 0.45), math_node(n, l, "MULTIPLY", tex.outputs["Fac"], 0.55))
    base = ramp(n, l, f, [(0.25, (0.20, 0.17, 0.13)), (0.5, (0.34, 0.30, 0.24)), (0.75, (0.46, 0.42, 0.35))])
    # vertical grey streaks (like Xiaozhai's walls)
    st = N(n, "ShaderNodeTexNoise"); inp(st, "Scale").default_value = 1.0
    mp = N(n, "ShaderNodeMapping"); mp.inputs["Scale"].default_value = (0.6, 0.6, 0.04); l.new(geo.outputs["Position"], mp.inputs["Vector"]); l.new(mp.outputs[0], st.inputs["Vector"])
    col = mix_col(n, l, math_node(n, l, "MULTIPLY", math_node(n, l, "GREATER_THAN", st.outputs["Fac"], 0.55), 0.6), base, (0.12, 0.12, 0.12))
    if depth_tint:
        # deeper = darker; hot zone = reddish
        dz = math_node(n, l, "MAP_RANGE" if False else "MULTIPLY", sep.outputs["Z"], -1 / 260.0)
        dark = math_node(n, l, "SUBTRACT", 1.0, math_node(n, l, "MULTIPLY", math_node(n, l, "MINIMUM", dz, 1.0), 0.55))
        cm = N(n, "ShaderNodeMix"); cm.data_type = "RGBA"; cm.blend_type = "MULTIPLY"; cm.inputs[0].default_value = 1.0
        l.new(col, cm.inputs[6]); cr = N(n, "ShaderNodeCombineXYZ")
        hot = math_node(n, l, "MULTIPLY", math_node(n, l, "SUBTRACT", math_node(n, l, "MINIMUM", math_node(n, l, "MAXIMUM", math_node(n, l, "MULTIPLY", math_node(n, l, "ADD", sep.outputs["Z"], 185.0), -1 / 50.0), 0.0), 1.0), 0.0), 1.0)
        l.new(dark, cr.inputs[0]); l.new(math_node(n, l, "MULTIPLY", dark, math_node(n, l, "SUBTRACT", 1.0, math_node(n, l, "MULTIPLY", hot, 0.45))), cr.inputs[1])
        l.new(math_node(n, l, "MULTIPLY", dark, math_node(n, l, "SUBTRACT", 1.0, math_node(n, l, "MULTIPLY", hot, 0.6))), cr.inputs[2])
        l.new(cr.outputs[0], cm.inputs[7])
        col = cm.outputs[2]
    if moss:
        mn = N(n, "ShaderNodeTexNoise"); inp(mn, "Scale").default_value = 0.35; l.new(geo.outputs["Position"], mn.inputs["Vector"])
        upf = math_node(n, l, "GREATER_THAN", up, 0.5)
        side = math_node(n, l, "MULTIPLY", math_node(n, l, "GREATER_THAN", mn.outputs["Fac"], 0.52), 0.85)
        mf = math_node(n, l, "MAXIMUM", upf, side)
        mf = math_node(n, l, "MULTIPLY", mf, math_node(n, l, "GREATER_THAN", math_node(n, l, "ADD", math_node(n, l, "MULTIPLY", rnd, 0.6), mn.outputs["Fac"]), 0.45))
        mosscol = ramp(n, l, rnd, [(0.0, (0.05, 0.12, 0.02)), (0.5, (0.10, 0.22, 0.03)), (1.0, (0.20, 0.30, 0.05))])
        col = mix_col(n, l, mf, col, mosscol)
    l.new(col, bs.inputs["Base Color"])
    bs.inputs["Roughness"].default_value = 0.85
    l.new(bs.outputs[0], out.inputs[0])
    return m

def mat_simple(name, col, rough=0.5, metal=0.0, emis=None, es=0.0, jitter=0.0):
    m, nt, n, l = nodes_mat(name)
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    if jitter:
        rnd = attr(n, "rnd")
        c2 = tuple(max(0, c * (1 - jitter)) for c in col); c3 = tuple(min(1, c * (1 + jitter)) for c in col)
        l.new(ramp(n, l, rnd, [(0.0, c2), (1.0, c3)]), bs.inputs["Base Color"])
    else:
        bs.inputs["Base Color"].default_value = (*col, 1)
    bs.inputs["Roughness"].default_value = rough; bs.inputs["Metallic"].default_value = metal
    if emis:
        inp(bs, "Emission Color", "Emission").default_value = (*emis, 1); bs.inputs["Emission Strength"].default_value = es
    l.new(bs.outputs[0], out.inputs[0])
    return m

def mat_leaf():
    m, nt, n, l = nodes_mat("Leaf")
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    rnd = attr(n, "rnd")
    col = ramp(n, l, rnd, [(0.0, (0.03, 0.09, 0.015)), (0.4, (0.07, 0.17, 0.025)), (0.8, (0.14, 0.26, 0.04)), (1.0, (0.25, 0.32, 0.06))])
    l.new(col, bs.inputs["Base Color"])
    bs.inputs["Roughness"].default_value = 0.6
    try:
        inp(bs, "Subsurface Weight", "Subsurface").default_value = 0.15
    except KeyError:
        pass
    tr = N(n, "ShaderNodeBsdfTranslucent"); l.new(col, tr.inputs["Color"])
    mx = N(n, "ShaderNodeMixShader"); mx.inputs[0].default_value = 0.25
    l.new(bs.outputs[0], mx.inputs[1]); l.new(tr.outputs[0], mx.inputs[2]); l.new(mx.outputs[0], out.inputs[0])
    return m

def mat_water(deep=(0.02, 0.18, 0.16)):
    if args.shot == "section":
        return mat_simple("Water", (0.03, 0.25, 0.3), 0.1, emis=(0.05, 0.35, 0.4), es=0.6, jitter=0.2)
    m, nt, n, l = nodes_mat("Water")
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    bs.inputs["Base Color"].default_value = (*deep, 1)
    bs.inputs["Roughness"].default_value = 0.04
    inp(bs, "Transmission Weight", "Transmission").default_value = 1.0
    bs.inputs["IOR"].default_value = 1.33
    # absorb with distance travelled inside (rock below the surface fades to teal)
    va = N(n, "ShaderNodeVolumeAbsorption"); va.inputs["Color"].default_value = (0.35, 0.75, 0.68, 1); va.inputs["Density"].default_value = 0.25
    l.new(bs.outputs[0], out.inputs["Surface"]); l.new(va.outputs[0], out.inputs["Volume"])
    return m

def mat_foam():
    m, nt, n, l = nodes_mat("Foam")
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    rnd = attr(n, "rnd")
    l.new(ramp(n, l, rnd, [(0.0, (0.55, 0.65, 0.66)), (1.0, (0.92, 0.96, 0.97))]), bs.inputs["Base Color"])
    bs.inputs["Roughness"].default_value = 0.3
    inp(bs, "Transmission Weight", "Transmission").default_value = 0.35
    inp(bs, "Emission Color", "Emission").default_value = (0.7, 0.8, 0.85, 1); bs.inputs["Emission Strength"].default_value = 0.08
    l.new(bs.outputs[0], out.inputs[0])
    return m

def mat_lava():
    m, nt, n, l = nodes_mat("Lava")
    out = N(n, "ShaderNodeOutputMaterial"); em = N(n, "ShaderNodeEmission")
    geo = N(n, "ShaderNodeNewGeometry")
    tex = N(n, "ShaderNodeTexNoise"); inp(tex, "Scale").default_value = 0.6; inp(tex, "Detail").default_value = 6
    l.new(geo.outputs["Position"], tex.inputs["Vector"])
    rnd = attr(n, "rnd")
    f = math_node(n, l, "ADD", math_node(n, l, "MULTIPLY", tex.outputs["Fac"], 0.8), math_node(n, l, "MULTIPLY", rnd, 0.2))
    col = ramp(n, l, f, [(0.4, (0.02, 0.003, 0.0)), (0.5, (0.4, 0.04, 0.0)), (0.6, (1.0, 0.22, 0.02)), (0.72, (1.0, 0.55, 0.12))])
    l.new(col, em.inputs["Color"])
    em.inputs["Strength"].default_value = 6.0
    l.new(em.outputs[0], out.inputs[0])
    return m

def mat_vein():
    m, nt, n, l = nodes_mat("Vein")
    out = N(n, "ShaderNodeOutputMaterial"); em = N(n, "ShaderNodeEmission")
    rnd = attr(n, "rnd")
    l.new(ramp(n, l, rnd, [(0.0, (0.5, 0.05, 0.0)), (0.6, (1.0, 0.3, 0.03)), (1.0, (1.0, 0.7, 0.25))]), em.inputs["Color"])
    em.inputs["Strength"].default_value = 6.0
    l.new(em.outputs[0], out.inputs[0])
    return m

def mat_crust():
    m, nt, n, l = nodes_mat("Crust")
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    rnd = attr(n, "rnd")
    l.new(ramp(n, l, rnd, [(0.0, (0.02, 0.018, 0.018)), (1.0, (0.08, 0.07, 0.065))]), bs.inputs["Base Color"])
    bs.inputs["Roughness"].default_value = 0.75
    glow = math_node(n, l, "MULTIPLY", math_node(n, l, "GREATER_THAN", rnd, 0.965), 1.2)
    inp(bs, "Emission Color", "Emission").default_value = (1.0, 0.22, 0.02, 1)
    l.new(glow, bs.inputs["Emission Strength"])
    l.new(bs.outputs[0], out.inputs[0])
    return m

def mat_granite():
    m, nt, n, l = nodes_mat("Granite")
    out = N(n, "ShaderNodeOutputMaterial"); bs = N(n, "ShaderNodeBsdfPrincipled")
    rnd = attr(n, "rnd")
    l.new(ramp(n, l, rnd, [(0.0, (0.025, 0.028, 0.035)), (0.985, (0.06, 0.065, 0.075)), (1.0, (0.16, 0.17, 0.19))]), bs.inputs["Base Color"])
    bs.inputs["Roughness"].default_value = 0.35
    l.new(bs.outputs[0], out.inputs[0])
    return m

M_LIME = mat_rock("Limestone")
M_MOSS = mat_rock("MossyLimestone", moss=True)
M_GRAN = mat_granite()
M_WATER = mat_water()
M_LAVA = mat_lava()
M_CRUST = mat_crust()
M_VEIN = mat_vein()
M_LEAF = mat_leaf()
M_TRUNK = mat_simple("Trunk", (0.06, 0.04, 0.025), 0.8, jitter=0.4)
M_FOAM = mat_foam()
M_SOIL = mat_simple("Soil", (0.06, 0.08, 0.025), 0.9, jitter=0.5)

SOLID_TYPES = [LIME, GRAN, CRUST, VEIN, LEAF, TRUNK, SOIL, MOSSY]
SOLID_MATS = {LIME: 0, GRAN: 1, CRUST: 2, VEIN: 3, LEAF: 4, TRUNK: 5, SOIL: 6, MOSSY: 7}
SOLID_LIST = [M_LIME, M_GRAN, M_CRUST, M_VEIN, M_LEAF, M_TRUNK, M_SOIL, M_MOSS]

def build_world(v, origin, S, section=False):
    open_sides = ("all",) if not section else ("all",)
    build_mesh("Rock", v, origin, S, SOLID_TYPES, SOLID_MATS, SOLID_LIST, see=[AIR, WATER, FOAM, LAVA], open_sides=open_sides)
    build_mesh("Water", v, origin, S, [WATER], {WATER: 0}, [M_WATER], see=[AIR, FOAM], open_sides=((0, -1, 0),) if section else ())
    build_mesh("Foam", v, origin, S, [FOAM], {FOAM: 0}, [M_FOAM], see=[AIR, WATER])
    build_mesh("Lava", v, origin, S, [LAVA], {LAVA: 0}, [M_LAVA], see=[AIR, WATER, FOAM], open_sides=((0, -1, 0),) if section else ())

# ------------------------------------------------------------------ props
def box(name, loc, size, mat, parent=None, rot=(0, 0, 0)):
    me = bpy.data.meshes.new(name)
    import bmesh
    bm = bmesh.new(); bmesh.ops.create_cube(bm, size=1.0); bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me); bpy.context.scene.collection.objects.link(ob)
    ob.location = loc; ob.scale = size; ob.rotation_euler = rot
    ob.data.materials.append(mat)
    if parent: ob.parent = parent
    return ob

M_SUIT = mat_simple("Suit", (0.04, 0.045, 0.05), 0.6)
M_PLATE = mat_simple("Plate", (0.12, 0.1, 0.07), 0.35, 0.8)
M_LED = mat_simple("LED", (0, 0, 0), 0.3, emis=(0.4, 0.9, 1.0), es=25)
M_BEACON = mat_simple("Beacon", (0, 0, 0), 0.3, emis=(0.15, 0.45, 1.0), es=60)
M_METAL = mat_simple("Steel", (0.3, 0.3, 0.3), 0.4, 1.0)
M_RUST = mat_simple("Rust", (0.18, 0.07, 0.03), 0.8, 0.3, jitter=0.3)
M_WOOD = mat_simple("Timber", (0.12, 0.08, 0.045), 0.85)
M_HAZ = mat_simple("Hazard", (0.6, 0.35, 0.02), 0.5)
M_DEADLAMP = mat_simple("DeadLamp", (0.3, 0.25, 0.15), 0.3, emis=(1.0, 0.55, 0.2), es=3)

def light(kind, loc, energy, color, size=0.1, rot=(0, 0, 0), spot=None, parent=None):
    ld = bpy.data.lights.new("L", kind); ld.energy = energy; ld.color = color
    if kind in ("POINT", "SPOT"): ld.shadow_soft_size = size
    if kind == "AREA": ld.size = size
    if spot: ld.spot_size = math.radians(spot); ld.spot_blend = 0.4
    ob = bpy.data.objects.new("L", ld); bpy.context.scene.collection.objects.link(ob)
    ob.location = loc; ob.rotation_euler = rot
    if parent: ob.parent = parent
    return ob

def hidden(ob):
    ob.visible_camera = False
    return ob

def miner(loc, yaw, lamp=900, pitch=100):
    root = bpy.data.objects.new("Miner", None); bpy.context.scene.collection.objects.link(root)
    root.location = loc; root.rotation_euler = (0, 0, yaw)
    for nm, p, s, mt in [
        ("legL", (0, -0.14, 0.45), (0.22, 0.2, 0.9), M_SUIT), ("legR", (0, 0.14, 0.45), (0.22, 0.2, 0.9), M_SUIT),
        ("torso", (0, 0, 1.25), (0.32, 0.55, 0.72), M_SUIT), ("pack", (-0.25, 0, 1.3), (0.22, 0.45, 0.6), M_PLATE),
        ("armL", (0.05, -0.36, 1.2), (0.16, 0.16, 0.7), M_SUIT), ("armR", (0.2, 0.36, 1.25), (0.5, 0.16, 0.16), M_SUIT),
        ("head", (0, 0, 1.82), (0.3, 0.3, 0.32), M_PLATE), ("visor", (0.155, 0, 1.84), (0.02, 0.24, 0.08), M_LED),
        ("chestled", (0.165, 0.12, 1.45), (0.02, 0.1, 0.03), M_LED), ("tool", (0.5, 0.36, 1.1), (0.08, 0.08, 0.6), M_METAL)]:
        box("Miner_" + nm, p, s, mt, root)
    if lamp:
        light("SPOT", (0.2, 0, 1.95), lamp, (0.75, 0.88, 1.0), 0.05, (0, math.radians(pitch), 0), spot=40, parent=root)
    return root

def beacon(loc, energy=60):
    box("Beacon", (loc[0], loc[1], loc[2] + 0.15), (0.18, 0.18, 0.3), M_BEACON)
    box("BeaconBase", (loc[0], loc[1], loc[2] + 0.02), (0.3, 0.3, 0.06), M_METAL)
    light("POINT", (loc[0], loc[1], loc[2] + 0.45), energy, (0.25, 0.5, 1.0), 0.1)

def volume_box(name, center, size, density, color=(0.8, 0.85, 0.9), emission=None, es=0.0, anis=0.3, noise=True, blob=False):
    import bmesh
    me = bpy.data.meshes.new(name)
    bm = bmesh.new(); bmesh.ops.create_cube(bm, size=1.0); bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me); bpy.context.scene.collection.objects.link(ob)
    ob.location = center; ob.scale = size
    m, nt, n, l = nodes_mat(name + "Mat")
    out = N(n, "ShaderNodeOutputMaterial"); pv = N(n, "ShaderNodeVolumePrincipled")
    pv.inputs["Color"].default_value = (*color, 1); pv.inputs["Anisotropy"].default_value = anis
    if noise:
        tc = N(n, "ShaderNodeTexCoord"); tx = N(n, "ShaderNodeTexNoise"); inp(tx, "Scale").default_value = 3.0
        l.new(tc.outputs["Object"], tx.inputs["Vector"])
        # density fades toward the top of the box
        sep = N(n, "ShaderNodeSeparateXYZ"); l.new(tc.outputs["Object"], sep.inputs[0])
        fade = math_node(n, l, "SUBTRACT", 0.5, sep.outputs["Z"])
        if blob:
            vl = N(n, "ShaderNodeVectorMath"); vl.operation = "LENGTH"; l.new(tc.outputs["Object"], vl.inputs[0])
            fade = math_node(n, l, "MAXIMUM", math_node(n, l, "SUBTRACT", 1.0, math_node(n, l, "MULTIPLY", vl.outputs["Value"], 2.0)), 0.0)
        d = math_node(n, l, "MULTIPLY", math_node(n, l, "MULTIPLY", tx.outputs["Fac"], fade), density * 2.0)
        l.new(d, pv.inputs["Density"])
    else:
        pv.inputs["Density"].default_value = density
    if emission:
        pv.inputs["Emission Color"].default_value = (*emission, 1); pv.inputs["Emission Strength"].default_value = es
    l.new(pv.outputs[0], out.inputs["Volume"])
    ob.data.materials.append(m)
    return ob

# ------------------------------------------------------------------ render setup
def setup_render():
    scene.render.engine = "CYCLES"
    if not args.cpu:
        prefs = bpy.context.preferences.addons["cycles"].preferences
        for dt in ("OPTIX", "CUDA"):
            try:
                prefs.compute_device_type = dt; break
            except Exception:
                pass
        prefs.get_devices()
        for d in prefs.devices:
            d.use = d.type == prefs.compute_device_type
        scene.cycles.device = "GPU"
    scene.cycles.samples = args.samples
    scene.cycles.use_adaptive_sampling = True
    scene.cycles.use_denoising = True
    try: scene.cycles.denoiser = "OPTIX" if not args.cpu else "OPENIMAGEDENOISE"
    except Exception: pass
    scene.cycles.max_bounces = 6; scene.cycles.volume_bounces = 1; scene.cycles.transmission_bounces = 4
    scene.cycles.volume_step_rate = 2.0; scene.cycles.volume_max_steps = 256
    scene.render.resolution_x, scene.render.resolution_y = args.res
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = "AgX"
    for lk in ("AgX - Medium High Contrast", "Medium High Contrast"):
        try: scene.view_settings.look = lk; break
        except Exception: pass
    scene.render.image_settings.file_format = "PNG"

def world(color=(0.0, 0.0, 0.0), strength=0.0):
    w = bpy.data.worlds.new("World"); scene.world = w; w.use_nodes = True
    bg = w.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (*color, 1); bg.inputs["Strength"].default_value = strength

def sun(elev, azim, strength=4.5, color=(1.0, 0.95, 0.85), angle=1.0):
    ld = bpy.data.lights.new("Sun", "SUN"); ld.energy = strength; ld.color = color; ld.angle = math.radians(angle)
    ob = bpy.data.objects.new("Sun", ld); scene.collection.objects.link(ob)
    # direction the light travels: from azimuth/elevation of the sun position
    d = Vector((math.cos(math.radians(elev)) * math.cos(math.radians(azim)), math.cos(math.radians(elev)) * math.sin(math.radians(azim)), math.sin(math.radians(elev))))
    ob.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
    return ob

def camera(pos, target, lens=24, ortho=None, exposure=0.0):
    cd = bpy.data.cameras.new("Cam"); cd.lens = lens; cd.clip_end = 2000; cd.clip_start = 0.05
    if ortho: cd.type = "ORTHO"; cd.ortho_scale = ortho
    ob = bpy.data.objects.new("Cam", cd); scene.collection.objects.link(ob)
    ob.location = pos
    ob.rotation_euler = (Vector(target) - Vector(pos)).to_track_quat("-Z", "Y").to_euler()
    scene.camera = ob
    scene.view_settings.exposure = exposure
    return ob

def ground_z(v, origin, S, x, y, ztop):
    i, j = int((x - origin[0]) / S), int((y - origin[1]) / S)
    k = min(int((ztop - origin[2]) / S), v.shape[2] - 1)
    while k > 0 and v[i, j, k] in (AIR, FOAM): k -= 1
    while k > 0 and v[i, j, k] != AIR and k < v.shape[2] - 1 and v[i, j, k + 1] != AIR: k += 1
    return origin[2] + (k + 1) * S

# ------------------------------------------------------------------ shots
setup_render()
rng = np.random.default_rng(3)
shot = args.shot

def grid_for(box, S, **kw):
    v = build_grid(box, S, **kw)
    if args.dump:
        np.save(args.dump, v); np.save(args.dump + ".meta.npy", np.array([box[0], box[2], box[4], S]))
        log("dumped"); raise SystemExit(0)
    return v, (box[0], box[2], box[4])

if shot == "rim":
    S = args.vox or 0.35
    box_ = (-80.0, 80.0, -70.0, 90.0, -72.0, 26.0)
    v, o = grid_for(box_, S)
    KEEP_CLEAR += [(-10.0, -32.0, 7.0)]
    plants(v, *o, S, rng, garden=True, rim=True)
    waterfall(v, *o, S)
    build_world(v, o, S)
    world((0.55, 0.68, 0.85), 1.1)
    sun(58, -60, 4.0)
    volume_box("Mist", (0, 4, FLOOR + 9), (80, 80, 20), 0.02, anis=0.5)
    volume_box("Haze", (0, 10, -10), (150, 160, 40), 0.0015, noise=False, anis=0.6)
    camera((-9.0, -31.0, 13.0), (4.0, 14.0, -42.0), lens=16, exposure=0.2)
elif shot == "garden":
    S = args.vox or 0.25
    box_ = (-50.0, 50.0, -52.0, 52.0, -72.0, 4.0)
    v, o = grid_for(box_, S)
    KEEP_CLEAR += [(10.0, -24.0, 9.0), (6.0, -14.0, 5.0), (2.0, -4.0, 6.0)]
    plants(v, *o, S, rng, garden=True, rim=False)
    wy = waterfall(v, *o, S)
    build_world(v, o, S)
    world((0.55, 0.68, 0.85), 1.0)
    sun(76, -80, 5.0)
    volume_box("Mist", (0, 0, FLOOR + 10), (96, 100, 22), 0.018, anis=0.6)
    volume_box("Spray", (0, wy, FLOOR + 3), (12, 10, 8), 0.12, anis=0.3)
    mz = ground_z(v, o, S, 6.5, -15.0, FLOOR + 6)
    miner((6.5, -15.0, mz), math.radians(105), lamp=0)
    for bx_, by_ in ((3.5, -8.5), (-1.0, -1.0), (-3.5, 9.0)):
        beacon((bx_, by_, ground_z(v, o, S, bx_, by_, FLOOR + 6)), 30)
    camera((10.0, -26.0, FLOOR + 3.4), (-2.0, 20.0, FLOOR + 11.0), lens=18, exposure=0.1)
elif shot == "section":
    S = args.vox or 0.6
    box_ = (-66.0, 66.0, 0.0, 66.0, -266.0, 24.0)
    v, o = grid_for(box_, S, sec=True)
    plants(v, *o, S, rng, garden=True, rim=True)
    waterfall(v, *o, S)
    build_world(v, o, S, section=True)
    world((0.55, 0.68, 0.85), 0.8)
    sun(60, -100, 3.5)
    # soft fill from the viewer so the cut face reads
    light("AREA", (0, -140, -120), 15000, (0.75, 0.8, 0.9), size=300, rot=(math.radians(90), 0, 0))
    for (bx_, by_, bz_) in ((-20.0, 6.0, -88.0), (-8.0, 12.0, DRY_C[2]), (-1.0, 9.0, DRY_C[2]), (6.0, 12.0, DRY_C[2])):
        light("POINT", (bx_, by_ + 2, bz_ + 1.0), 3000, (0.25, 0.5, 1.0), 0.3)
    camera((0.0, -400.0, -120.0), (0.0, 0.0, -120.0), ortho=300, exposure=0.3)
    scene.render.resolution_x, scene.render.resolution_y = args.res[1] * 9 // 16 * 1 if False else args.res[0], args.res[1]
elif shot == "drowned":
    S = args.vox or 0.2
    cx, cy, cz = DROWN_C
    box_ = (cx - 26, cx + 26, cy - 18, cy + 18, cz - 10, FLOOR + 4)
    v, o = grid_for(box_, S)
    build_world(v, o, S)
    world()
    # daylight through the crack
    light("SPOT", (cx + 3, cy, FLOOR + 3), 120000, (0.85, 0.95, 1.0), 0.6, (0, 0, 0), spot=30)
    light("AREA", (cx + 3, cy, FLOOR + 2), 800, (0.8, 0.95, 1.0), 4.0)
    volume_box("Damp", (cx, cy, WT + 4), (44, 28, 8), 0.025, anis=0.6)
    volume_box("Shaft", (cx + 3, cy, (WT + FLOOR) / 2), (8, 8, FLOOR - WT), 0.03, anis=0.7, noise=False)
    volume_box("AirBell", (cx - 13, cy + 2, WT + 1.6), (10, 9, 3.6), 0.35, color=(0.6, 0.9, 0.25), blob=True)
    light("POINT", (cx - 13, cy + 2, WT + 0.6), 50, (0.5, 0.9, 0.2), 1.0)
    light("POINT", (cx + 3, cy, WT + 0.8), 400, (0.5, 0.95, 0.9), 2.0)
    mx_, my_ = cx + 6.0, cy - 5.0
    # a ledge for the miner
    mz = WT + 0.2
    i0, j0 = int((mx_ - 1.5 - o[0]) / S), int((my_ - 1.5 - o[1]) / S)
    v2 = None
    box("Ledge", (mx_, my_, WT - 0.3), (3.5, 3.0, 1.0), M_LIME)
    miner((mx_, my_, WT + 0.2), math.radians(170), lamp=1200)
    beacon((mx_ + 1.2, my_ + 0.6, WT + 0.2), 40)
    camera((cx + 13, cy - 4, WT + 2.2), (cx - 10, cy + 2, WT + 1.5), lens=18, exposure=0.6)
elif shot == "dry":
    S = args.vox or 0.2
    cx, cy, cz = DRY_C
    box_ = (cx - 30, cx + 30, cy - 22, cy + 22, cz - 4, cz + 12)
    v, o = grid_for(box_, S)
    build_world(v, o, S)
    world()
    # old mine works: rails and timber props along the hall, a dead work lamp
    for k in range(14):
        x = cx + 18 - k * 2.6
        z = ground_z(v, o, S, x, cy - 3, cz + 4)
        box("Sleeper", (x, cy - 3, z + 0.05), (0.25, 1.6, 0.12), M_WOOD)
    for side in (-0.6, 0.6):
        box("Rail", (cx + 1, cy - 3 + side, cz + 0.6), (36, 0.08, 0.1), M_RUST)
    for k in range(4):
        x = cx + 14 - k * 7.5
        for s_ in (-2.2, 2.2):
            box("Prop", (x, cy - 3 + s_, cz + 3.5), (0.3, 0.3, 7.0), M_WOOD)
        box("Cap", (x, cy - 3, cz + 7.1), (0.35, 5.0, 0.35), M_WOOD)
    box("Lamp", (cx + 6.6, cy - 5.1, cz + 5.0), (0.25, 0.25, 0.3), M_DEADLAMP)
    light("POINT", (cx + 6.6, cy - 4.8, cz + 4.9), 40, (1.0, 0.5, 0.18), 0.1)
    for k, (bx_, by_) in enumerate(((cx + 14, cy - 6), (cx + 6, cy - 7), (cx - 2, cy - 6.5), (cx - 10, cy - 5), (cx - 18, cy - 2))):
        beacon((bx_, by_, ground_z(v, o, S, bx_, by_, cz + 4)), 70)
    volume_box("GasCeiling", (cx, cy, cz + 7.0), (56, 40, 3.0), 0.05, color=(0.9, 0.7, 0.45), anis=0.2)
    volume_box("Dust", (cx, cy, cz + 3), (56, 40, 7), 0.012, anis=0.5, noise=False)
    mx_, my_ = cx + 13.0, cy - 4.5
    miner((mx_, my_, ground_z(v, o, S, mx_, my_, cz + 4)), math.radians(185), lamp=1500, pitch=95)
    camera((cx + 19, cy - 8.5, cz + 2.0), (cx - 8, cy - 1, cz + 2.8), lens=18, exposure=0.8)
elif shot == "lava":
    S = args.vox or 0.25
    cx, cy, cz = LAVA_C
    box_ = (-44.0, 44.0, -42.0, 42.0, -256.0, -228.0)
    v, o = grid_for(box_, S)
    # water routed down the north-west pitch falls onto the lava
    xs = o[0] + (np.arange(v.shape[0]) + 0.5) * S; ys = o[1] + (np.arange(v.shape[1]) + 0.5) * S; zs = o[2] + (np.arange(v.shape[2]) + 0.5) * S
    X, Y, Z = xs[:, None, None], ys[None, :, None], zs[None, None, :]
    fall = (np.hypot(X - 8, Y + 16) < 0.35 + 0.25 * vn3(X, Y, Z, 1 / 0.7, 990)) & (Z > LAVA_TOP + 3.0) & (vn3(X, Y, Z * 0.5, 1 / 0.5, 991) > 0.0)
    v[fall & (v == AIR)] = FOAM
    build_world(v, o, S)
    world()
    volume_box("Steam", (8, -16, LAVA_TOP + 3), (20, 20, 12), 0.6, color=(0.95, 0.95, 0.95), anis=0.2, blob=True)
    volume_box("Steam2", (14, -8, LAVA_TOP + 6), (22, 18, 10), 0.3, color=(0.95, 0.95, 0.95), anis=0.2, blob=True)
    volume_box("Heat", (0, 0, LAVA_TOP + 5), (84, 80, 12), 0.003, color=(1.0, 0.8, 0.7), anis=0.3, noise=False)
    mz = LAVA_TOP + 0.1
    miner((-6.0, 6.0, mz + 0.2), math.radians(-30), lamp=600, pitch=95)
    beacon((-12.0, 8.5, mz + 0.2), 60); beacon((-1.0, 4.5, mz + 0.2), 60)
    camera((-28.0, 22.0, LAVA_TOP + 5.0), (8.0, -6.0, LAVA_TOP + 0.5), lens=20, exposure=-0.9)
else:
    raise SystemExit("unknown shot " + shot)

if args.save:
    bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.save))
if not args.norender:
    scene.render.filepath = os.path.join(os.path.abspath(args.out), shot + ".png")
    bpy.ops.render.render(write_still=True)
    log("rendered", scene.render.filepath)
