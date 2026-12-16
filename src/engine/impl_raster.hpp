// ── Graphics (Line/Triangle) implementation ────────────────────
void
Line::draw(Screen& s, const Vec2& a, const Vec2& b, const Vec3& c) {
    bool sh = false;
    int64_t dx = std::abs((int64_t)b.x - a.x), dy = std::abs((int64_t)b.y - a.y);
    if (dx < dy) {
        int64_t t = dx;
        dx = dy;
        dy = t;
        sh = true;
    }
    int sx = b.x > a.x ? 1 : b.x < a.x ? -1 : 0, sy = b.y > a.y ? 1 : b.y < a.y ? -1 : 0;
    int64_t e = -dx;
    Vec2 p = a;
    for (int64_t i = 0; i < dx; i++) {
        s.set_pixel(p.x, p.y, c, 1);
        if (sh)
            p.y += sy;
        else
            p.x += sx;
        e += 2 * dy;
        if (e >= 0) {
            if (sh)
                p.x += sx;
            else
                p.y += sy;
            e -= 2 * dx;
        }
    }
    s.set_pixel(p.x, p.y, c, 1);
}

void
Line::fast_draw(Screen& s,
                const Vec2& a,
                const Vec2& b,
                const Material& mat,
                const LightPrecomp* lights,
                int light_count,
                const Vec2* verts,
                const Vec4* v,
                const Vec4& normal,
                const Vec3& ambient_col,
                const Tile* scissor) {
    int sx = b.x > a.x ? 1 : b.x < a.x ? -1 : 0;
    if (a.y > s.height - 1 || a.y < 0 || sx == 0)
        return;
    const auto &A = verts[0], &B = verts[1], &C = verts[2];
    const double Dx_a = ((double)B.y - C.y) * sx, Dx_b = ((double)C.y - A.y) * sx, Dx_g = ((double)A.y - B.y) * sx;
    auto edge = [&](Vec2 p, Vec2 q) {
        return ((double)p.x - a.x) * ((double)q.y - a.y) - ((double)p.y - a.y) * ((double)q.x - a.x);
    };
    double al = edge(B, C), be = edge(C, A), ga = edge(A, B);
    const float sum = (float)(al + be + ga);
    if (fabsf(sum) < 1e-6f)
        return;
    const float i0z = 1.0f / v[0].z, i1z = 1.0f / v[1].z, i2z = 1.0f / v[2].z;
    const int left = scissor ? scissor->x_start : 0, right = scissor ? scissor->x_end : s.width;
    if (left < 0 || right <= left || right > s.width ||
        (scissor && (a.y < scissor->y_start || a.y >= scissor->y_end)))
        return;
    const int lo = std::max(left, std::min(a.x, b.x));
    const int hi = std::min(right - 1, std::max(a.x, b.x));
    if (lo > hi) return;
    const int first = sx > 0 ? lo : hi;
    const double i0 = ((double)first - a.x) * sx;
    al += Dx_a * i0; be += Dx_b * i0; ga += Dx_g * i0;
    const int it_cnt = hi - lo;
    // Incremental perspective-correct interpolation along scanline
    const float v0x = v[0].x * i0z, v0y = v[0].y * i0z, v0z = v[0].z * i0z;
    const float v1x = v[1].x * i1z, v1y = v[1].y * i1z, v1z = v[1].z * i1z;
    const float v2x = v[2].x * i2z, v2y = v[2].y * i2z, v2z = v[2].z * i2z;
    float iz = al * i0z + be * i1z + ga * i2z;
    const float d_iz = Dx_a * i0z + Dx_b * i1z + Dx_g * i2z;
    float p3x = al * v0x + be * v1x + ga * v2x;
    float p3y = al * v0y + be * v1y + ga * v2y;
    float p3z = al * v0z + be * v1z + ga * v2z;
    const float d_p3x = Dx_a * v0x + Dx_b * v1x + Dx_g * v2x;
    const float d_p3y = Dx_a * v0y + Dx_b * v1y + Dx_g * v2y;
    const float d_p3z = Dx_a * v0z + Dx_b * v1z + Dx_g * v2z;
    const bool do_spec = (mat.k_specular > 0.0f);

    auto shade_pixel = [&](float id) -> Color {
        const float wx = p3x * id, wy = p3y * id, wz = p3z * id;
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (do_spec) {
            float v_len2 = wx * wx + wy * wy + wz * wz;
            if (v_len2 > 1e-8f) {
                float iv = fast_rsqrt(v_len2);
                vx = -wx * iv;
                vy = -wy * iv;
                vz = -wz * iv;
            }
        }
        float cr = (float)ambient_col.x;
        float cg = (float)ambient_col.y;
        float cb = (float)ambient_col.z;
        for (int li = 0; li < light_count; ++li) {
            const auto& Linfo = lights[li];
            const float lx = Linfo.pos.x - wx;
            const float ly = Linfo.pos.y - wy;
            const float lz = Linfo.pos.z - wz;
            const float Ls = lx * lx + ly * ly + lz * lz;
            if (Ls <= 1e-8f)
                continue;
            const float id2 = fast_rsqrt(Ls);
            const float d2 = Ls * id2;
            const float atten = Linfo.intensity / (0.1f + 0.01f * d2 + 0.1f * Ls);
            const float ldx = lx * id2, ldy = ly * id2, ldz = lz * id2;
            const float ndl = ldx * normal.x + ldy * normal.y + ldz * normal.z;
            if (ndl > 0.0f) {
                const float diff_w = ndl * atten;
                cr += Linfo.dr * diff_w;
                cg += Linfo.dg * diff_w;
                cb += Linfo.db * diff_w;
                if (do_spec) {
                    const float hx = ldx + vx, hy = ldy + vy, hz = ldz + vz;
                    const float hs = hx * hx + hy * hy + hz * hz;
                    if (hs > 1e-8f) {
                        const float ih = fast_rsqrt(hs);
                        const float ndh = std::max((hx * normal.x + hy * normal.y + hz * normal.z) * ih, 0.0f);
                        if (ndh > 0.0f) {
                            // Schlick rational specular approximation (avoids expensive powf per pixel)
                            const float denom = mat.ns - mat.ns * ndh + ndh;
                            const float sp = (denom > 1e-6f ? (ndh / denom) : 1.0f) * atten;
                            cr += Linfo.sr * sp;
                            cg += Linfo.sg * sp;
                            cb += Linfo.sb * sp;
                        }
                    }
                }
            }
        }
        return pack_color(Vec3((int)std::min(cr, 255.0f), (int)std::min(cg, 255.0f), (int)std::min(cb, 255.0f)));
    };

    const float inv_sum = 1.0f / sum;
    if (scissor) {
        const int tw = scissor->x_end - scissor->x_start;
        const int tox = scissor->x_start, toy = scissor->y_start;
        int px = first;
        const size_t row_off = (size_t)(a.y - toy) * (size_t)tw;
        for (int i = 0; i <= it_cnt; i++) {
            const float inv_z = iz * inv_sum;
            if (inv_z > 1e-8f) {
                const size_t idx = (size_t)(px - tox) + row_off;
                if (inv_z > s.z_buffer[idx]) {
                    s.z_buffer[idx] = inv_z;
                    s.buffer[idx] = shade_pixel(1.0f / iz);
                }
            }
            px += sx;
            iz += d_iz;
            p3x += d_p3x;
            p3y += d_p3y;
            p3z += d_p3z;
        }
    } else {
        int px = first;
        for (int i = 0; i <= it_cnt; i++) {
            const float inv_z = iz * inv_sum;
            if (inv_z > 1e-8f) {
                const float dep = 1.0f / inv_z;
                if (s.depth_test(px, a.y, dep)) {
                    Color packed = shade_pixel(1.0f / iz);
                    s.set_pixel(px, a.y, unpack_color(packed), dep);
                }
            }
            px += sx;
            iz += d_iz;
            p3x += d_p3x;
            p3y += d_p3y;
            p3z += d_p3z;
        }
    }
}

void
Triangle::scan_draw(Screen& s,
                    const Vec2& a,
                    const Vec2& b,
                    const Vec2& c,
                    const Vec3& col,
                    const Material& mat,
                    const std::vector<Light>& lights,
                    const Vec4* v,
                    const Vec4& /*dir*/,
                    const Tile* scissor) {
    if (!v || !(v[0].z > 0 && v[1].z > 0 && v[2].z > 0))
        return;
    Vec4 n = (v[2] - v[0]).cross3(v[1] - v[0]);
    n.normalize();

    const Vec3 ambient_col((int)(col.x * mat.k_ambient), (int)(col.y * mat.k_ambient), (int)(col.z * mat.k_ambient));
    LightPrecomp stack_lights[16];
    std::vector<LightPrecomp> heap_lights;
    const int lc = (int)lights.size();
    LightPrecomp* lp = stack_lights;
    if (lc > 16) {
        heap_lights.resize(lc);
        lp = heap_lights.data();
    }
    if (lc > 0) {
        const float kd = mat.k_diffuse / 255.0f;
        const float ks = mat.k_specular;
        for (int i = 0; i < lc; ++i) {
            const auto& L = lights[i];
            if (mat.pbr) {
                lp[i] = { L.pos, L.intensity, PBRTables::srgb_u8_to_linear(L.color.x) * L.intensity,
                          PBRTables::srgb_u8_to_linear(L.color.y) * L.intensity,
                          PBRTables::srgb_u8_to_linear(L.color.z) * L.intensity, 0, 0, 0 };
                continue;
            }
            lp[i] = { L.pos, L.intensity,
                      col.x * L.color.x * kd, col.y * L.color.y * kd, col.z * L.color.z * kd,
                      L.color.x * ks, L.color.y * ks, L.color.z * ks };
        }
    }

    auto fixed = [](Vec2 p) {
        constexpr int limit = 1 << 25;
        return Vec2(std::clamp(p.x, -limit, limit) * 16, std::clamp(p.y, -limit, limit) * 16);
    };
    ScreenTriangle tri{};
    tri.p0 = fixed(a); tri.p1 = fixed(b); tri.p2 = fixed(c);
    tri.v0 = v[0]; tri.v1 = v[1]; tri.v2 = v[2];
    tri.v0.w = 1.0f / v[0].z; tri.v1.w = 1.0f / v[1].z; tri.v2.w = 1.0f / v[2].z;
    tri.normal = n; tri.ambient_col = ambient_col; tri.base_color_srgb = col;
    tri.mat = mat; tri.light_count = lc;
    scan_draw_binned(s, tri, lp, scissor);
}

static constexpr float raster_bayer4[4][4] = {
    { -0.46875f,  0.03125f, -0.34375f,  0.15625f },
    {  0.28125f, -0.21875f,  0.40625f, -0.09375f },
    { -0.28125f,  0.21875f, -0.40625f,  0.09375f },
    {  0.46875f, -0.03125f,  0.34375f, -0.15625f },
};

