#include "voxel_model.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>

// --- Mat34 ------------------------------------------------------------------

Mat34 Mat34::translation(float x, float y, float z) {
    Mat34 r;
    r.m[3] = x;
    r.m[7] = y;
    r.m[11] = z;
    return r;
}
Mat34 Mat34::rotationY(float a) {
    const float c = std::cos(a), s = std::sin(a);
    Mat34 r;
    r.m[0] = c;
    r.m[2] = s;
    r.m[8] = -s;
    r.m[10] = c;
    return r;
}
Mat34 Mat34::rotationX(float a) {
    const float c = std::cos(a), s = std::sin(a);
    Mat34 r;
    r.m[5] = c;
    r.m[6] = -s;
    r.m[9] = s;
    r.m[10] = c;
    return r;
}
Mat34 Mat34::rotationZ(float a) {
    const float c = std::cos(a), s = std::sin(a);
    Mat34 r;
    r.m[0] = c;
    r.m[1] = -s;
    r.m[4] = s;
    r.m[5] = c;
    return r;
}
Mat34 Mat34::scale(float s) {
    Mat34 r;
    r.m[0] = r.m[5] = r.m[10] = s;
    return r;
}
Mat34 Mat34::operator*(const Mat34& b) const {
    Mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            float v = m[i * 4 + 0] * b.m[0 * 4 + j] + m[i * 4 + 1] * b.m[1 * 4 + j] + m[i * 4 + 2] * b.m[2 * 4 + j];
            if (j == 3) v += m[i * 4 + 3];
            r.m[i * 4 + j] = v;
        }
    }
    return r;
}
void Mat34::apply(const float p[3], float out[3]) const {
    for (int i = 0; i < 3; ++i) out[i] = m[i * 4] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2] + m[i * 4 + 3];
}
Mat34 Mat34::inverse() const {
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], k = m[10];
    const float A = e * k - f * h, B = -(d * k - f * g), C = d * h - e * g;
    const float det = a * A + b * B + c * C;
    const float inv = det != 0.0f ? 1.0f / det : 0.0f;
    Mat34 r;
    r.m[0] = A * inv;
    r.m[1] = -(b * k - c * h) * inv;
    r.m[2] = (b * f - c * e) * inv;
    r.m[4] = B * inv;
    r.m[5] = (a * k - c * g) * inv;
    r.m[6] = -(a * f - c * d) * inv;
    r.m[8] = C * inv;
    r.m[9] = -(a * h - b * g) * inv;
    r.m[10] = (a * e - b * d) * inv;
    for (int i = 0; i < 3; ++i) {
        r.m[i * 4 + 3] = -(r.m[i * 4] * m[3] + r.m[i * 4 + 1] * m[7] + r.m[i * 4 + 2] * m[11]);
    }
    return r;
}

// --- Model ------------------------------------------------------------------

size_t ModelPart::solidCount() const {
    return size_t(std::count_if(voxels.begin(), voxels.end(), [](uint8_t v) { return v != 0; }));
}

void VoxelModel::bounds(float lo[3], float hi[3]) const {
    for (int k = 0; k < 3; ++k) {
        lo[k] = 1e9f;
        hi[k] = -1e9f;
    }
    for (const ModelPart& p : parts) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], float(p.origin[k]));
            hi[k] = std::max(hi[k], float(p.origin[k] + p.size[k]));
        }
    }
    if (parts.empty()) {
        for (int k = 0; k < 3; ++k) lo[k] = hi[k] = 0.0f;
    }
}

size_t VoxelModel::solidCount() const {
    size_t n = 0;
    for (const ModelPart& p : parts) n += p.solidCount();
    return n;
}

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// "arm.L", "leg_r", "LegLeft", "front.leg.L" ...: which side.
int sideOf(const std::string& raw) {
    const std::string n = lower(raw);
    const size_t len = n.size();
    if (has(n, "left")) return -1;
    if (has(n, "right")) return 1;
    if (len >= 2 && (n[len - 2] == '.' || n[len - 2] == '_' || n[len - 2] == '-')) {
        if (n[len - 1] == 'l') return -1;
        if (n[len - 1] == 'r') return 1;
    }
    return 0;
}

