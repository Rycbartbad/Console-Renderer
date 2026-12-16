// ── Camera implementation ──────────────────────────────────────
Camera::Camera() {
    width = height = 1;
    n = 1;
    f = 100;
    pos = Vec4(0, 0, 0, 1);
    a_x = a_y = 0;
    platform::get_cursor_pos(p1x, p1y);
    p2x = p1x;
    p2y = p1y;
}
void
Camera::update_from(const Screen& s) {
    if (s.height > 0) {
        const float pixel_aspect =
            (s.protocol == TerminalProtocol::Ansi || s.protocol == TerminalProtocol::AnsiFull) ? 0.5f : 1.0f;
        width = (pixel_aspect * (float)s.width) / (float)s.height;
    }
}

void
Camera::pre_project_verts(const std::vector<Mesh>& meshes, std::vector<Vec4>& out) const {
    out.clear();
    const float kx = n * 2.0f / width;
    const float ky = -n * 2.0f;
    const float kz = (f + n) / (f - n);
    const float kw = (-2.0f * n * f) / (f - n);
    for (auto& m : meshes)
        for (auto& s : m.vertices)
            out.push_back({ s.x * kx, s.y * ky, s.z * kz + kw, s.z });
}

void
Camera::pre_project_visible(const std::vector<Mesh>& meshes,
                            const std::vector<bool>& visible,
                            const Mat4& vm,
                            int screen_w,
                            int screen_h,
                            std::vector<Vec4>& out_proj,
                            std::vector<size_t>& out_offsets,
                            std::vector<ScreenBounds>& out_bounds) const {
    out_proj.clear();
    out_offsets.resize(meshes.size());
    out_bounds.resize(meshes.size());
    const float kx = n * 2.0f / width;
    const float ky = -n * 2.0f;
    const float kz = (f + n) / (f - n);
    const float kw = (-2.0f * n * f) / (f - n);
    const float sx = 0.5f * screen_w;
    const float sy = 0.5f * screen_h;
    const bool has_jitter = (jitter_x != 0.0f || jitter_y != 0.0f) && screen_w > 0 && screen_h > 0;
    const float jx = has_jitter ? jitter_x * 1.2f / screen_w : 0.0f;
    const float jy = has_jitter ? jitter_y * 1.2f / screen_h : 0.0f;

    for (size_t mi = 0; mi < meshes.size(); ++mi) {
        out_offsets[mi] = out_proj.size();
        ScreenBounds b{ 1e9f, -1e9f, 1e9f, -1e9f, false };
        if (mi < visible.size() && !visible[mi]) {
            out_bounds[mi] = b;
            continue;
        }
        const auto& verts = meshes[mi].vertices;
        bool any_behind = false;
        for (const auto& wv : verts) {
            Vec4 s = vm * wv;
            Vec4 p{ s.x * kx, s.y * ky, s.z * kz + kw, s.z };
            if (has_jitter) {
                p.x += jx * p.w;
                p.y += jy * p.w;
            }
            out_proj.push_back(p);
            if (p.z < -p.w || p.w <= 0.001f) {
                any_behind = true;
                continue;
            }
            float iw = 1.0f / p.w;
            float scx = (p.x * iw + 1.0f) * sx;
            float scy = (p.y * iw + 1.0f) * sy;
            if (scx < b.mnx) b.mnx = scx;
            if (scx > b.mxx) b.mxx = scx;
            if (scy < b.mny) b.mny = scy;
            if (scy > b.mxy) b.mxy = scy;
            b.valid = true;
        }
        // If any vertex is behind the near plane, clipped triangles can expand beyond remaining vertices
        if (any_behind) {
            b.mnx = 0.0f;
            b.mxx = (float)screen_w;
            b.mny = 0.0f;
            b.mxy = (float)screen_h;
            b.valid = true;
        }
        out_bounds[mi] = b;
    }
}

namespace render_geometry_detail {

// One extra vertex per plane at most for a convex polygon. Keep attributes
// together so clipped triangles and quads use the same interpolation path.
struct ClipVertex {
    Vec4 p;
    Vec2f uv;
    Vec4 normal, tangent, previous;
};
constexpr int max_vertices = 3 + 6;
constexpr uint32_t invalid = 64u;
constexpr float max_fixed = 134217728.0f;

static inline bool finite(float x) {
    return (std::bit_cast<uint32_t>(x) & 0x7f800000u) != 0x7f800000u;
}

static inline uint32_t outcode(const Vec4& p) {
    if (!finite(p.x) || !finite(p.y) || !finite(p.z) || !finite(p.w)) return invalid;
    return (p.z < -p.w ? 1u : 0u) | (p.z > p.w ? 2u : 0u) |
           (p.x < -p.w ? 4u : 0u) | (p.x > p.w ? 8u : 0u) |
           (p.y < -p.w ? 16u : 0u) | (p.y > p.w ? 32u : 0u);
}

static inline double distance_to_plane(const Vec4& p, uint32_t plane) {
    const double axis = plane <= 2 ? p.z : (plane <= 8 ? p.x : p.y);
    return (double)p.w + ((plane & (1u | 4u | 16u)) ? axis : -axis);
}

static int clip_polygon(ClipVertex (&vertices)[max_vertices], uint32_t mask) {
    ClipVertex scratch[max_vertices];
    auto* src = vertices;
    auto* dst = scratch;
    int count = 3;
    for (uint32_t plane = 1; plane <= 32; plane <<= 1) {
        if (!(mask & plane)) continue;
        int written = 0;
        double d0 = distance_to_plane(src[count - 1].p, plane);
        for (int i = 0; i < count; ++i) {
            const auto& a = src[i ? i - 1 : count - 1];
            const auto& b = src[i];
            const double d1 = distance_to_plane(b.p, plane);
            // Strict crossings only: a vertex exactly on the plane is copied once.
            if ((d0 < 0 && d1 > 0) || (d0 > 0 && d1 < 0)) {
                if (written == max_vertices) return 0;
                // Compute both weights independently for edges spanning many orders
                // of magnitude; 1-t can round to zero at an extreme endpoint.
                const double wa = d1 / (d1 - d0), wb = d0 / (d0 - d1);
                auto mix = [=](float x, float y) { return (float)(wa * x + wb * y); };
                auto blend = [&](const Vec4& u, const Vec4& v) {
                    return Vec4{ mix(u.x, v.x), mix(u.y, v.y), mix(u.z, v.z), mix(u.w, v.w) };
                };
                Vec4 p = blend(a.p, b.p);
                const float boundary = (plane & (1u | 4u | 16u)) ? -p.w : p.w;
                if (plane <= 2) p.z = boundary;
                else if (plane <= 8) p.x = boundary;
                else p.y = boundary;
                dst[written++] = { p, { mix(a.uv.u, b.uv.u), mix(a.uv.v, b.uv.v) },
                                   blend(a.normal, b.normal), blend(a.tangent, b.tangent), blend(a.previous, b.previous) };
            }
            if (d1 >= 0) {
                if (written == max_vertices) return 0;
                dst[written++] = b;
            }
            d0 = d1;
        }
        if (written < 3) return 0;
        count = written;
        std::swap(src, dst);
    }
    if (src != vertices) std::copy_n(src, count, vertices);
    return count;
}

static inline int to_fixed(float p, float iw, float scale) {
    return fast_round_to_int(std::clamp((p * iw + 1.0f) * scale, 0.0f, max_fixed));
}

struct Projection {
    std::vector<float>& x;
    std::vector<float>& y;
    std::vector<float>& z;
    std::vector<float>& w;
    std::vector<float>& iw;
    std::vector<int>& sx;
    std::vector<int>& sy;
    std::vector<uint32_t>& clip;

