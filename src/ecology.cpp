#include "ecology.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <type_traits>

namespace {

constexpr float kPi = 3.14159265f;
constexpr uint8_t kMoss = 11;
constexpr uint8_t kLava = 3;
// Seconds over which moss samples fade from memory.
constexpr float kMossMemory = 12.0f;
// Light cells looked at per voxel and tick by the plants pass (PLANT_SAMPLES / 64), times ticks a second.
constexpr float kVisitsPerVoxelSecond = 2.0f / 64.0f * 30.0f;
constexpr int kMossCell = 20;  // voxels (4 m)

float wrapAngle(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}
int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
long long cellKey(int cx, int cy, int cz) {
    return (static_cast<long long>(cx & 0x1fffff) << 42) | (static_cast<long long>(cy & 0x1fffff) << 21) |
           static_cast<long long>(cz & 0x1fffff);
}
float dist3(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}
float distXZ(const float a[3], const float b[3]) { return std::hypot(a[0] - b[0], a[2] - b[2]); }
float yawTo(const float from[3], const float to[3]) { return std::atan2(to[0] - from[0], to[2] - from[2]); }

// Building models from boxes of palette colours, one part per name.
struct Builder {
    VoxelModel model;
    std::vector<std::string> names;
    std::vector<std::map<std::array<int, 3>, uint8_t>> cells;

    std::map<std::array<int, 3>, uint8_t>& part(const std::string& name) {
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i] == name) return cells[i];
        }
        names.push_back(name);
        cells.emplace_back();
        return cells.back();
    }
    template <class F>
    void box(const std::string& name, int x0, int y0, int z0, int x1, int y1, int z1, F paint) {
        auto& p = part(name);
        for (int x = x0; x <= x1; ++x) {
            for (int y = y0; y <= y1; ++y) {
                for (int z = z0; z <= z1; ++z) {
                    uint8_t c = 0;
                    if constexpr (std::is_invocable_v<F, int, int, int>) {
                        c = uint8_t(paint(x, y, z));
                    } else {
                        c = uint8_t(paint);
                    }
                    if (c != 0) p[{x, y, z}] = c;
                }
            }
        }
    }
    void colour(int index, uint8_t r, uint8_t g, uint8_t b, uint8_t glow = 0) {
        model.palette[size_t(index)] = {r, g, b, glow};
    }
    VoxelModel finish() {
        for (size_t i = 0; i < names.size(); ++i) {
            ModelPart p;
            p.name = names[i];
            int lo[3] = {1 << 20, 1 << 20, 1 << 20}, hi[3] = {-(1 << 20), -(1 << 20), -(1 << 20)};
            for (const auto& [at, c] : cells[i]) {
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min(lo[k], at[size_t(k)]);
                    hi[k] = std::max(hi[k], at[size_t(k)]);
                }
            }
            for (int k = 0; k < 3; ++k) {
                p.origin[k] = lo[k];
                p.size[k] = hi[k] - lo[k] + 1;
            }
            p.voxels.assign(size_t(p.size[0]) * size_t(p.size[1]) * size_t(p.size[2]), 0);
            for (const auto& [at, c] : cells[i]) {
                const size_t x = size_t(at[0] - lo[0]), y = size_t(at[1] - lo[1]), z = size_t(at[2] - lo[2]);
                p.voxels[(z * size_t(p.size[1]) + y) * size_t(p.size[0]) + x] = c;
            }
            model.parts.push_back(std::move(p));
        }
        buildSkeleton(model);
        return model;
    }
};

uint32_t hashi(int x, int y, int z) {
    uint32_t h = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z) * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    return h ^ (h >> 15);
}

// A pale, eyeless moss grazer about half a metre long: a low segmented
// shell with faint glowing specks (the moss it eats), six legs, feelers.
VoxelModel makeGrazer() {
    Builder b;
    b.model.name = "grazer";
    b.model.voxelMetres = 0.05f;
    enum : uint8_t { SHELL = 1, SHELL2, UNDER, GLOW, MANDIBLE, LEG, FEELER, SHELL3 };
    b.colour(SHELL, 122, 118, 104);
    b.colour(SHELL2, 98, 95, 84);
    b.colour(SHELL3, 140, 134, 116);
    b.colour(UNDER, 66, 63, 56);
    b.colour(GLOW, 70, 232, 190, 110);
    b.colour(MANDIBLE, 40, 35, 30);
    b.colour(LEG, 82, 77, 67);
    b.colour(FEELER, 132, 126, 110);
    // Shell: segments across, highest along the middle.
    b.box("body", -3, 2, -5, 3, 5, 5, [](int x, int y, int z) -> uint8_t {
        const int ax = std::abs(x);
        if (y == 5 && ax > 1) return 0;
        if (y == 4 && ax > 2) return 0;
        if (y == 2) return UNDER;
        if (y == 5 && ax == 1 && (z == -3 || z == 0 || z == 3)) return GLOW;
        const int seg = (z + 6) / 2;
        return seg % 2 == 0 ? SHELL : ((hashi(x, y, z) & 3) == 0 ? SHELL3 : SHELL2);
    });
    b.box("body", -2, 2, -7, 2, 3, -6, SHELL2);  // tail plate
    b.box("head", -2, 2, 6, 2, 4, 8, [](int x, int y, int z) -> uint8_t {
        if (y == 4 && std::abs(x) == 2) return 0;
        return y == 2 ? UNDER : (z == 8 && y == 3 ? SHELL3 : SHELL);
    });
    for (int s : {-1, 1}) {
        b.box("head", 2 * s, 2, 9, 2 * s, 2, 9, MANDIBLE);
        b.box("head", 1 * s, 2, 9, 1 * s, 2, 10, MANDIBLE);
        b.box("head", 1 * s, 4, 9, 1 * s, 4, 9, FEELER);
        b.box("head", 2 * s, 5, 10, 2 * s, 5, 11, FEELER);
        b.box("head", 3 * s, 5, 12, 3 * s, 5, 12, FEELER);
    }
    // Legs: front, middle (moving with the back pair) and back, each side.
    const struct {
        const char* name;
        int x, z;
    } legs[] = {{"leg.front.L", -4, 3},   {"leg.front.R", 4, 3},  {"leg.back.mid.L", -4, 0},
                {"leg.back.mid.R", 4, 0}, {"leg.back.L", -4, -3}, {"leg.back.R", 4, -3}};
    for (const auto& l : legs) {
        const int out = l.x < 0 ? -1 : 1;
        b.box(l.name, l.x, 1, l.z, l.x, 3, l.z, LEG);
        b.box(l.name, l.x + out, 0, l.z, l.x + out, 1, l.z, LEG);
    }
    return b.finish();
}