std::string baseName(const std::string& name) {
    const size_t at = name.find('@');
    return at == std::string::npos ? name : name.substr(0, at);
}

bool isLowerLimb(const std::string& raw) {
    const std::string n = lower(baseName(raw));
    return has(n, "shin") || has(n, "calf") || has(n, "lower") || has(n, "forearm") || has(n, "foot") ||
           has(n, "paw") || has(n, "hand");
}

}  // namespace

PartRole roleFromName(const std::string& raw) {
    const std::string n = lower(baseName(raw));
    const int side = sideOf(n);
    const bool front = has(n, "front") || (has(n, "fore") && !has(n, "forearm"));
    const bool back = (has(n, "back") && !has(n, "backpack")) || has(n, "hind") || has(n, "rear");
    if (has(n, "head") || has(n, "helmet") || has(n, "skull")) return PartRole::Head;
    if (has(n, "neck")) return PartRole::Neck;
    if (has(n, "tail")) return PartRole::Tail;
    if (has(n, "leg") || has(n, "thigh") || has(n, "shin") || has(n, "calf") || has(n, "foot") || has(n, "paw")) {
        if (front) return side < 0 ? PartRole::LegFrontL : PartRole::LegFrontR;
        if (back) return side < 0 ? PartRole::LegBackL : PartRole::LegBackR;
        return side < 0 ? PartRole::LegL : PartRole::LegR;
    }
    if (has(n, "arm") || has(n, "hand") || has(n, "shoulder")) return side < 0 ? PartRole::ArmL : PartRole::ArmR;
    if (has(n, "body") || has(n, "torso") || has(n, "pelvis") || has(n, "hip") || has(n, "chest") ||
        has(n, "spine")) {
        return PartRole::Body;
    }
    return PartRole::Other;
}

bool VoxelModel::fourLegged() const {
    bool f = false, b = false;
    for (const ModelPart& p : parts) {
        const PartRole r = roleFromName(p.name);
        f = f || r == PartRole::LegFrontL || r == PartRole::LegFrontR;
        b = b || r == PartRole::LegBackL || r == PartRole::LegBackR;
    }
    return f && b;
}

// --- Skeleton ---------------------------------------------------------------