    void resize(size_t count) {
        x.resize(count); y.resize(count); z.resize(count); w.resize(count);
        iw.resize(count); sx.resize(count); sy.resize(count); clip.resize(count);
    }

    void set(size_t i, const Vec4& p, float sx16, float sy16) {
        x[i] = p.x; y[i] = p.y; z[i] = p.z; w[i] = p.w;
        clip[i] = outcode(p);
        if (clip[i] || !(p.w >= 1e-30f)) {
            if (!(p.w >= 1e-30f) && !clip[i]) clip[i] = invalid;
            iw[i] = 0; sx[i] = sy[i] = 0;
            return;
        }
        iw[i] = 1.0f / p.w;
        sx[i] = to_fixed(p.x, iw[i], sx16);
        sy[i] = to_fixed(p.y, iw[i], sy16);
    }
};

static bool reset_bins(int cols, int rows, int tw, int th, int width, int height,
                       std::vector<std::vector<int>>& bins) {
    if (cols <= 0 || rows <= 0 || tw <= 0 || th <= 0 || width <= 0 || height <= 0 ||
        width > (1 << 23) || height > (1 << 23) || (size_t)rows > bins.max_size() / (size_t)cols) {
        bins.clear();
        return false;
    }
    bins.resize((size_t)cols * (size_t)rows);
    for (auto& bin : bins) bin.clear();
    return true;
}

static void bin_projected_mesh(const Mesh& mesh, const Projection& proj, const Mat4& vm,
                               const std::vector<Light>& lights, float inv_kx, float inv_ky, float jx, float jy,
                               int eff_w, int eff_h, int tile_cols, int tile_rows, int tile_w_eff, int tile_h_eff,
                               ScreenTriangleSoA& out_soa, std::vector<LightPrecomp>& out_tri_lights,
                               std::vector<std::vector<int>>& out_tile_bins, bool smooth_shading,
                               int part = 0, int parts = 1, const Vec4* previous = nullptr) {
    const size_t vn = mesh.vertices.size();
    const int lc = (int)lights.size();
    const auto& [px_out, py_out, pz_out, pw_out, iw_out, sx_out, sy_out, cl_out] = proj;
    const Vec4& vr0 = vm.row(0);
    const Vec4& vr1 = vm.row(1);
    const Vec4& vr2 = vm.row(2);
    const bool use_smooth = smooth_shading && (mesh.normals.size() == vn);
    const auto& mat = mesh.material;
    const bool is_pbr = mat.pbr;
    const Texture* mesh_tex = (mesh.texture && !mesh.texture->empty()) ? mesh.texture.get() : nullptr;
    const Texture* mesh_norm_tex = (is_pbr && mesh.normal_map && !mesh.normal_map->empty()) ? mesh.normal_map.get() : nullptr;
    const Texture* mesh_mr_tex = (is_pbr && mesh.metallic_roughness_map && !mesh.metallic_roughness_map->empty()) ? mesh.metallic_roughness_map.get() : nullptr;
    const Texture* mesh_ao_tex = (is_pbr && mesh.ao_map && !mesh.ao_map->empty()) ? mesh.ao_map.get() : nullptr;
    const Texture* mesh_em_tex = (is_pbr && mesh.emissive_map && !mesh.emissive_map->empty()) ? mesh.emissive_map.get() : nullptr;
    const bool any_tex = (mesh_tex || mesh_norm_tex || mesh_mr_tex || mesh_ao_tex || mesh_em_tex);
    const bool uv_per_idx = any_tex && (mesh.uvs.size() == mesh.indices.size());
    const bool uv_per_vert = any_tex && !uv_per_idx && (mesh.uvs.size() == vn);
    const bool use_uv = uv_per_idx || uv_per_vert;
    if (!use_uv) {
        mesh_tex = nullptr; mesh_norm_tex = nullptr; mesh_mr_tex = nullptr; mesh_ao_tex = nullptr; mesh_em_tex = nullptr;
    }
    const bool use_mesh_tangents = (mesh_norm_tex != nullptr) && (mesh.tangents.size() == vn);
    const bool has_face_tiles = mesh.face_tiles.size() == mesh.indices.size() / 3;
    const float kd = mat.k_diffuse * 255.0f;
    const float ks = mat.k_specular * 255.0f;

    bool has_cached = false;
    Vec3 cached_color(0, 0, 0);
    Vec3 cached_ambient(0, 0, 0);
    int cached_light_off = 0;
    uint32_t bid = 0;

    auto xform = [&](const Vec4& n_in, float handed) {
        Vec4 r{
            vr0.x * n_in.x + vr0.y * n_in.y + vr0.z * n_in.z,
            vr1.x * n_in.x + vr1.y * n_in.y + vr1.z * n_in.z,
            vr2.x * n_in.x + vr2.y * n_in.y + vr2.z * n_in.z,
            handed
        };
        const float l2 = r.x * r.x + r.y * r.y + r.z * r.z;
        if (l2 > 1e-10f) { const float il = fast_rsqrt(l2); r.x *= il; r.y *= il; r.z *= il; }
        return r;
    };

    auto emit_tri = [&](int ti,
                        int x0, int y0, int x1, int y1, int x2, int y2,
                        int mnx, int mxx, int mny, int mxy,
                        float b0x, float b0y, float b0z, float iz0_v,
                        float b1x, float b1y, float b1z, float iz1_v,
                        float b2x, float b2y, float b2z, float iz2_v,
                        const Vec2f& uv0, const Vec2f& uv1, const Vec2f& uv2,
                        const Vec4& n0_raw, const Vec4& n1_raw, const Vec4& n2_raw,
                        const Vec4& t0_raw, const Vec4& t1_raw, const Vec4& t2_raw) {
        const Vec3 color = mesh.colors.size() == 1 ? mesh.colors.front() : mesh_face_color(mesh, ti);
        if (!has_cached || !(color == cached_color)) {
            cached_color = color;
            // Ambient is a material term, independent of the number or color of direct lights.
            const float ka = finite(mat.k_ambient) ? std::clamp(mat.k_ambient, 0.0f, 1.0f) : 0.0f;
            cached_ambient = is_pbr ? Vec3{} : unpack_color(pack_color(color)) * ka;
            if (is_pbr) {
                if (!has_cached) {
                    cached_light_off = (int)out_tri_lights.size();
                    for (int li = 0; li < lc; ++li) {
                        const auto& L = lights[li];
                        const float lr = PBRTables::srgb_u8_to_linear(L.color.x) * L.intensity;
                        const float lg = PBRTables::srgb_u8_to_linear(L.color.y) * L.intensity;
                        const float lb = PBRTables::srgb_u8_to_linear(L.color.z) * L.intensity;
                        out_tri_lights.push_back({ L.pos, L.intensity, lr, lg, lb, 0.0f, 0.0f, 0.0f });
                    }
                }
            } else {
                cached_light_off = (int)out_tri_lights.size();
                for (int li = 0; li < lc; ++li) {
                    const auto& L = lights[li];
                    const float lr = PBRTables::srgb_u8_to_linear(L.color.x);
                    const float lg = PBRTables::srgb_u8_to_linear(L.color.y);
                    const float lb = PBRTables::srgb_u8_to_linear(L.color.z);
                    out_tri_lights.push_back({
                        L.pos, L.intensity,
                        PBRTables::srgb_u8_to_linear(color.x) * lr * kd,
                        PBRTables::srgb_u8_to_linear(color.y) * lg * kd,
                        PBRTables::srgb_u8_to_linear(color.z) * lb * kd,
                        lr * ks, lg * ks, lb * ks
                    });
                }
            }
            has_cached = true;
            bid = (uint32_t)out_soa.batches.size();
            TriBatch tb{};
            tb.mat = mat; tb.base_color_srgb = color; tb.ambient_col = cached_ambient;
            tb.linear_lighting = !is_pbr; tb.moving = previous != nullptr;
            tb.light_offset = cached_light_off; tb.light_count = lc;
            tb.tex = mesh_tex; tb.normal_tex = mesh_norm_tex; tb.mr_tex = mesh_mr_tex;
            tb.ao_tex = mesh_ao_tex; tb.emissive_tex = mesh_em_tex;
            tb.smooth = use_smooth; tb.has_uv = use_uv;
            tb.precompute_pbr();
            out_soa.batches.push_back(tb);
        }

        const float e2x = b2x - b0x, e2y = b2y - b0y, e2z = b2z - b0z;
        const float e1x = b1x - b0x, e1y = b1y - b0y, e1z = b1z - b0z;
        float fnx = e2y * e1z - e2z * e1y;
        float fny = e2z * e1x - e2x * e1z;
        float fnz = e2x * e1y - e2y * e1x;
        const float nlen2 = fnx * fnx + fny * fny + fnz * fnz;
        if (nlen2 > 1e-10f) {
            const float inl = fast_rsqrt(nlen2);
            fnx *= inl; fny *= inl; fnz *= inl;
        }

        int32_t s_idx = -1;
        if (use_smooth) {
            const Vec4 vn0 = xform(n0_raw, 0.0f);
            const Vec4 vn1 = xform(n1_raw, 0.0f);
            const Vec4 vn2 = xform(n2_raw, 0.0f);
            s_idx = (int32_t)out_soa.smooth_normals.size();
            out_soa.smooth_normals.push_back({ vn0.x, vn0.y, vn0.z, vn1.x, vn1.y, vn1.z, vn2.x, vn2.y, vn2.z });
        }

        int32_t t_idx = -1;
        if (mesh_norm_tex != nullptr) {
            Vec4 vt0{ 1, 0, 0, 1 }, vt1{ 1, 0, 0, 1 }, vt2{ 1, 0, 0, 1 };
            if (use_mesh_tangents) {
                vt0 = xform(t0_raw, t0_raw.w);
                vt1 = xform(t1_raw, t1_raw.w);
                vt2 = xform(t2_raw, t2_raw.w);
            } else {
                const float dx1 = b1x - b0x, dy1 = b1y - b0y, dz1 = b1z - b0z;
                const float dx2 = b2x - b0x, dy2 = b2y - b0y, dz2 = b2z - b0z;
                const float du1 = uv1.u - uv0.u, dv1 = uv1.v - uv0.v;
                const float du2 = uv2.u - uv0.u, dv2 = uv2.v - uv0.v;
                const float det = du1 * dv2 - du2 * dv1;
                if (fabsf(det) > 1e-8f) {
                    const float idet = 1.0f / det;
                    float tx = (dv2 * dx1 - dv1 * dx2) * idet;
                    float ty = (dv2 * dy1 - dv1 * dy2) * idet;
                    float tz = (dv2 * dz1 - dv1 * dz2) * idet;
                    const float bx = (-du2 * dx1 + du1 * dx2) * idet;
                    const float by = (-du2 * dy1 + du1 * dy2) * idet;
                    const float bz = (-du2 * dz1 + du1 * dz2) * idet;
                    const float l2 = tx * tx + ty * ty + tz * tz;
                    if (l2 > 1e-10f) { const float il = fast_rsqrt(l2); tx *= il; ty *= il; tz *= il; }
                    const float cx = fny * tz - fnz * ty;
                    const float cy = fnz * tx - fnx * tz;
                    const float cz = fnx * ty - fny * tx;
                    const float handed = (cx * bx + cy * by + cz * bz < 0.0f) ? -1.0f : 1.0f;
                    vt0 = vt1 = vt2 = Vec4(tx, ty, tz, handed);
                }
            }
            t_idx = (int32_t)out_soa.tri_tangents.size();
            out_soa.tri_tangents.push_back({ vt0.x, vt0.y, vt0.z, vt0.w, vt1.x, vt1.y, vt1.z, vt1.w, vt2.x, vt2.y, vt2.z, vt2.w });
        }

        const int tri_idx = (int)out_soa.max_inv_z.size();
        out_soa.max_inv_z.push_back(std::max(iz0_v, std::max(iz1_v, iz2_v)));
        out_soa.batch_id.push_back(bid);
        out_soa.data.push_back(ScreenTriangleSoA::TriData{
            x0, y0, x1, y1, x2, y2,
            b0x, b0y, b0z, iz0_v,
            b1x, b1y, b1z, iz1_v,
            b2x, b2y, b2z, iz2_v,
            fnx, fny, fnz,
            uv0.u, uv0.v, uv1.u, uv1.v, uv2.u, uv2.v,
            s_idx, t_idx,
            has_face_tiles ? mesh.face_tiles[(size_t)(ti / 3)] : (int16_t)-1,
            (size_t)(ti / 3) < mesh.face_ao_opacity.size() ? mesh.face_ao_opacity[ti / 3] : uint8_t{255}
        });

        const int tx0 = std::min(mnx / tile_w_eff, tile_cols - 1);
        const int ty0 = std::min(mny / tile_h_eff, tile_rows - 1);
        const size_t first_tile = (size_t)ty0 * tile_cols + tx0;
        if (mxx <= (int64_t)(tx0 + 1) * tile_w_eff && mxy <= (int64_t)(ty0 + 1) * tile_h_eff) {
            out_tile_bins[first_tile].push_back(tri_idx);
            return;
        }
        const int tx1 = std::min((mxx - 1) / tile_w_eff, tile_cols - 1);
        const int ty1 = std::min((mxy - 1) / tile_h_eff, tile_rows - 1);
        for (int ty = ty0; ty <= ty1; ++ty) {
            const size_t row_base = (size_t)ty * tile_cols;
            for (int tx = tx0; tx <= tx1; ++tx)
                out_tile_bins[row_base + (size_t)tx].push_back(tri_idx);
        }
    };

    auto record_motion = [&](const Vec4& a, const Vec4& b, const Vec4& c) {
        const auto& t = out_soa.data.back();
        out_soa.motion.resize(out_soa.data.size());
        out_soa.motion.back() = { a * t.iz0, b * t.iz1, c * t.iz2, t.x0,t.y0,t.x1,t.y1,t.x2,t.y2 };
    };
    const int* midx = mesh.indices.data();
    const int idx_n = (int)std::min(mesh.indices.size(), (size_t)INT32_MAX - 2);
    const int first = (int)((int64_t)(idx_n / 3) * part / parts) * 3;
    const int last = (int)((int64_t)(idx_n / 3) * (part + 1) / parts) * 3;
    for (int ti = first; ti < last; ti += 3) {
        const int ia = midx[ti], ib = midx[ti + 1], ic = midx[ti + 2];
        if ((size_t)ia >= vn || (size_t)ib >= vn || (size_t)ic >= vn)
            continue;
        const uint32_t ca = cl_out[ia], cb = cl_out[ib], cc = cl_out[ic];
        const uint32_t mask = ca | cb | cc;
        if ((ca & cb & cc) || (mask & invalid)) continue;

        // Fully inside: reuse the projected vertex buffers without dividing again.
        if (!mask) {
            const int x0 = sx_out[ia], y0 = sy_out[ia];
            const int x1 = sx_out[ib], y1 = sy_out[ib];
            const int x2 = sx_out[ic], y2 = sy_out[ic];
            const int64_t area2 = ((int64_t)x1 - (int64_t)x0) * ((int64_t)y2 - (int64_t)y0) -
                                  ((int64_t)y1 - (int64_t)y0) * ((int64_t)x2 - (int64_t)x0);
            if (area2 >= 0)
                continue;
            const int mnx = (std::min(x0, std::min(x1, x2)) + 7) >> 4;
            const int mxx = ((std::max(x0, std::max(x1, x2)) - 8) >> 4) + 1;
            const int mny = (std::min(y0, std::min(y1, y2)) + 7) >> 4;
            const int mxy = ((std::max(y0, std::max(y1, y2)) - 8) >> 4) + 1;
            if (mnx >= mxx || mny >= mxy) continue;
            if (mxx <= 0 || mnx >= eff_w || mxy <= 0 || mny >= eff_h) continue;

            // One pixel center in the bounding box: reject misses before generating
            // any attributes, material data or tile references. Winding is negative.
            if (mxx - mnx == 1 && mxy - mny == 1) {
                const int px = mnx * 16 + 8, py = mny * 16 + 8;
                auto outside = [=](int ax, int ay, int bx, int by) {
                    const int64_t e = (int64_t)(ax - px) * (by - py) - (int64_t)(ay - py) * (bx - px);
                    return e > 0 || (!e && !(by > ay || (by == ay && ax > bx)));
                };
                if (outside(x0,y0,x1,y1) || outside(x1,y1,x2,y2) || outside(x2,y2,x0,y0)) continue;
            }
            const float paw = pw_out[ia], pbw = pw_out[ib], pcw = pw_out[ic];
            const float b0x = (px_out[ia] - jx * paw) * inv_kx, b0y = (py_out[ia] - jy * paw) * inv_ky;
            const float b1x = (px_out[ib] - jx * pbw) * inv_kx, b1y = (py_out[ib] - jy * pbw) * inv_ky;
            const float b2x = (px_out[ic] - jx * pcw) * inv_kx, b2y = (py_out[ic] - jy * pcw) * inv_ky;
            const Vec2f uv0 = use_uv ? (uv_per_idx ? mesh.uvs[(size_t)ti] : mesh.uvs[(size_t)ia]) : Vec2f{};
            const Vec2f uv1 = use_uv ? (uv_per_idx ? mesh.uvs[(size_t)(ti + 1)] : mesh.uvs[(size_t)ib]) : Vec2f{};
            const Vec2f uv2 = use_uv ? (uv_per_idx ? mesh.uvs[(size_t)(ti + 2)] : mesh.uvs[(size_t)ic]) : Vec2f{};
            const Vec4 na = use_smooth ? mesh.normals[(size_t)ia] : Vec4{};
            const Vec4 nb = use_smooth ? mesh.normals[(size_t)ib] : Vec4{};
            const Vec4 nc = use_smooth ? mesh.normals[(size_t)ic] : Vec4{};
            const Vec4 ta = use_mesh_tangents ? mesh.tangents[(size_t)ia] : Vec4{ 1, 0, 0, 1 };
            const Vec4 tb = use_mesh_tangents ? mesh.tangents[(size_t)ib] : Vec4{ 1, 0, 0, 1 };
            const Vec4 tc = use_mesh_tangents ? mesh.tangents[(size_t)ic] : Vec4{ 1, 0, 0, 1 };
            emit_tri(ti, x0, y0, x1, y1, x2, y2, mnx, mxx, mny, mxy,
                     b0x, b0y, paw, iw_out[ia], b1x, b1y, pbw, iw_out[ib], b2x, b2y, pcw, iw_out[ic],
                     uv0, uv1, uv2, na, nb, nc, ta, tb, tc);
            if (previous) record_motion(previous[ia], previous[ib], previous[ic]);
            continue;
        }

        auto vertex = [&](int i, int k) {
            const Vec4 p{ px_out[i], py_out[i], pz_out[i], pw_out[i] };
            return ClipVertex{ p, use_uv ? mesh.uvs[uv_per_idx ? ti + k : i] : Vec2f{},
                               use_smooth ? mesh.normals[i] : Vec4{},
                               use_mesh_tangents ? mesh.tangents[i] : Vec4{}, previous ? previous[i] : Vec4{} };
        };
        ClipVertex poly[max_vertices] = { vertex(ia, 0), vertex(ib, 1), vertex(ic, 2) };
        const int count = clip_polygon(poly, mask);
        if (count < 3) continue;
        Vec2 screen[max_vertices];
        Vec4 view[max_vertices];
        bool valid = true;
        for (int i = 0; i < count; ++i) {
            const Vec4& p = poly[i].p;
            if (!(p.w >= 1e-30f)) { valid = false; break; }
            const float iw = 1.0f / p.w;
            screen[i] = { to_fixed(p.x, iw, 8.0f * eff_w), to_fixed(p.y, iw, 8.0f * eff_h) };
            view[i] = { (p.x - jx * p.w) * inv_kx, (p.y - jy * p.w) * inv_ky, p.w, iw };
        }
        if (!valid) continue;
        for (int j = 1; j + 1 < count; ++j) {
            const auto [x0, y0] = screen[0];
            const auto [x1, y1] = screen[j];
            const auto [x2, y2] = screen[j + 1];
            const int64_t area2 = ((int64_t)x1 - (int64_t)x0) * ((int64_t)y2 - (int64_t)y0) -
                                  ((int64_t)y1 - (int64_t)y0) * ((int64_t)x2 - (int64_t)x0);
            if (area2 >= 0)
                continue;
            const int mnx = (std::min(x0, std::min(x1, x2)) + 7) >> 4;
            const int mxx = ((std::max(x0, std::max(x1, x2)) - 8) >> 4) + 1;
            const int mny = (std::min(y0, std::min(y1, y2)) + 7) >> 4;
            const int mxy = ((std::max(y0, std::max(y1, y2)) - 8) >> 4) + 1;
            if (mnx >= mxx || mny >= mxy) continue;
            if (mxx <= 0 || mnx >= eff_w || mxy <= 0 || mny >= eff_h) continue;
            const auto& a = view[0];
            const auto& b = view[j];
            const auto& c = view[j + 1];
            emit_tri(ti, x0, y0, x1, y1, x2, y2, mnx, mxx, mny, mxy,
                     a.x, a.y, a.z, a.w, b.x, b.y, b.z, b.w, c.x, c.y, c.z, c.w,
                     poly[0].uv, poly[j].uv, poly[j + 1].uv,
                     poly[0].normal, poly[j].normal, poly[j + 1].normal,
                     poly[0].tangent, poly[j].tangent, poly[j + 1].tangent);
            if (previous) record_motion(poly[0].previous, poly[j].previous, poly[j + 1].previous);
        }
    }
}

// Compatibility entry points that consume existing homogeneous coordinates.
struct ProjectedScratch {
    std::vector<float> x, y, z, w, iw;
    std::vector<int> sx, sy;
    std::vector<uint32_t> clip;

