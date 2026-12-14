#include "editor/edit_model.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <functional>
#include <map>
#include <tuple>

namespace {

// --- Palette ------------------------------------------------------------------

struct NamedColour {
    uint8_t r, g, b, glow;
};

// Index 1 onwards. Keep the order: templates use these numbers (enum below).
const NamedColour kPalette[] = {
    {236, 196, 160, 0},  // 1 skin light
    {198, 146, 104, 0},  // 2 skin mid
    {120, 80, 56, 0},    // 3 skin dark
    {52, 38, 30, 0},     // 4 hair dark
    {212, 170, 96, 0},   // 5 hair fair
    {58, 92, 110, 0},    // 6 shirt teal
    {232, 120, 36, 0},   // 7 hi-vis orange
    {48, 50, 58, 0},     // 8 trousers
    {92, 62, 40, 0},     // 9 boots
    {150, 154, 160, 0},  // 10 metal
    {70, 74, 80, 0},     // 11 dark metal
    {236, 236, 230, 0},  // 12 white
    {18, 18, 20, 0},     // 13 black
    {90, 230, 255, 255}, // 14 glow cyan (eyes, screens)
    {255, 196, 110, 255},// 15 glow warm (lamps)
    {178, 40, 36, 0},    // 16 red
    {124, 84, 52, 0},    // 17 fur brown
    {196, 160, 116, 0},  // 18 fur light
    {60, 44, 34, 0},     // 19 fur dark
    {214, 120, 130, 0},  // 20 nose pink
    {96, 70, 50, 0},     // 21 bark
    {62, 46, 34, 0},     // 22 bark dark
    {84, 140, 60, 0},    // 23 leaf
    {46, 96, 44, 0},     // 24 leaf dark
    {110, 150, 70, 0},   // 25 moss
    {220, 210, 190, 0},  // 26 fungus stem
    {150, 70, 120, 0},   // 27 fungus cap
    {120, 255, 210, 200},// 28 fungus glow
    {170, 120, 70, 0},   // 29 wood
    {110, 74, 44, 0},    // 30 wood dark
    {226, 216, 190, 0},  // 31 bone
    {120, 118, 112, 0},  // 32 stone
    {255, 110, 30, 255}, // 33 lava glow
    {240, 200, 60, 0},   // 34 yellow
};

enum : uint8_t {
    SkinLight = 1, SkinMid, SkinDark, HairDark, HairFair, Shirt, HiVis, Trousers, Boots, Metal, DarkMetal, White,
    Black, GlowCyan, GlowWarm, Red, FurBrown, FurLight, FurDark, NosePink, Bark, BarkDark, Leaf, LeafDark, Moss,
    FungusStem, FungusCap, FungusGlow, Wood, WoodDark, Bone, Stone, LavaGlow, Yellow
};

// --- Template builder ---------------------------------------------------------

struct Builder {
    struct Part {
        std::string name, parent;
        float pivot[3] = {};
        float end[3] = {};  // the bone's far end (for "bones only")
        std::map<std::tuple<int, int, int>, uint8_t> cells;
    };
    std::vector<Part> parts;
    bool blockout = true;

    Part& part(const std::string& name, const std::string& parent, float px, float py, float pz, float ex, float ey,
               float ez) {
        Part p;
        p.name = name;
        p.parent = parent;
        p.pivot[0] = px; p.pivot[1] = py; p.pivot[2] = pz;
        p.end[0] = ex; p.end[1] = ey; p.end[2] = ez;
        parts.push_back(p);
        return parts.back();
    }
    Part* find(const std::string& name) {
        for (Part& p : parts) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }
    // Inclusive box; colour may depend on the cell (0 leaves it empty).
    void box(const std::string& name, int x0, int y0, int z0, int x1, int y1, int z1,
             const std::function<uint8_t(int, int, int)>& colour) {
        Part* p = find(name);
        if (p == nullptr || !blockout) return;
        for (int x = std::min(x0, x1); x <= std::max(x0, x1); ++x)
            for (int y = std::min(y0, y1); y <= std::max(y0, y1); ++y)
                for (int z = std::min(z0, z1); z <= std::max(z0, z1); ++z) {
                    const uint8_t c = colour(x, y, z);
                    if (c != 0) p->cells[{x, y, z}] = c;
                }
    }
    void box(const std::string& name, int x0, int y0, int z0, int x1, int y1, int z1, uint8_t colour) {
        box(name, x0, y0, z0, x1, y1, z1, [colour](int, int, int) { return colour; });
    }
    void set(const std::string& name, int x, int y, int z, uint8_t colour) {
        Part* p = find(name);
        if (p != nullptr && blockout) p->cells[{x, y, z}] = colour;
    }
    // Both sides: a box on the +x side (".L") and its mirror (".R") about x = -0.5.
    void boxLR(const std::string& stem, int x0, int y0, int z0, int x1, int y1, int z1, uint8_t colour) {
        box(stem + ".L", x0, y0, z0, x1, y1, z1, colour);
        box(stem + ".R", -1 - x0, y0, z0, -1 - x1, y1, z1, colour);
    }
    void partLR(const std::string& stem, const std::string& parent, float px, float py, float pz, float ex, float ey,
                float ez) {
        const bool sided = parent.size() > 2 && parent[parent.size() - 2] == '.';
        const std::string base = sided ? parent.substr(0, parent.size() - 2) : parent;
        part(stem + ".L", sided ? base + ".L" : parent, px, py, pz, ex, ey, ez);
        part(stem + ".R", sided ? base + ".R" : parent, -1.0f - px, py, pz, -1.0f - ex, ey, ez);
    }