void buildSkeleton(VoxelModel& model) {
    auto& parts = model.parts;
    const int n = int(parts.size());
    if (n == 0) return;
    std::vector<bool> placed(size_t(n), false);
    // Named parents first ("child@parent").
    for (int i = 0; i < n; ++i) {
        const size_t at = parts[size_t(i)].name.find('@');
        if (at == std::string::npos) continue;
        const std::string parentName = parts[size_t(i)].name.substr(at + 1);
        for (int j = 0; j < n; ++j) {
            if (j != i && baseName(parts[size_t(j)].name) == parentName) {
                parts[size_t(i)].parent = j;
                placed[size_t(i)] = true;
            }
        }
    }
    // The root: a body part by name, else the biggest.
    int root = -1;
    const char* rootNames[] = {"pelvis", "hip", "body", "torso", "chest"};
    for (const char* rn : rootNames) {
        for (int i = 0; i < n && root < 0; ++i) {
            if (!placed[size_t(i)] && has(lower(baseName(parts[size_t(i)].name)), rn)) root = i;
        }
    }
    if (root < 0) {
        size_t best = 0;
        for (int i = 0; i < n; ++i) {
            const size_t c = parts[size_t(i)].solidCount();
            if (!placed[size_t(i)] && (root < 0 || c > best)) {
                root = i;
                best = c;
            }
        }
    }
    if (root < 0) root = 0;
    parts[size_t(root)].parent = -1;
    placed[size_t(root)] = true;

    // How much two parts touch: the volume where one, grown by a voxel on
    // every side, overlaps the other (0: apart).
    auto contact = [&](int a, int b) {
        long long v = 1;
        for (int k = 0; k < 3; ++k) {
            const int lo = std::max(parts[size_t(a)].origin[k] - 1, parts[size_t(b)].origin[k]);
            const int hi = std::min(parts[size_t(a)].origin[k] + parts[size_t(a)].size[k] + 1,
                                    parts[size_t(b)].origin[k] + parts[size_t(b)].size[k]);
            if (hi <= lo) return 0LL;
            v *= hi - lo;
        }
        return v;
    };
    // Grow the tree from the root, always adding the part that touches it
    // most (an arm beside the chest hangs from the chest, not from the hips
    // it also brushes).
    std::vector<bool> inTree(size_t(n), false);
    inTree[size_t(root)] = true;
    for (;;) {
        // Parts with a named parent join once that parent is in.
        bool changed = true;
        while (changed) {
            changed = false;
            for (int i = 0; i < n; ++i) {
                const int p = parts[size_t(i)].parent;
                if (!inTree[size_t(i)] && placed[size_t(i)] && p >= 0 && inTree[size_t(p)]) {
                    inTree[size_t(i)] = true;
                    changed = true;
                }
            }
        }
        long long best = 0;
        int child = -1, parent = -1;
        for (int i = 0; i < n; ++i) {
            if (inTree[size_t(i)] || placed[size_t(i)]) continue;
            for (int j = 0; j < n; ++j) {
                if (!inTree[size_t(j)]) continue;
                const long long c = contact(i, j);
                if (c > best) {
                    best = c;
                    child = i;
                    parent = j;
                }
            }
        }
        if (child < 0) break;
        parts[size_t(child)].parent = parent;
        placed[size_t(child)] = true;
        inTree[size_t(child)] = true;
    }
    for (int i = 0; i < n; ++i) {
        if (!placed[size_t(i)]) parts[size_t(i)].parent = root;
    }
    // A named parent chain that loops falls back to the root.
    for (int i = 0; i < n; ++i) {
        int p = parts[size_t(i)].parent, steps = 0;
        while (p >= 0 && steps <= n) {
            p = parts[size_t(p)].parent;
            ++steps;
        }
        if (steps > n) parts[size_t(i)].parent = i == root ? -1 : root;
    }

    // Pivots: the middle of where the boxes meet; limbs turn at their top
    // end, heads and necks at their bottom.
    for (int i = 0; i < n; ++i) {
        ModelPart& c = parts[size_t(i)];
        if (c.parent < 0) {
            for (int k = 0; k < 3; ++k) c.pivot[k] = float(c.origin[k]) + float(c.size[k]) * 0.5f;
            continue;
        }
        const ModelPart& p = parts[size_t(c.parent)];
        for (int k = 0; k < 3; ++k) {
            const float lo = float(std::max(c.origin[k], p.origin[k] - 1));
            const float hi = float(std::min(c.origin[k] + c.size[k], p.origin[k] + p.size[k] + 1));
            c.pivot[k] = lo <= hi ? (lo + hi) * 0.5f : float(c.origin[k]) + float(c.size[k]) * 0.5f;
        }
        const PartRole r = roleFromName(c.name);
        const float top = float(c.origin[1] + c.size[1]), bottom = float(c.origin[1]);
        switch (r) {
        case PartRole::ArmL: case PartRole::ArmR: case PartRole::LegL: case PartRole::LegR:
        case PartRole::LegFrontL: case PartRole::LegFrontR: case PartRole::LegBackL: case PartRole::LegBackR:
            c.pivot[1] = std::max(bottom, top - 1.0f);
            for (int k : {0, 2}) c.pivot[k] = float(c.origin[k]) + float(c.size[k]) * 0.5f;
            break;
        case PartRole::Head: case PartRole::Neck:
            c.pivot[1] = bottom + 0.5f;
            break;
        default: break;
        }
    }
}