    Projection prepare(const Vec4* p, size_t count, int width, int height) {
        Projection proj{ x, y, z, w, iw, sx, sy, clip };
        proj.resize(count);
        for (size_t i = 0; i < count; ++i)
            proj.set(i, p[i], 8.0f * width, 8.0f * height);
        return proj;
    }
};

} // namespace render_geometry_detail

void
Camera::bin_visible_triangles(const std::vector<Mesh>& meshes,
                              const std::vector<int>& visible_order,
                              const std::vector<Light>& lights,
                              const std::vector<Vec4>& proj_verts,
                              const std::vector<size_t>& vert_offsets,
                              int eff_w,
                              int eff_h,
                              int tile_cols,
                              int tile_rows,
                              int tile_w_eff,
                              int tile_h_eff,
                              std::vector<ScreenTriangle>& out_tris,
                              std::vector<LightPrecomp>& out_tri_lights,
                              std::vector<std::vector<int>>& out_tile_bins) const {
    out_tris.clear();
    out_tri_lights.clear();
    if (!render_geometry_detail::reset_bins(tile_cols, tile_rows, tile_w_eff, tile_h_eff, eff_w, eff_h, out_tile_bins))
        return;
    ScreenTriangleSoA soa;
    render_geometry_detail::ProjectedScratch scratch;
    const float jx = jitter_x * 1.2f / eff_w, jy = jitter_y * 1.2f / eff_h;
    for (int mi : visible_order) {
        if ((size_t)mi >= meshes.size() || (size_t)mi >= vert_offsets.size()) continue;
        const Mesh& mesh = meshes[mi];
        const size_t offset = vert_offsets[mi], count = mesh.vertices.size();
        if (!count || offset > proj_verts.size() || count > proj_verts.size() - offset) continue;
        const auto proj = scratch.prepare(proj_verts.data() + offset, count, eff_w, eff_h);
        render_geometry_detail::bin_projected_mesh(mesh, proj, Mat4{}, lights, width / (2 * n), -1 / (2 * n), jx, jy,
                                                  eff_w, eff_h, tile_cols, tile_rows, tile_w_eff, tile_h_eff,
                                                  soa, out_tri_lights, out_tile_bins, false);
    }
    out_tris.reserve(soa.size());
    for (size_t i = 0; i < soa.size(); ++i) out_tris.push_back(soa.unpack(i));
}