    VoxelModel finish(const std::string& modelName) {
        VoxelModel m;
        m.name = modelName;
        defaultPalette(m);
        for (Part& p : parts) {
            if (!blockout || p.cells.empty()) {
                // Bones only: a rod from the pivot to the far end, and a knuckle at the joint.
                p.cells.clear();
                const float d[3] = {p.end[0] - p.pivot[0], p.end[1] - p.pivot[1], p.end[2] - p.pivot[2]};
                const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const int steps = std::max(1, int(len * 4.0f));
                for (int i = 0; i <= steps; ++i) {
                    const float f = float(i) / float(steps);
                    const int x = int(std::floor(p.pivot[0] + d[0] * f));
                    const int y = int(std::floor(p.pivot[1] + d[1] * f - (d[1] < 0 ? 0.01f : 0.0f)));
                    const int z = int(std::floor(p.pivot[2] + d[2] * f));
                    p.cells[{x, y, z}] = Bone;
                }
            }
        }
        for (const Part& p : parts) {
            ModelPart mp;
            mp.name = p.name;
            int lo[3] = {1 << 20, 1 << 20, 1 << 20}, hi[3] = {-(1 << 20), -(1 << 20), -(1 << 20)};
            for (const auto& [c, col] : p.cells) {
                const int v[3] = {std::get<0>(c), std::get<1>(c), std::get<2>(c)};
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min(lo[k], v[k]);
                    hi[k] = std::max(hi[k], v[k]);
                }
            }
            for (int k = 0; k < 3; ++k) {
                mp.origin[k] = lo[k];
                mp.size[k] = hi[k] - lo[k] + 1;
                mp.pivot[k] = p.pivot[k];
            }
            mp.voxels.assign(size_t(mp.size[0]) * size_t(mp.size[1]) * size_t(mp.size[2]), 0);
            for (const auto& [c, col] : p.cells) {
                const size_t x = size_t(std::get<0>(c) - lo[0]), y = size_t(std::get<1>(c) - lo[1]),
                             z = size_t(std::get<2>(c) - lo[2]);
                mp.voxels[(z * size_t(mp.size[1]) + y) * size_t(mp.size[0]) + x] = col;
            }
            m.parts.push_back(std::move(mp));
        }
        for (size_t i = 0; i < parts.size(); ++i) {
            for (size_t j = 0; j < parts.size(); ++j) {
                if (parts[i].parent == parts[j].name) m.parts[i].parent = int(j);
            }
        }
        return m;
    }
};

int r(float v) { return int(std::lround(v)); }

