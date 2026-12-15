#include "editor/mesh_import.h"

#include "cgltf.h"
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>

namespace {

void decodeImage(const cgltf_image* image, const std::string& baseDir, ImportMaterial& m) {
    int w = 0, h = 0, n = 0;
    stbi_uc* px = nullptr;
    if (image->buffer_view != nullptr) {
        const auto* bytes = static_cast<const stbi_uc*>(cgltf_buffer_view_data(image->buffer_view));
        if (bytes != nullptr) px = stbi_load_from_memory(bytes, int(image->buffer_view->size), &w, &h, &n, 4);
    } else if (image->uri != nullptr && std::strncmp(image->uri, "data:", 5) != 0) {
        const std::string path = (std::filesystem::path(baseDir) / image->uri).string();
        px = stbi_load(path.c_str(), &w, &h, &n, 4);
    }
    if (px == nullptr) return;
    m.width = w;
    m.height = h;
    m.rgba.assign(px, px + size_t(w) * size_t(h) * 4);
    stbi_image_free(px);
}

struct Colour {
    float r = 0, g = 0, b = 0;
};

Colour sampleTriangle(const ImportMesh& mesh, size_t tri, float u, float v) {
    const uint32_t i0 = mesh.indices[tri * 3], i1 = mesh.indices[tri * 3 + 1], i2 = mesh.indices[tri * 3 + 2];
    const float w0 = 1.0f - u - v;
    Colour c;
    c.r = mesh.colours[i0 * 3] * w0 + mesh.colours[i1 * 3] * u + mesh.colours[i2 * 3] * v;
    c.g = mesh.colours[i0 * 3 + 1] * w0 + mesh.colours[i1 * 3 + 1] * u + mesh.colours[i2 * 3 + 1] * v;
    c.b = mesh.colours[i0 * 3 + 2] * w0 + mesh.colours[i1 * 3 + 2] * u + mesh.colours[i2 * 3 + 2] * v;
    const int mi = mesh.triMaterial[tri];
    if (mi >= 0 && size_t(mi) < mesh.materials.size()) {
        const ImportMaterial& m = mesh.materials[size_t(mi)];
        // The factor is linear; the texture sRGB. Bring the factor to sRGB-ish.
        c.r *= std::pow(m.factor[0], 1.0f / 2.2f);
        c.g *= std::pow(m.factor[1], 1.0f / 2.2f);
        c.b *= std::pow(m.factor[2], 1.0f / 2.2f);
        if (m.width > 0) {
            const float tu = mesh.uvs[i0 * 2] * w0 + mesh.uvs[i1 * 2] * u + mesh.uvs[i2 * 2] * v;
            const float tv = mesh.uvs[i0 * 2 + 1] * w0 + mesh.uvs[i1 * 2 + 1] * u + mesh.uvs[i2 * 2 + 1] * v;
            const float fu = tu - std::floor(tu), fv = tv - std::floor(tv);
            const int x = std::clamp(int(fu * float(m.width)), 0, m.width - 1);
            const int y = std::clamp(int(fv * float(m.height)), 0, m.height - 1);
            const uint8_t* p = &m.rgba[(size_t(y) * size_t(m.width) + size_t(x)) * 4];
            c.r *= p[0] / 255.0f;
            c.g *= p[1] / 255.0f;
            c.b *= p[2] / 255.0f;
        }
    }
    return c;
}

}  // namespace