void
Camera::project_and_bin_slice(const std::vector<Mesh>& meshes,
                              const int* mesh_indices,
                              int mesh_count,
                              const Mat4& vm,
                              const std::vector<Light>& lights,
                              int eff_w,
                              int eff_h,
                              int tile_cols,
                              int tile_rows,
                              int tile_w_eff,
                              int tile_h_eff,
                              std::vector<Vec4>& scratch_proj,
                              std::vector<ScreenTriangle>& out_tris,
                              std::vector<LightPrecomp>& out_tri_lights,
                              std::vector<std::vector<int>>& out_tile_bins,
                              bool smooth_shading) const {
    out_tris.clear();
    ScreenTriangleSoA soa;
    render_geometry_detail::ProjectedScratch scratch;
    project_and_bin_slice_soa(meshes, mesh_indices, mesh_count, vm, lights, eff_w, eff_h,
                              tile_cols, tile_rows, tile_w_eff, tile_h_eff,
                              scratch.x, scratch.y, scratch.z, scratch.w, scratch.iw, scratch.sx, scratch.sy, scratch.clip,
                              soa, out_tri_lights, out_tile_bins, smooth_shading);
    scratch_proj.resize(scratch.x.size());
    for (size_t i = 0; i < scratch.x.size(); ++i)
        scratch_proj[i] = { scratch.x[i], scratch.y[i], scratch.z[i], scratch.w[i] };
    out_tris.reserve(soa.size());
    for (size_t i = 0; i < soa.size(); ++i) out_tris.push_back(soa.unpack(i));
}