// The stalker: a lean, grey-pale hunter on long jointed limbs, under a metre
// at the shoulder, hunched forward, with a long low eyeless head, a dark
// jaw full of teeth and two small pits that catch the light.
VoxelModel makeStalker() {
    Builder b;
    b.model.name = "stalker";
    enum : uint8_t { SKIN = 1, SKIN2, DARK, MOUTH, TOOTH, EYE, SPINE, CLAW, SKIN3 };
    b.colour(SKIN, 112, 106, 100);
    b.colour(SKIN2, 86, 81, 77);
    b.colour(SKIN3, 128, 121, 112);
    b.colour(DARK, 44, 40, 38);
    b.colour(MOUTH, 78, 15, 13);
    b.colour(TOOTH, 176, 166, 146);
    b.colour(EYE, 255, 150, 70, 140);
    b.colour(SPINE, 64, 60, 58);
    b.colour(CLAW, 30, 27, 25);
    auto mottled = [](int x, int y, int z) -> uint8_t {
        const uint32_t h = hashi(x, y, z) & 15u;
        return h < 3 ? SKIN2 : (h == 3 ? SKIN3 : SKIN);
    };
    // Body: hips low, shoulders high, rounded, ribs down the sides.
    b.box("body", -3, 8, -8, 3, 13, 6, [&](int x, int y, int z) -> uint8_t {
        const int ax = std::abs(x);
        const int top = 12 + (z > -2 ? 1 : 0);
        if (y > top) return 0;
        if (ax == 3 && (y == 8 || y == top)) return 0;
        if (ax == 3 && z > -3 && z < 6 && (z & 1) == 0) return SKIN2;  // ribs
        return y == 8 ? SKIN2 : mottled(x, y, z);
    });
    b.box("body", -2, 13, -1, 2, 14, 6, mottled);  // the hunched shoulders
    b.box("body", 0, 13, -7, 0, 15, 5, [](int, int y, int z) -> uint8_t {
        if (y == 13 && z > -2) return 0;
        if (y == 15 && (z & 1) != 0) return 0;
        return y == 15 || z < -1 ? SPINE : 0;
    });
    b.box("neck", -1, 10, 7, 1, 13, 9, mottled);
    b.box("head", -2, 9, 10, 2, 13, 18, [&](int x, int y, int z) -> uint8_t {
        const int ax = std::abs(x);
        if (y == 13 && (ax == 2 || z > 14)) return 0;
        if (z == 18 && (y >= 12 || ax == 2)) return 0;
        if (y == 9 && z >= 13) return ax == 2 ? TOOTH : MOUTH;  // the jaw's gap
        if (ax == 2 && y == 12 && z == 12) return EYE;           // pits that catch light
        if (ax == 2 && y == 11 && z == 12) return DARK;
        return mottled(x, y, z);
    });
    b.box("head", -1, 8, 12, 1, 8, 17, [](int x, int, int z) -> uint8_t {  // lower jaw
        return (z & 1) == 0 && std::abs(x) == 1 ? TOOTH : DARK;
    });
    // Jointed limbs: a thigh from the body, a shin that bends, long claws.
    const struct {
        const char* upper;
        const char* lower;
        int x, z, shinZ;
    } legs[] = {{"leg.front.L", "leg.front.lower.L", -5, 3, 4},
                {"leg.front.R", "leg.front.lower.R", 4, 3, 4},
                {"leg.back.L", "leg.back.lower.L", -5, -7, -8},
                {"leg.back.R", "leg.back.lower.R", 4, -7, -8}};
    for (const auto& l : legs) {
        b.box(l.upper, l.x, 5, l.z, l.x + 1, 11, l.z + 1, mottled);
        b.box(l.lower, l.x, 1, l.shinZ, l.x + 1, 4, l.shinZ + 1, SKIN2);
        b.box(l.lower, l.x, 0, l.shinZ - 1, l.x + 1, 0, l.shinZ + 2, CLAW);
        b.box(l.lower, l.x, 0, l.shinZ + 3, l.x + 1, 0, l.shinZ + 3, [&](int x, int, int) -> uint8_t {
            return (x & 1) == 0 ? CLAW : 0;
        });
    }
    b.box("tail", 0, 9, -17, 0, 10, -9, [](int, int y, int z) -> uint8_t {
        if (z < -13 && y == 10) return 0;
        return SKIN2;
    });
    return b.finish();
}

int headPart(const VoxelModel& m) {
    for (size_t i = 0; i < m.parts.size(); ++i) {
        if (roleFromName(m.parts[i].name) == PartRole::Head) return int(i);
    }
    return -1;
}

}  // namespace

bool Ecology::init(Engine& engine, std::string& error) {
    grazerModel_ = makeGrazer();
    stalkerModel_ = makeStalker();
    grazerId_ = engine.addModel(grazerModel_, error);
    if (grazerId_ < 0) return false;
    stalkerId_ = engine.addModel(stalkerModel_, error);
    if (stalkerId_ < 0) return false;
    headPart_[0] = headPart(grazerModel_);
    headPart_[1] = headPart(stalkerModel_);
    return true;
}

