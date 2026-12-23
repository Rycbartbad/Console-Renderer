#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define RENDER_ENGINE_IMPLEMENTATION
#include "render_engine.h"

static std::vector<Mesh> split_into_chunks(const std::vector<Mesh>& raw_meshes,
                                           const std::shared_ptr<Texture>& solid_atlas,
                                           const std::shared_ptr<Texture>& cutout_atlas,
                                           const Material& mat,
                                           int grid_n = 8,
                                           size_t* out_double_sided_tris = nullptr,
                                           size_t* out_culled_quads = nullptr,
                                           size_t* out_merged_quads = nullptr) {
    const auto& atlas = cutout_atlas;
    constexpr int ATLAS_COLS = 64;
    constexpr int ATLAS_ROWS = 16;
    constexpr int TILE_W = 32;
    constexpr int TILE_H = 32;
    bool tile_has_cutout[ATLAS_ROWS][ATLAS_COLS] = {};
    if (atlas && atlas->has_alpha && atlas->width == ATLAS_COLS * TILE_W && atlas->height == ATLAS_ROWS * TILE_H) {
        for (int row = 0; row < ATLAS_ROWS; ++row) {
            for (int col = 0; col < ATLAS_COLS; ++col) {
                bool has_trans = false;
                bool has_opaque = false;
                for (int dy = 0; dy < TILE_H && !(has_trans && has_opaque); ++dy) {
                    const size_t y = (size_t)(row * TILE_H + dy);
                    for (int dx = 0; dx < TILE_W; ++dx) {
                        const uint8_t a = atlas->alpha[y * (size_t)atlas->width + (size_t)(col * TILE_W + dx)];
                        if (a < 128) has_trans = true;
                        else has_opaque = true;
                    }
                }
                tile_has_cutout[row][col] = (has_trans && has_opaque);
            }
        }
    }

    float min_x = 1e30f, max_x = -1e30f, min_z = 1e30f, max_z = -1e30f;
    for (const auto& m : raw_meshes) {
        for (const auto& v : m.vertices) {
            if (v.x < min_x) min_x = v.x;
            if (v.x > max_x) max_x = v.x;
            if (v.z < min_z) min_z = v.z;
            if (v.z > max_z) max_z = v.z;
        }
    }
    const float span_x = std::max(1.0f, max_x - min_x);
    const float span_z = std::max(1.0f, max_z - min_z);

    struct QuadRec {
        Vec4 v[4];
        Vec2f uv[4];
        int col = 0, row = 0;
        int chunk_id = 0;
        bool has_uv = false;
        bool is_cutout = false;
        bool culled = false;
        // Axis-aligned greedy-mesh properties
        int8_t axis = -1; // 0=X, 1=Y, 2=Z, -1=non-grid
        int8_t sgn = 0;   // +1 or -1
        int32_t plane_q = 0;
        int32_t ix = 0, iy = 0;
        uint8_t uv_sig = 0; // packed (lu00, lv00, dlu_dx+1, dlu_dy+1, dlv_dx+1, dlv_dy+1)
        int8_t lu00 = 0, lv00 = 0, dlu_dx = 0, dlu_dy = 0, dlv_dx = 0, dlv_dy = 0;
    };

    std::vector<QuadRec> quads;
    for (size_t mi = 0; mi < raw_meshes.size(); ++mi) {
        const auto& m = raw_meshes[mi];
        const bool has_uv = (m.uvs.size() == m.indices.size());
        // LoadOBJ triangulates each quad (p0,p1,p2,p3) with flipped CW winding:
        // tri 0 = (p0, p2, p1) at t+0, t+1, t+2; tri 1 = (p0, p3, p2) at t+3, t+4, t+5.
        for (size_t t = 0; t + 5 < m.indices.size(); t += 6) {
            int i0 = m.indices[t], i1 = m.indices[t + 2], i2 = m.indices[t + 1], i3 = m.indices[t + 4];
            QuadRec q;
            q.v[0] = m.vertices[i0];
            q.v[1] = m.vertices[i1];
            q.v[2] = m.vertices[i2];
            q.v[3] = m.vertices[i3];
            q.has_uv = has_uv;
            if (has_uv) {
                q.uv[0] = m.uvs[t];
                q.uv[1] = m.uvs[t + 2];
                q.uv[2] = m.uvs[t + 1];
                q.uv[3] = m.uvs[t + 4];
                float cu = (q.uv[0].u + q.uv[1].u + q.uv[2].u + q.uv[3].u) * 0.25f * 16384.0f;
                float cv = (q.uv[0].v + q.uv[1].v + q.uv[2].v + q.uv[3].v) * 0.25f * 16384.0f;
                q.col = std::clamp((int)floorf(cu / 258.0f), 0, ATLAS_COLS - 1);
                q.row = std::clamp((int)floorf(cv / 258.0f), 0, ATLAS_ROWS - 1);
                q.is_cutout = tile_has_cutout[q.row][q.col];
            }
            float cx = (q.v[0].x + q.v[1].x + q.v[2].x + q.v[3].x) * 0.25f;
            float cz = (q.v[0].z + q.v[1].z + q.v[2].z + q.v[3].z) * 0.25f;
            int gx = std::clamp((int)((cx - min_x) / span_x * grid_n), 0, grid_n - 1);
            int gz = std::clamp((int)((cz - min_z) / span_z * grid_n), 0, grid_n - 1);
            q.chunk_id = gz * grid_n + gx;

            // Detect axis-aligned unit 1x1 integer grid quad
            float e1x = q.v[1].x - q.v[0].x, e1y = q.v[1].y - q.v[0].y, e1z = q.v[1].z - q.v[0].z;
            float e2x = q.v[2].x - q.v[0].x, e2y = q.v[2].y - q.v[0].y, e2z = q.v[2].z - q.v[0].z;
            float nx = e1y * e2z - e1z * e2y;
            float ny = e1z * e2x - e1x * e2z;
            float nz = e1x * e2y - e1y * e2x;
            float nl = sqrtf(nx * nx + ny * ny + nz * nz);
            if (nl > 1e-6f) {
                nx /= nl; ny /= nl; nz /= nl;
                int8_t ax = -1, sg = 0;
                if (fabsf(fabsf(nx) - 1.0f) < 1e-3f) { ax = 0; sg = (nx > 0.0f) ? 1 : -1; }
                else if (fabsf(fabsf(ny) - 1.0f) < 1e-3f) { ax = 1; sg = (ny > 0.0f) ? 1 : -1; }
                else if (fabsf(fabsf(nz) - 1.0f) < 1e-3f) { ax = 2; sg = (nz > 0.0f) ? 1 : -1; }
                if (ax >= 0) {
                    const int a1 = (ax == 0) ? 1 : 0;
                    const int a2 = (ax == 2) ? 1 : 2;
                    auto comp = [](const Vec4& p, int a) { return a == 0 ? p.x : (a == 1 ? p.y : p.z); };
                    float min1 = 1e30f, max1 = -1e30f, min2 = 1e30f, max2 = -1e30f;
                    for (int k = 0; k < 4; ++k) {
                        float c1 = comp(q.v[k], a1), c2 = comp(q.v[k], a2);
                        if (c1 < min1) min1 = c1; if (c1 > max1) max1 = c1;
                        if (c2 < min2) min2 = c2; if (c2 > max2) max2 = c2;
                    }
                    int ix = (int)llroundf(min1), iy = (int)llroundf(min2);
                    if (fabsf((max1 - min1) - 1.0f) < 1e-2f && fabsf((max2 - min2) - 1.0f) < 1e-2f &&
                        fabsf(min1 - (float)ix) < 1e-2f && fabsf(min2 - (float)iy) < 1e-2f) {
                        q.axis = ax;
                        q.sgn = sg;
                        q.plane_q = (int32_t)llroundf(comp(q.v[0], ax) * 16.0f);
                        q.ix = ix;
                        q.iy = iy;
                        if (has_uv) {
                            int lu[2][2] = {}, lv[2][2] = {};
                            for (int k = 0; k < 4; ++k) {
                                int cx_b = (fabsf(comp(q.v[k], a1) - min1) < 0.1f) ? 0 : 1;
                                int cy_b = (fabsf(comp(q.v[k], a2) - min2) < 0.1f) ? 0 : 1;
                                float flu = (q.uv[k].u * 16384.0f - (q.col * 258.0f + 1.0f)) * (1.0f / 256.0f);
                                float flv = (q.uv[k].v * 16384.0f - (q.row * 258.0f + 1.0f)) * (1.0f / 256.0f);
                                lu[cx_b][cy_b] = (flu > 0.5f) ? 1 : 0;
                                lv[cx_b][cy_b] = (flv > 0.5f) ? 1 : 0;
                            }
                            q.lu00 = (int8_t)lu[0][0];
                            q.lv00 = (int8_t)lv[0][0];
                            q.dlu_dx = (int8_t)(lu[1][0] - lu[0][0]);
                            q.dlu_dy = (int8_t)(lu[0][1] - lu[0][0]);
                            q.dlv_dx = (int8_t)(lv[1][0] - lv[0][0]);
                            q.dlv_dy = (int8_t)(lv[0][1] - lv[0][0]);
                            // Ensure affine UV (diagonal matches)
                            if (lu[1][1] == q.lu00 + q.dlu_dx + q.dlu_dy &&
                                lv[1][1] == q.lv00 + q.dlv_dx + q.dlv_dy) {
                                q.uv_sig = (uint8_t)((q.lu00 & 1) | ((q.lv00 & 1) << 1) |
                                                     (((q.dlu_dx + 1) & 3) << 2) |
                                                     (((q.dlu_dy + 1) & 3) << 4) |
                                                     (((q.dlv_dx + 1) & 3) << 6));
                            } else {
                                q.axis = -1;
                            }
                        }
                    }
                }
            }
            quads.push_back(q);
        }
    }

    // Step 1: Hidden face culling for coincident opposite-facing solid 1x1 quads
    size_t culled_cnt = 0;
    {
        struct KeyHash {
            size_t operator()(uint64_t k) const noexcept {
                k ^= k >> 33; k *= 0xff51afd7ed558ccdULL; k ^= k >> 33; return (size_t)k;
            }
        };
        auto pack_pos = [](int8_t ax, int32_t pq, int32_t ix, int32_t iy) -> uint64_t {
            uint64_t a = (uint64_t)(ax & 3);
            uint64_t p = (uint64_t)((uint32_t)(pq + 32768) & 0xFFFFFu);
            uint64_t x = (uint64_t)((uint32_t)(ix + 32768) & 0xFFFFFu);
            uint64_t y = (uint64_t)((uint32_t)(iy + 32768) & 0xFFFFFu);
            return (a << 60) | (p << 40) | (x << 20) | y;
        };
        std::unordered_map<uint64_t, int, KeyHash> pos_map;
        pos_map.reserve(quads.size());
        for (int i = 0; i < (int)quads.size(); ++i) {
            const auto& q = quads[i];
            if (q.axis < 0 || q.is_cutout) continue;
            uint64_t key = pack_pos(q.axis, q.plane_q, q.ix, q.iy);
            auto it = pos_map.find(key);
            if (it == pos_map.end()) {
                pos_map.emplace(key, i);
            } else {
                int j = it->second;
                if (j >= 0 && quads[j].sgn == -q.sgn && !quads[j].culled) {
                    quads[j].culled = true;
                    quads[i].culled = true;
                    it->second = -1;
                    culled_cnt += 2;
                }
            }
        }
    }
    if (out_culled_quads) *out_culled_quads = culled_cnt;

    struct Bucket {
        std::vector<Vec4> verts;
        std::vector<int> idx;
        std::vector<Vec2f> uvs;
        std::vector<int16_t> face_tiles;
        std::vector<uint8_t> ao_opacity;
        std::unordered_map<uint64_t, int> vert_map;
    };
    const int num_chunks = grid_n * grid_n;
    std::vector<Bucket> solid_buckets((size_t)num_chunks);
    std::vector<Bucket> cutout_buckets((size_t)num_chunks);

    auto pack_vert_key = [](const Vec4& v) -> uint64_t {
        uint64_t x = (uint64_t)((uint32_t)((int32_t)llroundf(v.x * 64.0f) + 524288) & 0xFFFFFu);
        uint64_t y = (uint64_t)((uint32_t)((int32_t)llroundf(v.y * 64.0f) + 524288) & 0xFFFFFu);
        uint64_t z = (uint64_t)((uint32_t)((int32_t)llroundf(v.z * 64.0f) + 524288) & 0xFFFFFu);
        return (x << 40) | (y << 20) | z;
    };

    auto vertex_index = [&](Bucket& b, const Vec4& v) {
        auto [it, inserted] = b.vert_map.emplace(pack_vert_key(v), (int)b.verts.size());
        if (inserted) b.verts.push_back(v);
        return it->second;
    };

    auto emit_quad = [&](Bucket& b, const Vec4 v[4], const Vec2f uv[4], int16_t tile_id, bool double_sided, bool has_uv) {
        int vi[4];
        for (int k = 0; k < 4; ++k) vi[k] = vertex_index(b, v[k]);
        // Preserve LoadOBJ's exact CW winding: (0, 2, 1) and (0, 3, 2)
        b.idx.push_back(vi[0]); b.idx.push_back(vi[2]); b.idx.push_back(vi[1]);
        b.idx.push_back(vi[0]); b.idx.push_back(vi[3]); b.idx.push_back(vi[2]);
        if (has_uv) {
            b.uvs.push_back(uv[0]); b.uvs.push_back(uv[2]); b.uvs.push_back(uv[1]);
            b.uvs.push_back(uv[0]); b.uvs.push_back(uv[3]); b.uvs.push_back(uv[2]);
        }
        b.face_tiles.push_back(tile_id);
        b.face_tiles.push_back(tile_id);
        if (double_sided) {
            b.idx.push_back(vi[0]); b.idx.push_back(vi[1]); b.idx.push_back(vi[2]);
            b.idx.push_back(vi[0]); b.idx.push_back(vi[2]); b.idx.push_back(vi[3]);
            if (has_uv) {
                b.uvs.push_back(uv[0]); b.uvs.push_back(uv[1]); b.uvs.push_back(uv[2]);
                b.uvs.push_back(uv[0]); b.uvs.push_back(uv[2]); b.uvs.push_back(uv[3]);
            }
            b.face_tiles.push_back(tile_id);
            b.face_tiles.push_back(tile_id);
        }
    };

    // Step 2: Emit non-mergeable / cutout quads directly, and group solid grid quads for greedy meshing
    struct GroupKey {
        int chunk_id;
        int8_t axis, sgn;
        int32_t plane_q;
        int16_t col, row;
        int8_t lu00, lv00, dlu_dx, dlu_dy, dlv_dx, dlv_dy;
        bool operator==(const GroupKey& o) const {
            return chunk_id == o.chunk_id && axis == o.axis && sgn == o.sgn &&
                   plane_q == o.plane_q && col == o.col && row == o.row &&
                   lu00 == o.lu00 && lv00 == o.lv00 &&
                   dlu_dx == o.dlu_dx && dlu_dy == o.dlu_dy &&
                   dlv_dx == o.dlv_dx && dlv_dy == o.dlv_dy;
        }
    };
    struct GroupHash {
        size_t operator()(const GroupKey& g) const noexcept {
            uint64_t h = (uint64_t)(uint32_t)g.chunk_id * 0x9e3779b97f4a7c15ULL;
            h ^= (uint64_t)(uint32_t)g.plane_q * 0xbf58476d1ce4e5b9ULL;
            h ^= ((uint64_t)(uint16_t)g.col << 16) | (uint16_t)g.row;
            h ^= ((uint64_t)(g.axis & 3) << 32) | ((uint64_t)(g.sgn > 0 ? 1 : 0) << 34);
            h ^= ((uint64_t)(g.lu00 & 1) << 36) | ((uint64_t)(g.lv00 & 1) << 37) |
                 ((uint64_t)((g.dlu_dx + 1) & 3) << 38) | ((uint64_t)((g.dlu_dy + 1) & 3) << 40) |
                 ((uint64_t)((g.dlv_dx + 1) & 3) << 42) | ((uint64_t)((g.dlv_dy + 1) & 3) << 44);
            return (size_t)(h ^ (h >> 30));
        }
    };
    std::unordered_map<GroupKey, std::vector<int>, GroupHash> groups;
    size_t ds_added = 0;

    for (int qi = 0; qi < (int)quads.size(); ++qi) {
        const auto& q = quads[qi];
        if (q.culled) continue;
        if (q.is_cutout || q.axis < 0 || !q.has_uv) {
            Vec2f remapped[4] = {};
            if (q.has_uv) {
                for (int k = 0; k < 4; ++k) {
                    float lu = std::clamp((q.uv[k].u * 16384.0f - (q.col * 258.0f + 1.0f)) * (1.0f / 256.0f), 0.001f, 0.999f);
                    float lv = std::clamp((q.uv[k].v * 16384.0f - (q.row * 258.0f + 1.0f)) * (1.0f / 256.0f), 0.001f, 0.999f);
                    remapped[k].u = ((float)q.col + lu) * (1.0f / (float)ATLAS_COLS);
                    remapped[k].v = ((float)q.row + lv) * (1.0f / (float)ATLAS_ROWS);
                }
            }
            Bucket& b = q.is_cutout ? cutout_buckets[(size_t)q.chunk_id] : solid_buckets[(size_t)q.chunk_id];
            emit_quad(b, q.v, remapped, -1, q.is_cutout, q.has_uv);
            if (q.is_cutout) {
                // This atlas: short grass and the two halves of tall grass. Do not
                // weaken occlusion on other alpha-tested surfaces (leaves, fences).
                const int atlas_id = q.row * ATLAS_COLS + q.col;
                const bool grass = atlas_id == 39 || atlas_id == 298 || atlas_id == 299;
                b.ao_opacity.insert(b.ao_opacity.end(), 4, grass ? 102 : 255);
                ds_added += 2;
            }
        } else {
            GroupKey gk{ q.chunk_id, q.axis, q.sgn, q.plane_q, (int16_t)q.col, (int16_t)q.row,
                         q.lu00, q.lv00, q.dlu_dx, q.dlu_dy, q.dlv_dx, q.dlv_dy };
            groups[gk].push_back(qi);
        }
    }
    if (out_double_sided_tris) *out_double_sided_tris = ds_added;

    // Step 3: 2D Greedy Meshing per group
    size_t merged_cnt = 0;
    for (auto& kv : groups) {
        const auto& gk = kv.first;
        const auto& qlist = kv.second;
        if (qlist.size() == 1) {
            const auto& q = quads[qlist[0]];
            Vec2f remapped[4];
            for (int k = 0; k < 4; ++k) {
                float lu = std::clamp((q.uv[k].u * 16384.0f - (q.col * 258.0f + 1.0f)) * (1.0f / 256.0f), 0.001f, 0.999f);
                float lv = std::clamp((q.uv[k].v * 16384.0f - (q.row * 258.0f + 1.0f)) * (1.0f / 256.0f), 0.001f, 0.999f);
                remapped[k].u = ((float)q.col + lu) * (1.0f / (float)ATLAS_COLS);
                remapped[k].v = ((float)q.row + lv) * (1.0f / (float)ATLAS_ROWS);
            }
            emit_quad(solid_buckets[(size_t)gk.chunk_id], q.v, remapped, -1, false, true);
            ++merged_cnt;
            continue;
        }

        int min_x_i = INT32_MAX, max_x_i = INT32_MIN, min_y_i = INT32_MAX, max_y_i = INT32_MIN;
        for (int qi : qlist) {
            const auto& q = quads[qi];
            if (q.ix < min_x_i) min_x_i = q.ix;
            if (q.ix > max_x_i) max_x_i = q.ix;
            if (q.iy < min_y_i) min_y_i = q.iy;
            if (q.iy > max_y_i) max_y_i = q.iy;
        }
        const int gw = max_x_i - min_x_i + 1;
        const int gh = max_y_i - min_y_i + 1;
        std::vector<int> grid((size_t)gw * (size_t)gh, -1);
        for (int qi : qlist) {
            const auto& q = quads[qi];
            grid[(size_t)(q.iy - min_y_i) * (size_t)gw + (size_t)(q.ix - min_x_i)] = qi;
        }

        for (int gy = 0; gy < gh; ++gy) {
            for (int gx = 0; gx < gw; ++gx) {
                int qi = grid[(size_t)gy * (size_t)gw + (size_t)gx];
                if (qi < 0) continue;
                int w = 1;
                while (gx + w < gw && grid[(size_t)gy * (size_t)gw + (size_t)(gx + w)] >= 0) ++w;
                int h = 1;
                while (gy + h < gh) {
                    bool ok = true;
                    for (int dx = 0; dx < w; ++dx) {
                        if (grid[(size_t)(gy + h) * (size_t)gw + (size_t)(gx + dx)] < 0) { ok = false; break; }
                    }
                    if (!ok) break;
                    ++h;
                }
                for (int dy = 0; dy < h; ++dy)
                    for (int dx = 0; dx < w; ++dx)
                        grid[(size_t)(gy + dy) * (size_t)gw + (size_t)(gx + dx)] = -1;

                const auto& q = quads[qi];
                if (w == 1 && h == 1) {
                    Vec2f remapped[4];
                    for (int k = 0; k < 4; ++k) {
                        float lu = std::clamp((q.uv[k].u * 16384.0f - (q.col * 258.0f + 1.0f)) * (1.0f / 256.0f), 0.001f, 0.999f);
                        float lv = std::clamp((q.uv[k].v * 16384.0f - (q.row * 258.0f + 1.0f)) * (1.0f / 256.0f), 0.001f, 0.999f);
                        remapped[k].u = ((float)q.col + lu) * (1.0f / (float)ATLAS_COLS);
                        remapped[k].v = ((float)q.row + lv) * (1.0f / (float)ATLAS_ROWS);
                    }
                    emit_quad(solid_buckets[(size_t)gk.chunk_id], q.v, remapped, -1, false, true);
                } else {
                    const int a1 = (gk.axis == 0) ? 1 : 0;
                    const int a2 = (gk.axis == 2) ? 1 : 2;
                    auto comp = [](const Vec4& p, int a) { return a == 0 ? p.x : (a == 1 ? p.y : p.z); };
                    auto set_comp = [](Vec4& p, int a, float val) {
                        if (a == 0) p.x = val; else if (a == 1) p.y = val; else p.z = val;
                    };
                    const float x0_f = (float)(min_x_i + gx);
                    const float y0_f = (float)(min_y_i + gy);
                    const float x1_f = x0_f + (float)w;
                    const float y1_f = y0_f + (float)h;
                    Vec4 mv[4];
                    Vec2f muv[4];
                    for (int k = 0; k < 4; ++k) {
                        mv[k] = q.v[k];
                        int cx_b = (fabsf(comp(q.v[k], a1) - (float)q.ix) < 0.1f) ? 0 : 1;
                        int cy_b = (fabsf(comp(q.v[k], a2) - (float)q.iy) < 0.1f) ? 0 : 1;
                        set_comp(mv[k], a1, cx_b ? x1_f : x0_f);
                        set_comp(mv[k], a2, cy_b ? y1_f : y0_f);
                        muv[k].u = (float)gk.lu00 + (cx_b ? (float)gk.dlu_dx * (float)w : 0.0f) + (cy_b ? (float)gk.dlu_dy * (float)h : 0.0f);
                        muv[k].v = (float)gk.lv00 + (cx_b ? (float)gk.dlv_dx * (float)w : 0.0f) + (cy_b ? (float)gk.dlv_dy * (float)h : 0.0f);
                    }
                    const int16_t tid = (int16_t)((gk.row << 8) | gk.col);
                    emit_quad(solid_buckets[(size_t)gk.chunk_id], mv, muv, tid, false, true);
                }
                ++merged_cnt;
            }
        }
    }
    if (out_merged_quads) *out_merged_quads = merged_cnt;

    // A merged rectangle can meet several shorter edges, including across chunks.
    // Split its legs at existing grid vertices before projection: rounding one long
    // edge and several short ones to 1/16 pixel independently leaves T-junctions.
    std::unordered_set<uint64_t> grid_corners;
    for (const auto& b : solid_buckets)
        for (const auto& v : b.verts) grid_corners.insert(pack_vert_key(v));

    struct Corner { int index; Vec2f uv; };
    for (auto& b : solid_buckets) {
        if (b.uvs.size() != b.idx.size()) continue;
        const size_t original = b.idx.size();
        std::vector<Corner> leg;
        for (size_t t = 0; t < original; t += 3) {
            const int16_t tile = b.face_tiles[t / 3];
            if (tile < 0) continue; // Only the merged, tile-local rectangles.
            auto at = [&](int k) { return Corner{b.idx[t+k], b.uvs[t+k]}; };
            // Both triangles have the original 0-2 diagonal; rotate cyclically
            // so the hypotenuse is A-B and the two outer legs are B-C and C-A.
            const int k = (t / 3) % 2 ? 2 : 0;
            const Corner a = at(k), c = at((k+2)%3);
            Corner anchor = at((k+1)%3);
            auto append = [&](Corner x, Corner y, Corner z) {
                b.idx.insert(b.idx.end(), {x.index, y.index, z.index});
                b.uvs.insert(b.uvs.end(), {x.uv, y.uv, z.uv});
                b.face_tiles.push_back(tile);
            };
            auto splits = [&](Corner from, Corner to) {
                leg.clear();
                const auto p = b.verts[from.index], q = b.verts[to.index];
                const Vec4 d = q - p;
                const int steps = (int)std::round(std::max({fabsf(d.x), fabsf(d.y), fabsf(d.z)}));
                if (steps < 2) return;
                const Vec4 step = d / (float)steps;
                for (int j = 1; j < steps; ++j) {
                    const Vec4 v = p + step * (float)j;
                    const auto key = pack_vert_key(v);
                    if (!grid_corners.contains(key)) continue;
                    const int id = vertex_index(b, v);
                    const float f = (float)j / steps;
                    leg.push_back({id, {std::lerp(from.uv.u, to.uv.u, f), std::lerp(from.uv.v, to.uv.v, f)}});
                }
            };
            splits(anchor, c);
            for (auto p : leg) { append(a, anchor, p); anchor = p; }
            splits(c, a);
            Corner last = c;
            for (auto p : leg) { append(anchor, last, p); last = p; }
            b.idx[t] = a.index; b.idx[t+1] = anchor.index; b.idx[t+2] = last.index;
            b.uvs[t] = a.uv; b.uvs[t+1] = anchor.uv; b.uvs[t+2] = last.uv;
        }
    }

    std::vector<Mesh> chunks;
    chunks.reserve(solid_buckets.size() + cutout_buckets.size());
    auto emit_buckets = [&](std::vector<Bucket>& bvec, const std::shared_ptr<Texture>& tex) {
        for (auto& b : bvec) {
            if (b.idx.empty()) continue;
            Mesh cm;
            cm.vertices = std::move(b.verts);
            cm.indices = std::move(b.idx);
            cm.colors.emplace_back(255, 255, 255); // One uniform color, not three copies per triangle.
            cm.uvs = std::move(b.uvs);
            cm.face_tiles = std::move(b.face_tiles);
            cm.face_ao_opacity = std::move(b.ao_opacity);
            cm.material = mat;
            cm.texture = tex;
            Vec4 c{0, 0, 0, 0};
            for (const auto& v : cm.vertices) c = c + v;
            c = c * (1.0f / (float)cm.vertices.size());
            c.w = 1.0f;
            cm.center = c;
            float r = 0.0f;
            for (const auto& v : cm.vertices) {
                float dx = v.x - c.x, dy = v.y - c.y, dz = v.z - c.z;
                float d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d > r) r = d;
            }
            cm.bounding_radius = r;
            chunks.push_back(std::move(cm));
        }
    };
    emit_buckets(solid_buckets, solid_atlas);
    emit_buckets(cutout_buckets, cutout_atlas);
    return chunks;
}