void
Camera::project_and_bin_slice_soa(const std::vector<Mesh>& meshes,
                                  const int* mesh_indices,
                                  int mesh_count,
                                  const Mat4& vm,
                                  const std::vector<Light>& lights,
                                  int eff_w,
                                  int eff_h,
                                  int tile_cols,
                                  int tile_rows,
                                  int tile_w_eff,
                                  int tile_h_eff,
                                  std::vector<float>& proj_x,
                                  std::vector<float>& proj_y,
                                  std::vector<float>& proj_z,
                                  std::vector<float>& proj_w,
                                  std::vector<float>& proj_iw,
                                  std::vector<int>& proj_sx,
                                  std::vector<int>& proj_sy,
                                  std::vector<uint32_t>& proj_clip,
                                  ScreenTriangleSoA& out_soa,
                                  std::vector<LightPrecomp>& out_tri_lights,
                                  std::vector<std::vector<int>>& out_tile_bins,
                                  bool smooth_shading) const {
    project_mesh_range(meshes, mesh_indices, mesh_count, vm, lights, eff_w, eff_h, tile_cols, tile_rows,
                       tile_w_eff, tile_h_eff, proj_x, proj_y, proj_z, proj_w, proj_iw, proj_sx, proj_sy,
                       proj_clip, out_soa, out_tri_lights, out_tile_bins, smooth_shading, 0, 1);
}