// --- MagicaVoxel .vox ---------------------------------------------------------

namespace {

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    int32_t i32() {
        if (end - p < 4) {
            ok = false;
            return 0;
        }
        int32_t v;
        std::memcpy(&v, p, 4);
        p += 4;
        return v;
    }
    std::string str() {
        const int32_t n = i32();
        if (n < 0 || end - p < n) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p), size_t(n));
        p += n;
        return s;
    }
    std::map<std::string, std::string> dict() {
        std::map<std::string, std::string> d;
        const int32_t n = i32();
        for (int32_t i = 0; i < n && ok; ++i) {
            std::string k = str();
            d[k] = str();
        }
        return d;
    }
};

struct VoxShape {
    int size[3] = {};
    std::vector<std::array<uint8_t, 4>> voxels;  // x, y, z, colour index
};
struct VoxNode {
    enum Kind { Transform, Group, Shape } kind = Transform;
    std::string name;
    int t[3] = {};
    bool rotated = false;
    std::vector<int> children;  // node ids (transform: one child)
    std::vector<int> models;    // shape: model ids
};

bool readFile(const std::string& path, std::vector<uint8_t>& out, std::string& error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "cannot open " + path;
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

}  // namespace

bool loadVox(const std::string& path, VoxelModel& model, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!readFile(path, bytes, error)) return false;
    if (bytes.size() < 20 || std::memcmp(bytes.data(), "VOX ", 4) != 0) {
        error = path + " is not a MagicaVoxel .vox file";
        return false;
    }
    std::vector<VoxShape> shapes;
    std::map<int, VoxNode> nodes;
    std::array<uint32_t, 256> rgba{};
    bool haveRgba = false;
    std::array<uint8_t, 256> emit{};

    Reader top{bytes.data() + 8, bytes.data() + bytes.size()};
    // MAIN: no content, every other chunk is its child.
    char id[4];
    std::memcpy(id, top.p, 4);
    top.p += 4;
    const int32_t mainContent = top.i32();
    top.i32();
    if (std::memcmp(id, "MAIN", 4) != 0 || !top.ok) {
        error = path + ": no MAIN chunk";
        return false;
    }
    top.p += mainContent;
    while (top.ok && top.end - top.p >= 12) {
        std::memcpy(id, top.p, 4);
        top.p += 4;
        const int32_t content = top.i32();
        const int32_t children = top.i32();
        if (content < 0 || children < 0 || top.end - top.p < int64_t(content) + children) {
            error = path + ": chunk runs past the end of the file";
            return false;
        }
        Reader r{top.p, top.p + content};
        const std::string chunk(id, 4);
        if (chunk == "SIZE") {
            VoxShape s;
            s.size[0] = r.i32();
            s.size[1] = r.i32();
            s.size[2] = r.i32();
            shapes.push_back(s);
        } else if (chunk == "XYZI") {
            if (shapes.empty()) {
                error = path + ": XYZI before SIZE";
                return false;
            }
            const int32_t count = r.i32();
            if (count < 0 || r.end - r.p < int64_t(count) * 4) {
                error = path + ": bad XYZI chunk";
                return false;
            }
            auto& v = shapes.back().voxels;
            v.resize(size_t(count));
            std::memcpy(v.data(), r.p, size_t(count) * 4);
        } else if (chunk == "RGBA") {
            if (content >= 1024) {
                std::memcpy(rgba.data(), r.p, 1024);
                haveRgba = true;
            }
        } else if (chunk == "MATL") {
            const int32_t mid = r.i32();
            auto d = r.dict();
            if (mid > 0 && mid < 256 && d["_type"] == "_emit") {
                const float e = d.count("_emit") ? float(std::atof(d["_emit"].c_str())) : 1.0f;
                const float flux = d.count("_flux") ? float(std::atof(d["_flux"].c_str())) : 0.0f;
                emit[size_t(mid)] = uint8_t(std::clamp((e * (1.0f + flux)) * 255.0f, 1.0f, 255.0f));
            }
        } else if (chunk == "nTRN") {
            const int32_t nid = r.i32();
            VoxNode node;
            auto attr = r.dict();
            node.name = attr.count("_name") ? attr["_name"] : "";
            node.children.push_back(r.i32());
            r.i32();  // reserved
            r.i32();  // layer
            const int32_t frames = r.i32();
            for (int32_t f = 0; f < frames && r.ok; ++f) {
                auto fd = r.dict();
                if (f == 0 && fd.count("_t")) {
                    const std::string& t = fd["_t"];
                    const char* c = t.c_str();
                    char* e = nullptr;
                    for (int k = 0; k < 3; ++k) {
                        node.t[k] = int(std::strtol(c, &e, 10));
                        c = e;
                    }
                }
                if (f == 0 && fd.count("_r") && std::atoi(fd["_r"].c_str()) != 4) node.rotated = true;
            }
            node.kind = VoxNode::Transform;
            nodes[nid] = node;
        } else if (chunk == "nGRP") {
            const int32_t nid = r.i32();
            VoxNode node;
            node.kind = VoxNode::Group;
            r.dict();
            const int32_t count = r.i32();
            for (int32_t i = 0; i < count && r.ok; ++i) node.children.push_back(r.i32());
            nodes[nid] = node;
        } else if (chunk == "nSHP") {
            const int32_t nid = r.i32();
            VoxNode node;
            node.kind = VoxNode::Shape;
            r.dict();
            const int32_t count = r.i32();
            for (int32_t i = 0; i < count && r.ok; ++i) {
                node.models.push_back(r.i32());
                r.dict();
            }
            nodes[nid] = node;
        }
        if (!r.ok) {
            error = path + ": bad " + chunk + " chunk";
            return false;
        }
        top.p += content + children;
    }
    if (shapes.empty()) {
        error = path + ": no models in the file";
        return false;
    }

    // Placed shapes: model id, translation (MagicaVoxel axes) and name.
    struct Placed {
        int model;
        int t[3];
        std::string name;
    };
    std::vector<Placed> placed;
    bool rotated = false;
    std::function<void(int, const int*, const std::string&, int)> walk = [&](int nid, const int* t,
                                                                             const std::string& name, int depth) {
        auto it = nodes.find(nid);
        if (it == nodes.end() || depth > 64) return;
        const VoxNode& node = it->second;
        if (node.kind == VoxNode::Transform) {
            const int nt[3] = {t[0] + node.t[0], t[1] + node.t[1], t[2] + node.t[2]};
            rotated = rotated || node.rotated;
            for (int c : node.children) walk(c, nt, node.name.empty() ? name : node.name, depth + 1);
        } else if (node.kind == VoxNode::Group) {
            for (int c : node.children) walk(c, t, name, depth + 1);
        } else {
            for (int m : node.models) placed.push_back({m, {t[0], t[1], t[2]}, name});
        }
    };
    const int zero[3] = {0, 0, 0};
    if (!nodes.empty()) walk(0, zero, "", 0);
    if (rotated) {
        error = path + ": rotated shapes are not supported yet (reset their rotation in MagicaVoxel)";
        return false;
    }
    if (placed.empty()) {
        for (int i = 0; i < int(shapes.size()); ++i) placed.push_back({i, {0, 0, 0}, ""});
    }

    model = VoxelModel{};
    {
        std::string base = path;
        const size_t slash = base.find_last_of("/\\");
        if (slash != std::string::npos) base = base.substr(slash + 1);
        const size_t dot = base.rfind('.');
        model.name = dot == std::string::npos ? base : base.substr(0, dot);
    }
    for (int i = 1; i < 256; ++i) {
        // RGBA entry k is the colour of index k + 1.
        const uint32_t c = haveRgba ? rgba[size_t(i - 1)] : 0xff808080u;
        PaletteEntry& e = model.palette[size_t(i)];
        e.r = uint8_t(c);
        e.g = uint8_t(c >> 8);
        e.b = uint8_t(c >> 16);
        e.emissive = emit[size_t(i)];
    }
    int unnamed = 0;
    for (const Placed& pl : placed) {
        if (pl.model < 0 || pl.model >= int(shapes.size())) continue;
        const VoxShape& s = shapes[size_t(pl.model)];
        if (s.voxels.empty()) continue;
        // MagicaVoxel puts a model's middle (size / 2, rounded down) at its translation.
        // To y-up: engine (x, y, z) = (x, z, -y - 1) for a cell.
        int lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
        std::vector<std::array<int, 4>> cells;
        cells.reserve(s.voxels.size());
        for (const auto& v : s.voxels) {
            const int vx = pl.t[0] + v[0] - s.size[0] / 2;
            const int vy = pl.t[1] + v[1] - s.size[1] / 2;
            const int vz = pl.t[2] + v[2] - s.size[2] / 2;
            const std::array<int, 4> c = {vx, vz, -vy - 1, int(v[3])};
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], c[size_t(k)]);
                hi[k] = std::max(hi[k], c[size_t(k)] + 1);
            }
            cells.push_back(c);
        }
        ModelPart part;
        part.name = pl.name.empty() ? "part" + std::to_string(unnamed++) : pl.name;
        for (int k = 0; k < 3; ++k) {
            part.origin[k] = lo[k];
            part.size[k] = hi[k] - lo[k];
            if (part.size[k] > 255) {
                error = path + ": part " + part.name + " is more than 255 voxels across";
                return false;
            }
        }
        part.voxels.assign(size_t(part.size[0]) * size_t(part.size[1]) * size_t(part.size[2]), 0);
        for (const auto& c : cells) {
            const size_t idx = (size_t(c[2] - lo[2]) * size_t(part.size[1]) + size_t(c[1] - lo[1])) * size_t(part.size[0]) +
                               size_t(c[0] - lo[0]);
            part.voxels[idx] = uint8_t(c[3]);
        }
        model.parts.push_back(std::move(part));
    }
    if (model.parts.empty()) {
        error = path + ": every model is empty";
        return false;
    }
    buildSkeleton(model);
    return true;
}