bool loadGlb(const std::string& path, ImportMesh& mesh, std::string& error) {
    mesh = {};
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        error = "not a glTF file: " + path;
        return false;
    }
    struct Free {
        cgltf_data* d;
        ~Free() { cgltf_free(d); }
    } guard{data};
    for (cgltf_size i = 0; i < data->extensions_required_count; ++i) {
        const std::string ext = data->extensions_required[i];
        if (ext == "KHR_draco_mesh_compression" || ext == "EXT_meshopt_compression") {
            error = "compressed meshes (" + ext + ") are not supported yet";
            return false;
        }
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
        error = "could not read the mesh data in " + path;
        return false;
    }
    const std::string baseDir = std::filesystem::path(path).parent_path().string();

    // Materials, decoded once.
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        const cgltf_material& src = data->materials[i];
        ImportMaterial m;
        if (src.has_pbr_metallic_roughness) {
            std::copy(src.pbr_metallic_roughness.base_color_factor, src.pbr_metallic_roughness.base_color_factor + 4,
                      m.factor);
            const cgltf_texture* tex = src.pbr_metallic_roughness.base_color_texture.texture;
            if (tex != nullptr && tex->image != nullptr) decodeImage(tex->image, baseDir, m);
        }
        mesh.materials.push_back(std::move(m));
    }

    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (node.mesh == nullptr) continue;
        float world[16];
        cgltf_node_transform_world(&node, world);  // column-major
        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) continue;
            const cgltf_accessor *pos = nullptr, *uv = nullptr, *col = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& at = prim.attributes[a];
                if (at.type == cgltf_attribute_type_position) pos = at.data;
                if (at.type == cgltf_attribute_type_texcoord && at.index == 0) uv = at.data;
                if (at.type == cgltf_attribute_type_color && at.index == 0) col = at.data;
            }
            if (pos == nullptr) continue;
            const uint32_t base = uint32_t(mesh.positions.size() / 3);
            for (cgltf_size v = 0; v < pos->count; ++v) {
                float p[3] = {};
                cgltf_accessor_read_float(pos, v, p, 3);
                for (int r = 0; r < 3; ++r) {
                    mesh.positions.push_back(world[r] * p[0] + world[4 + r] * p[1] + world[8 + r] * p[2] + world[12 + r]);
                }
                float t[2] = {0, 0};
                if (uv != nullptr) cgltf_accessor_read_float(uv, v, t, 2);
                mesh.uvs.push_back(t[0]);
                mesh.uvs.push_back(t[1]);
                float c[4] = {1, 1, 1, 1};
                if (col != nullptr) cgltf_accessor_read_float(col, v, c, cgltf_num_components(col->type));
                for (int k = 0; k < 3; ++k) mesh.colours.push_back(std::pow(std::clamp(c[k], 0.0f, 1.0f), 1.0f / 2.2f));
            }
            const int material = prim.material != nullptr ? int(prim.material - data->materials) : -1;
            const size_t n = prim.indices != nullptr ? prim.indices->count : pos->count;
            for (size_t k = 0; k + 2 < n; k += 3) {
                for (size_t j = 0; j < 3; ++j) {
                    const size_t idx = prim.indices != nullptr ? cgltf_accessor_read_index(prim.indices, k + j) : k + j;
                    mesh.indices.push_back(base + uint32_t(idx));
                }
                mesh.triMaterial.push_back(material);
            }
        }
    }
    if (mesh.indices.empty()) {
        error = "no triangles in " + path;
        return false;
    }
    return true;
}