template<class MeshRange>
void
Camera::project_mesh_range(const MeshRange& meshes,
                                  const int* mesh_indices,
                                  int mesh_count,
                                  const Mat4& vm,
                                  const std::vector<Light>& lights,
                                  int eff_w,
                                  int eff_h,
                                  int tile_cols,
                                  int tile_rows,
                                  int tile_w_eff,
                                  int tile_h_eff,
                                  std::vector<float>& proj_x,
                                  std::vector<float>& proj_y,
                                  std::vector<float>& proj_z,
                                  std::vector<float>& proj_w,
                                  std::vector<float>& proj_iw,
                                  std::vector<int>& proj_sx,
                                  std::vector<int>& proj_sy,
                                  std::vector<uint32_t>& proj_clip,
                                  ScreenTriangleSoA& out_soa,
                                  std::vector<LightPrecomp>& out_tri_lights,
                                  std::vector<std::vector<int>>& out_tile_bins,
                                  bool smooth_shading, int part, int parts, const Vec4* const* previous) const {
    out_soa.clear();
    out_tri_lights.clear();
    if (!render_geometry_detail::reset_bins(tile_cols, tile_rows, tile_w_eff, tile_h_eff, eff_w, eff_h, out_tile_bins) ||
        !mesh_indices || mesh_count <= 0 || !(n > 0 && f > n && width > 0)) return;
    render_geometry_detail::Projection proj{ proj_x, proj_y, proj_z, proj_w, proj_iw, proj_sx, proj_sy, proj_clip };

    const float kx = n * 2.0f / width;
    const float ky = -n * 2.0f;
    const float kz = (f + n) / (f - n);
    const float kw = (-2.0f * n * f) / (f - n);
    const float sx16 = 8.0f * (float)eff_w;
    const float sy16 = 8.0f * (float)eff_h;
    const float inv_kx = width / (2.0f * n);
    const float inv_ky = -1.0f / (2.0f * n);
    const bool has_jitter = (jitter_x != 0.0f || jitter_y != 0.0f) && eff_w > 0 && eff_h > 0;
    const float jx = has_jitter ? jitter_x * 1.2f / eff_w : 0.0f;
    const float jy = has_jitter ? jitter_y * 1.2f / eff_h : 0.0f;

    const Vec4& vr0 = vm.row(0);
    const Vec4& vr1 = vm.row(1);
    const Vec4& vr2 = vm.row(2);
    const Vec4 pr0{ vr0.x * kx, vr0.y * kx, vr0.z * kx, vr0.w * kx };
    const Vec4 pr1{ vr1.x * ky, vr1.y * ky, vr1.z * ky, vr1.w * ky };
    const Vec4 pr2{ vr2.x * kz, vr2.y * kz, vr2.z * kz, vr2.w * kz + kw };

    for (int idx_i = 0; idx_i < mesh_count; ++idx_i) {
        if ((size_t)mesh_indices[idx_i] >= meshes.size()) continue;
        const auto& mesh = meshes[(size_t)mesh_indices[idx_i]];
        const size_t vn = mesh.vertices.size();
        if constexpr (std::is_same_v<MeshRange, std::vector<Mesh>>) proj.resize(vn);
        if (vn == 0)
            continue;
        // In split mode the main thread prepares the shared vertex streams before dispatch.
        if (parts == 1 || part < 0) {
            // Worker streams are overwritten completely. Keep their high-water size;
            // shrinking and regrowing eight vectors would zero-fill every larger mesh.
            if (proj.x.size() < vn) proj.resize(vn);
            size_t vi = 0;
#if RENDER_ENGINE_HAS_AVX2
            float* px_out = proj_x.data();
            float* py_out = proj_y.data();
            float* pz_out = proj_z.data();
            float* pw_out = proj_w.data();
            float* iw_out = proj_iw.data();
            int* sx_out = proj_sx.data();
            int* sy_out = proj_sy.data();
            uint32_t* cl_out = proj_clip.data();

            // Pure SoA AVX2 8-wide vertex projection + 6-plane Cohen-Sutherland clip mask + screen fixed-point coords
            if (mesh.vx.size() == vn && mesh.vy.size() == vn && mesh.vz.size() == vn) {
                const float* mx = mesh.vx.data();
                const float* my = mesh.vy.data();
                const float* mz = mesh.vz.data();
                const __m256 v_pr0x = _mm256_set1_ps(pr0.x), v_pr0y = _mm256_set1_ps(pr0.y), v_pr0z = _mm256_set1_ps(pr0.z), v_pr0w = _mm256_set1_ps(pr0.w);
                const __m256 v_pr1x = _mm256_set1_ps(pr1.x), v_pr1y = _mm256_set1_ps(pr1.y), v_pr1z = _mm256_set1_ps(pr1.z), v_pr1w = _mm256_set1_ps(pr1.w);
                const __m256 v_pr2x = _mm256_set1_ps(pr2.x), v_pr2y = _mm256_set1_ps(pr2.y), v_pr2z = _mm256_set1_ps(pr2.z), v_pr2w = _mm256_set1_ps(pr2.w);
                const __m256 v_vr2x = _mm256_set1_ps(vr2.x), v_vr2y = _mm256_set1_ps(vr2.y), v_vr2z = _mm256_set1_ps(vr2.z), v_vr2w = _mm256_set1_ps(vr2.w);
                const __m256 v_zero = _mm256_setzero_ps();
                const __m256 v_one = _mm256_set1_ps(1.0f);
                const __m256 min_w = _mm256_set1_ps(1e-30f);
                const __m256 v_sx16 = _mm256_set1_ps(sx16);
                const __m256 v_sy16 = _mm256_set1_ps(sy16);
                const __m256 v_maxf = _mm256_set1_ps(render_geometry_detail::max_fixed);
                const __m256i inf_bits = _mm256_set1_epi32(0x7f800000);
                for (; vi + 7 < vn; vi += 8) {
                    const __m256 vx = _mm256_loadu_ps(mx + vi);
                    const __m256 vy = _mm256_loadu_ps(my + vi);
                    const __m256 vz = _mm256_loadu_ps(mz + vi);
                    __m256 ox = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_pr0x, vx), _mm256_mul_ps(v_pr0y, vy)),
                                                    _mm256_add_ps(_mm256_mul_ps(v_pr0z, vz), v_pr0w));
                    __m256 oy = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_pr1x, vx), _mm256_mul_ps(v_pr1y, vy)),
                                                    _mm256_add_ps(_mm256_mul_ps(v_pr1z, vz), v_pr1w));
                    const __m256 oz = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_pr2x, vx), _mm256_mul_ps(v_pr2y, vy)),
                                                    _mm256_add_ps(_mm256_mul_ps(v_pr2z, vz), v_pr2w));
                    const __m256 ow = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_vr2x, vx), _mm256_mul_ps(v_vr2y, vy)),
                                                    _mm256_add_ps(_mm256_mul_ps(v_vr2z, vz), v_vr2w));
                    if (has_jitter) {
                        ox = _mm256_add_ps(ox, _mm256_mul_ps(_mm256_set1_ps(jx), ow));
                        oy = _mm256_add_ps(oy, _mm256_mul_ps(_mm256_set1_ps(jy), ow));
                    }
                    _mm256_storeu_ps(px_out + vi, ox);
                    _mm256_storeu_ps(py_out + vi, oy);
                    _mm256_storeu_ps(pz_out + vi, oz);
                    _mm256_storeu_ps(pw_out + vi, ow);

                    // Homogeneous 6-plane clip outcodes (exact & conservative for all w)
                    const __m256 neg_ow = _mm256_sub_ps(v_zero, ow);
                    const __m256 m_near = _mm256_cmp_ps(oz, neg_ow, _CMP_LT_OQ);
                    const __m256 m_far  = _mm256_cmp_ps(oz, ow, _CMP_GT_OQ);
                    const __m256 m_left = _mm256_cmp_ps(ox, neg_ow, _CMP_LT_OQ);
                    const __m256 m_rgt  = _mm256_cmp_ps(ox, ow, _CMP_GT_OQ);
                    const __m256 m_top  = _mm256_cmp_ps(oy, neg_ow, _CMP_LT_OQ);
                    const __m256 m_bot  = _mm256_cmp_ps(oy, ow, _CMP_GT_OQ);
                    __m256i v_cl = _mm256_and_si256(_mm256_castps_si256(m_near), _mm256_set1_epi32(1));
                    v_cl = _mm256_or_si256(v_cl, _mm256_and_si256(_mm256_castps_si256(m_far),  _mm256_set1_epi32(2)));
                    v_cl = _mm256_or_si256(v_cl, _mm256_and_si256(_mm256_castps_si256(m_left), _mm256_set1_epi32(4)));
                    v_cl = _mm256_or_si256(v_cl, _mm256_and_si256(_mm256_castps_si256(m_rgt),  _mm256_set1_epi32(8)));
                    v_cl = _mm256_or_si256(v_cl, _mm256_and_si256(_mm256_castps_si256(m_top),  _mm256_set1_epi32(16)));
                    v_cl = _mm256_or_si256(v_cl, _mm256_and_si256(_mm256_castps_si256(m_bot),  _mm256_set1_epi32(32)));
                    auto nonfinite = [=](__m256 v) {
                        return _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_castps_si256(v), inf_bits), inf_bits);
                    };
                    const __m256i bad = _mm256_or_si256(_mm256_or_si256(nonfinite(ox), nonfinite(oy)),
                                                         _mm256_or_si256(nonfinite(oz), nonfinite(ow)));
                    v_cl = _mm256_or_si256(v_cl, _mm256_and_si256(bad, _mm256_set1_epi32(render_geometry_detail::invalid)));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(cl_out + vi), v_cl);

                    const __m256 v_iw = avx2_rcp_nr(_mm256_max_ps(ow, min_w));
                    _mm256_storeu_ps(iw_out + vi, v_iw);
                    const __m256 v_ndx = _mm256_add_ps(_mm256_mul_ps(ox, v_iw), v_one);
                    const __m256 v_ndy = _mm256_add_ps(_mm256_mul_ps(oy, v_iw), v_one);
                    const __m256i v_sx = _mm256_cvtps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(v_ndx, v_sx16), v_zero), v_maxf));
                    const __m256i v_sy = _mm256_cvtps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(v_ndy, v_sy16), v_zero), v_maxf));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(sx_out + vi), v_sx);
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(sy_out + vi), v_sy);
                }
            }