static inline Color raster_pack(float r, float g, float b) {
    auto channel = [](float v) -> Color {
        return (Color)std::min(255.0f, std::max(0.0f, v + 0.5f));
    };
    return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

// Shared 28.4 fixed-point setup. Keep interpolation unbiased; only coverage
// uses the top-left rule. The public binned API can also receive unprojected
// input, so check a guard band before subtracting or multiplying coordinates.
struct RasterEdges {
    int min_x, max_x, min_y, max_y;
    int64_t dw0_dx, dw0_dy, dw1_dx, dw1_dy, dw2_dx, dw2_dy;
    int64_t w0_row, w1_row, w2_row;
    float inv_area;

    bool setup(const Screen& s, const Tile* scissor, Vec2 A, Vec2 B, Vec2 C) {
        const int clip_x0 = scissor ? scissor->x_start : 0;
        const int clip_x1 = scissor ? scissor->x_end : s.width;
        const int clip_y0 = scissor ? scissor->y_start : 0;
        const int clip_y1 = scissor ? scissor->y_end : s.height;

        if (clip_x0 < 0 || clip_y0 < 0 || clip_x1 <= clip_x0 || clip_y1 <= clip_y0 ||
            clip_x1 > s.width || clip_y1 > s.height)
            return false;
        const uint64_t size = (uint64_t)(clip_x1 - clip_x0) * (clip_y1 - clip_y0);
        if (size > s.buffer.size() || size > s.z_buffer.size())
            return false;
        return setup_bounds({clip_x0, clip_x1, clip_y0, clip_y1}, A, B, C);
    }

    bool setup_bounds(const Tile& clip, Vec2 A, Vec2 B, Vec2 C) {
        const auto [clip_x0, clip_x1, clip_y0, clip_y1] = clip;
        auto valid = [](Vec2 p) {
            constexpr int limit = 1 << 29; // differences <= 2^30; cross products <= 2^61
            return p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit;
        };
        if (!valid(A) || !valid(B) || !valid(C))
            return false;
        const int64_t area2 = ((int64_t)B.x - (int64_t)A.x) * ((int64_t)C.y - (int64_t)A.y) -
                              ((int64_t)B.y - (int64_t)A.y) * ((int64_t)C.x - (int64_t)A.x);
        if (area2 == 0)
            return false;

        min_x = std::max(clip_x0, (std::min(A.x, std::min(B.x, C.x)) + 7) >> 4);
        max_x = std::min(clip_x1 - 1, (std::max(A.x, std::max(B.x, C.x)) - 8) >> 4);
        min_y = std::max(clip_y0, (std::min(A.y, std::min(B.y, C.y)) + 7) >> 4);
        max_y = std::min(clip_y1 - 1, (std::max(A.y, std::max(B.y, C.y)) - 8) >> 4);
        if (min_x > max_x || min_y > max_y)
            return false;

        // 28.4 fixed-point edge functions sampled at pixel centers (x*16+8, y*16+8)
        const int64_t sign = (area2 < 0) ? -1 : 1;
        const double pos_area = (double)(area2 * sign);
        dw0_dx = ((int64_t)B.y - (int64_t)C.y) * sign * 16; dw0_dy = ((int64_t)C.x - (int64_t)B.x) * sign * 16;
        dw1_dx = ((int64_t)C.y - (int64_t)A.y) * sign * 16; dw1_dy = ((int64_t)A.x - (int64_t)C.x) * sign * 16;
        dw2_dx = ((int64_t)A.y - (int64_t)B.y) * sign * 16; dw2_dy = ((int64_t)B.x - (int64_t)A.x) * sign * 16;

        const int64_t sx0 = ((int64_t)min_x << 4) + 8;
        const int64_t sy0 = ((int64_t)min_y << 4) + 8;
        w0_row = (((int64_t)B.x - sx0) * ((int64_t)C.y - sy0) - ((int64_t)B.y - sy0) * ((int64_t)C.x - sx0)) * sign;
        w1_row = (((int64_t)C.x - sx0) * ((int64_t)A.y - sy0) - ((int64_t)C.y - sy0) * ((int64_t)A.x - sx0)) * sign;
        w2_row = (((int64_t)A.x - sx0) * ((int64_t)B.y - sy0) - ((int64_t)A.y - sy0) * ((int64_t)B.x - sx0)) * sign;
        inv_area = 1.0f / (float)pos_area;
        return true;
    }

    void bias_coverage() {
        if (!((dw0_dx > 0) || (dw0_dx == 0 && dw0_dy > 0))) --w0_row;
        if (!((dw1_dx > 0) || (dw1_dx == 0 && dw1_dy > 0))) --w1_row;
        if (!((dw2_dx > 0) || (dw2_dx == 0 && dw2_dy > 0))) --w2_row;
    }

    bool fits_i32() const {
        // Overflow-safe check (using double) before entering 32-bit SIMD edge loops
        const double dx_span_d = (double)(max_x - min_x) + 16.0;
        const double dy_span_d = (double)(max_y - min_y) + 1.0;
        auto edge_ok = [&](int64_t w_init, int64_t ddx, int64_t ddy) -> bool {
            const double bound = std::fabs((double)w_init) + std::fabs((double)ddx) * dx_span_d +
                                 std::fabs((double)ddy) * dy_span_d;
            return bound < 1.9e9;
        };
        return edge_ok(w0_row, dw0_dx, dw0_dy) && edge_ok(w1_row, dw1_dx, dw1_dy) &&
               edge_ok(w2_row, dw2_dx, dw2_dy);
    }
};

// Renderer normally precomputes these once per frame. Direct callers may pass
// an unprepared effects object; keep its projection alive throughout the draw.
static inline bool raster_prepare_shadow(const RenderEffects*& fx, RenderEffects& scratch) {
    if (!fx || !fx->shadow || !fx->shadow->enabled || fx->shadow->depth.empty())
        return false;
    if (!fx->sm_depth || fx->sm_size < 2) {
        scratch = *fx;
        scratch.precompute_shadow();
        fx = &scratch;
    }
    return fx->sm_depth && fx->sm_size >= 2;
}

#if RENDER_ENGINE_HAS_SSE2
template<class V>
static inline V raster_shadow_lanes(const RenderEffects& fx, unsigned mask,
                                    const V& x, const V& y, const V& z,
                                    const V& nx, const V& ny, const V& nz) {
    // Use the same PCF and light projection for all backends. Do not sample
    // lanes rejected by coverage, depth or alpha testing.
    struct Lanes { float v[sizeof(V) / sizeof(float)]; };
    const auto px = std::bit_cast<Lanes>(x), py = std::bit_cast<Lanes>(y), pz = std::bit_cast<Lanes>(z);
    const auto ax = std::bit_cast<Lanes>(nx), ay = std::bit_cast<Lanes>(ny), az = std::bit_cast<Lanes>(nz);
    Lanes visibility{};
    for (; mask; mask &= mask - 1) {
        const int i = std::countr_zero(mask);
        visibility.v[i] = fx.sample_shadow(px.v[i], py.v[i], pz.v[i], ax.v[i], ay.v[i], az.v[i]);
    }
    return std::bit_cast<V>(visibility);
}
#endif

template<bool DoSmooth, bool DoShadow, bool DoPostFX>
static void
scan_draw_binned_impl(Screen& s,
                      const ScreenTriangle& tri,
                      const LightPrecomp* all_lights,
                      const Tile* scissor,
                      const RenderEffects* fx) {
    const Vec2& A = tri.p0;
    const Vec2& B = tri.p1;
    const Vec2& C = tri.p2;
    RasterEdges edges;
    if (!edges.setup(s, scissor, A, B, C))
        return;
    auto& [min_x, max_x, min_y, max_y, dw0_dx, dw0_dy, dw1_dx, dw1_dy, dw2_dx, dw2_dy,
           w0_row, w1_row, w2_row, inv_area] = edges;
    [[maybe_unused]] const int span_w = max_x - min_x + 1;
    const float iz0 = inv_area * tri.v0.w;
    const float iz1 = inv_area * tri.v1.w;
    const float iz2 = inv_area * tri.v2.w;
    const float x0z = tri.v0.x * iz0, y0z = tri.v0.y * iz0;
    const float x1z = tri.v1.x * iz1, y1z = tri.v1.y * iz1;
    const float x2z = tri.v2.x * iz2, y2z = tri.v2.y * iz2;

    float iz_row = (float)w0_row * iz0 + (float)w1_row * iz1 + (float)w2_row * iz2;
    float px_row = (float)w0_row * x0z + (float)w1_row * x1z + (float)w2_row * x2z;
    float py_row = (float)w0_row * y0z + (float)w1_row * y1z + (float)w2_row * y2z;

    const float d_iz_dx = (float)dw0_dx * iz0 + (float)dw1_dx * iz1 + (float)dw2_dx * iz2;
    const float d_iz_dy = (float)dw0_dy * iz0 + (float)dw1_dy * iz1 + (float)dw2_dy * iz2;
    const float d_px_dx = (float)dw0_dx * x0z + (float)dw1_dx * x1z + (float)dw2_dx * x2z;
    const float d_px_dy = (float)dw0_dy * x0z + (float)dw1_dy * x1z + (float)dw2_dy * x2z;
    const float d_py_dx = (float)dw0_dx * y0z + (float)dw1_dx * y1z + (float)dw2_dx * y2z;
    const float d_py_dy = (float)dw0_dy * y0z + (float)dw1_dy * y1z + (float)dw2_dy * y2z;

    float nx_row = 0.0f, ny_row = 0.0f, nz_row = 0.0f;
    float d_nx_dx = 0.0f, d_nx_dy = 0.0f;
    float d_ny_dx = 0.0f, d_ny_dy = 0.0f;
    float d_nz_dx = 0.0f, d_nz_dy = 0.0f;
    if constexpr (DoSmooth) {
        const float n0x = tri.n0.x * iz0, n0y = tri.n0.y * iz0, n0z = tri.n0.z * iz0;
        const float n1x = tri.n1.x * iz1, n1y = tri.n1.y * iz1, n1z = tri.n1.z * iz1;
        const float n2x = tri.n2.x * iz2, n2y = tri.n2.y * iz2, n2z = tri.n2.z * iz2;
        nx_row = (float)w0_row * n0x + (float)w1_row * n1x + (float)w2_row * n2x;
        ny_row = (float)w0_row * n0y + (float)w1_row * n1y + (float)w2_row * n2y;
        nz_row = (float)w0_row * n0z + (float)w1_row * n1z + (float)w2_row * n2z;
        d_nx_dx = (float)dw0_dx * n0x + (float)dw1_dx * n1x + (float)dw2_dx * n2x;
        d_nx_dy = (float)dw0_dy * n0x + (float)dw1_dy * n1x + (float)dw2_dy * n2x;
        d_ny_dx = (float)dw0_dx * n0y + (float)dw1_dx * n1y + (float)dw2_dx * n2y;
        d_ny_dy = (float)dw0_dy * n0y + (float)dw1_dy * n1y + (float)dw2_dy * n2y;
        d_nz_dx = (float)dw0_dx * n0z + (float)dw1_dx * n1z + (float)dw2_dx * n2z;
        d_nz_dy = (float)dw0_dy * n0z + (float)dw1_dy * n1z + (float)dw2_dy * n2z;
    }

    edges.bias_coverage();
    [[maybe_unused]] const bool edge_fits_i32 = edges.fits_i32();

    const LightPrecomp* lp = (all_lights && tri.light_count > 0) ? (all_lights + tri.light_offset) : nullptr;
    const int light_count = lp ? tri.light_count : 0;
    const bool do_spec = (tri.mat.k_specular > 0.0f);
    const float flat_nx = tri.normal.x, flat_ny = tri.normal.y, flat_nz = tri.normal.z;
    const bool linear = tri.linear_lighting;
    const float ambient = std::min(1.0f, std::max(0.0f, tri.mat.k_ambient)) * 255.0f;
    const float amb_r = linear ? PBRTables::srgb_u8_to_linear(tri.base_color_srgb.x) * ambient : (float)tri.ambient_col.x;
    const float amb_g = linear ? PBRTables::srgb_u8_to_linear(tri.base_color_srgb.y) * ambient : (float)tri.ambient_col.y;
    const float amb_b = linear ? PBRTables::srgb_u8_to_linear(tri.base_color_srgb.z) * ambient : (float)tri.ambient_col.z;
    const float scale = (linear && fx ? fx->exposure : 1.0f) / 255.0f;
    const float mat_ns = tri.mat.ns;

    const bool do_fog = DoPostFX && (fx && fx->fog && fx->fog->enabled && fx->fog->end > fx->fog->start);
    const float fog_start = do_fog ? fx->fog->start : 0.0f;
    const float fog_inv_range = do_fog ? (1.0f / (fx->fog->end - fx->fog->start)) : 0.0f;
    const float fog_r = do_fog ? (linear ? PBRTables::srgb_u8_to_linear(fx->fog->color.x) * 255.0f : (float)fx->fog->color.x) : 0.0f;
    const float fog_g = do_fog ? (linear ? PBRTables::srgb_u8_to_linear(fx->fog->color.y) * 255.0f : (float)fx->fog->color.y) : 0.0f;
    const float fog_b = do_fog ? (linear ? PBRTables::srgb_u8_to_linear(fx->fog->color.z) * 255.0f : (float)fx->fog->color.z) : 0.0f;
    const bool do_tonemap = DoPostFX && (fx && fx->tone_mapping);
    const bool do_dither = DoPostFX && (fx && fx->dithering);

    auto finish_channel = [&](float c) {
        float x = c * scale;
        if (do_tonemap) x = PBRTables::aces_filmic_linear(x);
        return linear ? PBRTables::linear_to_srgb_255(x) : std::clamp(x, 0.0f, 1.0f) * 255.0f;
    };

    const int stride = scissor ? (scissor->x_end - scissor->x_start) : s.width;
    const int tox = scissor ? scissor->x_start : 0;
    const int toy = scissor ? scissor->y_start : 0;

    auto shade_scalar = [&](float inv_z, float px_z, float py_z, float cur_nx, float cur_ny, float cur_nz, int sx_i, int sy_i) -> Color {
        const float z = 1.0f / inv_z;
        const float wx = px_z * z, wy = py_z * z, wz = z;
        float nx = flat_nx, ny = flat_ny, nz = flat_nz;
        if constexpr (DoSmooth) {
            const float nl2 = cur_nx * cur_nx + cur_ny * cur_ny + cur_nz * cur_nz;
            if (nl2 > 1e-12f) {
                const float inl = fast_rsqrt(nl2);
                nx = cur_nx * inl;
                ny = cur_ny * inl;
                nz = cur_nz * inl;
            }
        }
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (do_spec) {
            const float v_len2 = wx * wx + wy * wy + wz * wz;
            if (v_len2 > 1e-8f) {
                const float iv = fast_rsqrt(v_len2);
                vx = -wx * iv;
                vy = -wy * iv;
                vz = -wz * iv;
            }
        }
        const float occlusion = fx && fx->screen_ao ? *fx->ao_row(sx_i, sy_i) : 1.0f;
        float cr = amb_r * occlusion, cg = amb_g * occlusion, cb = amb_b * occlusion;
        for (int li = 0; li < light_count; ++li) {
            const float vis = DoShadow ? fx->visibility(li, wx, wy, wz, nx, ny, nz) : 1.0f;
            if constexpr (DoShadow) {
                if (vis <= 0.0f)
                    continue;
            }
            const auto& L = lp[li];
            const float lx = L.pos.x - wx;
            const float ly = L.pos.y - wy;
            const float lz = L.pos.z - wz;
            const float Ls = lx * lx + ly * ly + lz * lz;
            if (Ls <= 1e-8f)
                continue;
            const float id2 = fast_rsqrt(Ls);
            const float d2 = Ls * id2;
            const float atten = (L.intensity * vis) / (0.1f + 0.01f * d2 + 0.1f * Ls);
            const float ldx = lx * id2, ldy = ly * id2, ldz = lz * id2;
            const float ndl = ldx * nx + ldy * ny + ldz * nz;
            if (ndl > 0.0f) {
                const float diff_w = ndl * atten;
                cr += L.dr * diff_w;
                cg += L.dg * diff_w;
                cb += L.db * diff_w;
                if (do_spec) {
                    const float hx = ldx + vx, hy = ldy + vy, hz = ldz + vz;
                    const float hs = hx * hx + hy * hy + hz * hz;
                    if (hs > 1e-8f) {
                        const float ih = fast_rsqrt(hs);
                        const float ndh = std::max((hx * nx + hy * ny + hz * nz) * ih, 0.0f);
                        if (ndh > 0.0f) {
                            const float denom = mat_ns - mat_ns * ndh + ndh;
                            const float sp = (denom > 1e-6f ? (ndh / denom) : 1.0f) * atten;
                            cr += L.sr * sp;
                            cg += L.sg * sp;
                            cb += L.sb * sp;
                        }
                    }
                }
            }
        }
        if constexpr (DoPostFX) {
            if (do_fog) {
                const float ft = std::clamp((z - fog_start) * fog_inv_range, 0.0f, 1.0f);
                cr += (fog_r - cr) * ft;
                cg += (fog_g - cg) * ft;
                cb += (fog_b - cb) * ft;
            }
            cr = finish_channel(cr); cg = finish_channel(cg); cb = finish_channel(cb);
            if (do_dither) {
                const float d = raster_bayer4[sy_i & 3][sx_i & 3];
                cr += d;
                cg += d;
                cb += d;
            }
        }
        return raster_pack(cr, cg, cb);
    };

    // Micro-triangle or 64-bit-edge fallback scalar path
#if RENDER_ENGINE_HAS_SSE2
    if (span_w < 4 || !edge_fits_i32)
#endif
    {
        for (int y = min_y; y <= max_y; ++y) {
            const size_t row_base = (size_t)(y - toy) * (size_t)stride + (size_t)(min_x - tox);
            float* z_ptr = &s.z_buffer[row_base];
            Color* c_ptr = &s.buffer[row_base];
            int64_t w0 = w0_row, w1 = w1_row, w2 = w2_row;
            float iz = iz_row, px_z = px_row, py_z = py_row;
            float cur_nx = nx_row, cur_ny = ny_row, cur_nz = nz_row;
            bool hit = false;
            for (int x = min_x; x <= max_x; ++x, ++z_ptr, ++c_ptr) {
                if ((w0 | w1 | w2) >= 0) {
                    hit = true;
                    if (iz > 1e-8f && iz > *z_ptr) {
                        *z_ptr = iz;
                        s.commit_motion(z_ptr);
                        *c_ptr = shade_scalar(iz, px_z, py_z, cur_nx, cur_ny, cur_nz, x, y);
                    }
                } else if (hit) {
                    break;
                }
                w0 += dw0_dx;
                w1 += dw1_dx;
                w2 += dw2_dx;
                iz += d_iz_dx;
                px_z += d_px_dx;
                py_z += d_py_dx;
                if constexpr (DoSmooth) {
                    cur_nx += d_nx_dx;
                    cur_ny += d_ny_dx;
                    cur_nz += d_nz_dx;
                }
            }
            w0_row += dw0_dy;
            w1_row += dw1_dy;
            w2_row += dw2_dy;
            iz_row += d_iz_dy;
            px_row += d_px_dy;
            py_row += d_py_dy;
            if constexpr (DoSmooth) {
                nx_row += d_nx_dy;
                ny_row += d_ny_dy;
                nz_row += d_nz_dy;
            }
        }
        return;
    }

#if RENDER_ENGINE_HAS_SSE2
    const int dw0_dx32 = (int)dw0_dx, dw1_dx32 = (int)dw1_dx, dw2_dx32 = (int)dw2_dx;
    const __m128i v_dw0_step = _mm_set1_epi32(dw0_dx32 * 4);
    const __m128i v_dw1_step = _mm_set1_epi32(dw1_dx32 * 4);
    const __m128i v_dw2_step = _mm_set1_epi32(dw2_dx32 * 4);
    const __m128i v_dw0_lane = _mm_set_epi32(dw0_dx32 * 3, dw0_dx32 * 2, dw0_dx32, 0);
    const __m128i v_dw1_lane = _mm_set_epi32(dw1_dx32 * 3, dw1_dx32 * 2, dw1_dx32, 0);
    const __m128i v_dw2_lane = _mm_set_epi32(dw2_dx32 * 3, dw2_dx32 * 2, dw2_dx32, 0);
    const __m128 v_diz_step = _mm_set1_ps(d_iz_dx * 4.0f);
    const __m128 v_dpx_step = _mm_set1_ps(d_px_dx * 4.0f);
    const __m128 v_dpy_step = _mm_set1_ps(d_py_dx * 4.0f);
    const __m128 v_diz_lane = _mm_set_ps(d_iz_dx * 3.0f, d_iz_dx * 2.0f, d_iz_dx, 0.0f);
    const __m128 v_dpx_lane = _mm_set_ps(d_px_dx * 3.0f, d_px_dx * 2.0f, d_px_dx, 0.0f);
    const __m128 v_dpy_lane = _mm_set_ps(d_py_dx * 3.0f, d_py_dx * 2.0f, d_py_dx, 0.0f);
    const __m128 v_zero = _mm_setzero_ps();
    const __m128i v_zero_i = _mm_setzero_si128();
    const __m128 v_one = _mm_set1_ps(1.0f);
    const __m128 v_half = _mm_set1_ps(0.5f);
    const __m128 v_eps = _mm_set1_ps(1e-8f);
    const __m128 v_eps6 = _mm_set1_ps(1e-6f);
    const __m128 v_c01 = _mm_set1_ps(0.1f);
    const __m128 v_c001 = _mm_set1_ps(0.01f);
    const __m128 v_255 = _mm_set1_ps(255.0f);
    const __m128 v_flat_nx = _mm_set1_ps(flat_nx);
    const __m128 v_flat_ny = _mm_set1_ps(flat_ny);
    const __m128 v_flat_nz = _mm_set1_ps(flat_nz);
    __m128 v_dnx_step = v_zero, v_dny_step = v_zero, v_dnz_step = v_zero;
    __m128 v_dnx_lane = v_zero, v_dny_lane = v_zero, v_dnz_lane = v_zero;
    if constexpr (DoSmooth) {
        v_dnx_step = _mm_set1_ps(d_nx_dx * 4.0f);
        v_dny_step = _mm_set1_ps(d_ny_dx * 4.0f);
        v_dnz_step = _mm_set1_ps(d_nz_dx * 4.0f);
        v_dnx_lane = _mm_set_ps(d_nx_dx * 3.0f, d_nx_dx * 2.0f, d_nx_dx, 0.0f);
        v_dny_lane = _mm_set_ps(d_ny_dx * 3.0f, d_ny_dx * 2.0f, d_ny_dx, 0.0f);
        v_dnz_lane = _mm_set_ps(d_nz_dx * 3.0f, d_nz_dx * 2.0f, d_nz_dx, 0.0f);
    }
    const __m128 v_amb_r = _mm_set1_ps(amb_r);
    const __m128 v_amb_g = _mm_set1_ps(amb_g);
    const __m128 v_amb_b = _mm_set1_ps(amb_b);
    const __m128 v_ns = _mm_set1_ps(mat_ns);

    // Hoist single-light constants once per triangle
    const bool single_light = (light_count == 1);
    __m128 v_l0x = v_zero, v_l0y = v_zero, v_l0z = v_zero, v_l0i = v_zero;
    __m128 v_l0dr = v_zero, v_l0dg = v_zero, v_l0db = v_zero;
    __m128 v_l0sr = v_zero, v_l0sg = v_zero, v_l0sb = v_zero;
    if (single_light) {
        const auto& L0 = lp[0];
        v_l0x = _mm_set1_ps(L0.pos.x); v_l0y = _mm_set1_ps(L0.pos.y); v_l0z = _mm_set1_ps(L0.pos.z);
        v_l0i = _mm_set1_ps(L0.intensity);
        v_l0dr = _mm_set1_ps(L0.dr); v_l0dg = _mm_set1_ps(L0.dg); v_l0db = _mm_set1_ps(L0.db);
        if (do_spec) {
            v_l0sr = _mm_set1_ps(L0.sr); v_l0sg = _mm_set1_ps(L0.sg); v_l0sb = _mm_set1_ps(L0.sb);
        }
    }

    __m128 v_fog_start = v_zero, v_fog_inv = v_zero, v_fog_r = v_zero, v_fog_g = v_zero, v_fog_b = v_zero;
    __m128 v_aces_a = v_zero, v_aces_b = v_zero, v_aces_c = v_zero, v_aces_d = v_zero, v_aces_e = v_zero;
    if constexpr (DoPostFX) {
        if (do_fog) {
            v_fog_start = _mm_set1_ps(fog_start);
            v_fog_inv = _mm_set1_ps(fog_inv_range);
            v_fog_r = _mm_set1_ps(fog_r);
            v_fog_g = _mm_set1_ps(fog_g);
            v_fog_b = _mm_set1_ps(fog_b);
        }
        if (do_tonemap) {
            v_aces_a = _mm_set1_ps(2.51f);
            v_aces_b = _mm_set1_ps(0.03f);
            v_aces_c = _mm_set1_ps(2.43f);
            v_aces_d = _mm_set1_ps(0.59f);
            v_aces_e = _mm_set1_ps(0.14f);
        }
    }

    auto run_sse2_and_tail = [&](int y, int x, float* z_ptr, Color* c_ptr,
                                 int w0, int w1, int w2,
                                 float iz, float px_z, float py_z,
                                 float cur_nx, float cur_ny, float cur_nz,
                                 bool hit) {
        if (x + 3 <= max_x) {
            const int x_start_4 = x;
            __m128i vw0 = _mm_add_epi32(_mm_set1_epi32(w0), v_dw0_lane);
            __m128i vw1 = _mm_add_epi32(_mm_set1_epi32(w1), v_dw1_lane);
            __m128i vw2 = _mm_add_epi32(_mm_set1_epi32(w2), v_dw2_lane);
            __m128 v_iz = _mm_add_ps(_mm_set1_ps(iz), v_diz_lane);
            __m128 v_px = _mm_add_ps(_mm_set1_ps(px_z), v_dpx_lane);
            __m128 v_py = _mm_add_ps(_mm_set1_ps(py_z), v_dpy_lane);
            __m128 v_inx = DoSmooth ? _mm_add_ps(_mm_set1_ps(cur_nx), v_dnx_lane) : v_flat_nx;
            __m128 v_iny = DoSmooth ? _mm_add_ps(_mm_set1_ps(cur_ny), v_dny_lane) : v_flat_ny;
            __m128 v_inz = DoSmooth ? _mm_add_ps(_mm_set1_ps(cur_nz), v_dnz_lane) : v_flat_nz;

            for (; x + 3 <= max_x; x += 4, z_ptr += 4, c_ptr += 4) {
                __m128i v_or = _mm_or_si128(_mm_or_si128(vw0, vw1), vw2);
                if (_mm_movemask_ps(_mm_castsi128_ps(v_or)) != 0xF) {
                    hit = true;
                    __m128 v_zbuf = _mm_loadu_ps(z_ptr);
                    __m128 v_outside = _mm_castsi128_ps(_mm_cmplt_epi32(v_or, v_zero_i));
                    __m128 v_zpass = _mm_and_ps(_mm_cmpgt_ps(v_iz, v_eps), _mm_cmpgt_ps(v_iz, v_zbuf));
                    __m128 v_pass = _mm_andnot_ps(v_outside, v_zpass);
                    int pass_bits = _mm_movemask_ps(v_pass);
                    if (pass_bits != 0) {
                        __m128 v_new_z = _mm_or_ps(_mm_and_ps(v_pass, v_iz), _mm_andnot_ps(v_pass, v_zbuf));
                        _mm_storeu_ps(z_ptr, v_new_z);
                        s.commit_motion(z_ptr, (unsigned)pass_bits);

                        __m128 v_z = sse2_rcp_nr(_mm_max_ps(v_iz, v_eps));
                        __m128 v_wx = _mm_mul_ps(v_px, v_z);
                        __m128 v_wy = _mm_mul_ps(v_py, v_z);
                        __m128 v_wz = v_z;

                        __m128 v_nx = v_flat_nx, v_ny = v_flat_ny, v_nz = v_flat_nz;
                        if constexpr (DoSmooth) {
                            __m128 v_nl2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(v_inx, v_inx), _mm_mul_ps(v_iny, v_iny)),
                                                      _mm_mul_ps(v_inz, v_inz));
                            __m128 v_inl = sse2_rsqrt_nr(_mm_max_ps(v_nl2, v_eps));
                            v_nx = _mm_mul_ps(v_inx, v_inl);
                            v_ny = _mm_mul_ps(v_iny, v_inl);
                            v_nz = _mm_mul_ps(v_inz, v_inl);
                        }

                        __m128 v_vx = v_zero, v_vy = v_zero, v_vz = v_zero;
                        if (do_spec) {
                            __m128 v_len2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(v_wx, v_wx), _mm_mul_ps(v_wy, v_wy)),
                                                       _mm_mul_ps(v_wz, v_wz));
                            __m128 v_iv = sse2_rsqrt_nr(_mm_max_ps(v_len2, v_eps));
                            __m128 v_neg_iv = _mm_sub_ps(v_zero, v_iv);
                            v_vx = _mm_mul_ps(v_wx, v_neg_iv);
                            v_vy = _mm_mul_ps(v_wy, v_neg_iv);
                            v_vz = _mm_mul_ps(v_wz, v_neg_iv);
                        }

                        __m128 v_cr = v_amb_r, v_cg = v_amb_g, v_cb = v_amb_b;
                        if (fx && fx->screen_ao) {
                            const __m128 ao = _mm_loadu_ps(fx->ao_row(x, y));
                            v_cr = _mm_mul_ps(v_cr, ao);
                            v_cg = _mm_mul_ps(v_cg, ao);
                            v_cb = _mm_mul_ps(v_cb, ao);
                        }
                        auto accum_light = [&](__m128 vlpx, __m128 vlpy, __m128 vlpz, __m128 vli,
                                               __m128 vdr, __m128 vdg, __m128 vdb,
                                               __m128 vsr, __m128 vsg, __m128 vsb, int light_idx) {
                            __m128 v_lx = _mm_sub_ps(vlpx, v_wx);
                            __m128 v_ly = _mm_sub_ps(vlpy, v_wy);
                            __m128 v_lz = _mm_sub_ps(vlpz, v_wz);
                            __m128 v_Ls = _mm_add_ps(_mm_add_ps(_mm_mul_ps(v_lx, v_lx), _mm_mul_ps(v_ly, v_ly)),
                                                     _mm_mul_ps(v_lz, v_lz));
                            __m128 v_Ls_safe = _mm_max_ps(v_Ls, v_eps);
                            __m128 v_id2 = sse2_rsqrt_nr(v_Ls_safe);
                            __m128 v_d2 = _mm_mul_ps(v_Ls_safe, v_id2);
                            __m128 v_att_den = _mm_add_ps(v_c01, _mm_add_ps(_mm_mul_ps(v_c001, v_d2),
                                                                            _mm_mul_ps(v_c01, v_Ls_safe)));
                            __m128 v_atten = _mm_mul_ps(vli, sse2_rcp_nr(v_att_den));
                            if constexpr (DoShadow) {
                                if (const auto* view = fx->shadow_for(light_idx)) {
                                    const auto vis = raster_shadow_lanes(*view, pass_bits, v_wx, v_wy, v_wz, v_nx, v_ny, v_nz);
                                    v_atten = _mm_mul_ps(v_atten, vis);
                                }
                            }
                            __m128 v_ldx = _mm_mul_ps(v_lx, v_id2);
                            __m128 v_ldy = _mm_mul_ps(v_ly, v_id2);
                            __m128 v_ldz = _mm_mul_ps(v_lz, v_id2);
                            __m128 v_ndl = _mm_add_ps(_mm_add_ps(_mm_mul_ps(v_ldx, v_nx), _mm_mul_ps(v_ldy, v_ny)),
                                                      _mm_mul_ps(v_ldz, v_nz));
                            __m128 v_lit = _mm_and_ps(_mm_cmpgt_ps(v_ndl, v_zero), _mm_cmpgt_ps(v_Ls, v_eps));
                            if (_mm_movemask_ps(v_lit) != 0) {
                                __m128 v_diff_w = _mm_and_ps(v_lit, _mm_mul_ps(v_ndl, v_atten));
                                v_cr = _mm_add_ps(v_cr, _mm_mul_ps(vdr, v_diff_w));
                                v_cg = _mm_add_ps(v_cg, _mm_mul_ps(vdg, v_diff_w));
                                v_cb = _mm_add_ps(v_cb, _mm_mul_ps(vdb, v_diff_w));
                                if (do_spec) {
                                    __m128 v_hx = _mm_add_ps(v_ldx, v_vx);
                                    __m128 v_hy = _mm_add_ps(v_ldy, v_vy);
                                    __m128 v_hz = _mm_add_ps(v_ldz, v_vz);
                                    __m128 v_hs = _mm_add_ps(_mm_add_ps(_mm_mul_ps(v_hx, v_hx), _mm_mul_ps(v_hy, v_hy)),
                                                             _mm_mul_ps(v_hz, v_hz));
                                    __m128 v_ih = sse2_rsqrt_nr(_mm_max_ps(v_hs, v_eps));
                                    __m128 v_ndh = _mm_max_ps(
                                        _mm_mul_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(v_hx, v_nx), _mm_mul_ps(v_hy, v_ny)),
                                                              _mm_mul_ps(v_hz, v_nz)),
                                                   v_ih),
                                        v_zero);
                                    __m128 v_den = _mm_max_ps(_mm_add_ps(_mm_sub_ps(v_ns, _mm_mul_ps(v_ns, v_ndh)), v_ndh),
                                                              v_eps6);
                                    __m128 v_sp = _mm_and_ps(v_lit, _mm_mul_ps(_mm_mul_ps(v_ndh, sse2_rcp_nr(v_den)), v_atten));
                                    v_cr = _mm_add_ps(v_cr, _mm_mul_ps(vsr, v_sp));
                                    v_cg = _mm_add_ps(v_cg, _mm_mul_ps(vsg, v_sp));
                                    v_cb = _mm_add_ps(v_cb, _mm_mul_ps(vsb, v_sp));
                                }
                            }
                        };
                        if (single_light) {
                            accum_light(v_l0x, v_l0y, v_l0z, v_l0i, v_l0dr, v_l0dg, v_l0db, v_l0sr, v_l0sg, v_l0sb, 0);
                        } else {
                            for (int li = 0; li < light_count; ++li) {
                                const auto& L = lp[li];
                                accum_light(_mm_set1_ps(L.pos.x), _mm_set1_ps(L.pos.y), _mm_set1_ps(L.pos.z),
                                            _mm_set1_ps(L.intensity),
                                            _mm_set1_ps(L.dr), _mm_set1_ps(L.dg), _mm_set1_ps(L.db),
                                            _mm_set1_ps(L.sr), _mm_set1_ps(L.sg), _mm_set1_ps(L.sb), li);
                            }
                        }

                        if constexpr (DoPostFX) {
                            if (do_fog) {
                                __m128 v_ft = _mm_min_ps(_mm_max_ps(_mm_mul_ps(_mm_sub_ps(v_z, v_fog_start), v_fog_inv), v_zero), v_one);
                                v_cr = _mm_add_ps(v_cr, _mm_mul_ps(_mm_sub_ps(v_fog_r, v_cr), v_ft));
                                v_cg = _mm_add_ps(v_cg, _mm_mul_ps(_mm_sub_ps(v_fog_g, v_cg), v_ft));
                                v_cb = _mm_add_ps(v_cb, _mm_mul_ps(_mm_sub_ps(v_fog_b, v_cb), v_ft));
                            }
                            auto finish = [&](__m128 col) {
                                __m128 x = _mm_mul_ps(_mm_max_ps(col, v_zero), _mm_set1_ps(scale));
                                if (do_tonemap) {
                                    x = _mm_min_ps(x, _mm_set1_ps(1e6f));
                                    __m128 num = _mm_mul_ps(x, _mm_add_ps(_mm_mul_ps(v_aces_a, x), v_aces_b));
                                    __m128 den = _mm_add_ps(_mm_mul_ps(x, _mm_add_ps(_mm_mul_ps(v_aces_c, x), v_aces_d)), v_aces_e);
                                    x = _mm_mul_ps(num, sse2_rcp_nr(den));
                                }
                                if (linear) return sse2_linear_to_srgb_255(x);
                                return _mm_mul_ps(_mm_min_ps(x, v_one), v_255);
                            };
                            v_cr = finish(v_cr);
                            v_cg = finish(v_cg);
                            v_cb = finish(v_cb);
                            if (do_dither) {
                                const float* brow = raster_bayer4[y & 3];
                                const int x0m = x & 3;
                                __m128 v_dit = _mm_set_ps(brow[(x0m + 3) & 3],
                                                          brow[(x0m + 2) & 3],
                                                          brow[(x0m + 1) & 3],
                                                          brow[x0m]);
                                v_cr = _mm_add_ps(v_cr, v_dit);
                                v_cg = _mm_add_ps(v_cg, v_dit);
                                v_cb = _mm_add_ps(v_cb, v_dit);
                            }
                        }

                        __m128i ir = _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(_mm_add_ps(v_cr, v_half), v_zero), v_255));
                        __m128i ig = _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(_mm_add_ps(v_cg, v_half), v_zero), v_255));
                        __m128i ib = _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(_mm_add_ps(v_cb, v_half), v_zero), v_255));
                        __m128i v_col = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(ir, 16), _mm_slli_epi32(ig, 8)), ib);
                        __m128i v_old_c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(c_ptr));
                        __m128i v_mask_i = _mm_castps_si128(v_pass);
                        __m128i v_new_c = _mm_or_si128(_mm_and_si128(v_mask_i, v_col),
                                                       _mm_andnot_si128(v_mask_i, v_old_c));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(c_ptr), v_new_c);
                    }
                } else if (hit) {
                    return;
                }
                vw0 = _mm_add_epi32(vw0, v_dw0_step);
                vw1 = _mm_add_epi32(vw1, v_dw1_step);
                vw2 = _mm_add_epi32(vw2, v_dw2_step);
                v_iz = _mm_add_ps(v_iz, v_diz_step);
                v_px = _mm_add_ps(v_px, v_dpx_step);
                v_py = _mm_add_ps(v_py, v_dpy_step);
                if constexpr (DoSmooth) {
                    v_inx = _mm_add_ps(v_inx, v_dnx_step);
                    v_iny = _mm_add_ps(v_iny, v_dny_step);
                    v_inz = _mm_add_ps(v_inz, v_dnz_step);
                }
            }
            const int adv = x - x_start_4;
            w0 += dw0_dx32 * adv;
            w1 += dw1_dx32 * adv;
            w2 += dw2_dx32 * adv;
            iz += d_iz_dx * (float)adv;
            px_z += d_px_dx * (float)adv;
            py_z += d_py_dx * (float)adv;
            if constexpr (DoSmooth) {
                cur_nx += d_nx_dx * (float)adv;
                cur_ny += d_ny_dx * (float)adv;
                cur_nz += d_nz_dx * (float)adv;
            }
        }
        for (; x <= max_x; ++x, ++z_ptr, ++c_ptr) {
            if ((w0 | w1 | w2) >= 0) {
                hit = true;
                if (iz > 1e-8f && iz > *z_ptr) {
                    *z_ptr = iz;
                    s.commit_motion(z_ptr);
                    *c_ptr = shade_scalar(iz, px_z, py_z, cur_nx, cur_ny, cur_nz, x, y);
                }
            } else if (hit) {
                return;
            }
            w0 += dw0_dx32;
            w1 += dw1_dx32;
            w2 += dw2_dx32;
            iz += d_iz_dx;
            px_z += d_px_dx;
            py_z += d_py_dx;
            if constexpr (DoSmooth) {
                cur_nx += d_nx_dx;
                cur_ny += d_ny_dx;
                cur_nz += d_nz_dx;
            }
        }
    };