void Ecology::newCreature(Kind kind, const float feet[3], float yaw) {
    Creature c;
    c.kind = kind;
    c.id = nextId_++;
    if (kind == Kind::Grazer) {
        c.body.halfWidth = 0.14f;
        c.body.height = 0.3f;
        c.body.stepUp = 0.25f;
        c.state = State::Wander;
    } else {
        c.body.halfWidth = 0.3f;
        c.body.height = 1.0f;
        c.body.stepUp = 0.5f;
        c.state = State::Hunt;
    }
    for (int k = 0; k < 3; ++k) c.body.pos[k] = feet[k];
    c.yaw = c.targetYaw = yaw;
    c.phase = uniform(0.0f, 2.0f * kPi);
    c.think = uniform(0.0f, 0.5f);
    c.sound = uniform(2.0f, 8.0f);
    list_.push_back(c);
}

void Ecology::spawnGrazer(const float feet[3]) { newCreature(Kind::Grazer, feet, uniform(-kPi, kPi)); }
void Ecology::spawnStalker(const float feet[3]) { newCreature(Kind::Stalker, feet, uniform(-kPi, kPi)); }

bool Ecology::takeShove(float out[3]) {
    if (!hasShove_) return false;
    for (int k = 0; k < 3; ++k) out[k] = shove_[k];
    hasShove_ = false;
    return true;
}

Ecology::Creature* Ecology::byId(int id) {
    for (Creature& c : list_) {
        if (c.id == id && !c.dead) return &c;
    }
    return nullptr;
}

bool Ecology::nearBeacon(const float pos[3], float metres) const {
    for (const auto& b : beacons_) {
        if (dist3(pos, b.data()) < metres) return true;
    }
    return false;
}