// --- .fvm ---------------------------------------------------------------------

namespace {

constexpr uint32_t kFvmVersion = 1;

void put32(std::vector<uint8_t>& o, uint32_t v) {
    for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i)));
}
void putF(std::vector<uint8_t>& o, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    put32(o, v);
}
void putStr(std::vector<uint8_t>& o, const std::string& s) {
    put32(o, uint32_t(s.size()));
    o.insert(o.end(), s.begin(), s.end());
}

}  // namespace

bool saveFvm(const std::string& path, const VoxelModel& model, std::string& error) {
    std::vector<uint8_t> o = {'F', 'V', 'M', '1'};
    put32(o, kFvmVersion);
    putStr(o, model.name);
    putF(o, model.voxelMetres);
    for (const PaletteEntry& e : model.palette) {
        o.push_back(e.r);
        o.push_back(e.g);
        o.push_back(e.b);
        o.push_back(e.emissive);
    }
    put32(o, uint32_t(model.parts.size()));
    for (const ModelPart& p : model.parts) {
        putStr(o, p.name);
        put32(o, uint32_t(p.parent));
        for (int k = 0; k < 3; ++k) put32(o, uint32_t(p.origin[k]));
        for (int k = 0; k < 3; ++k) put32(o, uint32_t(p.size[k]));
        for (int k = 0; k < 3; ++k) putF(o, p.pivot[k]);
        // Runs: (length - 1, value), at most 256 long.
        std::vector<uint8_t> rle;
        for (size_t i = 0; i < p.voxels.size();) {
            size_t run = 1;
            while (i + run < p.voxels.size() && run < 256 && p.voxels[i + run] == p.voxels[i]) ++run;
            rle.push_back(uint8_t(run - 1));
            rle.push_back(p.voxels[i]);
            i += run;
        }
        put32(o, uint32_t(rle.size()));
        o.insert(o.end(), rle.begin(), rle.end());
    }
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        error = "cannot write " + path;
        return false;
    }
    f.write(reinterpret_cast<const char*>(o.data()), std::streamsize(o.size()));
    if (!f) {
        error = "write failed: " + path;
        return false;
    }
    return true;
}