#if RENDER_ENGINE_HAS_AVX2
    if (span_w >= 16) {
        const __m256i v8_dw0_step = _mm256_set1_epi32(dw0_dx32 * 8);
        const __m256i v8_dw1_step = _mm256_set1_epi32(dw1_dx32 * 8);
        const __m256i v8_dw2_step = _mm256_set1_epi32(dw2_dx32 * 8);
        const __m256i v8_dw0_lane = _mm256_set_epi32(dw0_dx32 * 7, dw0_dx32 * 6, dw0_dx32 * 5, dw0_dx32 * 4, dw0_dx32 * 3, dw0_dx32 * 2, dw0_dx32, 0);
        const __m256i v8_dw1_lane = _mm256_set_epi32(dw1_dx32 * 7, dw1_dx32 * 6, dw1_dx32 * 5, dw1_dx32 * 4, dw1_dx32 * 3, dw1_dx32 * 2, dw1_dx32, 0);
        const __m256i v8_dw2_lane = _mm256_set_epi32(dw2_dx32 * 7, dw2_dx32 * 6, dw2_dx32 * 5, dw2_dx32 * 4, dw2_dx32 * 3, dw2_dx32 * 2, dw2_dx32, 0);
        const __m256 v8_diz_step = _mm256_set1_ps(d_iz_dx * 8.0f);
        const __m256 v8_dpx_step = _mm256_set1_ps(d_px_dx * 8.0f);
        const __m256 v8_dpy_step = _mm256_set1_ps(d_py_dx * 8.0f);
        const __m256 v8_diz_lane = _mm256_set_ps(d_iz_dx * 7.0f, d_iz_dx * 6.0f, d_iz_dx * 5.0f, d_iz_dx * 4.0f, d_iz_dx * 3.0f, d_iz_dx * 2.0f, d_iz_dx, 0.0f);
        const __m256 v8_dpx_lane = _mm256_set_ps(d_px_dx * 7.0f, d_px_dx * 6.0f, d_px_dx * 5.0f, d_px_dx * 4.0f, d_px_dx * 3.0f, d_px_dx * 2.0f, d_px_dx, 0.0f);
        const __m256 v8_dpy_lane = _mm256_set_ps(d_py_dx * 7.0f, d_py_dx * 6.0f, d_py_dx * 5.0f, d_py_dx * 4.0f, d_py_dx * 3.0f, d_py_dx * 2.0f, d_py_dx, 0.0f);
        const __m256 v8_zero = _mm256_setzero_ps();
        const __m256i v8_zero_i = _mm256_setzero_si256();
        const __m256 v8_one = _mm256_set1_ps(1.0f);
        const __m256 v8_half = _mm256_set1_ps(0.5f);
        const __m256 v8_eps = _mm256_set1_ps(1e-8f);
        const __m256 v8_eps6 = _mm256_set1_ps(1e-6f);
        const __m256 v8_c01 = _mm256_set1_ps(0.1f);
        const __m256 v8_c001 = _mm256_set1_ps(0.01f);
        const __m256 v8_255 = _mm256_set1_ps(255.0f);
        const __m256 v8_flat_nx = _mm256_set1_ps(flat_nx);
        const __m256 v8_flat_ny = _mm256_set1_ps(flat_ny);
        const __m256 v8_flat_nz = _mm256_set1_ps(flat_nz);
        __m256 v8_dnx_step = v8_zero, v8_dny_step = v8_zero, v8_dnz_step = v8_zero;
        __m256 v8_dnx_lane = v8_zero, v8_dny_lane = v8_zero, v8_dnz_lane = v8_zero;
        if constexpr (DoSmooth) {
            v8_dnx_step = _mm256_set1_ps(d_nx_dx * 8.0f);
            v8_dny_step = _mm256_set1_ps(d_ny_dx * 8.0f);
            v8_dnz_step = _mm256_set1_ps(d_nz_dx * 8.0f);
            v8_dnx_lane = _mm256_set_ps(d_nx_dx * 7.0f, d_nx_dx * 6.0f, d_nx_dx * 5.0f, d_nx_dx * 4.0f, d_nx_dx * 3.0f, d_nx_dx * 2.0f, d_nx_dx, 0.0f);
            v8_dny_lane = _mm256_set_ps(d_ny_dx * 7.0f, d_ny_dx * 6.0f, d_ny_dx * 5.0f, d_ny_dx * 4.0f, d_ny_dx * 3.0f, d_ny_dx * 2.0f, d_ny_dx, 0.0f);
            v8_dnz_lane = _mm256_set_ps(d_nz_dx * 7.0f, d_nz_dx * 6.0f, d_nz_dx * 5.0f, d_nz_dx * 4.0f, d_nz_dx * 3.0f, d_nz_dx * 2.0f, d_nz_dx, 0.0f);
        }
        const __m256 v8_amb_r = _mm256_set1_ps(amb_r);
        const __m256 v8_amb_g = _mm256_set1_ps(amb_g);
        const __m256 v8_amb_b = _mm256_set1_ps(amb_b);
        const __m256 v8_ns = _mm256_set1_ps(mat_ns);

        __m256 v8_l0x = v8_zero, v8_l0y = v8_zero, v8_l0z = v8_zero, v8_l0i = v8_zero;
        __m256 v8_l0dr = v8_zero, v8_l0dg = v8_zero, v8_l0db = v8_zero;
        __m256 v8_l0sr = v8_zero, v8_l0sg = v8_zero, v8_l0sb = v8_zero;
        if (single_light) {
            const auto& L0 = lp[0];
            v8_l0x = _mm256_set1_ps(L0.pos.x); v8_l0y = _mm256_set1_ps(L0.pos.y); v8_l0z = _mm256_set1_ps(L0.pos.z);
            v8_l0i = _mm256_set1_ps(L0.intensity);
            v8_l0dr = _mm256_set1_ps(L0.dr); v8_l0dg = _mm256_set1_ps(L0.dg); v8_l0db = _mm256_set1_ps(L0.db);
            if (do_spec) {
                v8_l0sr = _mm256_set1_ps(L0.sr); v8_l0sg = _mm256_set1_ps(L0.sg); v8_l0sb = _mm256_set1_ps(L0.sb);
            }
        }

        __m256 v8_fog_start = v8_zero, v8_fog_inv = v8_zero, v8_fog_r = v8_zero, v8_fog_g = v8_zero, v8_fog_b = v8_zero;
        __m256 v8_aces_a = v8_zero, v8_aces_b = v8_zero, v8_aces_c = v8_zero, v8_aces_d = v8_zero, v8_aces_e = v8_zero;
        if constexpr (DoPostFX) {
            if (do_fog) {
                v8_fog_start = _mm256_set1_ps(fog_start);
                v8_fog_inv = _mm256_set1_ps(fog_inv_range);
                v8_fog_r = _mm256_set1_ps(fog_r);
                v8_fog_g = _mm256_set1_ps(fog_g);
                v8_fog_b = _mm256_set1_ps(fog_b);
            }
            if (do_tonemap) {
                v8_aces_a = _mm256_set1_ps(2.51f);
                v8_aces_b = _mm256_set1_ps(0.03f);
                v8_aces_c = _mm256_set1_ps(2.43f);
                v8_aces_d = _mm256_set1_ps(0.59f);
                v8_aces_e = _mm256_set1_ps(0.14f);
            }
        }

        for (int y = min_y; y <= max_y; ++y) {
            const size_t row_base = (size_t)(y - toy) * (size_t)stride + (size_t)(min_x - tox);
            float* z_ptr = &s.z_buffer[row_base];
            Color* c_ptr = &s.buffer[row_base];
            int w0 = (int)w0_row, w1 = (int)w1_row, w2 = (int)w2_row;
            float iz = iz_row, px_z = px_row, py_z = py_row;
            float cur_nx = nx_row, cur_ny = ny_row, cur_nz = nz_row;
            int x = min_x;
            bool hit = false;
            bool exited = false;

            const int x_start_8 = x;
            __m256i vw0 = _mm256_add_epi32(_mm256_set1_epi32(w0), v8_dw0_lane);
            __m256i vw1 = _mm256_add_epi32(_mm256_set1_epi32(w1), v8_dw1_lane);
            __m256i vw2 = _mm256_add_epi32(_mm256_set1_epi32(w2), v8_dw2_lane);
            __m256 v_iz = _mm256_add_ps(_mm256_set1_ps(iz), v8_diz_lane);
            __m256 v_px = _mm256_add_ps(_mm256_set1_ps(px_z), v8_dpx_lane);
            __m256 v_py = _mm256_add_ps(_mm256_set1_ps(py_z), v8_dpy_lane);
            __m256 v_inx = DoSmooth ? _mm256_add_ps(_mm256_set1_ps(cur_nx), v8_dnx_lane) : v8_flat_nx;
            __m256 v_iny = DoSmooth ? _mm256_add_ps(_mm256_set1_ps(cur_ny), v8_dny_lane) : v8_flat_ny;
            __m256 v_inz = DoSmooth ? _mm256_add_ps(_mm256_set1_ps(cur_nz), v8_dnz_lane) : v8_flat_nz;

            for (; x + 7 <= max_x; x += 8, z_ptr += 8, c_ptr += 8) {
                __m256i v_or = _mm256_or_si256(_mm256_or_si256(vw0, vw1), vw2);
                if (_mm256_movemask_ps(_mm256_castsi256_ps(v_or)) != 0xFF) {
                    hit = true;
                    __m256 v_zbuf = _mm256_loadu_ps(z_ptr);
                    __m256 v_outside = _mm256_castsi256_ps(_mm256_cmpgt_epi32(v8_zero_i, v_or));
                    __m256 v_zpass = _mm256_and_ps(_mm256_cmp_ps(v_iz, v8_eps, _CMP_GT_OQ),
                                                   _mm256_cmp_ps(v_iz, v_zbuf, _CMP_GT_OQ));
                    __m256 v_pass = _mm256_andnot_ps(v_outside, v_zpass);
                    int pass_bits = _mm256_movemask_ps(v_pass);
                    if (pass_bits != 0) {
                        _mm256_storeu_ps(z_ptr, _mm256_blendv_ps(v_zbuf, v_iz, v_pass));
                        s.commit_motion(z_ptr, (unsigned)pass_bits);
                        __m256 v_z = avx2_rcp_nr(_mm256_max_ps(v_iz, v8_eps));
                        __m256 v_wx = _mm256_mul_ps(v_px, v_z);
                        __m256 v_wy = _mm256_mul_ps(v_py, v_z);
                        __m256 v_wz = v_z;

                        __m256 v_nx = v8_flat_nx, v_ny = v8_flat_ny, v_nz = v8_flat_nz;
                        if constexpr (DoSmooth) {
                            __m256 v_nl2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_inx, v_inx), _mm256_mul_ps(v_iny, v_iny)),
                                                         _mm256_mul_ps(v_inz, v_inz));
                            __m256 v_inl = avx2_rsqrt_nr(_mm256_max_ps(v_nl2, v8_eps));
                            v_nx = _mm256_mul_ps(v_inx, v_inl);
                            v_ny = _mm256_mul_ps(v_iny, v_inl);
                            v_nz = _mm256_mul_ps(v_inz, v_inl);
                        }

                        __m256 v_vx = v8_zero, v_vy = v8_zero, v_vz = v8_zero;
                        if (do_spec) {
                            __m256 v_len2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_wx, v_wx), _mm256_mul_ps(v_wy, v_wy)),
                                                          _mm256_mul_ps(v_wz, v_wz));
                            __m256 v_iv = avx2_rsqrt_nr(_mm256_max_ps(v_len2, v8_eps));
                            __m256 v_neg_iv = _mm256_sub_ps(v8_zero, v_iv);
                            v_vx = _mm256_mul_ps(v_wx, v_neg_iv);
                            v_vy = _mm256_mul_ps(v_wy, v_neg_iv);
                            v_vz = _mm256_mul_ps(v_wz, v_neg_iv);
                        }

                        __m256 v_cr = v8_amb_r, v_cg = v8_amb_g, v_cb = v8_amb_b;
                        if (fx && fx->screen_ao) {
                            const __m256 ao = _mm256_loadu_ps(fx->ao_row(x, y));
                            v_cr = _mm256_mul_ps(v_cr, ao);
                            v_cg = _mm256_mul_ps(v_cg, ao);
                            v_cb = _mm256_mul_ps(v_cb, ao);
                        }
                        auto accum_light8 = [&](__m256 vlpx, __m256 vlpy, __m256 vlpz, __m256 vli,
                                                __m256 vdr, __m256 vdg, __m256 vdb,
                                                __m256 vsr, __m256 vsg, __m256 vsb, int light_idx) {
                            __m256 v_lx = _mm256_sub_ps(vlpx, v_wx);
                            __m256 v_ly = _mm256_sub_ps(vlpy, v_wy);
                            __m256 v_lz = _mm256_sub_ps(vlpz, v_wz);
                            __m256 v_Ls = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_lx, v_lx), _mm256_mul_ps(v_ly, v_ly)),
                                                        _mm256_mul_ps(v_lz, v_lz));
                            __m256 v_Ls_safe = _mm256_max_ps(v_Ls, v8_eps);
                            __m256 v_id2 = avx2_rsqrt_nr(v_Ls_safe);
                            __m256 v_d2 = _mm256_mul_ps(v_Ls_safe, v_id2);
                            __m256 v_att_den = _mm256_add_ps(v8_c01, _mm256_add_ps(_mm256_mul_ps(v8_c001, v_d2),
                                                                                   _mm256_mul_ps(v8_c01, v_Ls_safe)));
                            __m256 v_atten = _mm256_mul_ps(vli, avx2_rcp_nr(v_att_den));
                            if constexpr (DoShadow) {
                                if (const auto* view = fx->shadow_for(light_idx)) {
                                    const auto vis = raster_shadow_lanes(*view, pass_bits, v_wx, v_wy, v_wz, v_nx, v_ny, v_nz);
                                    v_atten = _mm256_mul_ps(v_atten, vis);
                                }
                            }
                            __m256 v_ldx = _mm256_mul_ps(v_lx, v_id2);
                            __m256 v_ldy = _mm256_mul_ps(v_ly, v_id2);
                            __m256 v_ldz = _mm256_mul_ps(v_lz, v_id2);
                            __m256 v_ndl = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_ldx, v_nx), _mm256_mul_ps(v_ldy, v_ny)),
                                                         _mm256_mul_ps(v_ldz, v_nz));
                            __m256 v_lit = _mm256_and_ps(_mm256_cmp_ps(v_ndl, v8_zero, _CMP_GT_OQ),
                                                         _mm256_cmp_ps(v_Ls, v8_eps, _CMP_GT_OQ));
                            if (_mm256_movemask_ps(v_lit) != 0) {
                                __m256 v_diff_w = _mm256_and_ps(v_lit, _mm256_mul_ps(v_ndl, v_atten));
                                v_cr = _mm256_add_ps(v_cr, _mm256_mul_ps(vdr, v_diff_w));
                                v_cg = _mm256_add_ps(v_cg, _mm256_mul_ps(vdg, v_diff_w));
                                v_cb = _mm256_add_ps(v_cb, _mm256_mul_ps(vdb, v_diff_w));
                                if (do_spec) {
                                    __m256 v_hx = _mm256_add_ps(v_ldx, v_vx);
                                    __m256 v_hy = _mm256_add_ps(v_ldy, v_vy);
                                    __m256 v_hz = _mm256_add_ps(v_ldz, v_vz);
                                    __m256 v_hs = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_hx, v_hx), _mm256_mul_ps(v_hy, v_hy)),
                                                                _mm256_mul_ps(v_hz, v_hz));
                                    __m256 v_ih = avx2_rsqrt_nr(_mm256_max_ps(v_hs, v8_eps));
                                    __m256 v_ndh = _mm256_max_ps(
                                        _mm256_mul_ps(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_hx, v_nx), _mm256_mul_ps(v_hy, v_ny)),
                                                                    _mm256_mul_ps(v_hz, v_nz)),
                                                      v_ih),
                                        v8_zero);
                                    __m256 v_den = _mm256_max_ps(_mm256_add_ps(_mm256_sub_ps(v8_ns, _mm256_mul_ps(v8_ns, v_ndh)), v_ndh),
                                                                 v8_eps6);
                                    __m256 v_sp = _mm256_and_ps(v_lit, _mm256_mul_ps(_mm256_mul_ps(v_ndh, avx2_rcp_nr(v_den)), v_atten));
                                    v_cr = _mm256_add_ps(v_cr, _mm256_mul_ps(vsr, v_sp));
                                    v_cg = _mm256_add_ps(v_cg, _mm256_mul_ps(vsg, v_sp));
                                    v_cb = _mm256_add_ps(v_cb, _mm256_mul_ps(vsb, v_sp));
                                }
                            }
                        };
                        if (single_light) {
                            accum_light8(v8_l0x, v8_l0y, v8_l0z, v8_l0i, v8_l0dr, v8_l0dg, v8_l0db, v8_l0sr, v8_l0sg, v8_l0sb, 0);
                        } else {
                            for (int li = 0; li < light_count; ++li) {
                                const auto& L = lp[li];
                                accum_light8(_mm256_set1_ps(L.pos.x), _mm256_set1_ps(L.pos.y), _mm256_set1_ps(L.pos.z),
                                             _mm256_set1_ps(L.intensity),
                                             _mm256_set1_ps(L.dr), _mm256_set1_ps(L.dg), _mm256_set1_ps(L.db),
                                             _mm256_set1_ps(L.sr), _mm256_set1_ps(L.sg), _mm256_set1_ps(L.sb), li);
                            }
                        }

                        if constexpr (DoPostFX) {
                            if (do_fog) {
                                __m256 v_ft = _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(_mm256_sub_ps(v_z, v8_fog_start), v8_fog_inv), v8_zero), v8_one);
                                v_cr = _mm256_add_ps(v_cr, _mm256_mul_ps(_mm256_sub_ps(v8_fog_r, v_cr), v_ft));
                                v_cg = _mm256_add_ps(v_cg, _mm256_mul_ps(_mm256_sub_ps(v8_fog_g, v_cg), v_ft));
                                v_cb = _mm256_add_ps(v_cb, _mm256_mul_ps(_mm256_sub_ps(v8_fog_b, v_cb), v_ft));
                            }
                            auto finish = [&](__m256 col) {
                                __m256 x = _mm256_mul_ps(_mm256_max_ps(col, v8_zero), _mm256_set1_ps(scale));
                                if (do_tonemap) {
                                    x = _mm256_min_ps(x, _mm256_set1_ps(1e6f));
                                    __m256 num = _mm256_mul_ps(x, _mm256_add_ps(_mm256_mul_ps(v8_aces_a, x), v8_aces_b));
                                    __m256 den = _mm256_add_ps(_mm256_mul_ps(x, _mm256_add_ps(_mm256_mul_ps(v8_aces_c, x), v8_aces_d)), v8_aces_e);
                                    x = _mm256_mul_ps(num, avx2_rcp_nr(den));
                                }
                                if (linear) return avx2_linear_to_srgb_255(x);
                                return _mm256_mul_ps(_mm256_min_ps(x, v8_one), v8_255);
                            };
                            v_cr = finish(v_cr);
                            v_cg = finish(v_cg);
                            v_cb = finish(v_cb);
                            if (do_dither) {
                                const float* brow = raster_bayer4[y & 3];
                                const int x0m = x & 3;
                                const float d0 = brow[x0m];
                                const float d1 = brow[(x0m + 1) & 3];
                                const float d2 = brow[(x0m + 2) & 3];
                                const float d3 = brow[(x0m + 3) & 3];
                                __m256 v_dit = _mm256_set_ps(d3, d2, d1, d0, d3, d2, d1, d0);
                                v_cr = _mm256_add_ps(v_cr, v_dit);
                                v_cg = _mm256_add_ps(v_cg, v_dit);
                                v_cb = _mm256_add_ps(v_cb, v_dit);
                            }
                        }

                        __m256i ir = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_add_ps(v_cr, v8_half), v8_zero), v8_255));
                        __m256i ig = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_add_ps(v_cg, v8_half), v8_zero), v8_255));
                        __m256i ib = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_add_ps(v_cb, v8_half), v8_zero), v8_255));
                        __m256i v_col = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(ir, 16), _mm256_slli_epi32(ig, 8)), ib);
                        const __m256i old_color = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(c_ptr));
                        _mm256_storeu_si256(reinterpret_cast<__m256i*>(c_ptr),
                                            _mm256_blendv_epi8(old_color, v_col, _mm256_castps_si256(v_pass)));
                    }
                } else if (hit) {
                    exited = true;
                    break;
                }
                vw0 = _mm256_add_epi32(vw0, v8_dw0_step);
                vw1 = _mm256_add_epi32(vw1, v8_dw1_step);
                vw2 = _mm256_add_epi32(vw2, v8_dw2_step);
                v_iz = _mm256_add_ps(v_iz, v8_diz_step);
                v_px = _mm256_add_ps(v_px, v8_dpx_step);
                v_py = _mm256_add_ps(v_py, v8_dpy_step);
                if constexpr (DoSmooth) {
                    v_inx = _mm256_add_ps(v_inx, v8_dnx_step);
                    v_iny = _mm256_add_ps(v_iny, v8_dny_step);
                    v_inz = _mm256_add_ps(v_inz, v8_dnz_step);
                }
            }
            if (!exited && x <= max_x) {
                const int adv = x - x_start_8;
                w0 += dw0_dx32 * adv;
                w1 += dw1_dx32 * adv;
                w2 += dw2_dx32 * adv;
                iz += d_iz_dx * (float)adv;
                px_z += d_px_dx * (float)adv;
                py_z += d_py_dx * (float)adv;
                if constexpr (DoSmooth) {
                    cur_nx += d_nx_dx * (float)adv;
                    cur_ny += d_ny_dx * (float)adv;
                    cur_nz += d_nz_dx * (float)adv;
                }
                run_sse2_and_tail(y, x, z_ptr, c_ptr, w0, w1, w2, iz, px_z, py_z, cur_nx, cur_ny, cur_nz, hit);
            }

            w0_row += dw0_dy;
            w1_row += dw1_dy;
            w2_row += dw2_dy;
            iz_row += d_iz_dy;
            px_row += d_px_dy;
            py_row += d_py_dy;
            if constexpr (DoSmooth) {
                nx_row += d_nx_dy;
                ny_row += d_ny_dy;
                nz_row += d_nz_dy;
            }
        }
        return;
    }