bool Ecology::inView(const Player& p, const float pos[3], float maxM, float cosMin) const {
    float d[3] = {pos[0] - p.eye[0], pos[1] + 0.3f - p.eye[1], pos[2] - p.eye[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len > maxM) return false;
    if (len < 1e-3f) return true;
    return (d[0] * p.forward[0] + d[1] * p.forward[1] + d[2] * p.forward[2]) / len > cosMin;
}

bool Ecology::litByLamp(const Player& p, const float pos[3]) const {
    return p.lamp && lamp_ > 0.5f && inView(p, pos, p.lampRangeM * 0.75f, p.lampCos);
}

const Nearby* Ecology::boxFor(const Creature& c, const Engine& engine) const {
    const float feet[3] = {c.body.pos[0] / vs_, c.body.pos[1] / vs_, c.body.pos[2] / vs_};
    const float head[3] = {feet[0], feet[1] + c.body.height / vs_ + 2.0f, feet[2]};
    const float below[3] = {feet[0], feet[1] - 3.0f, feet[2]};
    auto fits = [&](const Nearby& n) { return n.holds(feet, 5.0f) && n.holds(head, 1.0f) && n.holds(below, 0.5f); };
    if (fits(engine.nearby())) return &engine.nearby();
    for (const Nearby& n : engine.creatureBoxes()) {
        if (fits(n)) return &n;
    }
    return nullptr;
}

// Moss within reach of a grazer: floor moss with room above it, the nearest
// that no other grazer is after.
bool Ecology::findMoss(Creature& c, const Nearby& box) const {
    const int fx = int(std::floor(c.body.pos[0] / vs_)), fy = int(std::floor(c.body.pos[1] / vs_)),
              fz = int(std::floor(c.body.pos[2] / vs_));
    float best = 1e9f;
    bool found = false;
    for (int dy = -4; dy <= 3; ++dy) {
        for (int dz = -11; dz <= 11; ++dz) {
            for (int dx = -11; dx <= 11; ++dx) {
                const int x = fx + dx, y = fy - 1 + dy, z = fz + dz;
                if ((box.at(x, y, z) & 63) != kMoss) continue;
                const uint8_t a1 = box.at(x, y + 1, z), a2 = box.at(x, y + 2, z);
                if (a1 != 0 || a2 != 0) continue;  // open, dry air above
                float d = float(dx * dx + dz * dz) + 3.0f * float(dy * dy);
                for (const Creature& o : list_) {
                    if (&o != &c && o.kind == Kind::Grazer && o.hasTarget && std::abs(o.target[0] - x) <= 1 &&
                        std::abs(o.target[2] - z) <= 1 && std::abs(o.target[1] - y) <= 1) {
                        d += 400.0f;
                    }
                }
                if (d < best) {
                    best = d;
                    c.target[0] = x;
                    c.target[1] = y;
                    c.target[2] = z;
                    found = true;
                }
            }
        }
    }
    c.hasTarget = found;
    return found;
}

// Steers round walls, drops and lava: of a few headings near the one wanted,
// the first whose way ahead has floor to stand on.
void Ecology::steer(Creature& c, const Nearby& box, float wantYaw, float wantSpeed, float dt) {
    auto walkable = [&](float yaw, float ahead) {
        const float x = c.body.pos[0] + std::sin(yaw) * ahead, z = c.body.pos[2] + std::cos(yaw) * ahead;
        const int vx = int(std::floor(x / vs_)), vz = int(std::floor(z / vs_));
        const int feet = int(std::floor(c.body.pos[1] / vs_ + 0.5f));
        const int up = int(c.body.stepUp / vs_ + 0.5f);
        const int tall = std::max(1, int(std::ceil(c.body.height / vs_)));
        for (int y = feet + up - 1; y >= feet - 6; --y) {
            const uint8_t cell = box.at(vx, y, vz);
            if (!solidMaterial(cell)) {
                if ((cell & 63) == kLava || (cell & 128) != 0) return false;  // lava, deep water
                continue;
            }
            for (int h = 1; h <= tall; ++h) {
                if (solidMaterial(box.at(vx, y + h, vz))) return false;
            }
            return true;
        }
        return false;  // a drop
    };
    const float ahead = std::max(0.45f, c.body.halfWidth * 2.5f);
    static const float kTries[] = {0.0f, 0.45f, -0.45f, 0.9f, -0.9f, 1.5f, -1.5f, 2.3f, -2.3f, kPi};
    float yaw = wantYaw;
    bool ok = false;
    for (float t : kTries) {
        if (walkable(wantYaw + t, ahead)) {
            yaw = wantYaw + t;
            ok = true;
            break;
        }
    }
    c.targetYaw = yaw;
    c.targetSpeed = ok ? wantSpeed : 0.0f;
    c.speed += (c.targetSpeed - c.speed) * std::min(1.0f, dt * 4.0f);
    c.yaw += wrapAngle(c.targetYaw - c.yaw) * std::min(1.0f, dt * (c.kind == Kind::Grazer ? 5.0f : 3.5f));
    c.yaw = wrapAngle(c.yaw);
}

bool Ecology::walk(Creature& c, const Nearby& box, float dt) {
    c.body.vel[0] = std::sin(c.yaw) * c.speed;
    c.body.vel[2] = std::cos(c.yaw) * c.speed;
    c.body.vel[1] = std::max(c.body.vel[1] - 20.0f * dt, -20.0f);
    const float before[3] = {c.body.pos[0], c.body.pos[1], c.body.pos[2]};
    if (!moveBody(c.body, box, vs_, dt)) return false;
    const float moved = std::hypot(c.body.pos[0] - before[0], c.body.pos[2] - before[2]);
    c.stuck = (c.speed > 0.3f && moved < c.speed * dt * 0.3f) ? c.stuck + dt : 0.0f;
    const float stride = std::max(0.12f, c.body.height * (c.kind == Kind::Grazer ? 0.9f : 0.8f));
    c.phase += moved / stride * kPi;
    return true;
}

void Ecology::readMoss(const EcologyFeed& feed, float time, float dt) {
    (void)time;
    const float fade = std::exp(-dt / kMossMemory);
    for (auto it = moss_.begin(); it != moss_.end();) {
        it->second.weight *= fade;
        if (it->second.weight < 0.05f) {
            it = moss_.erase(it);
        } else {
            ++it;
        }
    }
    for (const MossSample& s : feed.fresh) {
        const long long key = cellKey(floorDiv(s.voxel[0], kMossCell), floorDiv(s.voxel[1], kMossCell),
                                      floorDiv(s.voxel[2], kMossCell));
        MossCell& cell = moss_[key];
        if (cell.firstSeen < 0.0f) cell.firstSeen = clock_;
        cell.weight += 1.0f;
        for (int k = 0; k < 3; ++k) cell.last[k] = s.voxel[k];
    }
}

void Ecology::spawnFromMoss(const Player& p, float dt) {
    // How much floor moss lies near the player, and so how many grazers it feeds.
    const float perVoxel = kMossMemory * kVisitsPerVoxelSecond * std::max(0.01f, tuning.plantSpeed);
    float total = 0.0f;
    std::vector<const MossCell*> ripe;
    for (const auto& [key, cell] : moss_) {
        const float at[3] = {(float(cell.last[0]) + 0.5f) * vs_, (float(cell.last[1]) + 1.0f) * vs_,
                             (float(cell.last[2]) + 0.5f) * vs_};
        const float d = dist3(at, p.feet);
        if (d > 45.0f) continue;
        const float voxels = cell.weight / perVoxel;
        total += voxels;
        if (cell.firstSeen <= clock_ - tuning.firstAfter && voxels >= tuning.mossPerGrazer * 0.5f && d > 3.0f &&
            !inView(p, at, 22.0f, 0.5f)) {
            ripe.push_back(&cell);
        }
    }
    stats_.floorMoss = total;
    capacity_ = std::min(tuning.maxGrazers, int(total / std::max(1.0f, tuning.mossPerGrazer)));
    spawnTimer_ -= dt;
    if (stats_.grazers >= capacity_ || spawnTimer_ > 0.0f || ripe.empty()) return;
    // Out of a crack near the moss.
    const MossCell* cell = ripe[size_t(uniform(0.0f, float(ripe.size()) - 0.001f))];
    const float feet[3] = {(float(cell->last[0]) + 0.5f) * vs_, (float(cell->last[1]) + 1.0f) * vs_ + 0.02f,
                           (float(cell->last[2]) + 0.5f) * vs_};
    newCreature(Kind::Grazer, feet, uniform(-kPi, kPi));
    sound(SoundEvent::Scurry, feet);
    spawnTimer_ = tuning.spawnEvery * uniform(0.7f, 1.3f);
}

void Ecology::thinkGrazer(Creature& c, const Player& p, float dt, Engine& engine) {
    c.timer += dt;
    c.think -= dt;
    if (c.state == State::Wander) c.hungry += dt;  // time spent looking for moss
    c.sound -= dt;
    // Threats: the player close (or the lamp on it from near), the stalker.
    auto fleeFrom = [&](const float from[3], float seconds) {
        if (c.state == State::Leave) return;
        c.state = State::Flee;
        c.timer = -seconds;
        for (int k = 0; k < 3; ++k) c.flee[k] = from[k];
        c.hasTarget = false;
    };
    const float toPlayer = dist3(c.body.pos, p.feet);
    if (c.state != State::Flee) {
        if (toPlayer < 2.0f || (toPlayer < 4.0f && litByLamp(p, c.body.pos))) {
            fleeFrom(p.feet, uniform(1.5f, 2.5f));
            if (uniform(0.0f, 1.0f) < 0.5f) sound(SoundEvent::Scurry, c.body.pos);
        }
        for (const Creature& o : list_) {
            if (o.kind != Kind::Stalker || o.dead) continue;
            const float d = dist3(o.body.pos, c.body.pos);
            if (d < 4.5f) {
                fleeFrom(o.body.pos, 2.0f);
                // Close to it, some freeze instead, flat to the rock.
                if (d < 3.0f && uniform(0.0f, 1.0f) < 0.45f) c.timer = -1.2f, c.flee[1] = -1e6f;
            }
        }
    }
    if (c.state == State::Wander || c.state == State::Seek || c.state == State::Graze) {
        if (c.sound <= 0.0f) {
            c.sound = uniform(6.0f, 16.0f);
            if (toPlayer < 25.0f) sound(SoundEvent::Chitter, c.body.pos);
        }
    }

    const Nearby* box = boxFor(c, engine);
    c.headDown += ((c.state == State::Graze ? 1.0f : 0.0f) - c.headDown) * std::min(1.0f, dt * 6.0f);
    if (!box) {  // the voxels here are not known yet: wait
        c.speed = 0.0f;
        return;
    }
    switch (c.state) {
    case State::Wander: {
        if (c.hungry > tuning.starveAfter) {
            c.state = State::Leave;
            c.timer = 0.0f;
            break;
        }
        if (c.think <= 0.0f) {
            c.think = uniform(0.4f, 0.8f);
            if (findMoss(c, *box)) {
                c.state = State::Seek;
                c.timer = 0.0f;
                break;
            }
            if (c.hasHome && distXZ(c.body.pos, c.home) > 1.8f) {
                // Back to the moss it was eating.
                c.targetYaw = yawTo(c.body.pos, c.home) + uniform(-0.3f, 0.3f);
                c.targetSpeed = 0.7f;
            } else {
                if (uniform(0.0f, 1.0f) < 0.3f) c.targetYaw = c.yaw + uniform(-1.2f, 1.2f);
                c.targetSpeed = uniform(0.0f, 1.0f) < 0.6f ? uniform(0.3f, 0.7f) : 0.0f;
            }
        }
        steer(c, *box, c.targetYaw, c.targetSpeed, dt);
        break;
    }
    case State::Seek: {
        const float at[3] = {(float(c.target[0]) + 0.5f) * vs_, (float(c.target[1]) + 1.0f) * vs_,
                             (float(c.target[2]) + 0.5f) * vs_};
        const float d = distXZ(c.body.pos, at);
        if (d < 0.22f && std::abs(at[1] - c.body.pos[1]) < 0.5f) {
            c.state = State::Graze;
            c.timer = 0.0f;
            c.think = tuning.biteEvery * uniform(0.6f, 1.0f);
            break;
        }
        if (c.timer > 8.0f || c.stuck > 1.5f) {  // can't get there
            c.state = State::Wander;
            c.hasTarget = false;
            c.targetYaw = c.yaw + kPi * uniform(0.5f, 1.5f);
            c.stuck = 0.0f;
            break;
        }
        steer(c, *box, yawTo(c.body.pos, at), d > 1.0f ? 0.8f : 0.4f, dt);
        break;
    }
    case State::Graze: {
        c.speed = 0.0f;
        c.targetSpeed = 0.0f;
        if (c.think > 0.0f) break;
        c.think = tuning.biteEvery * uniform(0.8f, 1.2f);
        if ((box->at(c.target[0], c.target[1], c.target[2]) & 63) == kMoss) {
            EditRequest e;
            e.kind = EditRequest::Scrub;
            for (int k = 0; k < 3; ++k) e.centre[k] = float(c.target[k]) + 0.5f;
            e.radius = 0.9f;
            e.direction = 0;  // no spores: a quiet bite
            engine.queueEdit(e);
            ++c.food;
            ++stats_.bites;
            c.hasHome = true;
            for (int k = 0; k < 3; ++k) c.home[k] = (float(c.target[k]) + 0.5f) * vs_;
            c.hungry = 0.0f;
            if (uniform(0.0f, 1.0f) < 0.4f) sound(SoundEvent::Bite, c.body.pos);
            // Well fed while the moss lasts: another grazer.
            if (c.food >= tuning.bitesToBreed && stats_.grazers < std::min(tuning.maxGrazers, capacity_ + 2)) {
                c.food = 0;
                const float back[3] = {c.body.pos[0] - std::sin(c.yaw) * 0.3f, c.body.pos[1] + 0.02f,
                                       c.body.pos[2] - std::cos(c.yaw) * 0.3f};
                const bool home = c.hasHome;
                const float at[3] = {c.home[0], c.home[1], c.home[2]};
                newCreature(Kind::Grazer, back, c.yaw + kPi);
                list_.back().hasHome = home;
                for (int k = 0; k < 3; ++k) list_.back().home[k] = at[k];
                ++stats_.births;
                ++stats_.grazers;
                sound(SoundEvent::Chitter, back);
                return;  // list_ may have moved
            }
        }
        if (findMoss(c, *box)) {
            const float at[3] = {(float(c.target[0]) + 0.5f) * vs_, (float(c.target[1]) + 1.0f) * vs_,
                                 (float(c.target[2]) + 0.5f) * vs_};
            if (distXZ(c.body.pos, at) > 0.3f) {
                c.state = State::Seek;
                c.timer = 0.0f;
            }
        } else {
            c.state = State::Wander;
        }
        break;
    }
    case State::Flee: {
        const float away = yawTo(c.flee, c.body.pos);
        steer(c, *box, away, c.flee[1] < -1e5f ? 0.0f : 1.9f, dt);  // frozen with fear, or running
        if (c.timer > 0.0f) {
            c.state = c.hungry > tuning.starveAfter ? State::Leave : State::Wander;
            c.timer = 0.0f;
            c.think = 0.0f;
        }
        break;
    }
    case State::Leave: {
        // Off into the dark, away from the beacons and the player.
        float from[3] = {p.feet[0], p.feet[1], p.feet[2]};
        float best = 1e9f;
        for (const auto& b : beacons_) {
            const float d = dist3(b.data(), c.body.pos);
            if (d < best) {
                best = d;
                for (int k = 0; k < 3; ++k) from[k] = b[size_t(k)];
            }
        }
        if (c.think <= 0.0f) {
            c.think = 1.0f;
            c.targetYaw = yawTo(from, c.body.pos) + uniform(-0.6f, 0.6f);
        }
        steer(c, *box, c.targetYaw, 0.7f, dt);
        if ((!c.visible && toPlayer > 12.0f) || c.timer > 40.0f) {
            c.dead = true;
            ++stats_.left;
        }
        break;
    }
    default: c.state = State::Wander; break;
    }
    walk(c, *box, dt);
}

void Ecology::thinkStalker(Creature& c, const Player& p, float dt) {
    c.timer += dt;
    c.hungry += dt;
    c.think -= dt;
    const float toPlayer = dist3(c.body.pos, p.feet);
    const float chest[3] = {c.body.pos[0], c.body.pos[1] + 0.8f, c.body.pos[2]};
    const bool seen = litByLamp(p, chest) || (toPlayer < 3.0f && inView(p, chest, 3.0f, 0.4f));
    // Clicks: it finds its way by sound.
    clickTimer_ -= dt;
    if (clickTimer_ <= 0.0f && c.state != State::Feed && c.state != State::Spooked) {
        clickTimer_ = c.state == State::Stalk ? uniform(1.4f, 3.2f) : uniform(0.7f, 1.8f);
        sound(SoundEvent::Click, chest);
    }
    c.headDown += ((c.state == State::Feed ? 1.0f : 0.0f) - c.headDown) * std::min(1.0f, dt * 4.0f);
    const float crouch = c.state == State::Stalk ? 1.0f : (c.state == State::Hunt ? 0.5f : 0.0f);
    c.crouch += (crouch - c.crouch) * std::min(1.0f, dt * 3.0f);

    switch (c.state) {
    case State::Hunt: {
        Creature* prey = byId(c.prey);
        if (c.think <= 0.0f) {  // the nearest, looked for again now and then
            c.think = 0.5f;
            prey = nullptr;
        }
        if (!prey || prey->kind != Kind::Grazer) {
            prey = nullptr;
            float best = 40.0f;
            for (Creature& o : list_) {
                if (o.kind != Kind::Grazer || o.dead) continue;
                const float d = dist3(o.body.pos, c.body.pos);
                if (d < best) {
                    best = d;
                    prey = &o;
                }
            }
            c.prey = prey ? prey->id : -1;
        }
        if (!prey) {
            c.state = p.onFoot ? State::Stalk : State::Leave;
            c.timer = 0.0f;
            break;
        }
        const float d = dist3(prey->body.pos, c.body.pos);
        c.targetYaw = yawTo(c.body.pos, prey->body.pos);
        c.targetSpeed = d < 2.5f ? 5.5f : 3.4f;  // the last rush
        if (d < 0.9f) {
            prey->dead = true;
            ++stats_.kills;
            sound(SoundEvent::Kill, prey->body.pos);
            c.state = State::Feed;
            c.timer = 0.0f;
            c.hungry = 0.0f;
            c.prey = -1;
            for (Creature& o : list_) {  // the herd scatters
                if (o.kind == Kind::Grazer && !o.dead && dist3(o.body.pos, c.body.pos) < 12.0f) {
                    o.state = State::Flee;
                    o.timer = -uniform(2.5f, 4.0f);
                    for (int k = 0; k < 3; ++k) o.flee[k] = c.body.pos[k];
                }
            }
        }
        break;
    }
    case State::Feed:
        c.targetSpeed = 0.0f;
        if (c.timer > 6.0f) {
            c.state = State::Retreat;
            c.timer = 0.0f;
        }
        break;
    case State::Retreat:
    case State::Spooked: {
        if (c.state == State::Spooked && c.timer < 0.45f) {  // caught in the beam: it freezes
            c.targetSpeed = 0.0f;
            break;
        }
        c.targetYaw = yawTo(p.feet, c.body.pos);
        c.targetSpeed = c.state == State::Spooked ? 4.2f : 2.0f;
        if (c.timer > (c.state == State::Spooked ? 3.0f : 4.0f)) {
            const bool grazers = std::any_of(list_.begin(), list_.end(),
                                             [](const Creature& o) { return o.kind == Kind::Grazer && !o.dead; });
            c.state = stalkSpooks_ >= 3                              ? State::Leave
                      : (grazers && c.hungry > tuning.killPause)     ? State::Hunt
                      : p.onFoot                                     ? State::Stalk
                                                                     : State::Leave;
            c.timer = 0.0f;
        }
        break;
    }
    case State::Stalk: {
        if (!p.onFoot || c.timer > tuning.stalkLimit) {
            c.state = State::Leave;
            c.timer = 0.0f;
            break;
        }
        const bool grazers = std::any_of(list_.begin(), list_.end(),
                                         [](const Creature& o) { return o.kind == Kind::Grazer && !o.dead; });
        if (grazers && c.hungry > tuning.killPause) {
            c.state = State::Hunt;
            c.timer = 0.0f;
            break;
        }
        if (seen) {
            c.state = State::Spooked;
            c.timer = 0.0f;
            ++stalkSpooks_;
            ++stats_.spooks;
            sound(SoundEvent::Click, chest);
            break;
        }
        const bool safe = nearBeacon(p.feet, tuning.beaconSafeM);
        c.targetYaw = yawTo(c.body.pos, p.feet);
        // It keeps out of the beacons' light, and creeps once close.
        if (nearBeacon(c.body.pos, tuning.beaconSafeM * 0.8f)) {
            c.targetYaw += kPi;
            c.targetSpeed = 1.5f;
        } else if (safe && toPlayer < tuning.beaconSafeM + 3.0f) {
            c.targetSpeed = 0.0f;  // waits at the edge of the light
            c.targetYaw = yawTo(c.body.pos, p.feet);
        } else {
            c.targetSpeed = toPlayer > 12.0f ? 2.4f : 1.0f;
        }
        if (toPlayer < 2.0f && !safe) {
            c.state = State::Strike;
            c.timer = 0.0f;
        }
        break;
    }
    case State::Strike: {
        sound(SoundEvent::Screech, chest);
        ++stats_.strikes;
        float d[3] = {p.feet[0] - c.body.pos[0], 0.0f, p.feet[2] - c.body.pos[2]};
        const float len = std::max(0.1f, std::hypot(d[0], d[2]));
        shove_[0] = d[0] / len * 7.0f;
        shove_[1] = 3.0f;
        shove_[2] = d[2] / len * 7.0f;
        hasShove_ = true;
        strikeDark_ = 0.8f;
        c.state = State::Leave;
        c.timer = 0.0f;
        break;
    }
    case State::Leave:
        c.targetYaw = yawTo(p.feet, c.body.pos);
        c.targetSpeed = 3.5f;
        if ((!c.visible && toPlayer > 14.0f) || c.timer > 30.0f) {
            c.dead = true;
            ++stats_.left;
            cooldown_ = tuning.stalkerCooldown;
            stalkSpooks_ = 0;
        }
        break;
    default: c.state = State::Hunt; break;
    }
}

void Ecology::stalkerArrival(const Player& p, float dt) {
    if (stats_.stalkers > 0) {
        herdTime_ = 0.0f;
        return;
    }
    cooldown_ -= dt;
    int near = 0;
    for (const Creature& c : list_) {
        if (c.kind == Kind::Grazer && !c.dead && dist3(c.body.pos, p.feet) < 35.0f) ++near;
    }
    if (warnTimer_ > 0.0f) {
        // On its way: its clicks first, from where it will come.
        warnTimer_ -= dt;
        clickTimer_ -= dt;
        if (clickTimer_ <= 0.0f) {
            clickTimer_ = uniform(1.0f, 2.2f);
            sound(SoundEvent::Click, warnAt_);
        }
        if (warnTimer_ <= 0.0f) {
            if (inView(p, warnAt_, 22.0f, 0.5f) || dist3(warnAt_, p.feet) < 6.0f) {
                warnTimer_ = 1.0f;  // wait until no one is looking
            } else {
                newCreature(Kind::Stalker, warnAt_, yawTo(warnAt_, p.feet));
                stats_.stalkers = 1;
                warnTimer_ = -1.0f;
            }
        }
        return;
    }
    herdTime_ = near >= 3 ? herdTime_ + dt : std::max(0.0f, herdTime_ - dt * 0.5f);
    if (herdTime_ < tuning.herdForStalker || cooldown_ > 0.0f) return;
    // It comes from beyond the farthest grazer the player can't see.
    const Creature* from = nullptr;
    float best = 8.0f;
    for (const Creature& c : list_) {
        if (c.kind != Kind::Grazer || c.dead || c.visible) continue;
        const float d = dist3(c.body.pos, p.feet);
        if (d > best) {
            best = d;
            from = &c;
        }
    }
    if (!from) return;
    for (int k = 0; k < 3; ++k) warnAt_[k] = from->body.pos[k];
    warnAt_[1] += 0.05f;
    warnTimer_ = tuning.stalkerWarning;
    clickTimer_ = 0.0f;
    herdTime_ = 0.0f;
}

void Ecology::update(Engine& engine, const std::vector<ModelInstanceView>& others, const Player& player,
                     const std::vector<Tools::SoundEvent>& noises, float dt, float time) {
    if (!enabled || grazerId_ < 0) {
        list_.clear();
        engine.setModelInstances(others);
        engine.setCreatureBoxes({});
        lamp_ = 1.0f;
        return;
    }
    dt = std::min(dt, 0.1f);
    const float t = dt * tuning.timeScale;  // the ecology's own clock, faster in tests
    clock_ += t;
    const EcologyFeed& feed = engine.ecologyFeed();
    beacons_.clear();
    for (const auto& b : feed.beacons) beacons_.push_back({b[0] * vs_, b[1] * vs_, b[2] * vs_});
    readMoss(feed, time, dt);  // samples come in real time

    stats_.grazers = stats_.stalkers = 0;
    for (const Creature& c : list_) {
        if (c.dead) continue;
        (c.kind == Kind::Grazer ? stats_.grazers : stats_.stalkers)++;
    }
    spawnFromMoss(player, t);
    stalkerArrival(player, t);

    // Noises scare grazers: blasts from far off, the tools close by.
    for (const Tools::SoundEvent& n : noises) {
        float reach = 0.0f;
        switch (n.kind) {
        case Tools::SoundEvent::Blast: reach = 30.0f; break;
        case Tools::SoundEvent::BigBlast: reach = 45.0f; break;
        case Tools::SoundEvent::Pick: case Tools::SoundEvent::DrillBite: reach = 7.0f; break;
        case Tools::SoundEvent::Scrape: reach = 4.0f; break;
        default: break;
        }
        for (Creature& c : list_) {
            if (c.kind == Kind::Grazer && !c.dead && c.state != State::Leave && dist3(c.body.pos, n.position) < reach) {
                c.state = State::Flee;
                c.timer = -uniform(2.0f, 3.5f);
                for (int k = 0; k < 3; ++k) c.flee[k] = n.position[k];
            }
        }
    }

    for (size_t i = 0; i < list_.size(); ++i) {
        if (list_[i].dead) continue;
        // Far behind the player (beyond the streamed world): gone.
        if (dist3(list_[i].body.pos, player.feet) > 70.0f) {
            list_[i].dead = true;
            if (list_[i].kind == Kind::Stalker) cooldown_ = tuning.stalkerCooldown;
            continue;
        }
        if (list_[i].kind == Kind::Grazer) {
            thinkGrazer(list_[i], player, t, engine);
        } else {
            Creature& c = list_[i];
            thinkStalker(c, player, t);
            if (const Nearby* box = boxFor(c, engine)) {
                if (c.state == State::Hunt || c.state == State::Stalk || c.state == State::Retreat ||
                    c.state == State::Spooked || c.state == State::Leave) {
                    steer(c, *box, c.targetYaw, c.targetSpeed, dt);
                } else {
                    c.speed += (0.0f - c.speed) * std::min(1.0f, dt * 6.0f);
                }
                walk(c, *box, dt);
            }
        }
    }
    list_.erase(std::remove_if(list_.begin(), list_.end(), [](const Creature& c) { return c.dead; }), list_.end());

    // The lamp stutters while the stalker is near, and dies for a moment when it strikes.
    float nearest = 1e9f;
    for (const Creature& c : list_) {
        if (c.kind == Kind::Stalker) nearest = std::min(nearest, dist3(c.body.pos, player.feet));
    }
    if (warnTimer_ > 0.0f) nearest = std::min(nearest, 18.0f);
    if (strikeDark_ > 0.0f) {
        strikeDark_ -= dt;
        lamp_ = 0.04f;
    } else if (lampHold_ > 0.0f) {
        lampHold_ -= dt;
        lamp_ = lampDip_;
    } else {
        lamp_ = 1.0f;
        const float closeness = std::clamp(1.0f - nearest / 16.0f, 0.0f, 1.0f);
        if (uniform(0.0f, 1.0f) < dt * 6.0f * closeness * closeness) {
            lampHold_ = uniform(0.04f, 0.16f);
            lampDip_ = uniform(0.08f, 0.6f);
        }
    }

    // Poses, nearest first while there is room (32 instances on screen).
    std::vector<const Creature*> order;
    for (Creature& c : list_) {
        c.visible = inView(player, c.body.pos, 40.0f, 0.5f);
        order.push_back(&c);
    }
    std::sort(order.begin(), order.end(), [&](const Creature* a, const Creature* b) {
        return dist3(a->body.pos, player.feet) < dist3(b->body.pos, player.feet);
    });
    std::vector<ModelInstanceView> views = others;
    std::vector<std::array<float, 3>> boxes;
    for (const Creature* c : order) {
        const bool grazer = c->kind == Kind::Grazer;
        const VoxelModel& m = grazer ? grazerModel_ : stalkerModel_;
        if (views.size() < 32) {
            ModelPose pose = animate(m, c->speed, c->phase, c->look, time + float(c->id) * 1.7f);
            const int head = headPart_[grazer ? 0 : 1];
            if (head >= 0 && size_t(head) < pose.local.size()) {
                // Head down to graze or feed, nibbling.
                const float chew = c->headDown * (0.55f + 0.12f * std::sin(time * (grazer ? 14.0f : 9.0f) + float(c->id)));
                pose.local[size_t(head)] = Mat34::rotationX(chew) * pose.local[size_t(head)];
            }
            if (!grazer && !pose.local.empty() && c->crouch > 0.01f) {
                // The stalker hunches low, head forward.
                for (size_t i = 0; i < m.parts.size(); ++i) {
                    if (m.parts[i].parent < 0) {
                        pose.local[i] = Mat34::translation(0.0f, -2.5f * c->crouch, 0.0f) *
                                        Mat34::rotationX(0.12f * c->crouch) * pose.local[i];
                    }
                }
            }
            const float at[3] = {c->body.pos[0] / vs_, c->body.pos[1] / vs_, c->body.pos[2] / vs_};
            ModelInstanceView view;
            view.model = grazer ? grazerId_ : stalkerId_;
            view.parts = partTransforms(m, pose, at, c->yaw, vs_);
            views.push_back(std::move(view));
        }
        // Read back the voxels round the ones outside the player's box.
        const float feet[3] = {c->body.pos[0] / vs_, c->body.pos[1] / vs_, c->body.pos[2] / vs_};
        if (boxes.size() < size_t(Engine::kCreatureBoxes) && !engine.nearby().holds(feet, 8.0f)) {
            boxes.push_back({feet[0], feet[1] + 4.0f, feet[2]});
        }
    }
    engine.setModelInstances(views);
    engine.setCreatureBoxes(boxes);

    stats_.grazers = stats_.stalkers = 0;
    for (const Creature& c : list_) (c.kind == Kind::Grazer ? stats_.grazers : stats_.stalkers)++;
}

std::string Ecology::describe() const {
    char line[192];
    std::snprintf(line, sizeof(line),
                  "ecology: moss ~%.0f, grazers %d (room %d), stalker %d%s | bites %d births %d kills %d spooked %d "
                  "strikes %d left %d",
                  stats_.floorMoss, stats_.grazers, capacity_, stats_.stalkers, warnTimer_ > 0.0f ? " (coming)" : "",
                  stats_.bites, stats_.births, stats_.kills, stats_.spooks, stats_.strikes, stats_.left);
    return line;
}

void Ecology::printCreatures() const {
    static const char* kStates[] = {"wander", "seek", "graze", "flee",  "leave",   "warn",
                                    "hunt",   "feed", "stalk", "spooked", "strike", "retreat"};
    for (const Creature& c : list_) {
        std::printf("  %s %d %-8s at %.2f %.2f %.2f m, yaw %.0f, food %d\n", c.kind == Kind::Grazer ? "grazer" : "stalker",
                    c.id, kStates[int(c.state)], c.body.pos[0], c.body.pos[1], c.body.pos[2], c.yaw * 180.0f / kPi,
                    c.food);
    }
}