bool voxeliseMesh(const ImportMesh& mesh, const VoxeliseOptions& o, VoxelModel& model, std::string& error) {
    model = {};
    const float voxelMetres = model.voxelMetres;
    if (mesh.indices.empty()) {
        error = "the mesh is empty";
        return false;
    }
    // Turned positions and their bounds.
    const size_t nv = mesh.positions.size() / 3;
    std::vector<float> p(nv * 3);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    const int turns = ((o.quarterTurns % 4) + 4) % 4;
    for (size_t i = 0; i < nv; ++i) {
        float x = mesh.positions[i * 3], y = mesh.positions[i * 3 + 1], z = mesh.positions[i * 3 + 2];
        for (int t = 0; t < turns; ++t) {
            const float nx = z, nz = -x;  // 90 degrees about y
            x = nx;
            z = nz;
        }
        p[i * 3] = x;
        p[i * 3 + 1] = y;
        p[i * 3 + 2] = z;
        const float q[3] = {x, y, z};
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], q[k]);
            hi[k] = std::max(hi[k], q[k]);
        }
    }
    const float meshH = hi[1] - lo[1];
    if (!(meshH > 0.0f)) {
        error = "the mesh is flat";
        return false;
    }
    // Scale: the asked height in model voxels, no side over 250 voxels.
    float scale = std::max(2.0f, o.heightMetres / voxelMetres) / meshH;
    const float biggest = std::max({hi[0] - lo[0], meshH, hi[2] - lo[2]});
    scale = std::min(scale, 250.0f / biggest);
    int dim[3];
    for (int k = 0; k < 3; ++k) dim[k] = std::max(1, int(std::ceil((hi[k] - lo[k]) * scale - 1e-3f)));
    const size_t cells = size_t(dim[0]) * size_t(dim[1]) * size_t(dim[2]);
    auto at = [&](int x, int y, int z) { return (size_t(z) * size_t(dim[1]) + size_t(y)) * size_t(dim[0]) + size_t(x); };

    // The surface: points over every triangle, less than half a voxel apart.
    std::vector<std::array<float, 4>> sum(cells, {0, 0, 0, 0});
    for (size_t t = 0; t < mesh.triangleCount(); ++t) {
        float v[3][3];
        for (int j = 0; j < 3; ++j) {
            const uint32_t i = mesh.indices[t * 3 + size_t(j)];
            for (int k = 0; k < 3; ++k) v[j][k] = (p[i * 3 + size_t(k)] - lo[k]) * scale;
        }
        float longest = 0.0f;
        for (int j = 0; j < 3; ++j) {
            const float* a = v[j];
            const float* b = v[(j + 1) % 3];
            longest = std::max(longest, std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) +
                                                  (a[2] - b[2]) * (a[2] - b[2])));
        }
        const int n = std::min(400, int(std::ceil(longest * 2.0f)) + 1);
        for (int i = 0; i <= n; ++i) {
            for (int j = 0; j <= n - i; ++j) {
                const float u = float(i) / float(n), w = float(j) / float(n);
                int c[3];
                for (int k = 0; k < 3; ++k) {
                    const float q = v[0][k] + (v[1][k] - v[0][k]) * u + (v[2][k] - v[0][k]) * w;
                    c[k] = std::clamp(int(std::floor(q)), 0, dim[k] - 1);
                }
                const Colour col = sampleTriangle(mesh, t, u, w);
                auto& s = sum[at(c[0], c[1], c[2])];
                s[0] += col.r;
                s[1] += col.g;
                s[2] += col.b;
                s[3] += 1.0f;
            }
        }
    }

    // Inside: whatever empty cell the outside cannot reach. Each inside cell
    // takes the colour of the nearest surface cell (so a cut shows sensible
    // colours, though nothing sees it until it is dug or painted away).
    std::vector<int> owner(cells, -1);  // the surface cell whose colour a cell takes
    std::deque<size_t> queue;
    for (size_t i = 0; i < cells; ++i) {
        if (sum[i][3] > 0.0f) {
            owner[i] = int(i);
            queue.push_back(i);
        }
    }
    if (o.fillInside) {
        std::vector<uint8_t> outside(cells, 0);
        std::deque<size_t> out;
        for (int z = 0; z < dim[2]; ++z)
            for (int y = 0; y < dim[1]; ++y)
                for (int x = 0; x < dim[0]; ++x) {
                    const bool edge = x == 0 || y == 0 || z == 0 || x == dim[0] - 1 || y == dim[1] - 1 || z == dim[2] - 1;
                    const size_t i = at(x, y, z);
                    if (edge && owner[i] < 0) {
                        outside[i] = 1;
                        out.push_back(i);
                    }
                }
        auto neighbours = [&](size_t i, auto&& f) {
            const int x = int(i % size_t(dim[0])), y = int((i / size_t(dim[0])) % size_t(dim[1])),
                      z = int(i / (size_t(dim[0]) * size_t(dim[1])));
            if (x > 0) f(i - 1);
            if (x < dim[0] - 1) f(i + 1);
            if (y > 0) f(i - size_t(dim[0]));
            if (y < dim[1] - 1) f(i + size_t(dim[0]));
            if (z > 0) f(i - size_t(dim[0]) * size_t(dim[1]));
            if (z < dim[2] - 1) f(i + size_t(dim[0]) * size_t(dim[1]));
        };
        while (!out.empty()) {
            const size_t i = out.front();
            out.pop_front();
            neighbours(i, [&](size_t j) {
                if (!outside[j] && owner[j] < 0) {
                    outside[j] = 1;
                    out.push_back(j);
                }
            });
        }
        while (!queue.empty()) {
            const size_t i = queue.front();
            queue.pop_front();
            neighbours(i, [&](size_t j) {
                if (!outside[j] && owner[j] < 0) {
                    owner[j] = owner[i];
                    queue.push_back(j);
                }
            });
        }
    }

    // Colours: k-means on the surface colours, starting from colours spread
    // by brightness.
    std::vector<Colour> surface;
    std::vector<size_t> surfaceCell;
    for (size_t i = 0; i < cells; ++i) {
        if (sum[i][3] > 0.0f) {
            surface.push_back({sum[i][0] / sum[i][3], sum[i][1] / sum[i][3], sum[i][2] / sum[i][3]});
            surfaceCell.push_back(i);
        }
    }
    const int k = std::clamp(o.colours, 2, 64);
    std::vector<Colour> centre;
    {
        std::vector<size_t> order(surface.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        auto lum = [&](size_t i) { return surface[i].r * 0.3f + surface[i].g * 0.59f + surface[i].b * 0.11f; };
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return lum(a) < lum(b); });
        for (int c = 0; c < k && !order.empty(); ++c) {
            centre.push_back(surface[order[std::min(order.size() - 1, (order.size() * size_t(2 * c + 1)) / size_t(2 * k))]]);
        }
    }
    std::vector<int> label(surface.size(), 0);
    for (int iter = 0; iter < 10; ++iter) {
        std::vector<std::array<float, 4>> acc(centre.size(), {0, 0, 0, 0});
        for (size_t i = 0; i < surface.size(); ++i) {
            float best = 1e30f;
            for (size_t c = 0; c < centre.size(); ++c) {
                const float dr = surface[i].r - centre[c].r, dg = surface[i].g - centre[c].g, db = surface[i].b - centre[c].b;
                const float d = dr * dr * 0.3f + dg * dg * 0.59f + db * db * 0.11f;
                if (d < best) {
                    best = d;
                    label[i] = int(c);
                }
            }
            auto& a = acc[size_t(label[i])];
            a[0] += surface[i].r;
            a[1] += surface[i].g;
            a[2] += surface[i].b;
            a[3] += 1.0f;
        }
        for (size_t c = 0; c < centre.size(); ++c) {
            if (acc[c][3] > 0.0f) centre[c] = {acc[c][0] / acc[c][3], acc[c][1] / acc[c][3], acc[c][2] / acc[c][3]};
        }
    }
    // Palette: darkest first, unused centres dropped.
    std::vector<int> used(centre.size(), 0);
    for (int l : label) used[size_t(l)]++;
    std::vector<int> remap(centre.size(), 0);
    int next = 1;
    for (size_t c = 0; c < centre.size(); ++c) {
        if (used[c] == 0) continue;
        remap[c] = next;
        model.palette[size_t(next)] = {uint8_t(std::lround(std::clamp(centre[c].r, 0.0f, 1.0f) * 255.0f)),
                                       uint8_t(std::lround(std::clamp(centre[c].g, 0.0f, 1.0f) * 255.0f)),
                                       uint8_t(std::lround(std::clamp(centre[c].b, 0.0f, 1.0f) * 255.0f)), 0};
        ++next;
    }
    std::vector<uint8_t> colourOf(cells, 0);
    for (size_t i = 0; i < surfaceCell.size(); ++i) colourOf[surfaceCell[i]] = uint8_t(remap[size_t(label[i])]);
    for (size_t i = 0; i < cells; ++i) {
        if (owner[i] >= 0 && colourOf[i] == 0) colourOf[i] = colourOf[size_t(owner[i])];
    }

    // Model voxel of grid cell (0,0,0): centred on x (mirror plane x = -0.5
    // when the width is even), standing on y = 0, centred on z.
    const int org[3] = {-dim[0] / 2, 0, -dim[2] / 2};

    // Parts: each voxel goes to the template part whose body is nearest the
    // same place in the template, scaled to the same box.
    struct PartCells {
        std::vector<std::array<int, 3>> cells;
        std::vector<uint8_t> colour;
    };
    std::vector<ModelPart> parts;
    std::vector<PartCells> partCells;
    std::vector<int> partOfCell;  // label volume of the template
    VoxelModel tmpl;
    float tlo[3] = {}, thi[3] = {};
    int tdim[3] = {1, 1, 1};
    if (o.fit != TemplateKind::Count) {
        tmpl = makeTemplate(o.fit, {});
        tmpl.bounds(tlo, thi);
        for (int a = 0; a < 3; ++a) tdim[a] = std::max(1, int(thi[a] - tlo[a]));
        const size_t tcells = size_t(tdim[0]) * size_t(tdim[1]) * size_t(tdim[2]);
        partOfCell.assign(tcells, -1);
        std::deque<size_t> q;
        auto tat = [&](int x, int y, int z) { return (size_t(z) * size_t(tdim[1]) + size_t(y)) * size_t(tdim[0]) + size_t(x); };
        for (size_t pi = 0; pi < tmpl.parts.size(); ++pi) {
            const ModelPart& tp = tmpl.parts[pi];
            for (int z = 0; z < tp.size[2]; ++z)
                for (int y = 0; y < tp.size[1]; ++y)
                    for (int x = 0; x < tp.size[0]; ++x) {
                        if (tp.at(x, y, z) == 0) continue;
                        const int gx = tp.origin[0] + x - int(tlo[0]), gy = tp.origin[1] + y - int(tlo[1]),
                                  gz = tp.origin[2] + z - int(tlo[2]);
                        const size_t i = tat(gx, gy, gz);
                        if (partOfCell[i] < 0) {
                            partOfCell[i] = int(pi);
                            q.push_back(i);
                        }
                    }
        }
        while (!q.empty()) {
            const size_t i = q.front();
            q.pop_front();
            const int x = int(i % size_t(tdim[0])), y = int((i / size_t(tdim[0])) % size_t(tdim[1])),
                      z = int(i / (size_t(tdim[0]) * size_t(tdim[1])));
            const int nb[6][3] = {{x - 1, y, z}, {x + 1, y, z}, {x, y - 1, z}, {x, y + 1, z}, {x, y, z - 1}, {x, y, z + 1}};
            for (const auto& n : nb) {
                if (n[0] < 0 || n[1] < 0 || n[2] < 0 || n[0] >= tdim[0] || n[1] >= tdim[1] || n[2] >= tdim[2]) continue;
                const size_t j = tat(n[0], n[1], n[2]);
                if (partOfCell[j] < 0) {
                    partOfCell[j] = partOfCell[i];
                    q.push_back(j);
                }
            }
        }
        partCells.resize(tmpl.parts.size());
    } else {
        partCells.resize(1);
    }
    for (int z = 0; z < dim[2]; ++z)
        for (int y = 0; y < dim[1]; ++y)
            for (int x = 0; x < dim[0]; ++x) {
                const uint8_t c = colourOf[at(x, y, z)];
                if (c == 0) continue;
                int part = 0;
                if (o.fit != TemplateKind::Count) {
                    const int tx = std::clamp(int((float(x) + 0.5f) / float(dim[0]) * float(tdim[0])), 0, tdim[0] - 1);
                    const int ty = std::clamp(int((float(y) + 0.5f) / float(dim[1]) * float(tdim[1])), 0, tdim[1] - 1);
                    const int tz = std::clamp(int((float(z) + 0.5f) / float(dim[2]) * float(tdim[2])), 0, tdim[2] - 1);
                    part = std::max(0, partOfCell[(size_t(tz) * size_t(tdim[1]) + size_t(ty)) * size_t(tdim[0]) + size_t(tx)]);
                }
                partCells[size_t(part)].cells.push_back({x + org[0], y + org[1], z + org[2]});
                partCells[size_t(part)].colour.push_back(c);
            }

    const size_t partCount = partCells.size();
    for (size_t pi = 0; pi < partCount; ++pi) {
        ModelPart mp;
        if (o.fit != TemplateKind::Count) {
            const ModelPart& tp = tmpl.parts[pi];
            mp.name = tp.name;
            mp.parent = tp.parent;
            // The template's pivot, moved to the same place in this model's box.
            for (int a = 0; a < 3; ++a) {
                const float f = (tp.pivot[a] - tlo[a]) / float(tdim[a]);
                mp.pivot[a] = float(org[a]) + f * float(dim[a]);
            }
        } else {
            mp.name = "body";
            for (int a = 0; a < 3; ++a) mp.pivot[a] = float(org[a]) + float(dim[a]) * 0.5f;
        }
        const PartCells& pc = partCells[pi];
        int plo[3] = {1 << 20, 1 << 20, 1 << 20}, phi[3] = {-(1 << 20), -(1 << 20), -(1 << 20)};
        for (const auto& c : pc.cells) {
            for (int a = 0; a < 3; ++a) {
                plo[a] = std::min(plo[a], c[size_t(a)]);
                phi[a] = std::max(phi[a], c[size_t(a)]);
            }
        }
        if (pc.cells.empty()) {
            // Nothing landed here: an empty one-cell part keeps the bone.
            for (int a = 0; a < 3; ++a) plo[a] = phi[a] = int(std::floor(mp.pivot[a]));
        }
        for (int a = 0; a < 3; ++a) {
            mp.origin[a] = plo[a];
            mp.size[a] = phi[a] - plo[a] + 1;
        }
        mp.voxels.assign(size_t(mp.size[0]) * size_t(mp.size[1]) * size_t(mp.size[2]), 0);
        for (size_t i = 0; i < pc.cells.size(); ++i) {
            const auto& c = pc.cells[i];
            const size_t x = size_t(c[0] - plo[0]), y = size_t(c[1] - plo[1]), z = size_t(c[2] - plo[2]);
            mp.voxels[(z * size_t(mp.size[1]) + y) * size_t(mp.size[0]) + x] = pc.colour[i];
        }
        parts.push_back(std::move(mp));
    }
    model.parts = std::move(parts);
    model.name = "imported";
    if (model.solidCount() == 0) {
        error = "no voxels came out of the mesh";
        return false;
    }
    return true;
}