#endif

    for (int y = min_y; y <= max_y; ++y) {
        const size_t row_base = (size_t)(y - toy) * (size_t)stride + (size_t)(min_x - tox);
        run_sse2_and_tail(y, min_x, &s.z_buffer[row_base], &s.buffer[row_base],
                          (int)w0_row, (int)w1_row, (int)w2_row, iz_row, px_row, py_row, nx_row, ny_row, nz_row, false);
        w0_row += dw0_dy;
        w1_row += dw1_dy;
        w2_row += dw2_dy;
        iz_row += d_iz_dy;
        px_row += d_px_dy;
        py_row += d_py_dy;
        if constexpr (DoSmooth) {
            nx_row += d_nx_dy;
            ny_row += d_ny_dy;
            nz_row += d_nz_dy;
        }
    }
#endif
}

template <bool DoSmooth, bool DoShadow, bool DoPostFX>
static void
scan_draw_binned_uv_impl(Screen& s,
                         const ScreenTriangle& tri,
                         const LightPrecomp* all_lights,
                         const Tile* scissor,
                         const RenderEffects* fx) {
    const Vec2& A = tri.p0;
    const Vec2& B = tri.p1;
    const Vec2& C = tri.p2;
    RasterEdges edges;
    if (!edges.setup(s, scissor, A, B, C))
        return;
    auto& [min_x, max_x, min_y, max_y, dw0_dx, dw0_dy, dw1_dx, dw1_dy, dw2_dx, dw2_dy,
           w0_row, w1_row, w2_row, inv_area] = edges;
    const float iz0 = inv_area * tri.v0.w;
    const float iz1 = inv_area * tri.v1.w;
    const float iz2 = inv_area * tri.v2.w;
    const float x0z = tri.v0.x * iz0, y0z = tri.v0.y * iz0;
    const float x1z = tri.v1.x * iz1, y1z = tri.v1.y * iz1;
    const float x2z = tri.v2.x * iz2, y2z = tri.v2.y * iz2;

    const float u0z = tri.uv0.u * iz0, v0z = tri.uv0.v * iz0;
    const float u1z = tri.uv1.u * iz1, v1z = tri.uv1.v * iz1;
    const float u2z = tri.uv2.u * iz2, v2z = tri.uv2.v * iz2;

    float iz_row = (float)w0_row * iz0 + (float)w1_row * iz1 + (float)w2_row * iz2;
    float px_row = (float)w0_row * x0z + (float)w1_row * x1z + (float)w2_row * x2z;
    float py_row = (float)w0_row * y0z + (float)w1_row * y1z + (float)w2_row * y2z;
    float u_row  = (float)w0_row * u0z + (float)w1_row * u1z + (float)w2_row * u2z;
    float v_row  = (float)w0_row * v0z + (float)w1_row * v1z + (float)w2_row * v2z;

    const float d_iz_dx = (float)dw0_dx * iz0 + (float)dw1_dx * iz1 + (float)dw2_dx * iz2;
    const float d_iz_dy = (float)dw0_dy * iz0 + (float)dw1_dy * iz1 + (float)dw2_dy * iz2;
    const float d_px_dx = (float)dw0_dx * x0z + (float)dw1_dx * x1z + (float)dw2_dx * x2z;
    const float d_px_dy = (float)dw0_dy * x0z + (float)dw1_dy * x1z + (float)dw2_dy * x2z;
    const float d_py_dx = (float)dw0_dx * y0z + (float)dw1_dx * y1z + (float)dw2_dx * y2z;
    const float d_py_dy = (float)dw0_dy * y0z + (float)dw1_dy * y1z + (float)dw2_dy * y2z;
    const float d_u_dx  = (float)dw0_dx * u0z + (float)dw1_dx * u1z + (float)dw2_dx * u2z;
    const float d_u_dy  = (float)dw0_dy * u0z + (float)dw1_dy * u1z + (float)dw2_dy * u2z;
    const float d_v_dx  = (float)dw0_dx * v0z + (float)dw1_dx * v1z + (float)dw2_dx * v2z;
    const float d_v_dy  = (float)dw0_dy * v0z + (float)dw1_dy * v1z + (float)dw2_dy * v2z;

    float nx_row = 0.0f, ny_row = 0.0f, nz_row = 0.0f;
    float d_nx_dx = 0.0f, d_nx_dy = 0.0f;
    float d_ny_dx = 0.0f, d_ny_dy = 0.0f;
    float d_nz_dx = 0.0f, d_nz_dy = 0.0f;
    if constexpr (DoSmooth) {
        const float n0x = tri.n0.x * iz0, n0y = tri.n0.y * iz0, n0z = tri.n0.z * iz0;
        const float n1x = tri.n1.x * iz1, n1y = tri.n1.y * iz1, n1z = tri.n1.z * iz1;
        const float n2x = tri.n2.x * iz2, n2y = tri.n2.y * iz2, n2z = tri.n2.z * iz2;
        nx_row = (float)w0_row * n0x + (float)w1_row * n1x + (float)w2_row * n2x;
        ny_row = (float)w0_row * n0y + (float)w1_row * n1y + (float)w2_row * n2y;
        nz_row = (float)w0_row * n0z + (float)w1_row * n1z + (float)w2_row * n2z;
        d_nx_dx = (float)dw0_dx * n0x + (float)dw1_dx * n1x + (float)dw2_dx * n2x;
        d_nx_dy = (float)dw0_dy * n0x + (float)dw1_dy * n1x + (float)dw2_dy * n2x;
        d_ny_dx = (float)dw0_dx * n0y + (float)dw1_dx * n1y + (float)dw2_dx * n2y;
        d_ny_dy = (float)dw0_dy * n0y + (float)dw1_dy * n1y + (float)dw2_dy * n2y;
        d_nz_dx = (float)dw0_dx * n0z + (float)dw1_dx * n1z + (float)dw2_dx * n2z;
        d_nz_dy = (float)dw0_dy * n0z + (float)dw1_dy * n1z + (float)dw2_dy * n2z;
    }

    edges.bias_coverage();

    const Texture& tex = *tri.tex;
    const LightPrecomp* lp = (all_lights && tri.light_count > 0) ? (all_lights + tri.light_offset) : nullptr;
    const int light_count = lp ? tri.light_count : 0;
    const bool do_spec = (tri.mat.k_specular > 0.0f);
    const float flat_nx = tri.normal.x, flat_ny = tri.normal.y, flat_nz = tri.normal.z;
    const bool linear = tri.linear_lighting;
    const float ambient = std::min(1.0f, std::max(0.0f, tri.mat.k_ambient)) * 255.0f;
    const float amb_r = linear ? PBRTables::srgb_u8_to_linear(tri.base_color_srgb.x) * ambient : (float)tri.ambient_col.x;
    const float amb_g = linear ? PBRTables::srgb_u8_to_linear(tri.base_color_srgb.y) * ambient : (float)tri.ambient_col.y;
    const float amb_b = linear ? PBRTables::srgb_u8_to_linear(tri.base_color_srgb.z) * ambient : (float)tri.ambient_col.z;
    const float scale = (linear && fx ? fx->exposure : 1.0f) / 255.0f;
    const float mat_ns = tri.mat.ns;

    const bool do_fog = DoPostFX && (fx && fx->fog && fx->fog->enabled && fx->fog->end > fx->fog->start);
    const float fog_start = do_fog ? fx->fog->start : 0.0f;
    const float fog_inv_range = do_fog ? (1.0f / (fx->fog->end - fx->fog->start)) : 0.0f;
    const float fog_r = do_fog ? (linear ? PBRTables::srgb_u8_to_linear(fx->fog->color.x) * 255.0f : (float)fx->fog->color.x) : 0.0f;
    const float fog_g = do_fog ? (linear ? PBRTables::srgb_u8_to_linear(fx->fog->color.y) * 255.0f : (float)fx->fog->color.y) : 0.0f;
    const float fog_b = do_fog ? (linear ? PBRTables::srgb_u8_to_linear(fx->fog->color.z) * 255.0f : (float)fx->fog->color.z) : 0.0f;
    const bool do_tonemap = DoPostFX && (fx && fx->tone_mapping);
    const bool do_dither = DoPostFX && (fx && fx->dithering);

    auto finish_channel = [&](float c) {
        float x = c * scale;
        if (do_tonemap) x = PBRTables::aces_filmic_linear(x);
        return linear ? PBRTables::linear_to_srgb_255(x) : std::clamp(x, 0.0f, 1.0f) * 255.0f;
    };

    const int stride = scissor ? (scissor->x_end - scissor->x_start) : s.width;
    const int tox = scissor ? scissor->x_start : 0;
    const int toy = scissor ? scissor->y_start : 0;

    for (int y = min_y; y <= max_y; ++y) {
        int64_t w0 = w0_row, w1 = w1_row, w2 = w2_row;
        float iz = iz_row, px_z = px_row, py_z = py_row;
        float u_z = u_row, v_z = v_row;
        float cur_nx = nx_row, cur_ny = ny_row, cur_nz = nz_row;
        size_t row_idx = (size_t)(y - toy) * (size_t)stride + (size_t)(min_x - tox);
        Color* dst_col = s.buffer.data() + row_idx;
        float* dst_zb  = s.z_buffer.data() + row_idx;
        bool entered = false;

        for (int x = min_x; x <= max_x; ++x, ++dst_col, ++dst_zb) {
            if ((w0 | w1 | w2) >= 0) {
                entered = true;
                if (iz > 1e-8f && iz > *dst_zb &&
                    (!tex.has_alpha || tex.sample_alpha_lod(u_z / iz, v_z / iz, 0.0f) >= tex.alpha_cutoff)) {
                    *dst_zb = iz;
                    s.commit_motion(dst_zb);
                    const float z = 1.0f / iz;
                    const float wx = px_z * z, wy = py_z * z, wz = z;
                    float tr = 1.0f, tg = 1.0f, tb = 1.0f;
                    if (linear) tex.sample_linear_rgb(u_z * z, v_z * z, tr, tg, tb);
                    else tex.sample_rgb01(u_z * z, v_z * z, tr, tg, tb);

                    float nx = flat_nx, ny = flat_ny, nz = flat_nz;
                    if constexpr (DoSmooth) {
                        const float nl2 = cur_nx * cur_nx + cur_ny * cur_ny + cur_nz * cur_nz;
                        if (nl2 > 1e-12f) {
                            const float inl = fast_rsqrt(nl2);
                            nx = cur_nx * inl;
                            ny = cur_ny * inl;
                            nz = cur_nz * inl;
                        }
                    }
                    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
                    if (do_spec) {
                        const float v_len2 = wx * wx + wy * wy + wz * wz;
                        if (v_len2 > 1e-8f) {
                            const float iv = fast_rsqrt(v_len2);
                            vx = -wx * iv;
                            vy = -wy * iv;
                            vz = -wz * iv;
                        }
                    }
                    const float occlusion = fx && fx->screen_ao ? *fx->ao_row(x, y) : 1.0f;
                    float cr = amb_r * tr * occlusion, cg = amb_g * tg * occlusion, cb = amb_b * tb * occlusion;
                    for (int li = 0; li < light_count; ++li) {
                        const float vis = DoShadow ? fx->visibility(li, wx, wy, wz, nx, ny, nz) : 1.0f;
                        if constexpr (DoShadow) {
                            if (vis <= 0.0f) continue;
                        }
                        const auto& L = lp[li];
                        const float lx = L.pos.x - wx, ly = L.pos.y - wy, lz = L.pos.z - wz;
                        const float Ls = lx * lx + ly * ly + lz * lz;
                        if (Ls <= 1e-8f) continue;
                        const float id2 = fast_rsqrt(Ls);
                        const float d2 = Ls * id2;
                        const float atten = (L.intensity * vis) / (0.1f + 0.01f * d2 + 0.1f * Ls);
                        const float ldx = lx * id2, ldy = ly * id2, ldz = lz * id2;
                        const float ndl = ldx * nx + ldy * ny + ldz * nz;
                        if (ndl > 0.0f) {
                            const float diff_w = ndl * atten;
                            cr += L.dr * diff_w * tr;
                            cg += L.dg * diff_w * tg;
                            cb += L.db * diff_w * tb;
                            if (do_spec) {
                                const float hx = ldx + vx, hy = ldy + vy, hz = ldz + vz;
                                const float hs = hx * hx + hy * hy + hz * hz;
                                if (hs > 1e-8f) {
                                    const float ih = fast_rsqrt(hs);
                                    const float ndh = std::max((hx * nx + hy * ny + hz * nz) * ih, 0.0f);
                                    if (ndh > 0.0f) {
                                        const float denom = mat_ns - mat_ns * ndh + ndh;
                                        const float sp = (denom > 1e-6f ? (ndh / denom) : 1.0f) * atten;
                                        cr += L.sr * sp;
                                        cg += L.sg * sp;
                                        cb += L.sb * sp;
                                    }
                                }
                            }
                        }
                    }

                    if constexpr (DoPostFX) {
                        if (do_fog) {
                            const float ft = std::clamp((z - fog_start) * fog_inv_range, 0.0f, 1.0f);
                            cr += (fog_r - cr) * ft;
                            cg += (fog_g - cg) * ft;
                            cb += (fog_b - cb) * ft;
                        }
                        cr = finish_channel(cr); cg = finish_channel(cg); cb = finish_channel(cb);
                        if (do_dither) {
                            const float d = raster_bayer4[y & 3][x & 3];
                            cr += d; cg += d; cb += d;
                        }
                    }
                    *dst_col = raster_pack(cr, cg, cb);
                }
            } else if (entered) {
                break;
            }
            w0 += dw0_dx; w1 += dw1_dx; w2 += dw2_dx;
            iz += d_iz_dx; px_z += d_px_dx; py_z += d_py_dx;
            u_z += d_u_dx; v_z += d_v_dx;
            if constexpr (DoSmooth) { cur_nx += d_nx_dx; cur_ny += d_ny_dx; cur_nz += d_nz_dx; }
        }
        w0_row += dw0_dy; w1_row += dw1_dy; w2_row += dw2_dy;
        iz_row += d_iz_dy; px_row += d_px_dy; py_row += d_py_dy;
        u_row += d_u_dy; v_row += d_v_dy;
        if constexpr (DoSmooth) { nx_row += d_nx_dy; ny_row += d_ny_dy; nz_row += d_nz_dy; }
    }
}