VoxelModel makeHuman(const TemplateOptions& o) {
    Builder b;
    b.blockout = o.blockout;
    const float H = o.height, B = o.build, L = o.limbs, Hd = o.head;
    const int legW = std::max(2, r(3 * B));            // each leg's width (x)
    const int legD = std::max(2, r(3 * B));            // depth (z)
    const int shin = std::max(3, r(6 * H * L));
    const int thigh = std::max(3, r(6 * H * L));
    const int legTop = shin + thigh;                   // hip height
    const int hipHalf = legW;                          // legs side by side, no gap
    const int pelvisH = std::max(2, r(3 * H));
    const int torsoH = std::max(4, r(8 * H));
    const int torsoHalf = std::max(hipHalf, r(4 * B));
    const int depth = std::max(3, r(4 * B));
    const int z0 = -depth / 2, z1 = z0 + depth - 1;
    const int lz0 = -legD / 2, lz1 = lz0 + legD - 1;
    const int torsoTop = legTop + pelvisH + torsoH;    // shoulder height
    const int headS = std::max(4, 2 * r(2.75f * Hd));  // even, so it mirrors about x = -0.5
    const int upperArm = std::max(3, r(5 * H * L));
    const int forearm = std::max(3, r(5 * H * L));
    const int armW = std::max(2, r(2 * B));

    // Bones (pivots at the joints).
    b.part("pelvis", "", -0.5f, float(legTop) + pelvisH * 0.5f, 0.0f, -0.5f, float(legTop + pelvisH), 0.0f);
    b.part("torso", "pelvis", -0.5f, float(legTop + pelvisH), 0.0f, -0.5f, float(torsoTop), 0.0f);
    b.part("head", "torso", -0.5f, float(torsoTop), 0.0f, -0.5f, float(torsoTop + headS), 0.0f);
    const float legX = float(legW) * 0.5f;
    b.partLR("leg", "pelvis", legX, float(legTop), 0.0f, legX, float(shin), 0.0f);
    b.partLR("shin", "leg.L", legX, float(shin), 0.0f, legX, 0.0f, 0.5f);
    const float armX = float(torsoHalf) + float(armW) * 0.5f;
    b.partLR("arm", "torso", armX, float(torsoTop - 1), 0.0f, armX, float(torsoTop - 1 - upperArm), 0.0f);
    b.partLR("forearm", "arm.L", armX, float(torsoTop - 1 - upperArm), 0.0f, armX,
             float(torsoTop - 1 - upperArm - forearm), 0.0f);

    // Body.
    b.boxLR("leg", 0, shin, lz0, legW - 1, legTop - 1, lz1, Trousers);
    b.boxLR("shin", 0, 2, lz0, legW - 1, shin - 1, lz1, Trousers);
    b.boxLR("shin", 0, 0, lz0, legW - 1, 1, lz1 + 1, Boots);  // boots, toes forward
    b.box("pelvis", -hipHalf, legTop, z0, hipHalf - 1, legTop + pelvisH - 1, z1,
          [&](int, int y, int) -> uint8_t { return y == legTop + pelvisH - 1 ? Boots : Trousers; });  // belt
    b.box("torso", -torsoHalf, legTop + pelvisH, z0, torsoHalf - 1, torsoTop - 1, z1,
          [&](int x, int y, int z) -> uint8_t {
              // A hi-vis vest over a shirt: stripes front and back.
              const bool stripe = (y - (legTop + pelvisH)) % 4 == 2;
              if (z == z1 && std::abs(2 * x + 1) <= 1) return Shirt;  // the opening
              return stripe ? Yellow : HiVis;
          });
    const int hx0 = -headS / 2, hx1 = headS / 2 - 1;
    const int hz0 = -(headS + 1) / 2, hz1 = hz0 + headS - 1;
    const int hy0 = torsoTop, hy1 = torsoTop + headS - 1;
    b.box("head", hx0, hy0, hz0, hx1, hy1, hz1, [&](int x, int y, int z) -> uint8_t {
        if (y == hy1 || z == hz0 || (y >= hy1 - 1 && (x == hx0 || x == hx1))) return HairDark;
        return SkinMid;
    });
    const int eyeY = hy0 + std::max(1, headS / 2);
    b.set("head", -2, eyeY, hz1, Black);
    b.set("head", 1, eyeY, hz1, Black);
    b.boxLR("arm", torsoHalf, torsoTop - upperArm, z0 + depth / 2 - 1, torsoHalf + armW - 1, torsoTop - 1,
            z0 + depth / 2, HiVis);
    b.boxLR("forearm", torsoHalf, torsoTop - upperArm - forearm, z0 + depth / 2 - 1, torsoHalf + armW - 1,
            torsoTop - upperArm - 3, z0 + depth / 2, Shirt);
    b.boxLR("forearm", torsoHalf, torsoTop - upperArm - forearm - 1, z0 + depth / 2 - 1, torsoHalf + armW - 1,
            torsoTop - upperArm - forearm + 1, z0 + depth / 2, SkinMid);  // hands
    return b.finish("human");
}