#endif
            for (; vi < vn; ++vi) {
                const Vec4& v = mesh.vertices[vi];
                const float pw = vr2.x * v.x + vr2.y * v.y + vr2.z * v.z + vr2.w;
                const float px = pr0.x * v.x + pr0.y * v.y + pr0.z * v.z + pr0.w + jx * pw;
                const float py = pr1.x * v.x + pr1.y * v.y + pr1.z * v.z + pr1.w + jy * pw;
                const float pz = pr2.x * v.x + pr2.y * v.y + pr2.z * v.z + pr2.w;
                proj.set(vi, { px, py, pz, pw }, sx16, sy16);
            }
        }
        if (part < 0) continue;
        render_geometry_detail::bin_projected_mesh(mesh, proj, vm, lights, inv_kx, inv_ky, jx, jy,
                                                  eff_w, eff_h, tile_cols, tile_rows, tile_w_eff, tile_h_eff,
                                                  out_soa, out_tri_lights, out_tile_bins, smooth_shading, part, parts,
                                                  previous ? previous[mesh_indices[idx_i]] : nullptr);
    }
}

void
Camera::load(Screen& screen,
             const Mesh& mesh,
             const std::vector<Light>& lights,
             const Tile* clip_tile,
             const Vec4* proj_verts,
             const ScreenBounds* bounds) const {
    const size_t vn = mesh.vertices.size();
    if (!vn || screen.width <= 0 || screen.height <= 0 || !(n > 0 && f > n && width > 0)) return;
    if (clip_tile && bounds) {
        if (!bounds->valid || bounds->mxx < clip_tile->x_start || bounds->mnx >= clip_tile->x_end ||
            bounds->mxy < clip_tile->y_start || bounds->mny >= clip_tile->y_end)
            return;
    }
    std::vector<Vec4> local_vbuf;
    const Vec4* vbuf_ptr = proj_verts;
    const float jx = jitter_x * 1.2f / screen.width, jy = jitter_y * 1.2f / screen.height;
    if (!vbuf_ptr) {
        local_vbuf.resize(vn);
        const float kx = n * 2.0f / width;
        const float ky = -n * 2.0f;
        const float kz = (f + n) / (f - n);
        const float kw = (-2.0f * n * f) / (f - n);
        for (size_t i = 0; i < vn; ++i) {
            const auto& s = mesh.vertices[i];
            local_vbuf[i] = { s.x * kx + jx * s.z, s.y * ky + jy * s.z, s.z * kz + kw, s.z };
        }
        vbuf_ptr = local_vbuf.data();
    }
    render_geometry_detail::ProjectedScratch scratch;
    const auto proj = scratch.prepare(vbuf_ptr, vn, screen.width, screen.height);
    ScreenTriangleSoA soa;
    std::vector<LightPrecomp> precomputed;
    std::vector<std::vector<int>> bins(1);
    render_geometry_detail::bin_projected_mesh(mesh, proj, Mat4{}, lights, width / (2 * n), -1 / (2 * n), jx, jy,
                                              screen.width, screen.height, 1, 1, screen.width, screen.height,
                                              soa, precomputed, bins, false);
    for (int index : bins[0])
        Triangle::scan_draw_binned_soa(screen, soa, index, precomputed.data(), clip_tile);
}
void
Camera::set_jitter(float jx, float jy) {
    jitter_x = jx;
    jitter_y = jy;
}