template <bool DoSmooth, bool DoShadow, bool DoNormalMap, bool Matte = false>
static void
scan_draw_binned_pbr_soa_impl(Screen& s,
                              const ScreenTriangleSoA& soa,
                              int tri_idx,
                              const TriBatch& batch,
                              const LightPrecomp* all_lights,
                              const Tile* scissor,
                              const RenderEffects* fx) {
    const ScreenTriangleSoA::TriData& td = soa.data[(size_t)tri_idx];
    const Vec2 A{ td.x0, td.y0 };
    const Vec2 B{ td.x1, td.y1 };
    const Vec2 C{ td.x2, td.y2 };
    RasterEdges edges;
    if (!edges.setup(s, scissor, A, B, C))
        return;
    auto& [min_x, max_x, min_y, max_y, dw0_dx, dw0_dy, dw1_dx, dw1_dy, dw2_dx, dw2_dy,
           w0_row, w1_row, w2_row, inv_area] = edges;
    // Avoid attribute gradients, IBL and material work for occluded microtriangles.
    if (max_x - min_x < 4 && max_y - min_y < 4) {
        const int pitch = scissor ? scissor->x_end - scissor->x_start : s.width;
        const size_t pos = (size_t)(min_y - (scissor ? scissor->y_start : 0)) * pitch +
                           (size_t)(min_x - (scissor ? scissor->x_start : 0));
        const float nearest = std::max({td.iz0, td.iz1, td.iz2}) * 1.00001f;
        if (s.z_buffer[pos] > nearest) {
            bool hidden = true;
            for (int y = 0; hidden && y <= max_y - min_y; ++y) {
                const float* row = s.z_buffer.data() + pos + (size_t)y * pitch;
                for (int x = 0; x <= max_x - min_x; ++x) hidden &= row[x] > nearest;
            }
            if (hidden) return;
        }
    }
    const float iz0 = inv_area * td.iz0;
    const float iz1 = inv_area * td.iz1;
    const float iz2 = inv_area * td.iz2;
    const float x0z = td.v0x * iz0, y0z = td.v0y * iz0;
    const float x1z = td.v1x * iz1, y1z = td.v1y * iz1;
    const float x2z = td.v2x * iz2, y2z = td.v2y * iz2;

    float iz_row = (float)w0_row * iz0 + (float)w1_row * iz1 + (float)w2_row * iz2;
    float px_row = (float)w0_row * x0z + (float)w1_row * x1z + (float)w2_row * x2z;
    float py_row = (float)w0_row * y0z + (float)w1_row * y1z + (float)w2_row * y2z;
    const float d_iz_dx = (float)dw0_dx * iz0 + (float)dw1_dx * iz1 + (float)dw2_dx * iz2;
    const float d_iz_dy = (float)dw0_dy * iz0 + (float)dw1_dy * iz1 + (float)dw2_dy * iz2;
    const float d_px_dx = (float)dw0_dx * x0z + (float)dw1_dx * x1z + (float)dw2_dx * x2z;
    const float d_px_dy = (float)dw0_dy * x0z + (float)dw1_dy * x1z + (float)dw2_dy * x2z;
    const float d_py_dx = (float)dw0_dx * y0z + (float)dw1_dx * y1z + (float)dw2_dx * y2z;
    const float d_py_dy = (float)dw0_dy * y0z + (float)dw1_dy * y1z + (float)dw2_dy * y2z;

    const bool has_uv = batch.has_uv &&
                        std::isfinite(td.u0) && std::isfinite(td.v0) &&
                        std::isfinite(td.u1) && std::isfinite(td.v1) &&
                        std::isfinite(td.u2) && std::isfinite(td.v2);
    float u_row = 0.0f, v_row = 0.0f, d_u_dx = 0.0f, d_u_dy = 0.0f, d_v_dx = 0.0f, d_v_dy = 0.0f;
    if (has_uv) {
        const float u0z = td.u0 * iz0, v0z = td.v0 * iz0;
        const float u1z = td.u1 * iz1, v1z = td.v1 * iz1;
        const float u2z = td.u2 * iz2, v2z = td.v2 * iz2;
        u_row = (float)w0_row * u0z + (float)w1_row * u1z + (float)w2_row * u2z;
        v_row = (float)w0_row * v0z + (float)w1_row * v1z + (float)w2_row * v2z;
        d_u_dx = (float)dw0_dx * u0z + (float)dw1_dx * u1z + (float)dw2_dx * u2z;
        d_u_dy = (float)dw0_dy * u0z + (float)dw1_dy * u1z + (float)dw2_dy * u2z;
        d_v_dx = (float)dw0_dx * v0z + (float)dw1_dx * v1z + (float)dw2_dx * v2z;
        d_v_dy = (float)dw0_dy * v0z + (float)dw1_dy * v1z + (float)dw2_dy * v2z;
    }

    float nx_row = 0.0f, ny_row = 0.0f, nz_row = 0.0f;
    float d_nx_dx = 0.0f, d_nx_dy = 0.0f, d_ny_dx = 0.0f, d_ny_dy = 0.0f, d_nz_dx = 0.0f, d_nz_dy = 0.0f;
    if constexpr (DoSmooth) {
        const auto& sn = soa.smooth_normals[(size_t)td.smooth_idx];
        const float n0x = sn.n0x * iz0, n0y = sn.n0y * iz0, n0z = sn.n0z * iz0;
        const float n1x = sn.n1x * iz1, n1y = sn.n1y * iz1, n1z = sn.n1z * iz1;
        const float n2x = sn.n2x * iz2, n2y = sn.n2y * iz2, n2z = sn.n2z * iz2;
        nx_row = (float)w0_row * n0x + (float)w1_row * n1x + (float)w2_row * n2x;
        ny_row = (float)w0_row * n0y + (float)w1_row * n1y + (float)w2_row * n2y;
        nz_row = (float)w0_row * n0z + (float)w1_row * n1z + (float)w2_row * n2z;
        d_nx_dx = (float)dw0_dx * n0x + (float)dw1_dx * n1x + (float)dw2_dx * n2x;
        d_nx_dy = (float)dw0_dy * n0x + (float)dw1_dy * n1x + (float)dw2_dy * n2x;
        d_ny_dx = (float)dw0_dx * n0y + (float)dw1_dx * n1y + (float)dw2_dx * n2y;
        d_ny_dy = (float)dw0_dy * n0y + (float)dw1_dy * n1y + (float)dw2_dy * n2y;
        d_nz_dx = (float)dw0_dx * n0z + (float)dw1_dx * n1z + (float)dw2_dx * n2z;
        d_nz_dy = (float)dw0_dy * n0z + (float)dw1_dy * n1z + (float)dw2_dy * n2z;
    }

    float tx_row = 0.0f, ty_row = 0.0f, tz_row = 0.0f;
    float d_tx_dx = 0.0f, d_tx_dy = 0.0f, d_ty_dx = 0.0f, d_ty_dy = 0.0f, d_tz_dx = 0.0f, d_tz_dy = 0.0f;
    float t_handed = 1.0f;
    if constexpr (DoNormalMap) {
        const auto& tt = soa.tri_tangents[(size_t)td.tan_idx];
        t_handed = tt.t0w;
        const float t0x = tt.t0x * iz0, t0y = tt.t0y * iz0, t0z = tt.t0z * iz0;
        const float t1x = tt.t1x * iz1, t1y = tt.t1y * iz1, t1z = tt.t1z * iz1;
        const float t2x = tt.t2x * iz2, t2y = tt.t2y * iz2, t2z = tt.t2z * iz2;
        tx_row = (float)w0_row * t0x + (float)w1_row * t1x + (float)w2_row * t2x;
        ty_row = (float)w0_row * t0y + (float)w1_row * t1y + (float)w2_row * t2y;
        tz_row = (float)w0_row * t0z + (float)w1_row * t1z + (float)w2_row * t2z;
        d_tx_dx = (float)dw0_dx * t0x + (float)dw1_dx * t1x + (float)dw2_dx * t2x;
        d_tx_dy = (float)dw0_dy * t0x + (float)dw1_dy * t1x + (float)dw2_dy * t2x;
        d_ty_dx = (float)dw0_dx * t0y + (float)dw1_dx * t1y + (float)dw2_dx * t2y;
        d_ty_dy = (float)dw0_dy * t0y + (float)dw1_dy * t1y + (float)dw2_dy * t2y;
        d_tz_dx = (float)dw0_dx * t0z + (float)dw1_dx * t1z + (float)dw2_dx * t2z;
        d_tz_dy = (float)dw0_dy * t0z + (float)dw1_dy * t1z + (float)dw2_dy * t2z;
    }

    edges.bias_coverage();
    [[maybe_unused]] const bool edge_fits_i32 = edges.fits_i32();

    // Read precomputed per-batch PBR constants (zero divisions / zero sRGB LUT lookups per triangle!)
    const Material& mat = batch.mat;
    const float base_r = batch.base_lin_r;
    const float base_g = batch.base_lin_g;
    const float base_b = batch.base_lin_b;
    const float f0_dielectric = batch.f0_dielectric;
    const float mat_metal = mat.metallic;
    const float mat_rough = mat.roughness;
    const float mat_ao = mat.ao;
    const float norm_scale = mat.normal_scale;
    const float em_str = Matte ? 0.0f : mat.emissive_strength;
    const float em_r = batch.em_r;
    const float em_g = batch.em_g;
    const float em_b = batch.em_b;

    const Texture* albedo_tex = (batch.tex && !batch.tex->empty()) ? batch.tex : nullptr;
    const Texture* normal_tex = (batch.normal_tex && !batch.normal_tex->empty()) ? batch.normal_tex : nullptr;
    const Texture* mr_tex = (batch.mr_tex && !batch.mr_tex->empty()) ? batch.mr_tex : nullptr;
    const Texture* ao_tex = (batch.ao_tex && !batch.ao_tex->empty()) ? batch.ao_tex : nullptr;
    const Texture* em_tex = (batch.emissive_tex && !batch.emissive_tex->empty()) ? batch.emissive_tex : nullptr;

    const LightPrecomp* lp = (all_lights && batch.light_count > 0) ? (all_lights + batch.light_offset) : nullptr;
    const int light_count = lp ? batch.light_count : 0;
    const float flat_nx = td.nx, flat_ny = td.ny, flat_nz = td.nz;

    const EnvironmentIBL* ibl = (fx && fx->ibl) ? fx->ibl : nullptr;
    const float ibl_int = ibl ? ibl->intensity : 0.0f;
    const float exposure = fx ? fx->exposure : 1.0f;

    const bool do_fog = (fx && (fx->fog_ready || (fx->fog && fx->fog->enabled && fx->fog->end > fx->fog->start)));
    const float fog_start = do_fog ? (fx->fog_ready ? fx->fog_start_pre : fx->fog->start) : 0.0f;
    const float fog_inv_range = do_fog ? (fx->fog_ready ? fx->fog_inv_range_pre : (1.0f / (fx->fog->end - fx->fog->start))) : 0.0f;
    const float fog_r = do_fog ? (fx->fog_ready ? fx->fog_lin_r : PBRTables::srgb_u8_to_linear(fx->fog->color.x)) : 0.0f;
    const float fog_g = do_fog ? (fx->fog_ready ? fx->fog_lin_g : PBRTables::srgb_u8_to_linear(fx->fog->color.y)) : 0.0f;
    const float fog_b = do_fog ? (fx->fog_ready ? fx->fog_lin_b : PBRTables::srgb_u8_to_linear(fx->fog->color.z)) : 0.0f;
    const bool do_tm = fx && fx->tone_mapping;
    const bool do_dither = fx && fx->dithering;

    constexpr float INV_PI = 0.31830988618f;
    constexpr float HALF_INV_PI = 0.15915494309f;
    const int tox = scissor ? scissor->x_start : 0;
    const int toy = scissor ? scissor->y_start : 0;
    const int stride = scissor ? (scissor->x_end - scissor->x_start) : s.width;

    // Per-triangle invariants (using precomputed batch scales — zero divisions!)
    const bool do_mip = batch.do_mip && has_uv;
    const bool do_alpha = batch.do_alpha && has_uv;
    const int16_t tri_tile_id = td.tile_id;
    const bool tile_repeat = (tri_tile_id >= 0 && batch.has_atlas_tiles);
    const float tile_u_scale = tile_repeat ? batch.tile_u_scale : 1.0f;
    const float tile_v_scale = tile_repeat ? batch.tile_v_scale : 1.0f;
    const float tile_u_base = tile_repeat ? ((float)(tri_tile_id & 0xFF) * tile_u_scale) : 0.0f;
    const float tile_v_base = tile_repeat ? ((float)((tri_tile_id >> 8) & 0xFF) * tile_v_scale) : 0.0f;
    const float tex_w_f = tile_repeat ? batch.tex_tile_w_f : batch.tex_full_w_f;
    const float tex_h_f = tile_repeat ? batch.tex_tile_h_f : batch.tex_full_h_f;
    const float alpha_cut = batch.alpha_cut;

    const bool const_mat = Matte || batch.const_mat;
    const float c_metal = Matte ? 0.0f : batch.c_metal;
    const float c_rough = batch.c_rough;
    const float c_alpha = batch.c_alpha;
    const float c_alpha2 = batch.c_alpha2;
    const float c_oma_vis = batch.c_oma_vis;
    const float c_k_env = mat_ao * ibl_int;
    const float c_om_m = batch.c_om_m;
    const float c_one_m_r = batch.c_one_m_r;
    const float* dfg_r0 = batch.dfg_r0;
    const float* dfg_r1 = batch.dfg_r1;
    [[maybe_unused]] const int32_t* dfg_r0_u32 = batch.dfg_r0_u32;
    [[maybe_unused]] const int32_t* dfg_r1_u32 = batch.dfg_r1_u32;
    const float dfg_ty = batch.dfg_ty;
    const float dfg_oty = batch.dfg_oty;

    // Hoist flat-shaded world normal & IBL diffuse irradiance out of the pixel loop
    EnvironmentIBL::RGBf flat_irr{ 0.0f, 0.0f, 0.0f };
    if constexpr (!DoSmooth && !DoNormalMap) {
        if (ibl) {
            const float nwx = fx->iv00 * flat_nx + fx->iv01 * flat_ny + fx->iv02 * flat_nz;
            const float nwy = fx->iv10 * flat_nx + fx->iv11 * flat_ny + fx->iv12 * flat_nz;
            const float nwz = fx->iv20 * flat_nx + fx->iv21 * flat_ny + fx->iv22 * flat_nz;
            flat_irr = ibl->sample_irradiance(nwx, nwy, nwz);
        }
    }

    auto fast_log2f = [](float x) -> float {
        uint32_t bits;
        std::memcpy(&bits, &x, sizeof(bits));
        const float exp_val = (float)((int)((bits >> 23) & 0xFF) - 127);
        bits = (bits & 0x007FFFFFu) | 0x3F800000u;
        float m;
        std::memcpy(&m, &bits, sizeof(m));
        return exp_val + (-0.34484843f * m + 2.02466578f) * m - 1.67487759f;
    };

    // For small triangles (<=12x12 px), compute mip_lod once at triangle center
    const bool use_tri_lod = do_mip && ((max_x - min_x) <= 12 && (max_y - min_y) <= 12);
    float tri_mip_lod = 0.0f;
    if (use_tri_lod) {
        const float mx_off = 0.5f * (float)(max_x - min_x);
        const float my_off = 0.5f * (float)(max_y - min_y);
        const float iz_c = std::max(iz_row + d_iz_dx * mx_off + d_iz_dy * my_off, 1e-6f);
        const float z_c = 1.0f / iz_c;
        const float u_c = (u_row + d_u_dx * mx_off + d_u_dy * my_off) * z_c;
        const float v_c = (v_row + d_v_dx * mx_off + d_v_dy * my_off) * z_c;
        const float zw = z_c * tex_w_f, zh = z_c * tex_h_f;
        const float du_dx = (d_u_dx - u_c * d_iz_dx) * zw;
        const float dv_dx = (d_v_dx - v_c * d_iz_dx) * zh;
        const float du_dy = (d_u_dy - u_c * d_iz_dy) * zw;
        const float dv_dy = (d_v_dy - v_c * d_iz_dy) * zh;
        const float rho_sq = std::max(du_dx * du_dx + dv_dx * dv_dx, du_dy * du_dy + dv_dy * dv_dy);
        if (rho_sq > 1.0f) tri_mip_lod = 0.5f * fast_log2f(rho_sq);
    }
    const bool matte_flat_ibl = Matte || (!DoSmooth && !DoNormalMap && const_mat && c_rough >= 0.84f && c_metal < 0.01f);

    // Scalar single-pixel shading body (shared by micro-triangles and AVX2 row tails)
    auto shade_pixel_scalar = [&](int x, int y,
                                  float iz, float px_z, float py_z,
                                  float u_z, float v_z,
                                  float cur_nx, float cur_ny, float cur_nz,
                                  float cur_tx, float cur_ty, float cur_tz,
                                  float* z_ptr, Color* c_ptr, const float* bayer_row) {
        const float z = 1.0f / iz;
        const float u_raw = has_uv ? (u_z * z) : 0.0f;
        const float v_raw = has_uv ? (v_z * z) : 0.0f;
        float u = u_raw, v = v_raw;
        if (tile_repeat) {
            const float lu = std::clamp(u_raw - floorf(u_raw), 0.001f, 0.999f);
            const float lv = std::clamp(v_raw - floorf(v_raw), 0.001f, 0.999f);
            u = tile_u_base + lu * tile_u_scale;
            v = tile_v_base + lv * tile_v_scale;
        }
        float mip_lod = tri_mip_lod;
        if (do_mip && !use_tri_lod) {
            const float zw = z * tex_w_f;
            const float zh = z * tex_h_f;
            const float du_dx = (d_u_dx - u_raw * d_iz_dx) * zw;
            const float dv_dx = (d_v_dx - v_raw * d_iz_dx) * zh;
            const float du_dy = (d_u_dy - u_raw * d_iz_dy) * zw;
            const float dv_dy = (d_v_dy - v_raw * d_iz_dy) * zh;
            const float rho_sq = std::max(du_dx * du_dx + dv_dx * dv_dx, du_dy * du_dy + dv_dy * dv_dy);
            mip_lod = (rho_sq > 1.0f) ? (0.5f * fast_log2f(rho_sq)) : 0.0f;
        }
        if (do_alpha && albedo_tex->sample_alpha_lod(u, v, mip_lod) < alpha_cut)
            return;

        *z_ptr = iz;
        s.commit_motion(z_ptr);
        const float px = px_z * z;
        const float py = py_z * z;

        // View vector V = normalize(-P) in view space
        const float v_il = fast_rsqrt(px * px + py * py + z * z + 1e-10f);
        const float vx = -px * v_il;
        const float vy = -py * v_il;
        const float vz = -z * v_il;

        // Interpolated geometric/smooth normal N
        float nx = flat_nx, ny = flat_ny, nz = flat_nz;
        if constexpr (DoSmooth) {
            const float nl2 = cur_nx * cur_nx + cur_ny * cur_ny + cur_nz * cur_nz;
            if (nl2 > 1e-12f) {
                const float nil = fast_rsqrt(nl2);
                nx = cur_nx * nil; ny = cur_ny * nil; nz = cur_nz * nil;
            }
        }

        // Tangent-Space Normal Mapping with per-pixel Gram-Schmidt TBN
        if constexpr (DoNormalMap) {
            if (normal_tex) {
                float mr_x, mr_y, mr_z;
                normal_tex->sample_rgb01_lod(u, v, mip_lod, mr_x, mr_y, mr_z);
                const float map_x = (mr_x * 2.0f - 1.0f) * norm_scale;
                const float map_y = (mr_y * 2.0f - 1.0f) * norm_scale;
                const float map_z = mr_z * 2.0f - 1.0f;
                const float ndt = nx * cur_tx + ny * cur_ty + nz * cur_tz;
                float tx = cur_tx - nx * ndt;
                float ty = cur_ty - ny * ndt;
                float tz = cur_tz - nz * ndt;
                const float tl2 = tx * tx + ty * ty + tz * tz;
                if (tl2 > 1e-12f) {
                    const float til = fast_rsqrt(tl2);
                    tx *= til; ty *= til; tz *= til;
                    const float bx = (ny * tz - nz * ty) * t_handed;
                    const float by = (nz * tx - nx * tz) * t_handed;
                    const float bz = (nx * ty - ny * tx) * t_handed;
                    const float pnx = tx * map_x + bx * map_y + nx * map_z;
                    const float pny = ty * map_x + by * map_y + ny * map_z;
                    const float pnz = tz * map_x + bz * map_y + nz * map_z;
                    const float pnl = fast_rsqrt(pnx * pnx + pny * pny + pnz * pnz + 1e-12f);
                    nx = pnx * pnl; ny = pny * pnl; nz = pnz * pnl;
                }
            }
        }

        // Sample Albedo (linear RGB via pre-decoded Q0.15 LinTexel cache)
        float alb_r = base_r, alb_g = base_g, alb_b = base_b;
        if (albedo_tex) {
            float tr, tg, tb;
            albedo_tex->sample_linear_rgb_lod_dither_fast(u, v, mip_lod, x, y, tr, tg, tb);
            alb_r *= tr; alb_g *= tg; alb_b *= tb;
        }

        // Sample Metallic, Roughness (glTF 2.0: G=roughness, B=metallic) & AO
        float metallic = c_metal;
        float roughness = c_rough;
        float ao = mat_ao;
        float alpha2 = c_alpha2;
        if (!const_mat) {
            metallic = mat_metal;
            roughness = mat_rough;
            if (mr_tex) {
                float mr_r, mr_g, mr_b;
                mr_tex->sample_rgb01(u, v, mr_r, mr_g, mr_b);
                roughness *= mr_g;
                metallic *= mr_b;
                if (!ao_tex) ao *= mr_r;
            }
            if (ao_tex) {
                float ar, ag, ab;
                ao_tex->sample_rgb01(u, v, ar, ag, ab);
                ao *= ar;
            }
            metallic = std::clamp(metallic, 0.0f, 1.0f);
            roughness = std::clamp(roughness, 0.045f, 1.0f);
            const float alpha = roughness * roughness;
            alpha2 = alpha * alpha;
        }

        const float f0_r = Matte ? f0_dielectric : f0_dielectric + (alb_r - f0_dielectric) * metallic;
        const float f0_g = Matte ? f0_dielectric : f0_dielectric + (alb_g - f0_dielectric) * metallic;
        const float f0_b = Matte ? f0_dielectric : f0_dielectric + (alb_b - f0_dielectric) * metallic;

        const float NoV = std::max(nx * vx + ny * vy + nz * vz, 1e-4f);
        const float a_vis = const_mat ? c_alpha : (roughness * roughness);
        const float oma_vis = const_mat ? c_oma_vis : (1.0f - a_vis);
        const float nov_term = NoV * oma_vis + a_vis;

        // Precomputed DFG LUT (1D hoisted when const_mat) + Kulla-Conty Multi-Scattering
        float dfg_x, dfg_y;
        if (const_mat) {
            const float uf = std::clamp(NoV * (float)(EnvironmentIBL::DFG_SIZE - 1), 0.0f,
                                        (float)(EnvironmentIBL::DFG_SIZE - 1) - 1e-4f);
            const int x0 = (int)uf;
            const float tx = uf - (float)x0;
            const float otx = 1.0f - tx;
            const size_t i0 = (size_t)x0 * 2;
            const float s0 = dfg_r0[i0] * otx + dfg_r0[i0 + 2] * tx;
            const float b0 = dfg_r0[i0 + 1] * otx + dfg_r0[i0 + 3] * tx;
            const float s1 = dfg_r1[i0] * otx + dfg_r1[i0 + 2] * tx;
            const float b1 = dfg_r1[i0 + 1] * otx + dfg_r1[i0 + 3] * tx;
            dfg_x = s0 * dfg_oty + s1 * dfg_ty;
            dfg_y = b0 * dfg_oty + b1 * dfg_ty;
        } else {
            EnvironmentIBL::sample_dfg(NoV, roughness, dfg_x, dfg_y);
        }
        const float e_inv = (1.0f / std::max(dfg_x + dfg_y, 1e-4f)) - 1.0f;
        const float mc_r = 1.0f + f0_r * e_inv;
        const float mc_g = 1.0f + f0_g * e_inv;
        const float mc_b = 1.0f + f0_b * e_inv;

        // Direct Analytical Lights (Cook-Torrance GGX + Height-Correlated Smith + Multi-Scattering)
        float lo_r = 0.0f, lo_g = 0.0f, lo_b = 0.0f;
        const float om_m = const_mat ? c_om_m : (1.0f - metallic);
        const float diff_scale = om_m * INV_PI;
        const float half_a2_inv_pi = alpha2 * HALF_INV_PI;
        const float a2_m1 = alpha2 - 1.0f;
        for (int li = 0; li < light_count; ++li) {
            const auto& L = lp[li];
            const float ldx = L.pos.x - px;
            const float ldy = L.pos.y - py;
            const float ldz = L.pos.z - z;
            const float dist2 = ldx * ldx + ldy * ldy + ldz * ldz;
            const float inv_d = fast_rsqrt(dist2 + 1e-8f);
            const float lx = ldx * inv_d, ly = ldy * inv_d, lz = ldz * inv_d;
            const float NoL = nx * lx + ny * ly + nz * lz;
            if (NoL <= 0.0f) continue;

            const float l_vis = DoShadow ? fx->visibility(li, px, py, z, nx, ny, nz) : 1.0f;
            if constexpr (DoShadow) if (l_vis <= 0.0f) continue;
            const float hx_u = vx + lx, hy_u = vy + ly, hz_u = vz + lz;
            const float h_il = fast_rsqrt(hx_u * hx_u + hy_u * hy_u + hz_u * hz_u + 1e-10f);
            const float hx = hx_u * h_il, hy = hy_u * h_il, hz = hz_u * h_il;

            const float NoH = std::max(nx * hx + ny * hy + nz * hz, 0.0f);
            const float VoH = std::max(vx * hx + vy * hy + vz * hz, 0.0f);

            // Combined GGX D * Height-Correlated Smith Vis (single division)
            const float denom = NoH * NoH * a2_m1 + 1.0f;
            const float d2 = std::max(denom * denom, 1e-7f);
            const float nol_term = NoL * oma_vis + a_vis;
            const float vis_den = std::max(NoL * nov_term + NoV * nol_term, 1e-5f);
            const float dv = half_a2_inv_pi / (d2 * vis_den);

            // Fresnel-Schlick F
            const float omv = 1.0f - VoH;
            const float omv2 = omv * omv;
            const float fc = omv2 * omv2 * omv;
            const float Fr = f0_r + (1.0f - f0_r) * fc;
            const float Fg = f0_g + (1.0f - f0_g) * fc;
            const float Fb = f0_b + (1.0f - f0_b) * fc;

            const float brdf_r = (1.0f - Fr) * diff_scale * alb_r + dv * Fr * mc_r;
            const float brdf_g = (1.0f - Fg) * diff_scale * alb_g + dv * Fg * mc_g;
            const float brdf_b = (1.0f - Fb) * diff_scale * alb_b + dv * Fb * mc_b;

            const float rad = (NoL * l_vis) / (dist2 + 1.0f);
            lo_r += brdf_r * L.dr * rad;
            lo_g += brdf_g * L.dg * rad;
            lo_b += brdf_b * L.db * rad;
        }

        // Split-Sum Image-Based Lighting
        if (ibl) {
            EnvironmentIBL::RGBf irr;
            if constexpr (!DoSmooth && !DoNormalMap) {
                irr = flat_irr;
            } else {
                const float nwx = fx->iv00 * nx + fx->iv01 * ny + fx->iv02 * nz;
                const float nwy = fx->iv10 * nx + fx->iv11 * ny + fx->iv12 * nz;
                const float nwz = fx->iv20 * nx + fx->iv21 * ny + fx->iv22 * nz;
                irr = ibl->sample_irradiance(nwx, nwy, nwz);
            }
            const float omv = 1.0f - NoV;
            const float omv2 = omv * omv;
            const float fc = omv2 * omv2 * omv;
            const float one_m_r = const_mat ? c_one_m_r : (1.0f - roughness);
            const float fi_r = f0_r + (std::max(one_m_r, f0_r) - f0_r) * fc;
            const float fi_g = f0_g + (std::max(one_m_r, f0_g) - f0_g) * fc;
            const float fi_b = f0_b + (std::max(one_m_r, f0_b) - f0_b) * fc;

            EnvironmentIBL::RGBf pref;
            if (matte_flat_ibl) {
                pref = irr;
            } else {
                const float rv_dot = 2.0f * NoV;
                const float rx = rv_dot * nx - vx;
                const float ry = rv_dot * ny - vy;
                const float rz = rv_dot * nz - vz;
                const float rwx = fx->iv00 * rx + fx->iv01 * ry + fx->iv02 * rz;
                const float rwy = fx->iv10 * rx + fx->iv11 * ry + fx->iv12 * rz;
                const float rwz = fx->iv20 * rx + fx->iv21 * ry + fx->iv22 * rz;
                pref = ibl->sample_prefiltered(rwx, rwy, rwz, roughness);
            }
            const float visibility = fx->screen_ao ? *fx->ao_row(x, y) : 1.0f;
            const float k_env = (const_mat ? c_k_env : (ao * ibl_int)) * visibility;
            lo_r += ((1.0f - fi_r) * om_m * alb_r * irr.r + pref.r * (f0_r * dfg_x + dfg_y) * mc_r) * k_env;
            lo_g += ((1.0f - fi_g) * om_m * alb_g * irr.g + pref.g * (f0_g * dfg_x + dfg_y) * mc_g) * k_env;
            lo_b += ((1.0f - fi_b) * om_m * alb_b * irr.b + pref.b * (f0_b * dfg_x + dfg_y) * mc_b) * k_env;
        }

        // Emissive HDR term
        if (em_str > 0.0f) {
            if (em_tex) {
                float er, eg, eb;
                em_tex->sample_linear_rgb(u, v, er, eg, eb);
                lo_r += er * em_str;
                lo_g += eg * em_str;
                lo_b += eb * em_str;
            } else {
                lo_r += em_r;
                lo_g += em_g;
                lo_b += em_b;
            }
        }

        // Linear-space Fog
        if (do_fog && z > fog_start) {
            const float ff = std::min((z - fog_start) * fog_inv_range, 1.0f);
            lo_r += (fog_r - lo_r) * ff;
            lo_g += (fog_g - lo_g) * ff;
            lo_b += (fog_b - lo_b) * ff;
        }

        // Exposure + ACES Filmic Linear Tone Mapping + Linear-to-sRGB Gamma + Bayer Dithering
        lo_r *= exposure;
        lo_g *= exposure;
        lo_b *= exposure;
        if (do_tm) {
            lo_r = PBRTables::aces_filmic_linear(lo_r);
            lo_g = PBRTables::aces_filmic_linear(lo_g);
            lo_b = PBRTables::aces_filmic_linear(lo_b);
        }
        float cr = PBRTables::linear_to_srgb_255(lo_r);
        float cg = PBRTables::linear_to_srgb_255(lo_g);
        float cb = PBRTables::linear_to_srgb_255(lo_b);
        if (do_dither) {
            const float d = bayer_row[x & 3];
            cr += d; cg += d; cb += d;
        }
        *c_ptr = raster_pack(cr, cg, cb);
    };

#if RENDER_ENGINE_HAS_AVX2
    const int span_w = max_x - min_x + 1;
    const int clip_x1 = scissor ? scissor->x_end : s.width;
    // Allow 4..7px spans/tails in AVX2 whenever the 8-pixel store stays inside row [clip_x0, clip_x1)
    const bool use_avx2 = (span_w >= 4 && edge_fits_i32 && (min_x + 7 < clip_x1));
    const bool albedo_avx2_fast = Matte || (albedo_tex && batch.albedo_avx2_fast);
    // Even without valid UVs, the scalar path samples bound textures at (0,0).
    // Store that fallback for active lanes instead of reading uninitialized arrays.
    const bool need_lod_arr = do_alpha || (albedo_tex && !albedo_avx2_fast) || (DoNormalMap && normal_tex && do_mip);
    const bool need_uv_arr = need_lod_arr || (DoNormalMap && normal_tex) || !const_mat ||
                             (em_str > 0.0f && em_tex);
    const int dw0_dx32 = (int)dw0_dx, dw1_dx32 = (int)dw1_dx, dw2_dx32 = (int)dw2_dx;
    static constexpr float MIP_DITHER2[4] = { 0.125f, 0.625f, 0.875f, 0.375f };
#endif

    for (int y = min_y; y <= max_y; ++y) {
        const size_t row_off = (size_t)(y - toy) * (size_t)stride + (size_t)(min_x - tox);
        float* z_ptr = s.z_buffer.data() + row_off;
        Color* c_ptr = s.buffer.data() + row_off;
        const float* bayer_row = raster_bayer4[y & 3];
        int x = min_x;
        bool entered = false;
        bool exited = false;

#if RENDER_ENGINE_HAS_AVX2
        if (use_avx2) {
            const __m256i v8_dw0_step = _mm256_set1_epi32(dw0_dx32 * 8);
            const __m256i v8_dw1_step = _mm256_set1_epi32(dw1_dx32 * 8);
            const __m256i v8_dw2_step = _mm256_set1_epi32(dw2_dx32 * 8);
            const __m256 v8_diz_step = _mm256_set1_ps(d_iz_dx * 8.0f);
            const __m256 v8_dpx_step = _mm256_set1_ps(d_px_dx * 8.0f);
            const __m256 v8_dpy_step = _mm256_set1_ps(d_py_dx * 8.0f);
            const __m256 v8_du_step = has_uv ? _mm256_set1_ps(d_u_dx * 8.0f) : _mm256_setzero_ps();
            const __m256 v8_dv_step = has_uv ? _mm256_set1_ps(d_v_dx * 8.0f) : _mm256_setzero_ps();
            const __m256 v8_lane_f = _mm256_set_ps(7.0f, 6.0f, 5.0f, 4.0f, 3.0f, 2.0f, 1.0f, 0.0f);
            const __m256i v8_lane_i = _mm256_set_epi32(7, 6, 5, 4, 3, 2, 1, 0);
            const __m256i v8_max_xp1 = _mm256_set1_epi32(max_x + 1);

            __m256i vw0 = _mm256_add_epi32(_mm256_set1_epi32((int)w0_row),
                                           _mm256_set_epi32(dw0_dx32 * 7, dw0_dx32 * 6, dw0_dx32 * 5, dw0_dx32 * 4, dw0_dx32 * 3, dw0_dx32 * 2, dw0_dx32, 0));
            __m256i vw1 = _mm256_add_epi32(_mm256_set1_epi32((int)w1_row),
                                           _mm256_set_epi32(dw1_dx32 * 7, dw1_dx32 * 6, dw1_dx32 * 5, dw1_dx32 * 4, dw1_dx32 * 3, dw1_dx32 * 2, dw1_dx32, 0));
            __m256i vw2 = _mm256_add_epi32(_mm256_set1_epi32((int)w2_row),
                                           _mm256_set_epi32(dw2_dx32 * 7, dw2_dx32 * 6, dw2_dx32 * 5, dw2_dx32 * 4, dw2_dx32 * 3, dw2_dx32 * 2, dw2_dx32, 0));
            __m256 v_iz = _mm256_add_ps(_mm256_set1_ps(iz_row), _mm256_mul_ps(_mm256_set1_ps(d_iz_dx), v8_lane_f));
            __m256 v_pxz = _mm256_add_ps(_mm256_set1_ps(px_row), _mm256_mul_ps(_mm256_set1_ps(d_px_dx), v8_lane_f));
            __m256 v_pyz = _mm256_add_ps(_mm256_set1_ps(py_row), _mm256_mul_ps(_mm256_set1_ps(d_py_dx), v8_lane_f));
            __m256 v_uz = has_uv ? _mm256_add_ps(_mm256_set1_ps(u_row), _mm256_mul_ps(_mm256_set1_ps(d_u_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_vz = has_uv ? _mm256_add_ps(_mm256_set1_ps(v_row), _mm256_mul_ps(_mm256_set1_ps(d_v_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_inx = DoSmooth ? _mm256_add_ps(_mm256_set1_ps(nx_row), _mm256_mul_ps(_mm256_set1_ps(d_nx_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_iny = DoSmooth ? _mm256_add_ps(_mm256_set1_ps(ny_row), _mm256_mul_ps(_mm256_set1_ps(d_ny_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_inz = DoSmooth ? _mm256_add_ps(_mm256_set1_ps(nz_row), _mm256_mul_ps(_mm256_set1_ps(d_nz_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_itx = DoNormalMap ? _mm256_add_ps(_mm256_set1_ps(tx_row), _mm256_mul_ps(_mm256_set1_ps(d_tx_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_ity = DoNormalMap ? _mm256_add_ps(_mm256_set1_ps(ty_row), _mm256_mul_ps(_mm256_set1_ps(d_ty_dx), v8_lane_f)) : _mm256_setzero_ps();
            __m256 v_itz = DoNormalMap ? _mm256_add_ps(_mm256_set1_ps(tz_row), _mm256_mul_ps(_mm256_set1_ps(d_tz_dx), v8_lane_f)) : _mm256_setzero_ps();

            const int dy_bit = (y & 1) << 1;

            for (; x + 3 <= max_x && x + 7 < clip_x1; x += 8, z_ptr += 8, c_ptr += 8) {
                const __m256i v_or = _mm256_or_si256(_mm256_or_si256(vw0, vw1), vw2);
                const __m256 v_outside = _mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_setzero_si256(), v_or));
                const __m256 v_xin = _mm256_castsi256_ps(_mm256_cmpgt_epi32(v8_max_xp1, _mm256_add_epi32(_mm256_set1_epi32(x), v8_lane_i)));
                const __m256 v_in_tri = _mm256_andnot_ps(v_outside, v_xin);
                if (_mm256_movemask_ps(v_in_tri) != 0) {
                    entered = true;
                    const __m256 v_zbuf = _mm256_loadu_ps(z_ptr);
                    const __m256 v_zpass = _mm256_and_ps(_mm256_cmp_ps(v_iz, _mm256_set1_ps(1e-8f), _CMP_GT_OQ),
                                                         _mm256_cmp_ps(v_iz, v_zbuf, _CMP_GT_OQ));
                    __m256 v_pass = _mm256_and_ps(v_in_tri, v_zpass);
                    int pass_bits = _mm256_movemask_ps(v_pass);
                    if (pass_bits != 0) {
                        const __m256 v8_zero = _mm256_setzero_ps();
                        const __m256 v8_one = _mm256_set1_ps(1.0f);
                        const __m256 v_z = avx2_rcp_nr(_mm256_max_ps(v_iz, _mm256_set1_ps(1e-8f)));

                        __m256 v_u = v8_zero, v_v = v8_zero, v_lod = _mm256_set1_ps(tri_mip_lod);
                        if (has_uv) {
                            const __m256 v_uraw = _mm256_mul_ps(v_uz, v_z);
                            const __m256 v_vraw = _mm256_mul_ps(v_vz, v_z);
                            if (tile_repeat) {
                                const __m256 v_lu = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(v_uraw, _mm256_floor_ps(v_uraw)), _mm256_set1_ps(0.001f)), _mm256_set1_ps(0.999f));
                                const __m256 v_lv = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(v_vraw, _mm256_floor_ps(v_vraw)), _mm256_set1_ps(0.001f)), _mm256_set1_ps(0.999f));
                                v_u = _mm256_add_ps(_mm256_set1_ps(tile_u_base), _mm256_mul_ps(v_lu, _mm256_set1_ps(tile_u_scale)));
                                v_v = _mm256_add_ps(_mm256_set1_ps(tile_v_base), _mm256_mul_ps(v_lv, _mm256_set1_ps(tile_v_scale)));
                            } else {
                                v_u = v_uraw;
                                v_v = v_vraw;
                            }
                            if (do_mip && !use_tri_lod) {
                                const __m256 v_zw = _mm256_mul_ps(v_z, _mm256_set1_ps(tex_w_f));
                                const __m256 v_zh = _mm256_mul_ps(v_z, _mm256_set1_ps(tex_h_f));
                                const __m256 v_dudx = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(d_u_dx), _mm256_mul_ps(v_uraw, _mm256_set1_ps(d_iz_dx))), v_zw);
                                const __m256 v_dvdx = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(d_v_dx), _mm256_mul_ps(v_vraw, _mm256_set1_ps(d_iz_dx))), v_zh);
                                const __m256 v_dudy = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(d_u_dy), _mm256_mul_ps(v_uraw, _mm256_set1_ps(d_iz_dy))), v_zw);
                                const __m256 v_dvdy = _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(d_v_dy), _mm256_mul_ps(v_vraw, _mm256_set1_ps(d_iz_dy))), v_zh);
                                const __m256 v_rx = _mm256_add_ps(_mm256_mul_ps(v_dudx, v_dudx), _mm256_mul_ps(v_dvdx, v_dvdx));
                                const __m256 v_ry = _mm256_add_ps(_mm256_mul_ps(v_dudy, v_dudy), _mm256_mul_ps(v_dvdy, v_dvdy));
                                const __m256 v_rho = _mm256_max_ps(v_rx, v_ry);
                                const __m256 v_gt1 = _mm256_cmp_ps(v_rho, v8_one, _CMP_GT_OQ);
                                v_lod = _mm256_and_ps(v_gt1, _mm256_mul_ps(_mm256_set1_ps(0.5f), avx2_fast_log2(_mm256_max_ps(v_rho, v8_one))));
                            }
                        }

                        alignas(32) float uu[8], vv[8], ll[8];
                        if (need_uv_arr) {
                            _mm256_store_ps(uu, v_u);
                            _mm256_store_ps(vv, v_v);
                            if (need_lod_arr) _mm256_store_ps(ll, v_lod);
                        }

                        if (do_alpha) {
                            alignas(32) int32_t am[8] = {};
                            int m = pass_bits;
                            int kept = 0;
                            while (m) {
                                const int lane = std::countr_zero((unsigned)m);
                                m &= m - 1;
                                if (albedo_tex->sample_alpha_lod(uu[lane], vv[lane], ll[lane]) >= alpha_cut) {
                                    kept |= (1 << lane);
                                    am[lane] = -1;
                                }
                            }
                            pass_bits = kept;
                            v_pass = _mm256_and_ps(v_pass, _mm256_castsi256_ps(_mm256_load_si256(reinterpret_cast<const __m256i*>(am))));
                        }

                        if (pass_bits != 0) {
                            _mm256_storeu_ps(z_ptr, _mm256_blendv_ps(v_zbuf, v_iz, v_pass));
                            s.commit_motion(z_ptr, (unsigned)pass_bits);

                            const __m256 v_px = _mm256_mul_ps(v_pxz, v_z);
                            const __m256 v_py = _mm256_mul_ps(v_pyz, v_z);
                            const __m256 v_pl2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_px, v_px), _mm256_mul_ps(v_py, v_py)),
                                                               _mm256_add_ps(_mm256_mul_ps(v_z, v_z), _mm256_set1_ps(1e-10f)));
                            const __m256 v_vil = avx2_rsqrt_nr(v_pl2);
                            const __m256 v_vx = _mm256_mul_ps(_mm256_sub_ps(v8_zero, v_px), v_vil);
                            const __m256 v_vy = _mm256_mul_ps(_mm256_sub_ps(v8_zero, v_py), v_vil);
                            const __m256 v_vz_v = _mm256_mul_ps(_mm256_sub_ps(v8_zero, v_z), v_vil);

                            __m256 v_nx = _mm256_set1_ps(flat_nx), v_ny = _mm256_set1_ps(flat_ny), v_nz = _mm256_set1_ps(flat_nz);
                            if constexpr (DoSmooth) {
                                const __m256 v_nl2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_inx, v_inx), _mm256_mul_ps(v_iny, v_iny)),
                                                                   _mm256_mul_ps(v_inz, v_inz));
                                const __m256 v_eps12 = _mm256_set1_ps(1e-12f);
                                const __m256 v_nvalid = _mm256_cmp_ps(v_nl2, v_eps12, _CMP_GT_OQ);
                                const __m256 v_nil = avx2_rsqrt_nr(_mm256_max_ps(v_nl2, v_eps12));
                                v_nx = _mm256_blendv_ps(v_nx, _mm256_mul_ps(v_inx, v_nil), v_nvalid);
                                v_ny = _mm256_blendv_ps(v_ny, _mm256_mul_ps(v_iny, v_nil), v_nvalid);
                                v_nz = _mm256_blendv_ps(v_nz, _mm256_mul_ps(v_inz, v_nil), v_nvalid);
                            }
                            if constexpr (DoNormalMap) {
                                if (normal_tex) {
                                    alignas(32) float mrx[8] = {}, mry[8] = {}, mrz[8] = {};
                                    int m = pass_bits;
                                    while (m) {
                                        const int lane = std::countr_zero((unsigned)m);
                                        m &= m - 1;
                                        normal_tex->sample_rgb01_lod(uu[lane], vv[lane], ll[lane], mrx[lane], mry[lane], mrz[lane]);
                                    }
                                    const __m256 v_two = _mm256_set1_ps(2.0f);
                                    const __m256 v_ns = _mm256_set1_ps(norm_scale);
                                    const __m256 v_th = _mm256_set1_ps(t_handed);
                                    const __m256 v_eps12 = _mm256_set1_ps(1e-12f);
                                    const __m256 v_mapx = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(_mm256_load_ps(mrx), v_two), v8_one), v_ns);
                                    const __m256 v_mapy = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(_mm256_load_ps(mry), v_two), v8_one), v_ns);
                                    const __m256 v_mapz = _mm256_sub_ps(_mm256_mul_ps(_mm256_load_ps(mrz), v_two), v8_one);
                                    const __m256 v_ndt = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_nx, v_itx), _mm256_mul_ps(v_ny, v_ity)),
                                                                       _mm256_mul_ps(v_nz, v_itz));
                                    __m256 v_tx = _mm256_sub_ps(v_itx, _mm256_mul_ps(v_nx, v_ndt));
                                    __m256 v_ty = _mm256_sub_ps(v_ity, _mm256_mul_ps(v_ny, v_ndt));
                                    __m256 v_tz = _mm256_sub_ps(v_itz, _mm256_mul_ps(v_nz, v_ndt));
                                    const __m256 v_tl2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_tx, v_tx), _mm256_mul_ps(v_ty, v_ty)),
                                                                       _mm256_mul_ps(v_tz, v_tz));
                                    const __m256 v_tvalid = _mm256_cmp_ps(v_tl2, v_eps12, _CMP_GT_OQ);
                                    const __m256 v_til = avx2_rsqrt_nr(_mm256_max_ps(v_tl2, v_eps12));
                                    v_tx = _mm256_mul_ps(v_tx, v_til);
                                    v_ty = _mm256_mul_ps(v_ty, v_til);
                                    v_tz = _mm256_mul_ps(v_tz, v_til);
                                    const __m256 v_bx = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(v_ny, v_tz), _mm256_mul_ps(v_nz, v_ty)), v_th);
                                    const __m256 v_by = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(v_nz, v_tx), _mm256_mul_ps(v_nx, v_tz)), v_th);
                                    const __m256 v_bz = _mm256_mul_ps(_mm256_sub_ps(_mm256_mul_ps(v_nx, v_ty), _mm256_mul_ps(v_ny, v_tx)), v_th);
                                    const __m256 v_pnx = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_tx, v_mapx), _mm256_mul_ps(v_bx, v_mapy)), _mm256_mul_ps(v_nx, v_mapz));
                                    const __m256 v_pny = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_ty, v_mapx), _mm256_mul_ps(v_by, v_mapy)), _mm256_mul_ps(v_ny, v_mapz));
                                    const __m256 v_pnz = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_tz, v_mapx), _mm256_mul_ps(v_bz, v_mapy)), _mm256_mul_ps(v_nz, v_mapz));
                                    const __m256 v_pnl = avx2_rsqrt_nr(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_pnx, v_pnx), _mm256_mul_ps(v_pny, v_pny)),
                                                                                     _mm256_add_ps(_mm256_mul_ps(v_pnz, v_pnz), v_eps12)));
                                    v_nx = _mm256_blendv_ps(v_nx, _mm256_mul_ps(v_pnx, v_pnl), v_tvalid);
                                    v_ny = _mm256_blendv_ps(v_ny, _mm256_mul_ps(v_pny, v_pnl), v_tvalid);
                                    v_nz = _mm256_blendv_ps(v_nz, _mm256_mul_ps(v_pnz, v_pnl), v_tvalid);
                                }
                            }

                            // 8-wide Albedo sampling (pure AVX2 gather when lin_flat is ready, zero stack stalls!)
                            __m256 v_albr = _mm256_set1_ps(base_r);
                            __m256 v_albg = _mm256_set1_ps(base_g);
                            __m256 v_albb = _mm256_set1_ps(base_b);
                            if (albedo_tex) {
                                if (albedo_avx2_fast) {
                                    __m256 v_tu = v_u, v_tv = v_v;
                                    if (!tile_repeat) {
                                        if (albedo_tex->repeat) {
                                            v_tu = _mm256_sub_ps(v_tu, _mm256_floor_ps(v_tu));
                                            v_tv = _mm256_sub_ps(v_tv, _mm256_floor_ps(v_tv));
                                        } else {
                                            v_tu = _mm256_min_ps(_mm256_max_ps(v_tu, v8_zero), v8_one);
                                            v_tv = _mm256_min_ps(_mm256_max_ps(v_tv, v8_zero), v8_one);
                                        }
                                    }
                                    const bool use_mips = (do_mip && albedo_tex->lin_mip_count > 1);
                                    const int max_l = use_mips ? (albedo_tex->lin_mip_count - 1) : 0;
                                    const __m256 v_clamped_lod = use_mips ? _mm256_min_ps(_mm256_max_ps(v_lod, v8_zero), _mm256_set1_ps((float)max_l)) : v8_zero;
                                    const __m256i v_l0 = use_mips ? _mm256_cvttps_epi32(v_clamped_lod) : _mm256_setzero_si256();
                                    const __m256 v_frac = use_mips ? _mm256_sub_ps(v_clamped_lod, _mm256_cvtepi32_ps(v_l0)) : v8_zero;
                                    const __m256i v_l1 = use_mips ? _mm256_min_epi32(_mm256_add_epi32(v_l0, _mm256_set1_epi32(1)), _mm256_set1_epi32(max_l)) : _mm256_setzero_si256();
                                    const int32_t* flat = reinterpret_cast<const int32_t*>(albedo_tex->lin_flat.data());
                                    const __m256i v_one_i = _mm256_set1_epi32(1);
                                    const __m256i v_zero_i = _mm256_setzero_si256();
                                    const __m256i m11 = _mm256_set1_epi32(0x7FF);
                                    const __m256 v_half = _mm256_set1_ps(0.5f);
                                    auto sample_avx2_lvl = [&](__m256i v_lvl, bool allow_sharp, __m256& out_r, __m256& out_g, __m256& out_b) {
                                        const __m256i v_w = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_w, v_lvl, 4) : _mm256_set1_epi32(albedo_tex->width);
                                        const __m256i v_h = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_h, v_lvl, 4) : _mm256_set1_epi32(albedo_tex->height);
                                        const __m256i v_off = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_off, v_lvl, 4) : _mm256_setzero_si256();
                                        const __m256 v_uf = _mm256_mul_ps(v_tu, _mm256_cvtepi32_ps(v_w));
                                        const __m256 v_vf = _mm256_mul_ps(v_tv, _mm256_cvtepi32_ps(v_h));
                                        const __m256 v_fx = _mm256_sub_ps(v_uf, v_half);
                                        const __m256 v_fy = _mm256_sub_ps(v_vf, v_half);
                                        const __m256 v_flx = _mm256_floor_ps(v_fx);
                                        const __m256 v_fly = _mm256_floor_ps(v_fy);
                                        __m256i v_x0 = _mm256_cvttps_epi32(v_flx);
                                        __m256i v_y0 = _mm256_cvttps_epi32(v_fly);
                                        __m256 v_tx = _mm256_sub_ps(v_fx, v_flx);
                                        __m256 v_ty = _mm256_sub_ps(v_fy, v_fly);
                                        if (allow_sharp && albedo_tex->mag_nearest && use_mips) {
                                            const __m256 v_is_l0 = _mm256_castsi256_ps(_mm256_cmpeq_epi32(v_lvl, v_zero_i));
                                            const __m256 v_sh0 = _mm256_sub_ps(_mm256_set1_ps(4.0f),
                                                                               _mm256_mul_ps(_mm256_set1_ps(3.0f), _mm256_min_ps(v_clamped_lod, v8_one)));
                                            const __m256 v_sh = _mm256_blendv_ps(v8_one, v_sh0, v_is_l0);
                                            v_tx = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_sub_ps(v_tx, v_half), v_sh), v_half), v8_zero), v8_one);
                                            v_ty = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_sub_ps(v_ty, v_half), v_sh), v_half), v8_zero), v8_one);
                                        }
                                        const __m256i v_wm1 = _mm256_sub_epi32(v_w, v_one_i);
                                        const __m256i v_hm1 = _mm256_sub_epi32(v_h, v_one_i);
                                        __m256i v_x1 = _mm256_add_epi32(v_x0, v_one_i);
                                        __m256i v_y1 = _mm256_add_epi32(v_y0, v_one_i);
                                        if (albedo_tex->atlas_tile_w > 0 && albedo_tex->atlas_tile_h > 0) {
                                            const __m256i v_pxc = _mm256_min_epi32(_mm256_max_epi32(_mm256_cvttps_epi32(v_uf), v_zero_i), v_wm1);
                                            const __m256i v_pyc = _mm256_min_epi32(_mm256_max_epi32(_mm256_cvttps_epi32(v_vf), v_zero_i), v_hm1);
                                            const __m256i v_tw_mask = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_tw_mask, v_lvl, 4) : _mm256_set1_epi32(albedo_tex->mip_tw_mask[0]);
                                            const __m256i v_tw_m1 = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_tw_m1, v_lvl, 4) : _mm256_set1_epi32(albedo_tex->mip_tw_m1[0]);
                                            const __m256i v_th_mask = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_th_mask, v_lvl, 4) : _mm256_set1_epi32(albedo_tex->mip_th_mask[0]);
                                            const __m256i v_th_m1 = use_mips ? _mm256_i32gather_epi32(albedo_tex->mip_th_m1, v_lvl, 4) : _mm256_set1_epi32(albedo_tex->mip_th_m1[0]);
                                            const __m256i v_tmin_x = _mm256_and_si256(v_pxc, v_tw_mask);
                                            const __m256i v_tmax_x = _mm256_min_epi32(_mm256_add_epi32(v_tmin_x, v_tw_m1), v_wm1);
                                            const __m256i v_tmin_y = _mm256_and_si256(v_pyc, v_th_mask);
                                            const __m256i v_tmax_y = _mm256_min_epi32(_mm256_add_epi32(v_tmin_y, v_th_m1), v_hm1);
                                            v_x0 = _mm256_min_epi32(_mm256_max_epi32(v_x0, v_tmin_x), v_tmax_x);
                                            v_x1 = _mm256_min_epi32(_mm256_max_epi32(v_x1, v_tmin_x), v_tmax_x);
                                            v_y0 = _mm256_min_epi32(_mm256_max_epi32(v_y0, v_tmin_y), v_tmax_y);
                                            v_y1 = _mm256_min_epi32(_mm256_max_epi32(v_y1, v_tmin_y), v_tmax_y);
                                        } else if (albedo_tex->repeat) {
                                            v_x0 = _mm256_and_si256(v_x0, v_wm1);
                                            v_x1 = _mm256_and_si256(v_x1, v_wm1);
                                            v_y0 = _mm256_and_si256(v_y0, v_hm1);
                                            v_y1 = _mm256_and_si256(v_y1, v_hm1);
                                        } else {
                                            v_x0 = _mm256_min_epi32(_mm256_max_epi32(v_x0, v_zero_i), v_wm1);
                                            v_x1 = _mm256_min_epi32(_mm256_max_epi32(v_x1, v_zero_i), v_wm1);
                                            v_y0 = _mm256_min_epi32(_mm256_max_epi32(v_y0, v_zero_i), v_hm1);
                                            v_y1 = _mm256_min_epi32(_mm256_max_epi32(v_y1, v_zero_i), v_hm1);
                                        }
                                        const __m256i v_r0 = _mm256_add_epi32(v_off, _mm256_mullo_epi32(v_y0, v_w));
                                        const __m256i v_r1 = _mm256_add_epi32(v_off, _mm256_mullo_epi32(v_y1, v_w));
                                        const __m256i p00 = _mm256_i32gather_epi32(flat, _mm256_add_epi32(v_r0, v_x0), 4);
                                        const __m256i p10 = _mm256_i32gather_epi32(flat, _mm256_add_epi32(v_r0, v_x1), 4);
                                        const __m256i p01 = _mm256_i32gather_epi32(flat, _mm256_add_epi32(v_r1, v_x0), 4);
                                        const __m256i p11 = _mm256_i32gather_epi32(flat, _mm256_add_epi32(v_r1, v_x1), 4);
                                        const __m256 v_otx = _mm256_sub_ps(v8_one, v_tx);
                                        const __m256 v_oty = _mm256_sub_ps(v8_one, v_ty);
                                        const __m256 w00 = _mm256_mul_ps(v_otx, v_oty);
                                        const __m256 w10 = _mm256_mul_ps(v_tx, v_oty);
                                        const __m256 w01 = _mm256_mul_ps(v_otx, v_ty);
                                        const __m256 w11 = _mm256_mul_ps(v_tx, v_ty);
                                        auto bilerp_q = [&](__m256i c00, __m256i c10, __m256i c01, __m256i c11, __m256 sc) {
                                            __m256 s = _mm256_mul_ps(w00, _mm256_cvtepi32_ps(c00));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(w10, _mm256_cvtepi32_ps(c10)));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(w01, _mm256_cvtepi32_ps(c01)));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(w11, _mm256_cvtepi32_ps(c11)));
                                            return _mm256_mul_ps(s, sc);
                                        };
                                        out_r = bilerp_q(_mm256_and_si256(p00, m11), _mm256_and_si256(p10, m11),
                                                         _mm256_and_si256(p01, m11), _mm256_and_si256(p11, m11),
                                                         _mm256_set1_ps(base_r * (1.0f / 2047.0f)));
                                        out_g = bilerp_q(_mm256_and_si256(_mm256_srli_epi32(p00, 11), m11),
                                                         _mm256_and_si256(_mm256_srli_epi32(p10, 11), m11),
                                                         _mm256_and_si256(_mm256_srli_epi32(p01, 11), m11),
                                                         _mm256_and_si256(_mm256_srli_epi32(p11, 11), m11),
                                                         _mm256_set1_ps(base_g * (1.0f / 2047.0f)));
                                        out_b = bilerp_q(_mm256_srli_epi32(p00, 22), _mm256_srli_epi32(p10, 22),
                                                         _mm256_srli_epi32(p01, 22), _mm256_srli_epi32(p11, 22),
                                                         _mm256_set1_ps(base_b * (1.0f / 1023.0f)));
                                    };
                                    sample_avx2_lvl(v_l0, true, v_albr, v_albg, v_albb);
                                    if (use_mips && _mm256_movemask_ps(_mm256_cmp_ps(v_frac, _mm256_set1_ps(0.01f), _CMP_GT_OQ))) {
                                        __m256 r1, g1, b1;
                                        sample_avx2_lvl(v_l1, false, r1, g1, b1);
                                        v_albr = _mm256_add_ps(v_albr, _mm256_mul_ps(_mm256_sub_ps(r1, v_albr), v_frac));
                                        v_albg = _mm256_add_ps(v_albg, _mm256_mul_ps(_mm256_sub_ps(g1, v_albg), v_frac));
                                        v_albb = _mm256_add_ps(v_albb, _mm256_mul_ps(_mm256_sub_ps(b1, v_albb), v_frac));
                                    }
                                } else {
                                    alignas(32) float tr[8] = {}, tg[8] = {}, tb[8] = {};
                                    int m = pass_bits;
                                    while (m) {
                                        const int lane = std::countr_zero((unsigned)m);
                                        m &= m - 1;
                                        albedo_tex->sample_linear_rgb_lod_dither_fast(uu[lane], vv[lane], ll[lane], x + lane, y, tr[lane], tg[lane], tb[lane]);
                                    }
                                    v_albr = _mm256_mul_ps(v_albr, _mm256_load_ps(tr));
                                    v_albg = _mm256_mul_ps(v_albg, _mm256_load_ps(tg));
                                    v_albb = _mm256_mul_ps(v_albb, _mm256_load_ps(tb));
                                }
                            }

                            __m256 v_metal = _mm256_set1_ps(c_metal), v_rough = _mm256_set1_ps(c_rough);
                            __m256 v_alpha = _mm256_set1_ps(c_alpha), v_alpha2 = _mm256_set1_ps(c_alpha2);
                            __m256 v_oma_vis = _mm256_set1_ps(c_oma_vis), v_om_m = _mm256_set1_ps(c_om_m);
                            __m256 v_k_env = _mm256_set1_ps(c_k_env), v_one_m_r = _mm256_set1_ps(c_one_m_r);
                            if (!const_mat) {
                                alignas(32) float ma[8], ra[8], aoa[8];
                                for (int k = 0; k < 8; ++k) { ma[k] = c_metal; ra[k] = c_rough; aoa[k] = mat_ao; }
                                int m = pass_bits;
                                while (m) {
                                    const int lane = std::countr_zero((unsigned)m);
                                    m &= m - 1;
                                    float ml = mat_metal, rl = mat_rough, aol = mat_ao;
                                    if (mr_tex) {
                                        float mr_r, mr_g, mr_b;
                                        mr_tex->sample_rgb01(uu[lane], vv[lane], mr_r, mr_g, mr_b);
                                        rl *= mr_g;
                                        ml *= mr_b;
                                        if (!ao_tex) aol *= mr_r;
                                    }
                                    if (ao_tex) {
                                        float ar, ag, ab;
                                        ao_tex->sample_rgb01(uu[lane], vv[lane], ar, ag, ab);
                                        aol *= ar;
                                    }
                                    ma[lane] = std::clamp(ml, 0.0f, 1.0f);
                                    ra[lane] = std::clamp(rl, 0.045f, 1.0f);
                                    aoa[lane] = aol;
                                }
                                v_metal = _mm256_load_ps(ma);
                                v_rough = _mm256_load_ps(ra);
                                v_alpha = _mm256_mul_ps(v_rough, v_rough);
                                v_alpha2 = _mm256_mul_ps(v_alpha, v_alpha);
                                v_oma_vis = _mm256_sub_ps(v8_one, v_alpha);
                                v_om_m = _mm256_sub_ps(v8_one, v_metal);
                                v_k_env = _mm256_mul_ps(_mm256_load_ps(aoa), _mm256_set1_ps(ibl_int));
                                v_one_m_r = _mm256_sub_ps(v8_one, v_rough);
                            }

                            const __m256 v_f0d = _mm256_set1_ps(f0_dielectric);
                            const __m256 v_f0r = Matte ? v_f0d : _mm256_add_ps(v_f0d, _mm256_mul_ps(_mm256_sub_ps(v_albr, v_f0d), v_metal));
                            const __m256 v_f0g = Matte ? v_f0d : _mm256_add_ps(v_f0d, _mm256_mul_ps(_mm256_sub_ps(v_albg, v_f0d), v_metal));
                            const __m256 v_f0b = Matte ? v_f0d : _mm256_add_ps(v_f0d, _mm256_mul_ps(_mm256_sub_ps(v_albb, v_f0d), v_metal));

                            const __m256 v_eps4 = _mm256_set1_ps(1e-4f);
                            const __m256 v_nov = _mm256_max_ps(
                                _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_nx, v_vx), _mm256_mul_ps(v_ny, v_vy)),
                                              _mm256_mul_ps(v_nz, v_vz_v)),
                                v_eps4);
                            const __m256 v_nov_term = _mm256_add_ps(_mm256_mul_ps(v_nov, v_oma_vis), v_alpha);

                            // 8-wide DFG LUT lookup (4 packed uint32 gathers -> zero stack stalls!)
                            const __m256 v_dfg_sc = _mm256_set1_ps((float)(EnvironmentIBL::DFG_SIZE - 1));
                            const __m256 v_dfg_mx = _mm256_set1_ps((float)(EnvironmentIBL::DFG_SIZE - 1) - 1e-4f);
                            const __m256 v_duf = _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(v_nov, v_dfg_sc), v8_zero), v_dfg_mx);
                            const __m256i v_dx0 = _mm256_cvttps_epi32(v_duf);
                            const __m256 v_dtx = _mm256_sub_ps(v_duf, _mm256_cvtepi32_ps(v_dx0));
                            const __m256 v_dotx = _mm256_sub_ps(v8_one, v_dtx);
                            __m256i d00, d10, d01, d11;
                            __m256 v_dty, v_doty;
                            if (const_mat) {
                                d00 = _mm256_i32gather_epi32(dfg_r0_u32, v_dx0, 4);
                                d10 = _mm256_i32gather_epi32(dfg_r0_u32 + 1, v_dx0, 4);
                                d01 = _mm256_i32gather_epi32(dfg_r1_u32, v_dx0, 4);
                                d11 = _mm256_i32gather_epi32(dfg_r1_u32 + 1, v_dx0, 4);
                                v_dty = _mm256_set1_ps(dfg_ty);
                                v_doty = _mm256_set1_ps(dfg_oty);
                            } else {
                                const __m256 v_dvf = _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(v_rough, v_dfg_sc), v8_zero), v_dfg_mx);
                                const __m256i v_dy0 = _mm256_cvttps_epi32(v_dvf);
                                v_dty = _mm256_sub_ps(v_dvf, _mm256_cvtepi32_ps(v_dy0));
                                v_doty = _mm256_sub_ps(v8_one, v_dty);
                                const int32_t* dl = reinterpret_cast<const int32_t*>(EnvironmentIBL::dfg_lut().data_u32);
                                const __m256i v_di0 = _mm256_add_epi32(_mm256_slli_epi32(v_dy0, 6), v_dx0);
                                d00 = _mm256_i32gather_epi32(dl, v_di0, 4);
                                d10 = _mm256_i32gather_epi32(dl + 1, v_di0, 4);
                                d01 = _mm256_i32gather_epi32(dl + EnvironmentIBL::DFG_SIZE, v_di0, 4);
                                d11 = _mm256_i32gather_epi32(dl + EnvironmentIBL::DFG_SIZE + 1, v_di0, 4);
                            }
                            const __m256 dw00 = _mm256_mul_ps(v_dotx, v_doty);
                            const __m256 dw10 = _mm256_mul_ps(v_dtx, v_doty);
                            const __m256 dw01 = _mm256_mul_ps(v_dotx, v_dty);
                            const __m256 dw11 = _mm256_mul_ps(v_dtx, v_dty);
                            const __m256i m16 = _mm256_set1_epi32(0xFFFF);
                            const __m256 v_qinv = _mm256_set1_ps(1.0f / 32768.0f);
                            const __m256 v_dfgx = _mm256_mul_ps(
                                _mm256_add_ps(
                                    _mm256_add_ps(_mm256_mul_ps(dw00, _mm256_cvtepi32_ps(_mm256_and_si256(d00, m16))),
                                                  _mm256_mul_ps(dw10, _mm256_cvtepi32_ps(_mm256_and_si256(d10, m16)))),
                                    _mm256_add_ps(_mm256_mul_ps(dw01, _mm256_cvtepi32_ps(_mm256_and_si256(d01, m16))),
                                                  _mm256_mul_ps(dw11, _mm256_cvtepi32_ps(_mm256_and_si256(d11, m16))))),
                                v_qinv);
                            const __m256 v_dfgy = _mm256_mul_ps(
                                _mm256_add_ps(
                                    _mm256_add_ps(_mm256_mul_ps(dw00, _mm256_cvtepi32_ps(_mm256_srli_epi32(d00, 16))),
                                                  _mm256_mul_ps(dw10, _mm256_cvtepi32_ps(_mm256_srli_epi32(d10, 16)))),
                                    _mm256_add_ps(_mm256_mul_ps(dw01, _mm256_cvtepi32_ps(_mm256_srli_epi32(d01, 16))),
                                                  _mm256_mul_ps(dw11, _mm256_cvtepi32_ps(_mm256_srli_epi32(d11, 16))))),
                                v_qinv);
                            const __m256 v_einv = _mm256_sub_ps(avx2_rcp_nr(_mm256_max_ps(_mm256_add_ps(v_dfgx, v_dfgy), v_eps4)), v8_one);
                            const __m256 v_mcr = _mm256_add_ps(v8_one, _mm256_mul_ps(v_f0r, v_einv));
                            const __m256 v_mcg = _mm256_add_ps(v8_one, _mm256_mul_ps(v_f0g, v_einv));
                            const __m256 v_mcb = _mm256_add_ps(v8_one, _mm256_mul_ps(v_f0b, v_einv));

                            // Direct Analytical Lights (8-wide Cook-Torrance GGX)
                            __m256 v_lor = v8_zero, v_log = v8_zero, v_lob = v8_zero;
                            const __m256 v_dscale = _mm256_mul_ps(v_om_m, _mm256_set1_ps(INV_PI));
                            const __m256 v_half_a2_inv_pi = _mm256_mul_ps(v_alpha2, _mm256_set1_ps(HALF_INV_PI));
                            const __m256 v_a2_m1 = _mm256_sub_ps(v_alpha2, v8_one);
                            for (int li = 0; li < light_count; ++li) {
                                const auto& L = lp[li];
                                const __m256 v_ldx = _mm256_sub_ps(_mm256_set1_ps(L.pos.x), v_px);
                                const __m256 v_ldy = _mm256_sub_ps(_mm256_set1_ps(L.pos.y), v_py);
                                const __m256 v_ldz = _mm256_sub_ps(_mm256_set1_ps(L.pos.z), v_z);
                                const __m256 v_dist2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_ldx, v_ldx), _mm256_mul_ps(v_ldy, v_ldy)),
                                                                     _mm256_mul_ps(v_ldz, v_ldz));
                                const __m256 v_invd = avx2_rsqrt_nr(_mm256_add_ps(v_dist2, _mm256_set1_ps(1e-8f)));
                                const __m256 v_lx = _mm256_mul_ps(v_ldx, v_invd);
                                const __m256 v_ly = _mm256_mul_ps(v_ldy, v_invd);
                                const __m256 v_lz = _mm256_mul_ps(v_ldz, v_invd);
                                const __m256 v_nol = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_nx, v_lx), _mm256_mul_ps(v_ny, v_ly)),
                                                                   _mm256_mul_ps(v_nz, v_lz));
                                const __m256 v_lit = _mm256_cmp_ps(v_nol, v8_zero, _CMP_GT_OQ);
                                const unsigned lit = (unsigned)_mm256_movemask_ps(_mm256_and_ps(v_lit, v_pass));
                                if (!lit) continue;
                                __m256 v_lvis = v8_one;
                                if constexpr (DoShadow) {
                                    if (const auto* view = fx->shadow_for(li)) {
                                        v_lvis = raster_shadow_lanes(*view, lit, v_px, v_py, v_z, v_nx, v_ny, v_nz);
                                        if (!_mm256_movemask_ps(_mm256_cmp_ps(v_lvis, v8_zero, _CMP_GT_OQ))) continue;
                                    }
                                }

                                const __m256 v_hxu = _mm256_add_ps(v_vx, v_lx);
                                const __m256 v_hyu = _mm256_add_ps(v_vy, v_ly);
                                const __m256 v_hzu = _mm256_add_ps(v_vz_v, v_lz);
                                const __m256 v_hil = avx2_rsqrt_nr(_mm256_add_ps(
                                    _mm256_add_ps(_mm256_mul_ps(v_hxu, v_hxu), _mm256_mul_ps(v_hyu, v_hyu)),
                                    _mm256_add_ps(_mm256_mul_ps(v_hzu, v_hzu), _mm256_set1_ps(1e-10f))));
                                const __m256 v_hx = _mm256_mul_ps(v_hxu, v_hil);
                                const __m256 v_hy = _mm256_mul_ps(v_hyu, v_hil);
                                const __m256 v_hz = _mm256_mul_ps(v_hzu, v_hil);

                                const __m256 v_noh = _mm256_max_ps(
                                    _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_nx, v_hx), _mm256_mul_ps(v_ny, v_hy)),
                                                  _mm256_mul_ps(v_nz, v_hz)),
                                    v8_zero);
                                const __m256 v_voh = _mm256_max_ps(
                                    _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v_vx, v_hx), _mm256_mul_ps(v_vy, v_hy)),
                                                  _mm256_mul_ps(v_vz_v, v_hz)),
                                    v8_zero);

                                const __m256 v_denom = _mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(v_noh, v_noh), v_a2_m1), v8_one);
                                const __m256 v_d2 = _mm256_max_ps(_mm256_mul_ps(v_denom, v_denom), _mm256_set1_ps(1e-7f));
                                const __m256 v_nol_pos = _mm256_max_ps(v_nol, v8_zero);
                                const __m256 v_nol_term = _mm256_add_ps(_mm256_mul_ps(v_nol_pos, v_oma_vis), v_alpha);
                                const __m256 v_vis_den = _mm256_max_ps(
                                    _mm256_add_ps(_mm256_mul_ps(v_nol_pos, v_nov_term), _mm256_mul_ps(v_nov, v_nol_term)),
                                    _mm256_set1_ps(1e-5f));
                                const __m256 v_dv = _mm256_mul_ps(v_half_a2_inv_pi, avx2_rcp_nr(_mm256_mul_ps(v_d2, v_vis_den)));

                                const __m256 v_omv = _mm256_sub_ps(v8_one, v_voh);
                                const __m256 v_omv2 = _mm256_mul_ps(v_omv, v_omv);
                                const __m256 v_fc = _mm256_mul_ps(_mm256_mul_ps(v_omv2, v_omv2), v_omv);
                                const __m256 v_Fr = _mm256_add_ps(v_f0r, _mm256_mul_ps(_mm256_sub_ps(v8_one, v_f0r), v_fc));
                                const __m256 v_Fg = _mm256_add_ps(v_f0g, _mm256_mul_ps(_mm256_sub_ps(v8_one, v_f0g), v_fc));
                                const __m256 v_Fb = _mm256_add_ps(v_f0b, _mm256_mul_ps(_mm256_sub_ps(v8_one, v_f0b), v_fc));

                                const __m256 v_br = _mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(v8_one, v_Fr), v_dscale), v_albr),
                                                                  _mm256_mul_ps(_mm256_mul_ps(v_dv, v_Fr), v_mcr));
                                const __m256 v_bg = _mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(v8_one, v_Fg), v_dscale), v_albg),
                                                                  _mm256_mul_ps(_mm256_mul_ps(v_dv, v_Fg), v_mcg));
                                const __m256 v_bb = _mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(v8_one, v_Fb), v_dscale), v_albb),
                                                                  _mm256_mul_ps(_mm256_mul_ps(v_dv, v_Fb), v_mcb));

                                const __m256 v_rad = _mm256_and_ps(
                                    v_lit,
                                    _mm256_mul_ps(_mm256_mul_ps(v_nol_pos, v_lvis), avx2_rcp_nr(_mm256_add_ps(v_dist2, v8_one))));
                                v_lor = _mm256_add_ps(v_lor, _mm256_mul_ps(_mm256_mul_ps(v_br, _mm256_set1_ps(L.dr)), v_rad));
                                v_log = _mm256_add_ps(v_log, _mm256_mul_ps(_mm256_mul_ps(v_bg, _mm256_set1_ps(L.dg)), v_rad));
                                v_lob = _mm256_add_ps(v_lob, _mm256_mul_ps(_mm256_mul_ps(v_bb, _mm256_set1_ps(L.db)), v_rad));
                            }

                            // Split-Sum IBL (8-wide SH L2 diffuse + specular prefilter)
                            if (ibl) {
                                __m256 v_irrr = _mm256_set1_ps(flat_irr.r);
                                __m256 v_irrg = _mm256_set1_ps(flat_irr.g);
                                __m256 v_irrb = _mm256_set1_ps(flat_irr.b);
                                if constexpr (DoSmooth || DoNormalMap) {
                                    const __m256 v_nwx = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(fx->iv00), v_nx), _mm256_mul_ps(_mm256_set1_ps(fx->iv01), v_ny)),
                                                                       _mm256_mul_ps(_mm256_set1_ps(fx->iv02), v_nz));
                                    const __m256 v_nwy = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(fx->iv10), v_nx), _mm256_mul_ps(_mm256_set1_ps(fx->iv11), v_ny)),
                                                                       _mm256_mul_ps(_mm256_set1_ps(fx->iv12), v_nz));
                                    const __m256 v_nwz = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(fx->iv20), v_nx), _mm256_mul_ps(_mm256_set1_ps(fx->iv21), v_ny)),
                                                                       _mm256_mul_ps(_mm256_set1_ps(fx->iv22), v_nz));
                                    if (ibl->has_sh) {
                                        const auto& sh = ibl->sh_irr;
                                        const __m256 v_xy = _mm256_mul_ps(v_nwx, v_nwy);
                                        const __m256 v_yz = _mm256_mul_ps(v_nwy, v_nwz);
                                        const __m256 v_xz = _mm256_mul_ps(v_nwx, v_nwz);
                                        const __m256 v_z2 = _mm256_sub_ps(_mm256_mul_ps(_mm256_set1_ps(3.0f), _mm256_mul_ps(v_nwz, v_nwz)), v8_one);
                                        const __m256 v_x2y2 = _mm256_sub_ps(_mm256_mul_ps(v_nwx, v_nwx), _mm256_mul_ps(v_nwy, v_nwy));
                                        auto eval_sh_ch = [&](auto sel) -> __m256 {
                                            __m256 s = _mm256_set1_ps(sel(sh[0]));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[1])), v_nwy));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[2])), v_nwz));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[3])), v_nwx));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[4])), v_xy));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[5])), v_yz));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[6])), v_z2));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[7])), v_xz));
                                            s = _mm256_add_ps(s, _mm256_mul_ps(_mm256_set1_ps(sel(sh[8])), v_x2y2));
                                            return _mm256_max_ps(s, v8_zero);
                                        };
                                        v_irrr = eval_sh_ch([](const EnvironmentIBL::RGBf& c) { return c.r; });
                                        v_irrg = eval_sh_ch([](const EnvironmentIBL::RGBf& c) { return c.g; });
                                        v_irrb = eval_sh_ch([](const EnvironmentIBL::RGBf& c) { return c.b; });
                                    } else {
                                        alignas(32) float nwx_a[8], nwy_a[8], nwz_a[8];
                                        alignas(32) float ir_a[8] = {}, ig_a[8] = {}, ib_a[8] = {};
                                        _mm256_store_ps(nwx_a, v_nwx);
                                        _mm256_store_ps(nwy_a, v_nwy);
                                        _mm256_store_ps(nwz_a, v_nwz);
                                        int m = pass_bits;
                                        while (m) {
                                            const int lane = std::countr_zero((unsigned)m);
                                            m &= m - 1;
                                            const auto c = ibl->sample_irradiance(nwx_a[lane], nwy_a[lane], nwz_a[lane]);
                                            ir_a[lane] = c.r; ig_a[lane] = c.g; ib_a[lane] = c.b;
                                        }
                                        v_irrr = _mm256_load_ps(ir_a);
                                        v_irrg = _mm256_load_ps(ig_a);
                                        v_irrb = _mm256_load_ps(ib_a);
                                    }
                                }

                                const __m256 v_omv = _mm256_sub_ps(v8_one, v_nov);
                                const __m256 v_omv2 = _mm256_mul_ps(v_omv, v_omv);
                                const __m256 v_fc = _mm256_mul_ps(_mm256_mul_ps(v_omv2, v_omv2), v_omv);
                                const __m256 v_fir = _mm256_add_ps(v_f0r, _mm256_mul_ps(_mm256_sub_ps(_mm256_max_ps(v_one_m_r, v_f0r), v_f0r), v_fc));
                                const __m256 v_fig = _mm256_add_ps(v_f0g, _mm256_mul_ps(_mm256_sub_ps(_mm256_max_ps(v_one_m_r, v_f0g), v_f0g), v_fc));
                                const __m256 v_fib = _mm256_add_ps(v_f0b, _mm256_mul_ps(_mm256_sub_ps(_mm256_max_ps(v_one_m_r, v_f0b), v_f0b), v_fc));

                                __m256 v_prefr = v_irrr, v_prefg = v_irrg, v_prefb = v_irrb;
                                if (!matte_flat_ibl) {
                                    const __m256 v_rvd = _mm256_mul_ps(_mm256_set1_ps(2.0f), v_nov);
                                    const __m256 v_rx = _mm256_sub_ps(_mm256_mul_ps(v_rvd, v_nx), v_vx);
                                    const __m256 v_ry = _mm256_sub_ps(_mm256_mul_ps(v_rvd, v_ny), v_vy);
                                    const __m256 v_rz = _mm256_sub_ps(_mm256_mul_ps(v_rvd, v_nz), v_vz_v);
                                    const __m256 v_rwx = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(fx->iv00), v_rx), _mm256_mul_ps(_mm256_set1_ps(fx->iv01), v_ry)),
                                                                       _mm256_mul_ps(_mm256_set1_ps(fx->iv02), v_rz));
                                    const __m256 v_rwy = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(fx->iv10), v_rx), _mm256_mul_ps(_mm256_set1_ps(fx->iv11), v_ry)),
                                                                       _mm256_mul_ps(_mm256_set1_ps(fx->iv12), v_rz));
                                    const __m256 v_rwz = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(fx->iv20), v_rx), _mm256_mul_ps(_mm256_set1_ps(fx->iv21), v_ry)),
                                                                       _mm256_mul_ps(_mm256_set1_ps(fx->iv22), v_rz));
                                    alignas(32) float rwx_a[8], rwy_a[8], rwz_a[8], rg_a[8];
                                    alignas(32) float pr_a[8] = {}, pg_a[8] = {}, pb_a[8] = {};
                                    _mm256_store_ps(rwx_a, v_rwx);
                                    _mm256_store_ps(rwy_a, v_rwy);
                                    _mm256_store_ps(rwz_a, v_rwz);
                                    if (!const_mat) _mm256_store_ps(rg_a, v_rough);
                                    int m = pass_bits;
                                    while (m) {
                                        const int lane = std::countr_zero((unsigned)m);
                                        m &= m - 1;
                                        const float r_val = const_mat ? c_rough : rg_a[lane];
                                        const auto p = ibl->sample_prefiltered(rwx_a[lane], rwy_a[lane], rwz_a[lane], r_val);
                                        pr_a[lane] = p.r; pg_a[lane] = p.g; pb_a[lane] = p.b;
                                    }
                                    v_prefr = _mm256_load_ps(pr_a);
                                    v_prefg = _mm256_load_ps(pg_a);
                                    v_prefb = _mm256_load_ps(pb_a);
                                }

                                const __m256 v_spec_r = _mm256_mul_ps(_mm256_mul_ps(v_prefr, _mm256_add_ps(_mm256_mul_ps(v_f0r, v_dfgx), v_dfgy)), v_mcr);
                                const __m256 v_spec_g = _mm256_mul_ps(_mm256_mul_ps(v_prefg, _mm256_add_ps(_mm256_mul_ps(v_f0g, v_dfgx), v_dfgy)), v_mcg);
                                const __m256 v_spec_b = _mm256_mul_ps(_mm256_mul_ps(v_prefb, _mm256_add_ps(_mm256_mul_ps(v_f0b, v_dfgx), v_dfgy)), v_mcb);
                                const __m256 v_diff_r = _mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(v8_one, v_fir), v_om_m), _mm256_mul_ps(v_albr, v_irrr));
                                const __m256 v_diff_g = _mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(v8_one, v_fig), v_om_m), _mm256_mul_ps(v_albg, v_irrg));
                                const __m256 v_diff_b = _mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(v8_one, v_fib), v_om_m), _mm256_mul_ps(v_albb, v_irrb));
                                if (fx->screen_ao) v_k_env = _mm256_mul_ps(v_k_env, _mm256_loadu_ps(fx->ao_row(x, y)));
                                v_lor = _mm256_add_ps(v_lor, _mm256_mul_ps(_mm256_add_ps(v_diff_r, v_spec_r), v_k_env));
                                v_log = _mm256_add_ps(v_log, _mm256_mul_ps(_mm256_add_ps(v_diff_g, v_spec_g), v_k_env));
                                v_lob = _mm256_add_ps(v_lob, _mm256_mul_ps(_mm256_add_ps(v_diff_b, v_spec_b), v_k_env));
                            }

                            // Emissive HDR term
                            if (em_str > 0.0f) {
                                if (em_tex) {
                                    alignas(32) float er[8] = {}, eg[8] = {}, eb[8] = {};
                                    int m = pass_bits;
                                    while (m) {
                                        const int lane = std::countr_zero((unsigned)m);
                                        m &= m - 1;
                                        em_tex->sample_linear_rgb(uu[lane], vv[lane], er[lane], eg[lane], eb[lane]);
                                    }
                                    const __m256 v_ems = _mm256_set1_ps(em_str);
                                    v_lor = _mm256_add_ps(v_lor, _mm256_mul_ps(_mm256_load_ps(er), v_ems));
                                    v_log = _mm256_add_ps(v_log, _mm256_mul_ps(_mm256_load_ps(eg), v_ems));
                                    v_lob = _mm256_add_ps(v_lob, _mm256_mul_ps(_mm256_load_ps(eb), v_ems));
                                } else {
                                    v_lor = _mm256_add_ps(v_lor, _mm256_set1_ps(em_r));
                                    v_log = _mm256_add_ps(v_log, _mm256_set1_ps(em_g));
                                    v_lob = _mm256_add_ps(v_lob, _mm256_set1_ps(em_b));
                                }
                            }

                            // Linear-space Fog
                            if (do_fog) {
                                const __m256 v_ff = _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(_mm256_sub_ps(v_z, _mm256_set1_ps(fog_start)), _mm256_set1_ps(fog_inv_range)), v8_zero), v8_one);
                                v_lor = _mm256_add_ps(v_lor, _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(fog_r), v_lor), v_ff));
                                v_log = _mm256_add_ps(v_log, _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(fog_g), v_log), v_ff));
                                v_lob = _mm256_add_ps(v_lob, _mm256_mul_ps(_mm256_sub_ps(_mm256_set1_ps(fog_b), v_lob), v_ff));
                            }

                            // Exposure + ACES Filmic Linear + Linear-to-sRGB + Bayer Dithering
                            const __m256 v_exp = _mm256_set1_ps(exposure);
                            v_lor = _mm256_mul_ps(v_lor, v_exp);
                            v_log = _mm256_mul_ps(v_log, v_exp);
                            v_lob = _mm256_mul_ps(v_lob, v_exp);
                            if (do_tm) {
                                const __m256 v_aa = _mm256_set1_ps(2.51f), v_ab = _mm256_set1_ps(0.03f);
                                const __m256 v_ac = _mm256_set1_ps(2.43f), v_ad = _mm256_set1_ps(0.59f), v_ae = _mm256_set1_ps(0.14f);
                                auto aces_lin = [&](__m256 v) {
                                    v = _mm256_max_ps(v, v8_zero);
                                    const __m256 num = _mm256_mul_ps(v, _mm256_add_ps(_mm256_mul_ps(v_aa, v), v_ab));
                                    const __m256 den = _mm256_add_ps(_mm256_mul_ps(v, _mm256_add_ps(_mm256_mul_ps(v_ac, v), v_ad)), v_ae);
                                    return _mm256_min_ps(_mm256_max_ps(_mm256_mul_ps(num, avx2_rcp_nr(den)), v8_zero), v8_one);
                                };
                                v_lor = aces_lin(v_lor);
                                v_log = aces_lin(v_log);
                                v_lob = aces_lin(v_lob);
                            }

                            __m256 v_cr = avx2_linear_to_srgb_255(v_lor);
                            __m256 v_cg = avx2_linear_to_srgb_255(v_log);
                            __m256 v_cb = avx2_linear_to_srgb_255(v_lob);
                            if (do_dither) {
                                const int xm = x & 3;
                                const float d0 = bayer_row[xm];
                                const float d1 = bayer_row[(xm + 1) & 3];
                                const float d2 = bayer_row[(xm + 2) & 3];
                                const float d3 = bayer_row[(xm + 3) & 3];
                                const __m256 v_dit = _mm256_set_ps(d3, d2, d1, d0, d3, d2, d1, d0);
                                v_cr = _mm256_add_ps(v_cr, v_dit);
                                v_cg = _mm256_add_ps(v_cg, v_dit);
                                v_cb = _mm256_add_ps(v_cb, v_dit);
                            }

                            const __m256 v_half = _mm256_set1_ps(0.5f);
                            const __m256 v_255 = _mm256_set1_ps(255.0f);
                            const __m256i v_ir = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_add_ps(v_cr, v_half), v8_zero), v_255));
                            const __m256i v_ig = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_add_ps(v_cg, v_half), v8_zero), v_255));
                            const __m256i v_ib = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(_mm256_add_ps(v_cb, v_half), v8_zero), v_255));
                            const __m256i v_col = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(v_ir, 16), _mm256_slli_epi32(v_ig, 8)), v_ib);
                            const __m256i old_color = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(c_ptr));
                            _mm256_storeu_si256(reinterpret_cast<__m256i*>(c_ptr),
                                                _mm256_blendv_epi8(old_color, v_col, _mm256_castps_si256(v_pass)));
                        }
                    }
                } else if (entered) {
                    exited = true;
                    break;
                }

                vw0 = _mm256_add_epi32(vw0, v8_dw0_step);
                vw1 = _mm256_add_epi32(vw1, v8_dw1_step);
                vw2 = _mm256_add_epi32(vw2, v8_dw2_step);
                v_iz = _mm256_add_ps(v_iz, v8_diz_step);
                v_pxz = _mm256_add_ps(v_pxz, v8_dpx_step);
                v_pyz = _mm256_add_ps(v_pyz, v8_dpy_step);
                if (has_uv) { v_uz = _mm256_add_ps(v_uz, v8_du_step); v_vz = _mm256_add_ps(v_vz, v8_dv_step); }
                if constexpr (DoSmooth) {
                    v_inx = _mm256_add_ps(v_inx, _mm256_set1_ps(d_nx_dx * 8.0f));
                    v_iny = _mm256_add_ps(v_iny, _mm256_set1_ps(d_ny_dx * 8.0f));
                    v_inz = _mm256_add_ps(v_inz, _mm256_set1_ps(d_nz_dx * 8.0f));
                }
                if constexpr (DoNormalMap) {
                    v_itx = _mm256_add_ps(v_itx, _mm256_set1_ps(d_tx_dx * 8.0f));
                    v_ity = _mm256_add_ps(v_ity, _mm256_set1_ps(d_ty_dx * 8.0f));
                    v_itz = _mm256_add_ps(v_itz, _mm256_set1_ps(d_tz_dx * 8.0f));
                }
            }
        }