static void aim_camera(Camera& cam, const Vec4& pos, const Vec4& target) {
    cam.pos = pos;
    float dx = target.x - pos.x;
    float dy = target.y - pos.y;
    float dz = target.z - pos.z;
    float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len > 1e-5f) {
        dx /= len; dy /= len; dz /= len;
        cam.a_y = -asinf(std::clamp(dy, -0.99f, 0.99f));
        cam.a_x = atan2f(dx, dz);
    }
}

static void setup_renderer(Renderer& r, const std::vector<Mesh>& chunks, const std::shared_ptr<EnvironmentIBL>& sky) {
    r.set_aa(FXAA);
    r.set_shadows(false);
    r.set_smooth_shading(false);
    r.set_fog(true, Vec3(135, 185, 235), 110.0f, 310.0f);
    r.set_tone_mapping(true);
    r.set_dithering(false);
    r.set_ibl_environment(sky);
    r.set_exposure(1.05f);
    r.get_camera()->n = 0.5f;
    r.get_camera()->f = 360.0f;
    r.add_meshes(chunks);
    r.add_lights({
        Light{ Vec4(120, 180, 90, 1), Vec3(255, 245, 220), 42000.0f },
        Light{ Vec4(-110, 100, -100, 1), Vec3(150, 200, 255), 14000.0f }
    });
}