bool loadFvm(const std::string& path, VoxelModel& model, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!readFile(path, bytes, error)) return false;
    if (bytes.size() < 8 || std::memcmp(bytes.data(), "FVM1", 4) != 0) {
        error = path + " is not an .fvm model";
        return false;
    }
    Reader r{bytes.data() + 4, bytes.data() + bytes.size()};
    const uint32_t version = uint32_t(r.i32());
    if (version != kFvmVersion) {
        error = path + ": unknown .fvm version " + std::to_string(version);
        return false;
    }
    VoxelModel m;
    m.name = r.str();
    {
        const int32_t s = r.i32();
        std::memcpy(&m.voxelMetres, &s, 4);
        if (!(m.voxelMetres > 0.001f && m.voxelMetres < 10.0f)) r.ok = false;
    }
    if (r.end - r.p < 1024) {
        error = path + ": truncated";
        return false;
    }
    for (PaletteEntry& e : m.palette) {
        e.r = r.p[0];
        e.g = r.p[1];
        e.b = r.p[2];
        e.emissive = r.p[3];
        r.p += 4;
    }
    const int32_t count = r.i32();
    if (count < 0 || count > 4096) r.ok = false;
    for (int32_t i = 0; i < count && r.ok; ++i) {
        ModelPart p;
        p.name = r.str();
        p.parent = r.i32();
        for (int k = 0; k < 3; ++k) p.origin[k] = r.i32();
        for (int k = 0; k < 3; ++k) p.size[k] = r.i32();
        for (int k = 0; k < 3; ++k) {
            const int32_t v = r.i32();
            std::memcpy(&p.pivot[k], &v, 4);
        }
        for (int k = 0; k < 3; ++k) {
            if (p.size[k] < 1 || p.size[k] > 255) r.ok = false;
        }
        if (p.parent < -1 || p.parent >= count) r.ok = false;
        const int32_t rleBytes = r.i32();
        if (!r.ok || rleBytes < 0 || r.end - r.p < rleBytes) {
            r.ok = false;
            break;
        }
        const size_t n = size_t(p.size[0]) * size_t(p.size[1]) * size_t(p.size[2]);
        p.voxels.reserve(n);
        for (int32_t j = 0; j + 1 < rleBytes; j += 2) p.voxels.insert(p.voxels.end(), size_t(r.p[j]) + 1, r.p[j + 1]);
        r.p += rleBytes;
        if (p.voxels.size() != n) r.ok = false;
        m.parts.push_back(std::move(p));
    }
    if (!r.ok || m.parts.empty()) {
        error = path + ": damaged .fvm";
        return false;
    }
    model = std::move(m);
    return true;
}