VoxelModel makeAnimal(const TemplateOptions& o) {
    Builder b;
    b.blockout = o.blockout;
    const float H = o.height, B = o.build, L = o.limbs, Hd = o.head;
    const int legW = std::max(2, r(2 * B));
    const int lower = std::max(2, r(4 * H * L));
    const int upper = std::max(2, r(4 * H * L));
    const int bodyY0 = lower + upper;
    const int bodyH = std::max(3, r(6 * B));
    const int half = std::max(legW, r(3 * B));
    const int len = std::max(6, r(16 * H));
    const int bz0 = -len / 2, bz1 = bz0 + len - 1;
    const int headS = std::max(4, 2 * r(2.5f * Hd));
    const int neckLen = std::max(2, r(3 * H));

    b.part("body", "", -0.5f, float(bodyY0) + bodyH * 0.5f, 0.0f, -0.5f, float(bodyY0) + bodyH * 0.5f, float(bz1));
    b.part("neck", "body", -0.5f, float(bodyY0 + bodyH - 2), float(bz1), -0.5f, float(bodyY0 + bodyH + neckLen - 2),
           float(bz1 + 2));
    const float hy = float(bodyY0 + bodyH + neckLen - 2);
    b.part("head", "neck", -0.5f, hy, float(bz1 + 2), -0.5f, hy + headS * 0.5f, float(bz1 + 2 + headS));
    b.part("tail", "body", -0.5f, float(bodyY0 + bodyH - 1), float(bz0), -0.5f, float(bodyY0 + bodyH + 2),
           float(bz0 - std::max(3, r(5 * L))));
    const float lx = float(half - legW) + legW * 0.5f;
    const float fz = float(bz1 - 2), bzp = float(bz0 + 2);
    b.partLR("leg_front", "body", lx, float(bodyY0), fz, lx, float(lower), fz);
    b.partLR("shin_front", "leg_front.L", lx, float(lower), fz, lx, 0.0f, fz + 0.5f);
    b.partLR("leg_back", "body", lx, float(bodyY0), bzp, lx, float(lower), bzp);
    b.partLR("shin_back", "leg_back.L", lx, float(lower), bzp, lx, 0.0f, bzp + 0.5f);

    b.box("body", -half, bodyY0, bz0, half - 1, bodyY0 + bodyH - 1, bz1, [&](int x, int y, int z) -> uint8_t {
        if (y == bodyY0 && std::abs(2 * x + 1) < half) return FurLight;  // belly
        if (y == bodyY0 + bodyH - 1 && (z & 3) == 0) return FurDark;     // back markings
        return FurBrown;
    });
    const int nz0 = bz1 - 1, nz1 = bz1 + 1;
    b.box("neck", -2, bodyY0 + bodyH - 2, nz0, 1, bodyY0 + bodyH + neckLen - 2, nz1, FurBrown);
    const int hy0 = int(hy), hz0 = bz1 + 1, hz1 = hz0 + headS - 1;
    const int hx0 = -headS / 2, hx1 = headS / 2 - 1;
    b.box("head", hx0, hy0, hz0, hx1, hy0 + headS - 1, hz1, FurBrown);
    b.box("head", -1, hy0, hz1 + 1, 0, hy0 + std::max(1, headS / 2 - 1), hz1 + 2, FurLight);  // snout
    b.set("head", -1, hy0 + std::max(1, headS / 2 - 1), hz1 + 2, NosePink);
    b.set("head", 0, hy0 + std::max(1, headS / 2 - 1), hz1 + 2, NosePink);
    b.set("head", hx0, hy0 + headS - 2, hz1, Black);
    b.set("head", hx1, hy0 + headS - 2, hz1, Black);
    b.box("head", hx0, hy0 + headS, hz0 + 1, hx0, hy0 + headS + 1, hz0 + 1, FurDark);  // ears
    b.box("head", hx1, hy0 + headS, hz0 + 1, hx1, hy0 + headS + 1, hz0 + 1, FurDark);
    const int tailLen = std::max(3, r(5 * L));
    for (int i = 0; i < tailLen; ++i) {
        b.box("tail", -1, bodyY0 + bodyH - 1 + i / 2, bz0 - 1 - i, 0, bodyY0 + bodyH - 1 + i / 2, bz0 - 1 - i,
              i == tailLen - 1 ? FurLight : FurBrown);
    }
    for (const char* side : {".L", ".R"}) {
        const bool left = side[1] == 'L';
        const int x0 = left ? half - legW : -half, x1 = left ? half - 1 : -half + legW - 1;
        const int fz0 = bz1 - 3, bz0l = bz0 + 1;
        b.box(std::string("leg_front") + side, x0, lower, fz0, x1, bodyY0 - 1, fz0 + legW - 1, FurBrown);
        b.box(std::string("shin_front") + side, x0, 0, fz0, x1, lower - 1, fz0 + legW - 1, FurBrown);
        b.box(std::string("shin_front") + side, x0, 0, fz0 + legW, x1, 0, fz0 + legW, FurDark);  // paws
        b.box(std::string("leg_back") + side, x0, lower, bz0l, x1, bodyY0 - 1, bz0l + legW - 1, FurBrown);
        b.box(std::string("shin_back") + side, x0, 0, bz0l, x1, lower - 1, bz0l + legW - 1, FurBrown);
        b.box(std::string("shin_back") + side, x0, 0, bz0l + legW, x1, 0, bz0l + legW, FurDark);
    }
    return b.finish("animal");
}

VoxelModel makeTree(const TemplateOptions& o) {
    Builder b;
    b.blockout = o.blockout;
    const float H = o.height, B = o.build, Hd = o.head, L = o.limbs;
    const int trunkH = std::max(6, r(22 * H));
    const int tr = std::max(1, r(2 * B));  // trunk half width
    const int crown = std::max(4, r(9 * Hd));
    const int branch = std::max(3, r(7 * L));
    b.part("trunk", "", -0.5f, 0.0f, -0.5f, -0.5f, float(trunkH), -0.5f);
    b.partLR("branch", "trunk", float(tr), float(trunkH * 2 / 3), -0.5f, float(tr + branch), float(trunkH * 2 / 3 + branch),
             -0.5f);
    b.part("crown", "trunk", -0.5f, float(trunkH), -0.5f, -0.5f, float(trunkH + crown), -0.5f);
    b.box("trunk", -tr - 1, 0, -tr - 1, tr, trunkH - 1, tr, [&](int x, int y, int z) -> uint8_t {
        const bool edge = (x == -tr - 1 || x == tr) && (z == -tr - 1 || z == tr);
        if (edge && y > 2) return 0;  // round the corners above the roots
        return (x + y * 3 + z * 7) % 5 == 0 ? BarkDark : Bark;
    });
    for (int i = 0; i < branch; ++i) {
        b.boxLR("branch", tr + i, trunkH * 2 / 3 + i, -1, tr + i, trunkH * 2 / 3 + i, 0, Bark);
        b.boxLR("branch", tr + i + 1, trunkH * 2 / 3 + i, -1, tr + i + 1, trunkH * 2 / 3 + i, 0, Bark);
    }
    b.boxLR("branch", tr + branch - 1, trunkH * 2 / 3 + branch - 1, -2, tr + branch + 1, trunkH * 2 / 3 + branch + 1, 1,
            Leaf);
    const float cx = -0.5f, cy = float(trunkH) + crown * 0.8f, cz = -0.5f;
    b.box("crown", -crown - 1, trunkH - 1, -crown - 1, crown, trunkH + 2 * crown, crown,
          [&](int x, int y, int z) -> uint8_t {
              const float dx = (float(x) + 0.5f - cx), dy = (float(y) + 0.5f - cy) * 1.25f, dz = (float(z) + 0.5f - cz);
              const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
              const uint32_t h = uint32_t(x * 73856093) ^ uint32_t(y * 19349663) ^ uint32_t(z * 83492791);
              if (d > float(crown) + float(h % 3) * 0.5f - 0.6f) return 0;
              return (h % 7) < 2 ? LeafDark : Leaf;
          });
    return b.finish("tree");
}