int main(int argc, char** argv) {
    bool bench_mode = false, bench_ansi = false, ssao = true;
    bool adaptive_ansi = true, scroll_comp = false;
    int ansi_tolerance = 4;
    double duration_sec = 0.0;
    TerminalProtocol proto = TerminalProtocol::Ansi;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--bench") == 0) bench_mode = true;
        else if (strcmp(argv[i], "--bench-ansi") == 0) bench_mode = bench_ansi = true;
        else if (strcmp(argv[i], "--ssao") == 0) ssao = true;
        else if (strcmp(argv[i], "--no-ssao") == 0) ssao = false;
        else if (strcmp(argv[i], "--ansi-tolerance") == 0 && i + 1 < argc)
            ansi_tolerance = std::clamp(std::atoi(argv[++i]), 0, 32);
        else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) duration_sec = atof(argv[++i]);
        else if (strcmp(argv[i], "--sixel") == 0) proto = TerminalProtocol::Sixel;
        else if (strcmp(argv[i], "--kitty") == 0) proto = TerminalProtocol::Kitty;
        else if (strcmp(argv[i], "--ansi") == 0 || strcmp(argv[i], "--quarter") == 0) proto = TerminalProtocol::Ansi;
        else if (strcmp(argv[i], "--half") == 0 || strcmp(argv[i], "--ansi-half") == 0) proto = TerminalProtocol::AnsiHalf;
        else if (strcmp(argv[i], "--full") == 0 || strcmp(argv[i], "--ansi-full") == 0) proto = TerminalProtocol::AnsiFull;
        else if (strcmp(argv[i], "--auto-protocol") == 0) proto = Renderer::detect_terminal_protocol();
        else if (strcmp(argv[i], "--adaptive") == 0) adaptive_ansi = true;
        else if (strcmp(argv[i], "--no-adaptive") == 0) adaptive_ansi = false;
        else if (strcmp(argv[i], "--scroll-comp") == 0) scroll_comp = true;
        else if (strcmp(argv[i], "--no-scroll-comp") == 0) scroll_comp = false;
    }

    auto t_load0 = std::chrono::high_resolution_clock::now();
    auto atlas = Texture::LoadPPM("assets/big_village/village_atlas.ppm");
    if (!atlas) {
        std::fprintf(stderr, "Failed to load assets/big_village/village_atlas.ppm\n");
        return 1;
    }
    if (!atlas->load_alpha_pgm("assets/big_village/village_alpha.pgm")) {
        std::fprintf(stderr, "Warning: failed to load assets/big_village/village_alpha.pgm\n");
    }
    atlas->atlas_tile_w = 32;
    atlas->atlas_tile_h = 32;
    atlas->bilinear = true;
    atlas->mag_nearest = true;
    atlas->alpha_nearest = true;
    atlas->alpha_cutoff = 0.5f;
    atlas->generate_mipmaps();

    // Solid-block atlas copy with has_alpha=false so opaque triangles completely skip alpha testing
    auto solid_atlas = std::make_shared<Texture>(*atlas);
    solid_atlas->has_alpha = false;
    solid_atlas->alpha.clear();
    for (auto& ml : solid_atlas->mips) ml.alpha.clear();

    Material pbr_mat = Material::PBR(0.0f, 0.88f, 1.0f, 1.5f, 1.0f);
    auto raw = Mesh::LoadOBJ("assets/big_village/Big Village.obj", { Vec3(255, 255, 255) }, pbr_mat);
    if (raw.empty()) {
        std::fprintf(stderr, "Failed to load assets/big_village/Big Village.obj\n");
        return 1;
    }
    size_t ds_tris = 0, culled_quads = 0, merged_quads = 0;
    auto chunks = split_into_chunks(raw, solid_atlas, atlas, pbr_mat, 8, &ds_tris, &culled_quads, &merged_quads);
    size_t total_tris = 0;
    for (const auto& c : chunks) total_tris += c.indices.size() / 3;
    auto sky = EnvironmentIBL::OutdoorSky(0.95f);
    auto t_load1 = std::chrono::high_resolution_clock::now();
    double load_ms = std::chrono::duration<double, std::milli>(t_load1 - t_load0).count();

    if (bench_mode) {
        std::printf("VILLAGE_LOADED chunks=%zu tris=%zu ds_added=%zu culled_quads=%zu merged_quads=%zu mips=%zu alpha=%d load=%.1fms threads=%u\n",
                    chunks.size(), total_tris, ds_tris, culled_quads, merged_quads, atlas->mips.size(),
                    atlas->has_alpha ? 1 : 0, load_ms, std::thread::hardware_concurrency());
        std::vector<std::pair<int, int>> res_list = {
            {640, 160}, {960, 240}, {1280, 320}, {1600, 400}, {1920, 480}
        };
        if (bench_ansi) res_list = {{320, 100}, {640, 160}, {960, 240}};
        for (auto [w, h] : res_list) {
            Renderer r(Renderer::Output::Offscreen);
            setup_renderer(r, chunks, sky);
            r.set_ssao(ssao, 5.0f, 1.35f);
            r.set_resolution(w, h);
            r.set_ansi_tolerance(ansi_tolerance);
            r.set_profiling(true);
            r.launch();
            for (int i = 0; i < 4; ++i) {
                float a = i * 0.05f;
                aim_camera(*r.get_camera(), Vec4(cosf(a) * 105.0f, 68.0f, sinf(a) * 105.0f, 1.0f), Vec4(0.0f, 28.0f, 0.0f, 1.0f));
                r.render_frame();
            }
            const int frames = 40;
            size_t bytes = 0, commands = 0;
            if (bench_ansi) r.get_screen()->draw();
            std::vector<double> times;
            times.reserve(frames);
            Renderer::FrameProfile psum{};
            for (int i = 0; i < frames; ++i) {
                float a = i * 0.04f;
                aim_camera(*r.get_camera(), Vec4(cosf(a) * 105.0f, 68.0f, sinf(a) * 105.0f, 1.0f), Vec4(0.0f, 28.0f, 0.0f, 1.0f));
                auto t0 = std::chrono::high_resolution_clock::now();
                r.render_frame();
                auto t1 = std::chrono::high_resolution_clock::now();
                if (bench_ansi) {
                    auto* screen = r.get_screen();
                    screen->draw();
                    const auto& text = screen->output_buf;
                    bytes += text.size();
                    commands += std::count(text.begin(), text.end(), '\x1b');
                    continue;
                }
                times.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
                const auto& lp = r.get_last_profile();
                psum.cull_ms += lp.cull_ms;
                psum.shadow_ms += lp.shadow_ms;
                psum.geom_bin_ms += lp.geom_bin_ms;
                psum.raster_ms += lp.raster_ms;
                psum.ssao_ms += lp.ssao_ms;
                psum.hiz_ms += lp.hiz_ms;
                psum.fxaa_ms += lp.fxaa_ms;
                psum.draw_band_ms += lp.draw_band_ms;
                psum.io_ms += lp.io_ms;
            }
            if (bench_ansi) {
                std::printf("ANSI %dx%d cells tol=%d: %.1f bytes/frame, %.1f sequences/frame\n",
                            w/2, h/2, ansi_tolerance, double(bytes)/frames, double(commands)/frames);
                continue;
            }
            double sum = 0.0;
            for (double t : times) sum += t;
            double avg = sum / times.size();
            const double inv_f = 1.0 / (double)frames;
            std::sort(times.begin(), times.end(), std::greater<double>());
            int n1 = std::max(1, (int)(times.size() * 0.01));
            int n5 = std::max(1, (int)(times.size() * 0.05));
            double s1 = 0.0, s5 = 0.0;
            for (int i = 0; i < n1; ++i) s1 += times[i];
            for (int i = 0; i < n5; ++i) s5 += times[i];
            std::printf("VLG %4dx%-3d (%3dx%-3d cells): avg=%7.3fms (%6.1f FPS) | 1%%Low=%6.1f | 5%%Low=%6.1f\n"
                        "    [prof ms] cull=%.3f sh=%.3f geom=%.3f rast=%.3f hiz=%.3f fxaa=%.3f draw=%.3f io=%.3f ssao=%.3f\n",
                        w, h, w / 2, h / 2, avg, 1000.0 / avg, 1000.0 / (s1 / n1), 1000.0 / (s5 / n5),
                        psum.cull_ms * inv_f, psum.shadow_ms * inv_f, psum.geom_bin_ms * inv_f,
                        psum.raster_ms * inv_f, psum.hiz_ms * inv_f, psum.fxaa_ms * inv_f,
                        psum.draw_band_ms * inv_f, psum.io_ms * inv_f, psum.ssao_ms * inv_f);
            std::fflush(stdout);
        }
        return 0;
    }

    Renderer r;
    setup_renderer(r, chunks, sky);
    r.set_ssao(ssao, 5.0f, 1.35f);
    r.set_ansi_tolerance(ansi_tolerance);
    r.set_terminal_protocol(proto);
    r.set_adaptive_ansi(adaptive_ansi);
    r.set_scroll_compensation(scroll_comp);
    r.set_skip_busy_frames(true);
    r.toggle_fps();
    r.launch();
    aim_camera(*r.get_camera(), Vec4(98.0f, 64.0f, 0.0f, 1.0f), Vec4(0.0f, 28.0f, 0.0f, 1.0f));

    auto t_start = std::chrono::high_resolution_clock::now();
    while (true) {
        if (platform::key_down(0x1B)) break;  // ESC to exit
        if (duration_sec > 0.0) {
            auto now = std::chrono::high_resolution_clock::now();
            double elapsed = std::chrono::duration<double>(now - t_start).count();
            if (elapsed >= duration_sec) break;
        }
        r.controller();
        r.update();
    }
    return 0;
}