#endif

        if (!exited && x <= max_x) {
            const int adv = x - min_x;
            const float fadv = (float)adv;
            int64_t w0 = w0_row + dw0_dx * (int64_t)adv;
            int64_t w1 = w1_row + dw1_dx * (int64_t)adv;
            int64_t w2 = w2_row + dw2_dx * (int64_t)adv;
            float iz = iz_row + d_iz_dx * fadv;
            float px_z = px_row + d_px_dx * fadv;
            float py_z = py_row + d_py_dx * fadv;
            float u_z = has_uv ? (u_row + d_u_dx * fadv) : 0.0f;
            float v_z = has_uv ? (v_row + d_v_dx * fadv) : 0.0f;
            float cur_nx = DoSmooth ? (nx_row + d_nx_dx * fadv) : 0.0f;
            float cur_ny = DoSmooth ? (ny_row + d_ny_dx * fadv) : 0.0f;
            float cur_nz = DoSmooth ? (nz_row + d_nz_dx * fadv) : 0.0f;
            float cur_tx = DoNormalMap ? (tx_row + d_tx_dx * fadv) : 0.0f;
            float cur_ty = DoNormalMap ? (ty_row + d_ty_dx * fadv) : 0.0f;
            float cur_tz = DoNormalMap ? (tz_row + d_tz_dx * fadv) : 0.0f;
            for (; x <= max_x; ++x, ++z_ptr, ++c_ptr) {
                if ((w0 | w1 | w2) >= 0) {
                    entered = true;
                    if (iz > 1e-8f && iz > *z_ptr) {
                        shade_pixel_scalar(x, y, iz, px_z, py_z, u_z, v_z,
                                           cur_nx, cur_ny, cur_nz, cur_tx, cur_ty, cur_tz,
                                           z_ptr, c_ptr, bayer_row);
                    }
                } else if (entered) {
                    break;
                }
                w0 += dw0_dx; w1 += dw1_dx; w2 += dw2_dx;
                iz += d_iz_dx; px_z += d_px_dx; py_z += d_py_dx;
                if (has_uv) { u_z += d_u_dx; v_z += d_v_dx; }
                if constexpr (DoSmooth) { cur_nx += d_nx_dx; cur_ny += d_ny_dx; cur_nz += d_nz_dx; }
                if constexpr (DoNormalMap) { cur_tx += d_tx_dx; cur_ty += d_ty_dx; cur_tz += d_tz_dx; }
            }
        }

        w0_row += dw0_dy; w1_row += dw1_dy; w2_row += dw2_dy;
        iz_row += d_iz_dy; px_row += d_px_dy; py_row += d_py_dy;
        if (has_uv) { u_row += d_u_dy; v_row += d_v_dy; }
        if constexpr (DoSmooth) { nx_row += d_nx_dy; ny_row += d_ny_dy; nz_row += d_nz_dy; }
        if constexpr (DoNormalMap) { tx_row += d_tx_dy; ty_row += d_ty_dy; tz_row += d_tz_dy; }
    }
}