void
Camera::controller() {
    // Delta time (frame-rate independent movement)
    auto now_t = std::chrono::steady_clock::now();
    float dt = 0;
    if (last_control != std::chrono::steady_clock::time_point{})
        dt = std::chrono::duration<float>(now_t - last_control).count();
    if (dt > 0.1f) dt = 0.1f;  // cap for large pauses
    last_control = now_t;
#ifdef _WIN32
    if (!platform::console_has_focus()) {
        reset_mouse = true;
        return;
    }
#endif

    constexpr float base_spd = 5.0f;
    float spd = base_spd * dt;
#ifdef _WIN32
    if (platform::key_down(0x10)) spd *= 4.0f;  // Shift speed boost
#endif
    if (platform::key_down('W'))
        Transform::translate(pos, Vec4(sin(a_x), 0, cos(a_x), 0) * spd);
    if (platform::key_down('S'))
        Transform::translate(pos, Vec4(-sin(a_x), 0, -cos(a_x), 0) * spd);
    if (platform::key_down('A'))
        Transform::translate(pos, Vec4(-cos(a_x), 0, sin(a_x), 0) * spd);
    if (platform::key_down('D'))
        Transform::translate(pos, Vec4(cos(a_x), 0, -sin(a_x), 0) * spd);
    if (platform::key_down('Q'))
        Transform::translate(pos, Vec4(0, 1, 0, 0) * spd);
    if (platform::key_down('E'))
        Transform::translate(pos, Vec4(0, -1, 0, 0) * spd);
    platform::get_cursor_pos(p1x, p1y);
#ifdef _WIN32
    if (reset_mouse) {
        p2x = p1x;
        p2y = p1y;
        reset_mouse = false;
    }
#endif
    float ax = (p1x - p2x) * pi / 360.0f, ay = (p1y - p2y) * pi / 360.0f;
    p2x = p1x;
    p2y = p1y;
#ifdef _WIN32
    platform::continue_mouse_drag(p2x, p2y);
#endif
    a_x = std::fmod(a_x + ax, pi * 2);
    if (a_x < 0)
        a_x += pi * 2;
    constexpr float max_pitch = pi / 2 - 0.0001f;
    a_y = std::clamp(a_y + ay, -max_pitch, max_pitch);
    dir = get_dir();
}
Vec4
Camera::get_dir() const {
    auto d = Vec4(0, 0, 1, 0);
    Transform::rotate(d, Vec4(1, 0, 0, 0), a_y);
    Transform::rotate(d, Vec4(0, 1, 0, 0), a_x);
    d.normalize();
    return d;
}