VoxelModel makeFungus(const TemplateOptions& o) {
    Builder b;
    b.blockout = o.blockout;
    const float H = o.height, B = o.build, Hd = o.head;
    const int stemH = std::max(4, r(12 * H));
    const int sr = std::max(1, r(1.5f * B));
    const int cap = std::max(3, r(7 * Hd));
    b.part("stem", "", -0.5f, 0.0f, -0.5f, -0.5f, float(stemH), -0.5f);
    b.part("cap", "stem", -0.5f, float(stemH), -0.5f, -0.5f, float(stemH + cap / 2 + 1), -0.5f);
    b.box("stem", -sr - 1, 0, -sr - 1, sr, stemH - 1, sr, [&](int x, int y, int z) -> uint8_t {
        if ((x == -sr - 1 || x == sr) && (z == -sr - 1 || z == sr)) return y < 2 ? Moss : 0;
        return FungusStem;
    });
    b.box("cap", -cap - 1, stemH - 1, -cap - 1, cap, stemH + cap, cap, [&](int x, int y, int z) -> uint8_t {
        const float dx = float(x) + 0.5f, dz = float(z) + 0.5f, dy = float(y - (stemH - 1));
        const float rr = std::sqrt(dx * dx + dz * dz);
        const float top = float(cap) * 0.75f * (1.0f - (rr / float(cap + 1)) * (rr / float(cap + 1)));
        if (rr > float(cap) + 0.6f || dy > top + 1.0f || dy < 0.0f) return 0;
        if (dy < 1.0f) return rr < float(cap) - 0.5f ? FungusStem : FungusCap;  // gills underneath
        const uint32_t h = uint32_t(x * 73856093) ^ uint32_t(y * 19349663) ^ uint32_t(z * 83492791);
        return (h % 11) == 0 ? FungusGlow : FungusCap;
    });
    return b.finish("fungus");
}

VoxelModel makeCrate(const TemplateOptions& o) {
    Builder b;
    b.blockout = o.blockout;
    const int w = std::max(3, r(5 * o.build));     // half width
    const int h = std::max(3, r(8 * o.height));
    const int d = std::max(3, r(5 * o.build));
    const int lid = std::max(1, r(1.5f * o.head));
    b.part("body", "", -0.5f, float(h) * 0.5f, -0.5f, -0.5f, float(h), -0.5f);
    b.part("lid@body", "body", -0.5f, float(h), float(-d), -0.5f, float(h + lid), float(d));
    b.box("body", -w, 0, -d, w - 1, h - 1, d - 1, [&](int x, int y, int z) -> uint8_t {
        const bool ex = x == -w || x == w - 1, ey = y == 0 || y == h - 1, ez = z == -d || z == d - 1;
        if (int(ex) + int(ey) + int(ez) >= 2) return DarkMetal;  // metal edges
        if ((ex || ez) && y % 3 == 0) return WoodDark;           // plank gaps
        return Wood;
    });
    b.box("lid@body", -w, h, -d, w - 1, h + lid - 1, d - 1, [&](int x, int, int z) -> uint8_t {
        if (x == -w || x == w - 1 || z == -d || z == d - 1) return DarkMetal;
        return Wood;
    });
    b.set("lid@body", -1, h, d, Yellow);  // a latch
    b.set("lid@body", 0, h, d, Yellow);
    VoxelModel m = b.finish("crate");
    m.parts[1].name = "lid";
    return m;
}

std::string swapSide(const std::string& n) {
    const size_t len = n.size();
    if (len >= 2 && (n[len - 2] == '.' || n[len - 2] == '_' || n[len - 2] == '-')) {
        std::string s = n;
        const char c = n[len - 1];
        if (c == 'L') s[len - 1] = 'R';
        else if (c == 'R') s[len - 1] = 'L';
        else if (c == 'l') s[len - 1] = 'r';
        else if (c == 'r') s[len - 1] = 'l';
        else return n;
        return s;
    }
    for (const auto& [a, bb] : {std::pair<const char*, const char*>{"left", "right"}, {"right", "left"},
                                {"Left", "Right"}, {"Right", "Left"}}) {
        const size_t at = n.find(a);
        if (at != std::string::npos) return n.substr(0, at) + bb + n.substr(at + std::strlen(a));
    }
    return n;
}

}  // namespace

// --- Public helpers -------------------------------------------------------------

const char* templateName(TemplateKind kind) {
    switch (kind) {
    case TemplateKind::Human: return "Human";
    case TemplateKind::Animal: return "Animal";
    case TemplateKind::Tree: return "Tree";
    case TemplateKind::Fungus: return "Fungus";
    case TemplateKind::Crate: return "Crate";
    default: return "?";
    }
}

const char* templateHint(TemplateKind kind) {
    switch (kind) {
    case TemplateKind::Human: return "Two legs, two arms with elbows and knees, a head. Walks.";
    case TemplateKind::Animal: return "Four legs, neck, head and tail. Walks on all fours.";
    case TemplateKind::Tree: return "Trunk, two branches and a crown. Stands still.";
    case TemplateKind::Fungus: return "A stem and a cap with glowing spots.";
    case TemplateKind::Crate: return "An object: a box with a lid on a hinge.";
    default: return "";
    }
}