void
Triangle::scan_draw_binned(Screen& s,
                           const ScreenTriangle& tri,
                           const LightPrecomp* all_lights,
                           const Tile* scissor,
                           const RenderEffects* fx) {
    if (tri.mat.pbr) {
        thread_local ScreenTriangleSoA tmp;
        tmp.clear();
        TriBatch tb{};
        tb.mat = tri.mat; tb.base_color_srgb = tri.base_color_srgb; tb.ambient_col = tri.ambient_col;
        tb.light_offset = tri.light_offset; tb.light_count = tri.light_count;
        tb.tex = tri.tex; tb.normal_tex = tri.normal_tex; tb.mr_tex = tri.mr_tex;
        tb.ao_tex = tri.ao_tex; tb.emissive_tex = tri.emissive_tex;
        tb.smooth = tri.smooth; tb.has_uv = tri.has_uv;
        tb.precompute_pbr();
        tmp.batches.push_back(tb);
        tmp.max_inv_z.push_back(tri.max_inv_z);
        tmp.batch_id.push_back(0);
        int32_t s_idx = -1, t_idx = -1;
        if (tri.smooth) {
            s_idx = 0;
            tmp.smooth_normals.push_back({ tri.n0.x, tri.n0.y, tri.n0.z, tri.n1.x, tri.n1.y, tri.n1.z, tri.n2.x, tri.n2.y, tri.n2.z });
        }
        if (tri.normal_tex) {
            t_idx = 0;
            tmp.tri_tangents.push_back({ tri.t0.x, tri.t0.y, tri.t0.z, tri.t0.w, tri.t1.x, tri.t1.y, tri.t1.z, tri.t1.w, tri.t2.x, tri.t2.y, tri.t2.z, tri.t2.w });
        }
        tmp.data.push_back(ScreenTriangleSoA::TriData{
            tri.p0.x, tri.p0.y, tri.p1.x, tri.p1.y, tri.p2.x, tri.p2.y,
            tri.v0.x, tri.v0.y, tri.v0.z, tri.v0.w,
            tri.v1.x, tri.v1.y, tri.v1.z, tri.v1.w,
            tri.v2.x, tri.v2.y, tri.v2.z, tri.v2.w,
            tri.normal.x, tri.normal.y, tri.normal.z,
            tri.uv0.u, tri.uv0.v, tri.uv1.u, tri.uv1.v, tri.uv2.u, tri.uv2.v,
            s_idx, t_idx, tri.tile_id
        });
        scan_draw_binned_soa(s, tmp, 0, all_lights, scissor, fx);
        return;
    }
    RenderEffects scratch;
    const bool do_shadow = raster_prepare_shadow(fx, scratch);
    const bool do_postfx = tri.linear_lighting || (fx && ((fx->fog && fx->fog->enabled) || fx->tone_mapping || fx->dithering));
    const int key = (tri.smooth ? 4 : 0) | (do_shadow ? 2 : 0) | (do_postfx ? 1 : 0);
    if (tri.tex && !tri.tex->empty()) {
        switch (key) {
            case 0: scan_draw_binned_uv_impl<false, false, false>(s, tri, all_lights, scissor, fx); break;
            case 1: scan_draw_binned_uv_impl<false, false, true>(s, tri, all_lights, scissor, fx); break;
            case 2: scan_draw_binned_uv_impl<false, true, false>(s, tri, all_lights, scissor, fx); break;
            case 3: scan_draw_binned_uv_impl<false, true, true>(s, tri, all_lights, scissor, fx); break;
            case 4: scan_draw_binned_uv_impl<true, false, false>(s, tri, all_lights, scissor, fx); break;
            case 5: scan_draw_binned_uv_impl<true, false, true>(s, tri, all_lights, scissor, fx); break;
            case 6: scan_draw_binned_uv_impl<true, true, false>(s, tri, all_lights, scissor, fx); break;
            default: scan_draw_binned_uv_impl<true, true, true>(s, tri, all_lights, scissor, fx); break;
        }
        return;
    }
    switch (key) {
        case 0: scan_draw_binned_impl<false, false, false>(s, tri, all_lights, scissor, fx); break;
        case 1: scan_draw_binned_impl<false, false, true>(s, tri, all_lights, scissor, fx); break;
        case 2: scan_draw_binned_impl<false, true, false>(s, tri, all_lights, scissor, fx); break;
        case 3: scan_draw_binned_impl<false, true, true>(s, tri, all_lights, scissor, fx); break;
        case 4: scan_draw_binned_impl<true, false, false>(s, tri, all_lights, scissor, fx); break;
        case 5: scan_draw_binned_impl<true, false, true>(s, tri, all_lights, scissor, fx); break;
        case 6: scan_draw_binned_impl<true, true, false>(s, tri, all_lights, scissor, fx); break;
        default: scan_draw_binned_impl<true, true, true>(s, tri, all_lights, scissor, fx); break;
    }
}