bool loadModel(const std::string& path, VoxelModel& model, std::string& error) {
    const std::string ext = lower(path.size() >= 4 ? path.substr(path.size() - 4) : path);
    if (ext == ".fvm") return loadFvm(path, model, error);
    return loadVox(path, model, error);
}

// --- Animation ------------------------------------------------------------------

ModelPose animate(const VoxelModel& model, float speed, float phase, float look, float time) {
    ModelPose pose;
    pose.local.assign(model.parts.size(), Mat34::identity());
    const bool quad = model.fourLegged();
    // Stride: up to ~35 degrees at a run; standing still the limbs hang.
    const float stride = std::min(0.6f, speed * 0.32f);
    const float s = std::sin(phase);
    const float bend = std::max(0.0f, -std::cos(phase));
    float bob = speed > 0.05f ? std::abs(std::sin(phase)) * std::min(1.0f, speed * 0.4f)
                              : 0.25f * (0.5f + 0.5f * std::sin(time * 1.7f));  // breathing
    for (size_t i = 0; i < model.parts.size(); ++i) {
        const ModelPart& p = model.parts[i];
        const PartRole role = roleFromName(p.name);
        const bool lowerLimb = isLowerLimb(p.name);
        float swing = 0.0f;  // about x: positive moves the far end backwards (towards -z)
        switch (role) {
        case PartRole::LegL: swing = quad ? 0.0f : s * stride; break;
        case PartRole::LegR: swing = quad ? 0.0f : -s * stride; break;
        case PartRole::ArmL: swing = -s * stride * 0.8f; break;
        case PartRole::ArmR: swing = s * stride * 0.8f; break;
        case PartRole::LegFrontL: case PartRole::LegBackR: swing = s * stride; break;
        case PartRole::LegFrontR: case PartRole::LegBackL: swing = -s * stride; break;
        default: break;
        }
        Mat34 r = Mat34::rotationX(lowerLimb ? -bend * stride * 0.9f : swing);
        if (role == PartRole::Head) {
            r = Mat34::rotationY(look) * Mat34::rotationX(0.06f * std::sin(time * 1.3f) + (speed > 0.05f ? 0.04f * s : 0.0f));
        } else if (role == PartRole::Tail) {
            r = Mat34::rotationY(0.35f * std::sin(time * (speed > 0.05f ? 6.0f : 2.5f))) * Mat34::rotationX(-0.15f);
        } else if (p.parent < 0) {
            // The root carries the bob (model voxels) and a slight sway.
            r = Mat34::translation(0.0f, bob, 0.0f) * Mat34::rotationZ(0.03f * s * std::min(1.0f, speed));
        }
        pose.local[i] = r;
    }
    return pose;
}