VoxelModel makeTemplate(TemplateKind kind, const TemplateOptions& options) {
    switch (kind) {
    case TemplateKind::Animal: return makeAnimal(options);
    case TemplateKind::Tree: return makeTree(options);
    case TemplateKind::Fungus: return makeFungus(options);
    case TemplateKind::Crate: return makeCrate(options);
    default: return makeHuman(options);
    }
}

void defaultPalette(VoxelModel& model) {
    model.palette = {};
    for (size_t i = 0; i < sizeof(kPalette) / sizeof(kPalette[0]); ++i) {
        model.palette[i + 1] = {kPalette[i].r, kPalette[i].g, kPalette[i].b, kPalette[i].glow};
    }
}

int defaultPaletteSize() { return int(sizeof(kPalette) / sizeof(kPalette[0])); }

const char* toolName(Tool tool) {
    switch (tool) {
    case Tool::Paint: return "Paint";
    case Tool::Erase: return "Erase";
    case Tool::Recolour: return "Recolour";
    case Tool::Fill: return "Fill";
    case Tool::Pick: return "Pick colour";
    default: return "?";
    }
}

// --- EditModel --------------------------------------------------------------------

EditModel::EditModel() { reset(makeTemplate(TemplateKind::Human, {})); }

void EditModel::reset(VoxelModel model) {
    model_ = std::move(model);
    undo_.clear();
    redo_.clear();
    recentre();
    float lo[3], hi[3];
    model_.bounds(lo, hi);
    // Symmetric models made here mirror about x = -0.5; others about their middle.
    mirrorSum_ = int(std::lround(lo[0] + hi[0])) - 1;
    ++version_;
}

void EditModel::replace(VoxelModel model, bool push) {
    if (push) pushUndo();
    model_ = std::move(model);
    recentre();
    float lo[3], hi[3];
    model_.bounds(lo, hi);
    mirrorSum_ = int(std::lround(lo[0] + hi[0])) - 1;
}

void EditModel::recentre() {
    float lo[3], hi[3];
    model_.bounds(lo, hi);
    anchor_[0] = (lo[0] + hi[0]) * 0.5f;
    anchor_[1] = lo[1];
    anchor_[2] = (lo[2] + hi[2]) * 0.5f;
    ++version_;
}

std::vector<Mat34> EditModel::transforms(const ModelPose* pose) const {
    const size_t n = model_.parts.size();
    const Mat34 placement = Mat34::translation(-anchor_[0], -anchor_[1], -anchor_[2]);
    std::vector<Mat34> out(n, placement);
    if (pose == nullptr) return out;
    std::vector<int> state(n, 0);
    std::function<void(size_t)> solve = [&](size_t i) {
        if (state[i] == 2) return;
        state[i] = 1;
        const ModelPart& p = model_.parts[i];
        Mat34 parent = placement;
        if (p.parent >= 0 && size_t(p.parent) < n && state[size_t(p.parent)] != 1) {
            solve(size_t(p.parent));
            parent = out[size_t(p.parent)];
        }
        const Mat34 local = i < pose->local.size() ? pose->local[i] : Mat34::identity();
        out[i] = parent * Mat34::translation(p.pivot[0], p.pivot[1], p.pivot[2]) * local *
                 Mat34::translation(-p.pivot[0], -p.pivot[1], -p.pivot[2]);
        state[i] = 2;
    };
    for (size_t i = 0; i < n; ++i) solve(i);
    return out;
}

uint8_t EditModel::voxelIn(int part, const int mv[3]) const {
    if (part < 0 || size_t(part) >= model_.parts.size()) return 0;
    const ModelPart& p = model_.parts[size_t(part)];
    int c[3];
    for (int k = 0; k < 3; ++k) {
        c[k] = mv[k] - p.origin[k];
        if (c[k] < 0 || c[k] >= p.size[k]) return 0;
    }
    return p.at(c[0], c[1], c[2]);
}

int EditModel::partAt(const int mv[3], uint8_t* colour) const {
    for (size_t i = 0; i < model_.parts.size(); ++i) {
        const uint8_t v = voxelIn(int(i), mv);
        if (v != 0) {
            if (colour != nullptr) *colour = v;
            return int(i);
        }
    }
    return -1;
}