void
Triangle::scan_draw_binned_soa(Screen& s,
                               const ScreenTriangleSoA& soa,
                               int tri_idx,
                               const LightPrecomp* all_lights,
                               const Tile* scissor,
                               const RenderEffects* fx) {
    const size_t idx = (size_t)tri_idx;
    if (idx >= soa.data.size() || idx >= soa.batch_id.size() || soa.batch_id[idx] >= soa.batches.size())
        return;
    const TriBatch& batch = soa.batches[soa.batch_id[idx]];
    const ScreenTriangleSoA::TriData& td = soa.data[idx];
    if ((td.smooth_idx >= 0 && (size_t)td.smooth_idx >= soa.smooth_normals.size()) ||
        (td.tan_idx >= 0 && (size_t)td.tan_idx >= soa.tri_tangents.size()))
        return;
    // The common flat opaque/cutout PBR path needs neither an unpacked triangle
    // nor a temporary RenderEffects. The renderer has already set up its frame state.
    if (batch.mat.pbr && !batch.smooth && !batch.normal_tex && (!fx || !fx->shadow)) {
        // Dielectrics share F0, Fresnel and energy compensation across RGB.
        if (batch.const_mat && batch.c_metal == 0.0f && batch.c_rough >= 0.84f &&
            batch.mat.emissive_strength == 0.0f && batch.albedo_avx2_fast && batch.has_uv)
            scan_draw_binned_pbr_soa_impl<false, false, false, true>(s, soa, tri_idx, batch, all_lights, scissor, fx);
        else
            scan_draw_binned_pbr_soa_impl<false, false, false>(s, soa, tri_idx, batch, all_lights, scissor, fx);
        return;
    }
    if (!batch.mat.pbr) {
        scan_draw_binned(s, soa.unpack(idx), all_lights, scissor, fx);
        return;
    }
    RenderEffects scratch;
    const bool do_shadow = raster_prepare_shadow(fx, scratch);
    const bool do_smooth = batch.smooth && td.smooth_idx >= 0;
    const bool do_nmap = (batch.normal_tex != nullptr && !batch.normal_tex->empty() && batch.has_uv && td.tan_idx >= 0);
    const int key = (do_smooth ? 4 : 0) | (do_shadow ? 2 : 0) | (do_nmap ? 1 : 0);
    switch (key) {
        case 0:  scan_draw_binned_pbr_soa_impl<false, false, false>(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        case 1:  scan_draw_binned_pbr_soa_impl<false, false, true >(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        case 2:  scan_draw_binned_pbr_soa_impl<false, true , false>(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        case 3:  scan_draw_binned_pbr_soa_impl<false, true , true >(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        case 4:  scan_draw_binned_pbr_soa_impl<true , false, false>(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        case 5:  scan_draw_binned_pbr_soa_impl<true , false, true >(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        case 6:  scan_draw_binned_pbr_soa_impl<true , true , false>(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
        default: scan_draw_binned_pbr_soa_impl<true , true , true >(s, soa, tri_idx, batch, all_lights, scissor, fx); break;
    }
}

void
Triangle::scan_draw(Screen& s, const Vec2& a, const Vec2& b, const Vec2& c, const Vec3& col) {
    auto fixed = [](Vec2 p) {
        constexpr int limit = 1 << 25;
        return Vec2(std::clamp(p.x, -limit, limit) * 16, std::clamp(p.y, -limit, limit) * 16);
    };
    ScreenTriangle tri{};
    tri.p0 = fixed(a); tri.p1 = fixed(b); tri.p2 = fixed(c);
    tri.v0 = tri.v1 = tri.v2 = { 0, 0, 1, 1 };
    tri.ambient_col = col;
    scan_draw_binned(s, tri, nullptr, nullptr);
}