std::vector<Mat34> partTransforms(const VoxelModel& model, const ModelPose& pose, const float position[3], float yaw,
                                  float worldVoxelMetres) {
    const float worldVoxelsPerModelVoxel = model.voxelMetres / worldVoxelMetres;
    float lo[3], hi[3];
    model.bounds(lo, hi);
    // Model voxels -> world voxels: the underside's middle at position.
    const Mat34 placement = Mat34::translation(position[0], position[1], position[2]) * Mat34::rotationY(yaw) *
                            Mat34::scale(worldVoxelsPerModelVoxel) *
                            Mat34::translation(-(lo[0] + hi[0]) * 0.5f, -lo[1], -(lo[2] + hi[2]) * 0.5f);
    const size_t n = model.parts.size();
    std::vector<Mat34> out(n);
    std::vector<int> state(n, 0);  // 0 to do, 1 doing, 2 done
    std::function<void(size_t)> solve = [&](size_t i) {
        if (state[i] == 2) return;
        state[i] = 1;
        const ModelPart& p = model.parts[i];
        Mat34 parent = placement;
        if (p.parent >= 0 && size_t(p.parent) < n && state[size_t(p.parent)] != 1) {
            solve(size_t(p.parent));
            parent = out[size_t(p.parent)];
        }
        const Mat34 local = i < pose.local.size() ? pose.local[i] : Mat34::identity();
        out[i] = parent * Mat34::translation(p.pivot[0], p.pivot[1], p.pivot[2]) * local *
                 Mat34::translation(-p.pivot[0], -p.pivot[1], -p.pivot[2]);
        state[i] = 2;
    };
    for (size_t i = 0; i < n; ++i) solve(i);
    return out;
}