bool EditModel::raycast(const float roView[3], const float rd[3], VoxelHit& hit) const {
    if (model_.parts.empty()) return false;
    float lo[3], hi[3];
    model_.bounds(lo, hi);
    float ro[3], inv[3];
    for (int k = 0; k < 3; ++k) {
        ro[k] = roView[k] + anchor_[k];
        inv[k] = 1.0f / (std::abs(rd[k]) < 1e-7f ? 1e-7f : rd[k]);
    }
    float tIn = 0.0f, tOut = 1e30f;
    int axis = -1;
    for (int k = 0; k < 3; ++k) {
        float t0 = (lo[k] - ro[k]) * inv[k], t1 = (hi[k] - ro[k]) * inv[k];
        if (t0 > t1) std::swap(t0, t1);
        if (t0 > tIn) {
            tIn = t0;
            axis = k;
        }
        tOut = std::min(tOut, t1);
    }
    if (tOut < tIn) return false;
    int c[3], step[3];
    float tMax[3], tDelta[3];
    for (int k = 0; k < 3; ++k) {
        c[k] = int(std::floor(ro[k] + rd[k] * (tIn + 1e-4f)));
        c[k] = std::clamp(c[k], int(lo[k]), int(hi[k]) - 1);
        step[k] = rd[k] > 0.0f ? 1 : -1;
        tMax[k] = (float(c[k]) + (step[k] > 0 ? 1.0f : 0.0f) - ro[k]) * inv[k];
        tDelta[k] = std::abs(inv[k]);
    }
    float t = tIn;
    for (int i = 0; i < 2048; ++i) {
        const int part = partAt(c);
        if (part >= 0) {
            hit.part = part;
            hit.t = t;
            for (int k = 0; k < 3; ++k) {
                hit.voxel[k] = c[k];
                hit.normal[k] = 0;
            }
            if (axis >= 0) hit.normal[axis] = -step[axis];
            return true;
        }
        axis = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
        t = tMax[axis];
        c[axis] += step[axis];
        tMax[axis] += tDelta[axis];
        if (c[axis] < int(lo[axis]) || c[axis] >= int(hi[axis])) return false;
    }
    return false;
}

void EditModel::target(Tool tool, const VoxelHit& hit, int intoPart, int& part, int mv[3]) const {
    part = hit.part;
    for (int k = 0; k < 3; ++k) mv[k] = hit.voxel[k];
    if (tool == Tool::Paint) {
        for (int k = 0; k < 3; ++k) mv[k] += hit.normal[k];
        if (intoPart >= 0 && size_t(intoPart) < model_.parts.size()) part = intoPart;
    }
}

int EditModel::mirrorPart(int part) const {
    if (part < 0 || size_t(part) >= model_.parts.size()) return part;
    const std::string twin = swapSide(model_.parts[size_t(part)].name);
    if (twin == model_.parts[size_t(part)].name) return part;
    for (size_t i = 0; i < model_.parts.size(); ++i) {
        if (model_.parts[i].name == twin) return int(i);
    }
    return part;
}

bool EditModel::setVoxel(int part, const int mv[3], uint8_t colour) {
    if (part < 0 || size_t(part) >= model_.parts.size()) return false;
    ModelPart& p = model_.parts[size_t(part)];
    int c[3];
    bool inside = true;
    for (int k = 0; k < 3; ++k) {
        c[k] = mv[k] - p.origin[k];
        inside = inside && c[k] >= 0 && c[k] < p.size[k];
    }
    if (!inside) {
        if (colour == 0) return false;
        // Grow the grid to take the new voxel (at most 255 cells a side).
        int lo[3], hi[3];
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(p.origin[k], mv[k]);
            hi[k] = std::max(p.origin[k] + p.size[k], mv[k] + 1);
            if (hi[k] - lo[k] > 255) return false;
        }
        std::vector<uint8_t> grown(size_t(hi[0] - lo[0]) * size_t(hi[1] - lo[1]) * size_t(hi[2] - lo[2]), 0);
        for (int z = 0; z < p.size[2]; ++z)
            for (int y = 0; y < p.size[1]; ++y)
                for (int x = 0; x < p.size[0]; ++x) {
                    const size_t gx = size_t(x + p.origin[0] - lo[0]), gy = size_t(y + p.origin[1] - lo[1]),
                                 gz = size_t(z + p.origin[2] - lo[2]);
                    grown[(gz * size_t(hi[1] - lo[1]) + gy) * size_t(hi[0] - lo[0]) + gx] = p.at(x, y, z);
                }
        p.voxels = std::move(grown);
        for (int k = 0; k < 3; ++k) {
            p.origin[k] = lo[k];
            p.size[k] = hi[k] - lo[k];
            c[k] = mv[k] - lo[k];
        }
    }
    uint8_t& v = p.voxels[(size_t(c[2]) * size_t(p.size[1]) + size_t(c[1])) * size_t(p.size[0]) + size_t(c[0])];
    if (v == colour) return false;
    v = colour;
    ++version_;
    return true;
}

void EditModel::beginStroke() {
    pushUndo();
}

void EditModel::pushUndo() {
    undo_.push_back(snapshot());
    if (undo_.size() > 100) undo_.erase(undo_.begin());
    redo_.clear();
}

int EditModel::apply(Tool tool, const VoxelHit& hit, uint8_t colour, int radius, bool mirror, int intoPart,
                     uint8_t* picked) {
    if (hit.part < 0) return 0;
    int part, centre[3];
    target(tool, hit, intoPart, part, centre);
    if (tool == Tool::Pick) {
        const uint8_t v = voxelIn(hit.part, hit.voxel);
        if (picked != nullptr && v != 0) *picked = v;
        return 0;
    }
    int changed = 0;
    auto one = [&](int pt, const int mv[3]) {
        switch (tool) {
        case Tool::Paint:
            if (partAt(mv) < 0 && setVoxel(pt, mv, colour)) ++changed;
            break;
        case Tool::Erase:
            for (size_t i = 0; i < model_.parts.size(); ++i) {
                if (voxelIn(int(i), mv) != 0 && setVoxel(int(i), mv, 0)) ++changed;
            }
            break;
        case Tool::Recolour: {
            const int owner = partAt(mv);
            if (owner >= 0 && setVoxel(owner, mv, colour)) ++changed;
            break;
        }
        default: break;
        }
    };
    auto stroke = [&](int pt, const int c[3]) {
        if (tool == Tool::Fill) {
            // Every voxel joined to this one with the same colour, in the same part.
            const uint8_t from = voxelIn(pt, c);
            if (from == 0 || from == colour) return;
            std::vector<std::array<int, 3>> stack{{c[0], c[1], c[2]}};
            while (!stack.empty()) {
                const auto v = stack.back();
                stack.pop_back();
                if (voxelIn(pt, v.data()) != from) continue;
                if (setVoxel(pt, v.data(), colour)) ++changed;
                for (int k = 0; k < 3; ++k) {
                    for (int s = -1; s <= 1; s += 2) {
                        std::array<int, 3> n = v;
                        n[size_t(k)] += s;
                        stack.push_back(n);
                    }
                }
            }
            return;
        }
        const int rr = std::max(0, radius);
        for (int dz = -rr; dz <= rr; ++dz)
            for (int dy = -rr; dy <= rr; ++dy)
                for (int dx = -rr; dx <= rr; ++dx) {
                    if (dx * dx + dy * dy + dz * dz > rr * rr) continue;
                    const int mv[3] = {c[0] + dx, c[1] + dy, c[2] + dz};
                    one(pt, mv);
                }
    };
    stroke(part, centre);
    if (mirror) {
        const int m[3] = {mirrorSum_ - centre[0], centre[1], centre[2]};
        if (m[0] != centre[0] || mirrorPart(part) != part) {
            stroke(mirrorPart(part), m);
        }
    }
    return changed;
}

int EditModel::addPart(const std::string& name, int parent, const int mv[3], uint8_t colour) {
    ModelPart p;
    p.name = name;
    p.parent = parent;
    for (int k = 0; k < 3; ++k) {
        p.origin[k] = mv[k];
        p.size[k] = 1;
        p.pivot[k] = float(mv[k]) + 0.5f;
    }
    p.voxels.assign(1, colour == 0 ? uint8_t(1) : colour);
    model_.parts.push_back(std::move(p));
    ++version_;
    return int(model_.parts.size()) - 1;
}

void EditModel::deletePart(int part) {
    if (part < 0 || size_t(part) >= model_.parts.size() || model_.parts.size() <= 1) return;
    const int up = model_.parts[size_t(part)].parent;
    for (ModelPart& p : model_.parts) {
        if (p.parent == part) p.parent = up;
    }
    model_.parts.erase(model_.parts.begin() + part);
    for (ModelPart& p : model_.parts) {
        if (p.parent > part) --p.parent;
    }
    // A deleted root: the first part without a parent becomes the root; others hang from it.
    ++version_;
}

void EditModel::autoBones() {
    for (ModelPart& p : model_.parts) p.parent = -1;
    buildSkeleton(model_);
    ++version_;
}

void EditModel::trimPart(int part) {
    if (part < 0 || size_t(part) >= model_.parts.size()) return;
    ModelPart& p = model_.parts[size_t(part)];
    int lo[3] = {p.size[0], p.size[1], p.size[2]}, hi[3] = {-1, -1, -1};
    for (int z = 0; z < p.size[2]; ++z)
        for (int y = 0; y < p.size[1]; ++y)
            for (int x = 0; x < p.size[0]; ++x) {
                if (p.at(x, y, z) == 0) continue;
                const int c[3] = {x, y, z};
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min(lo[k], c[k]);
                    hi[k] = std::max(hi[k], c[k]);
                }
            }
    if (hi[0] < 0) return;  // empty: keep as is
    bool same = true;
    for (int k = 0; k < 3; ++k) same = same && lo[k] == 0 && hi[k] == p.size[k] - 1;
    if (same) return;
    const int ns[3] = {hi[0] - lo[0] + 1, hi[1] - lo[1] + 1, hi[2] - lo[2] + 1};
    std::vector<uint8_t> v(static_cast<size_t>(ns[0]) * size_t(ns[1]) * size_t(ns[2]));
    for (int z = 0; z < ns[2]; ++z)
        for (int y = 0; y < ns[1]; ++y)
            for (int x = 0; x < ns[0]; ++x) {
                v[(size_t(z) * size_t(ns[1]) + size_t(y)) * size_t(ns[0]) + size_t(x)] =
                    p.at(x + lo[0], y + lo[1], z + lo[2]);
            }
    p.voxels = std::move(v);
    for (int k = 0; k < 3; ++k) {
        p.origin[k] += lo[k];
        p.size[k] = ns[k];
    }
    ++version_;
}

EditModel::Snapshot EditModel::snapshot() const { return {model_.parts, model_.palette, model_.name}; }

void EditModel::restore(const Snapshot& s) {
    model_.parts = s.parts;
    model_.palette = s.palette;
    model_.name = s.name;
    ++version_;
}

bool EditModel::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(snapshot());
    restore(undo_.back());
    undo_.pop_back();
    return true;
}

bool EditModel::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(snapshot());
    restore(redo_.back());
    redo_.pop_back();
    return true;
}
