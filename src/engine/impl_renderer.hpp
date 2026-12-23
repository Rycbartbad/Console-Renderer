// ── Renderer implementation ────────────────────────────────────

static int
hw_threads() {
    return std::max(1, (int)std::thread::hardware_concurrency());
}

void
Renderer::set_thread_count(int total_threads) {
    requested_threads = std::max(0, total_threads);
    if (running.load(std::memory_order_relaxed)) {
        shutdown();
        launch();
    }
}

Renderer::Renderer() : Renderer(Output::Console) {}
Renderer::Renderer(Output target) : output(target) {
    if (output == Output::Console) Screen::init();
}
Renderer::~Renderer() {
    shutdown();
}

void
Renderer::set_target_fps(int fps) {
    m_target_fps = fps;
}

void
Renderer::update() {
    auto frame_start = std::chrono::steady_clock::now();
    if (output == Output::Console) {
        screen.update();
        camera.update_from(screen);
        if (adaptive_ansi_enabled && screen.protocol == TerminalProtocol::Ansi &&
            screen.width > 0 && screen.height > 0 && camera.width > 0.01f) {
            float dt = 0.016f;
            if (adapt_last_time != std::chrono::steady_clock::time_point{}) {
                dt = std::chrono::duration<float>(frame_start - adapt_last_time).count();
                dt = std::clamp(dt, 0.001f, 0.25f);
            }
            adapt_last_time = frame_start;
            float motion_sps = 0.0f; // screen-widths per second
            const float cur_fx = (float)screen.width * camera.n / std::max(0.01f, camera.width);
            const float cur_fy = (float)screen.height * camera.n;
            if (adapt_cam_valid && adapt_fx > 0.0f && adapt_fy > 0.0f) {
                const Mat4 prev_to_next = build_view_matrix() * adapt_inv_view;
                auto flow = screen.estimate_motion_flow(prev_to_next, adapt_fx, adapt_fy,
                                                        cur_fx, cur_fy, screen.width, screen.height, 2, 2);
                const float cols_f = std::max(1.0f, (float)(screen.width / 2));
                motion_sps = (flow.mean_speed_cells / cols_f) / dt;
            }
            adapt_inv_view = build_inv_view_matrix();
            adapt_fx = cur_fx;
            adapt_fy = cur_fy;
            adapt_cam_valid = true;
            const float alpha = (motion_sps >= smooth_motion_cps) ? 0.70f : 0.75f;
            smooth_motion_cps = (1.0f - alpha) * smooth_motion_cps + alpha * motion_sps;

            int desired = screen.adaptive_encode_level;
            if (motion_sps < 0.15f && smooth_motion_cps < 0.45f) {
                desired = 0; // Immediate crisp quarter-block recovery on stop
            } else if (smooth_motion_cps >= 1.60f) {
                desired = 2; // full-block (1x1) encoding on violent camera flicks
            } else if (smooth_motion_cps >= 0.75f) {
                desired = std::max(desired, 1); // half-block (1x2) encoding on fast swings
            } else if (smooth_motion_cps < 0.35f) {
                desired = 0;
            } else if (desired == 2 && smooth_motion_cps < 1.00f) {
                desired = 1;
            }
            screen.adaptive_encode_level = desired;
            // Scale transient spatial/temporal tolerance when terminal I/O saturates at high cell counts.
            const double recent_io_ms = (output == Output::Console && async_io_enabled)
                ? io_last_write_ms.load(std::memory_order_relaxed) : 0.0;
            const size_t cell_cnt = (size_t)(screen.width / 2) * (size_t)(screen.height / 2);
            int tol_boost = 0;
            if (recent_io_ms > 70.0) tol_boost += 4;
            else if (recent_io_ms > 35.0) tol_boost += 2;
            if (desired >= 1) tol_boost += (desired >= 2 ? 4 : 3);
            else if (cell_cnt >= 20000 && recent_io_ms > 25.0) tol_boost += 2;
            screen.adaptive_tol_boost = tol_boost;
            screen.color_diff_threshold = std::max(base_color_threshold, std::min(tol_boost, 5));
        } else {
            screen.adaptive_encode_level = 0;
            screen.adaptive_tol_boost = 0;
            screen.color_diff_threshold = base_color_threshold;
        }
    }
    render_frame();
    // Frame limiter (after render, so sleep paces from previous frame end)
    if (m_target_fps > 0) {
        auto now = std::chrono::steady_clock::now();
        int64_t elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            now - m_last_frame).count();
        int64_t target = 1000000 / m_target_fps;
        if (elapsed < target)
            platform::sleep_ms((int)((target - elapsed) / 1000));
        m_last_frame = std::chrono::steady_clock::now();
    }
    // FPS from total frame time (render + sleep + overhead + terminal presentation time)
    double fm = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - frame_start).count();
    if (output == Output::Console && async_io_enabled && io_running) {
        if (last_profile.presentation_skipped || io_had_recent_write.exchange(false, std::memory_order_relaxed)) {
            const double term_ms = io_last_write_ms.load(std::memory_order_relaxed);
            if (term_ms > fm) fm = term_ms;
        }
    }
    screen.calculate_fps(fm);
}

Mat4
Renderer::build_view_matrix() const {
    float ca = cosf(camera.a_x), sa = sinf(camera.a_x), cb = cosf(camera.a_y), sb = sinf(camera.a_y);
    Mat4 Ry(Vec4(ca, 0, -sa, 0), Vec4(0, 1, 0, 0), Vec4(sa, 0, ca, 0), Vec4(0, 0, 0, 1));
    Mat4 Rx(Vec4(1, 0, 0, 0), Vec4(0, cb, sb, 0), Vec4(0, -sb, cb, 0), Vec4(0, 0, 0, 1));
    Mat4 T(Vec4(1, 0, 0, -camera.pos.x), Vec4(0, 1, 0, -camera.pos.y), Vec4(0, 0, 1, -camera.pos.z), Vec4(0, 0, 0, 1));
    return Rx * Ry * T;
}

Mat4
Renderer::build_inv_view_matrix() const {
    float ca = cosf(camera.a_x), sa = sinf(camera.a_x), cb = cosf(camera.a_y), sb = sinf(camera.a_y);
    Mat4 RyT(Vec4(ca, 0, sa, 0), Vec4(0, 1, 0, 0), Vec4(-sa, 0, ca, 0), Vec4(0, 0, 0, 1));
    Mat4 RxT(Vec4(1, 0, 0, 0), Vec4(0, cb, -sb, 0), Vec4(0, sb, cb, 0), Vec4(0, 0, 0, 1));
    Mat4 Tinv(Vec4(1, 0, 0, camera.pos.x), Vec4(0, 1, 0, camera.pos.y), Vec4(0, 0, 1, camera.pos.z), Vec4(0, 0, 0, 1));
    return Tinv * RyT * RxT;
}

void
Renderer::run_shadow_slice(int worker_idx) {
    auto& lverts = worker_geoms[(size_t)worker_idx].shadow_lverts;
    int sid;
    while ((sid = shadow_strip_idx.fetch_add(1, std::memory_order_relaxed)) < shadow_num_strips)
        run_shadow_strip(sid, lverts);
}

uint64_t
Renderer::compute_scene_hash(bool include_coverage) {
    auto mix = [](uint64_t& h, uint64_t v) {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    };
    auto digest = [](const auto& data) -> uint64_t {
        if (data.empty()) return 0;
        return std::hash<std::string_view>{}({reinterpret_cast<const char*>(data.data()),
                                              data.size() * sizeof(data[0])});
    };
    uint64_t hash = meshes.size(), layout = meshes.size();
    std::unordered_set<const Texture*> seen;
    for (size_t i = 0; i < meshes.size(); ++i) {
        auto& m = meshes[i];
        uint64_t& cached = meshes.geometry_hash(i);
        // Only meshes handed out as mutable pointers can change behind our back.
        if (!cached || meshes.exposed(i)) {
            uint64_t layout = digest(m.indices);
            mix(layout, m.vertices.size());
            mix(layout, digest(m.uvs));
            mix(layout, digest(m.face_tiles));
            mix(layout, digest(m.face_ao_opacity));
            meshes.layout_hash(i) = layout;
            uint64_t current = digest(m.vertices);
            mix(current, layout);
            if (meshes.exposed(i) && current != cached) m.sync_soa_vertices();
            cached = current;
        }
        mix(layout, meshes.group(i));
        mix(layout, meshes.layout_hash(i));
        mix(hash, cached);
        if (!include_coverage) continue;
        const auto* t = m.texture.get();
        if (!t || !t->has_alpha) { mix(hash, 0); continue; }
        mix(hash, reinterpret_cast<uintptr_t>(t));
        if (!seen.insert(t).second) continue; // Shared atlases: once per frame.
        mix(hash, t->width); mix(hash, t->height);
        mix(hash, t->atlas_tile_w); mix(hash, t->atlas_tile_h);
        mix(hash, std::bit_cast<uint32_t>(t->alpha_cutoff));
        mix(hash, (unsigned)t->repeat | (t->bilinear << 1) | (t->alpha_nearest << 2) | (t->mipmap_enabled << 3));
        mix(hash, digest(t->alpha));
        for (const auto& level : t->mips) mix(hash, digest(level.alpha));
    }
    if (aa_mode == AA::TAA) {
        if (previous_layout != layout) screen.reset_taa();
        previous_layout = layout;
    }
    return hash;
}

void
Renderer::run_shadow_strip(int strip_idx, std::vector<Vec4>& lverts) {
    // Process independent faces (and, on larger pools, non-overlapping rows per face).
    const int faces = (int)dirty_lights.size() * 6;
    auto& entry = shadow_caches[dirty_lights[(strip_idx % faces) / 6]];
    const auto& shadow_light_pos = entry.pos;
    const int S = entry.map.size, face = strip_idx % 6, strips = shadow_num_strips / faces;
    const int y_start = S * (strip_idx / faces) / strips;
    const int y_end = S * (strip_idx / faces + 1) / strips;
    float* zbuf = entry.map.depth.data() + (size_t)face * (size_t)S * S;
    std::fill(zbuf + (size_t)y_start * S, zbuf + (size_t)y_end * S, 0.0f);

    // Project texel centres at integer coordinates. The widened 90-degree frustum
    // also renders the one-texel PCF guard band outside the nominal cube face.
    const double scale = 0.5 * (S - 2), center = 0.5 * (S - 1);
    const double limit = 0.5 * S / scale;
    struct ClipVertex { double x, y, z, u, v; };
    auto distance = [limit](const ClipVertex& p, int plane) {
        switch (plane) {
            case 0: return p.z - 1e-5;
            case 1: return limit * p.z + p.x;
            case 2: return limit * p.z - p.x;
            case 3: return limit * p.z + p.y;
            default: return limit * p.z - p.y;
        }
    };
    auto project = [&](const ClipVertex& p) {
        const double iz = 1.0 / p.z;
        return ClipVertex{ center + scale * (p.x * iz), center + scale * (p.y * iz), iz, p.u * iz, p.v * iz };
    };

    for (size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto& mesh = meshes[mi];
        const size_t vn = mesh.vertices.size();
        if (vn == 0 || mesh.indices.size() < 3)
            continue;
        // A cube face is a signed permutation, so two opposite AABB corners
        // give the exact per-axis bounds in that face. Skip whole off-face meshes.
        if (mesh.has_aabb) {
            const auto a = ShadowMap::face_coords(mesh.aabb_min - shadow_light_pos, face);
            const auto b = ShadowMap::face_coords(mesh.aabb_max - shadow_light_pos, face);
            const double far_z = std::max(a.z, b.z), extent = limit * far_z;
            if (far_z < 1e-5 || std::min(a.x, b.x) > extent || std::max(a.x, b.x) < -extent ||
                std::min(a.y, b.y) > extent || std::max(a.y, b.y) < -extent) continue;
        }
        if (vn > lverts.size()) lverts.resize(vn);
        // Cache a five-plane outcode in the otherwise unused homogeneous component.
        unsigned common = 31;
        for (size_t vi = 0; vi < vn; ++vi) {
            auto& p = lverts[vi];
            p = ShadowMap::face_coords(mesh.vertices[vi] - shadow_light_pos, face);
            const double bound = limit * p.z;
            const unsigned mask = (p.z < 1e-5 ? 1u : 0u) | (p.x < -bound ? 2u : 0u) |
                                  (p.x > bound ? 4u : 0u) | (p.y < -bound ? 8u : 0u) | (p.y > bound ? 16u : 0u);
            p.w = (float)mask;
            common &= mask;
        }
        if (common)
            continue;
        const bool uv_per_idx = (mesh.uvs.size() == mesh.indices.size());
        const bool uv_per_vert = !uv_per_idx && (mesh.uvs.size() == vn);
        const Texture* alpha_tex = (mesh.texture && mesh.texture->has_alpha && (uv_per_idx || uv_per_vert))
                                       ? mesh.texture.get()
                                       : nullptr;
        const float alpha_cut = alpha_tex ? alpha_tex->alpha_cutoff : 0.5f;
        const bool has_face_tiles = (alpha_tex && !mesh.face_tiles.empty() &&
                                     alpha_tex->atlas_tile_w > 0 && alpha_tex->atlas_tile_h > 0 &&
                                     alpha_tex->width > 0 && alpha_tex->height > 0);
        const int* idx = mesh.indices.data();
        const size_t in = mesh.indices.size();
        auto rasterize = [&](const ClipVertex& a, const ClipVertex& b, const ClipVertex& c, size_t ti) {
            // Four fractional bits give subpixel coverage. Clipping before conversion
            // bounds all fixed-point coordinates, even for triangles crossing the light.
            constexpr int unit = 16;
            auto fixed = [S](double x) {
                return (int)std::round(std::clamp(x, -0.5, (double)S - 0.5) * unit);
            };
            const int x0 = fixed(a.x), y0 = fixed(a.y);
            const int x1 = fixed(b.x), y1 = fixed(b.y);
            const int x2 = fixed(c.x), y2 = fixed(c.y);
            // Double-sided shadow casting (handles both CW/CCW and thin foliage/sheets)
            const int64_t area2 = ((int64_t)x1 - (int64_t)x0) * ((int64_t)y2 - (int64_t)y0) -
                                  ((int64_t)y1 - (int64_t)y0) * ((int64_t)x2 - (int64_t)x0);
            if (area2 == 0)
                return;
            const int min_y = std::max(y_start, (std::min({y0, y1, y2}) + unit - 1) / unit);
            const int max_y = std::min(y_end - 1, std::max({y0, y1, y2}) / unit);
            const int min_x = std::max(0, (std::min({x0, x1, x2}) + unit - 1) / unit);
            const int max_x = std::min(S - 1, std::max({x0, x1, x2}) / unit);
            if (min_x > max_x || min_y > max_y)
                return;
            const int span_w = max_x - min_x + 1;
            const int64_t sign = (area2 < 0) ? -1 : 1;
            const double pos_area = (double)(area2 * sign);
            const double inv_area = 1.0 / pos_area;
            const int64_t dw0_dx = ((int64_t)y1 - (int64_t)y2) * sign * unit, dw0_dy = ((int64_t)x2 - (int64_t)x1) * sign * unit;
            const int64_t dw1_dx = ((int64_t)y2 - (int64_t)y0) * sign * unit, dw1_dy = ((int64_t)x0 - (int64_t)x2) * sign * unit;
            const int64_t dw2_dx = ((int64_t)y0 - (int64_t)y1) * sign * unit, dw2_dy = ((int64_t)x1 - (int64_t)x0) * sign * unit;
            int64_t w0_row = (((int64_t)x1 - (int64_t)min_x * unit) * ((int64_t)y2 - (int64_t)min_y * unit) -
                              ((int64_t)y1 - (int64_t)min_y * unit) * ((int64_t)x2 - (int64_t)min_x * unit)) * sign;
            int64_t w1_row = (((int64_t)x2 - (int64_t)min_x * unit) * ((int64_t)y0 - (int64_t)min_y * unit) -
                              ((int64_t)y2 - (int64_t)min_y * unit) * ((int64_t)x0 - (int64_t)min_x * unit)) * sign;
            int64_t w2_row = (((int64_t)x0 - (int64_t)min_x * unit) * ((int64_t)y1 - (int64_t)min_y * unit) -
                              ((int64_t)y0 - (int64_t)min_y * unit) * ((int64_t)x1 - (int64_t)min_x * unit)) * sign;
            const double z0 = a.z * inv_area, z1 = b.z * inv_area, z2 = c.z * inv_area;
            float z_row = (float)(w0_row * z0 + w1_row * z1 + w2_row * z2);
            const float dz_dx = (float)(dw0_dx * z0 + dw1_dx * z1 + dw2_dx * z2);
            const float dz_dy = (float)(dw0_dy * z0 + dw1_dy * z1 + dw2_dy * z2);

            if (alpha_tex) {
                // Interpolate u/z and v/z in screen space, then recover the original UV.
                const double u0 = a.u * inv_area, u1 = b.u * inv_area, u2 = c.u * inv_area;
                const double v0 = a.v * inv_area, v1 = b.v * inv_area, v2 = c.v * inv_area;
                double u_row = w0_row * u0 + w1_row * u1 + w2_row * u2;
                double v_row = w0_row * v0 + w1_row * v1 + w2_row * v2;
                const double du_dx = dw0_dx * u0 + dw1_dx * u1 + dw2_dx * u2;
                const double du_dy = dw0_dy * u0 + dw1_dy * u1 + dw2_dy * u2;
                const double dv_dx = dw0_dx * v0 + dw1_dx * v1 + dw2_dx * v2;
                const double dv_dy = dw0_dy * v0 + dw1_dy * v1 + dw2_dy * v2;
                const size_t fi = ti / 3;
                const int16_t tid = (has_face_tiles && fi < mesh.face_tiles.size()) ? mesh.face_tiles[fi] : (int16_t)-1;
                const bool tile_repeat = (tid >= 0);
                const float tile_u_base = tile_repeat ? ((float)(tid & 0xFF) * (float)alpha_tex->atlas_tile_w / (float)alpha_tex->width) : 0.0f;
                const float tile_v_base = tile_repeat ? ((float)((tid >> 8) & 0xFF) * (float)alpha_tex->atlas_tile_h / (float)alpha_tex->height) : 0.0f;
                const float tile_u_scale = tile_repeat ? ((float)alpha_tex->atlas_tile_w / (float)alpha_tex->width) : 1.0f;
                const float tile_v_scale = tile_repeat ? ((float)alpha_tex->atlas_tile_h / (float)alpha_tex->height) : 1.0f;
                for (int y = min_y; y <= max_y; ++y) {
                    float* row = zbuf + (size_t)y * (size_t)S + (size_t)min_x;
                    int64_t w0 = w0_row, w1 = w1_row, w2 = w2_row;
                    float z = z_row;
                    double u_cur = u_row, v_cur = v_row;
                    for (int x = min_x; x <= max_x; ++x, ++row) {
                        if ((w0 | w1 | w2) >= 0 && z > *row) {
                            float su = (float)(u_cur / z), sv = (float)(v_cur / z);
                            if (tile_repeat) {
                                const float lu = std::clamp(su - floorf(su), 0.001f, 0.999f);
                                const float lv = std::clamp(sv - floorf(sv), 0.001f, 0.999f);
                                su = tile_u_base + lu * tile_u_scale;
                                sv = tile_v_base + lv * tile_v_scale;
                            }
                            if (alpha_tex->sample_alpha_lod(su, sv, 0.0f) >= alpha_cut)
                                *row = z;
                        }
                        w0 += dw0_dx; w1 += dw1_dx; w2 += dw2_dx;
                        z += dz_dx; u_cur += du_dx; v_cur += dv_dx;
                    }
                    w0_row += dw0_dy; w1_row += dw1_dy; w2_row += dw2_dy;
                    z_row += dz_dy; u_row += du_dy; v_row += dv_dy;
                }
                return;
            }

            const double max_dx_steps = (double)(span_w + 8);
            const double max_dy_steps = (double)(max_y - min_y + 1);
            auto edge_ok = [&](int64_t w_init, int64_t ddx, int64_t ddy) -> bool {
                const double bound = std::fabs((double)w_init) + std::fabs((double)ddx) * max_dx_steps +
                                     std::fabs((double)ddy) * max_dy_steps;
                return bound < 1.9e9;
            };
            [[maybe_unused]] const bool edge_fits_i32 =
                edge_ok(w0_row, dw0_dx, dw0_dy) && edge_ok(w1_row, dw1_dx, dw1_dy) && edge_ok(w2_row, dw2_dx, dw2_dy);

            // Width-gated and overflow-safe dispatch
#if RENDER_ENGINE_HAS_SSE2
            if (span_w < 4 || !edge_fits_i32)
#endif
            {
                for (int y = min_y; y <= max_y; ++y) {
                    float* row = zbuf + (size_t)y * (size_t)S + (size_t)min_x;
                    int64_t w0 = w0_row, w1 = w1_row, w2 = w2_row;
                    float z = z_row;
                    for (int x = min_x; x <= max_x; ++x, ++row) {
                        if ((w0 | w1 | w2) >= 0 && z > *row)
                            *row = z;
                        w0 += dw0_dx;
                        w1 += dw1_dx;
                        w2 += dw2_dx;
                        z += dz_dx;
                    }
                    w0_row += dw0_dy;
                    w1_row += dw1_dy;
                    w2_row += dw2_dy;
                    z_row += dz_dy;
                }
                return;
            }
#if RENDER_ENGINE_HAS_SSE2
            const int dw0_dx32 = (int)dw0_dx, dw0_dy32 = (int)dw0_dy;
            const int dw1_dx32 = (int)dw1_dx, dw1_dy32 = (int)dw1_dy;
            const int dw2_dx32 = (int)dw2_dx, dw2_dy32 = (int)dw2_dy;
            int w0_row32 = (int)w0_row, w1_row32 = (int)w1_row, w2_row32 = (int)w2_row;
            const __m128i v_dw0_step = _mm_set1_epi32(dw0_dx32 * 4);
            const __m128i v_dw1_step = _mm_set1_epi32(dw1_dx32 * 4);
            const __m128i v_dw2_step = _mm_set1_epi32(dw2_dx32 * 4);
            const __m128i v_dw0_lane = _mm_set_epi32(dw0_dx32 * 3, dw0_dx32 * 2, dw0_dx32, 0);
            const __m128i v_dw1_lane = _mm_set_epi32(dw1_dx32 * 3, dw1_dx32 * 2, dw1_dx32, 0);
            const __m128i v_dw2_lane = _mm_set_epi32(dw2_dx32 * 3, dw2_dx32 * 2, dw2_dx32, 0);
            const __m128 v_dz_step = _mm_set1_ps(dz_dx * 4.0f);
            const __m128 v_dz_lane = _mm_set_ps(dz_dx * 3.0f, dz_dx * 2.0f, dz_dx, 0.0f);
            const __m128i v_zero_i = _mm_setzero_si128();


#if RENDER_ENGINE_HAS_AVX2
            if (span_w < 8)
#endif
            {
                for (int y = min_y; y <= max_y; ++y) {
                    float* row = zbuf + (size_t)y * (size_t)S + (size_t)min_x;
                    int w0 = w0_row32, w1 = w1_row32, w2 = w2_row32;
                    float z = z_row;
                    int x = min_x;
                    const int x_start_4 = x;
                    __m128i vw0 = _mm_add_epi32(_mm_set1_epi32(w0), v_dw0_lane);
                    __m128i vw1 = _mm_add_epi32(_mm_set1_epi32(w1), v_dw1_lane);
                    __m128i vw2 = _mm_add_epi32(_mm_set1_epi32(w2), v_dw2_lane);
                    __m128 vz = _mm_add_ps(_mm_set1_ps(z), v_dz_lane);
                    for (; x + 3 <= max_x; x += 4, row += 4) {
                        __m128i v_or = _mm_or_si128(_mm_or_si128(vw0, vw1), vw2);
                        if (_mm_movemask_ps(_mm_castsi128_ps(v_or)) != 0xF) {
                            __m128 v_zb = _mm_loadu_ps(row);
                            __m128 v_out = _mm_castsi128_ps(_mm_cmplt_epi32(v_or, v_zero_i));
                            __m128 v_zpass = _mm_cmpgt_ps(vz, v_zb);
                            __m128 v_pass = _mm_andnot_ps(v_out, v_zpass);
                            if (_mm_movemask_ps(v_pass) != 0)
                                _mm_storeu_ps(row, _mm_or_ps(_mm_and_ps(v_pass, vz), _mm_andnot_ps(v_pass, v_zb)));
                        }
                        vw0 = _mm_add_epi32(vw0, v_dw0_step);
                        vw1 = _mm_add_epi32(vw1, v_dw1_step);
                        vw2 = _mm_add_epi32(vw2, v_dw2_step);
                        vz = _mm_add_ps(vz, v_dz_step);
                    }
                    const int step_n = x - x_start_4;
                    w0 += dw0_dx32 * step_n;
                    w1 += dw1_dx32 * step_n;
                    w2 += dw2_dx32 * step_n;
                    z += dz_dx * (float)step_n;
                    for (; x <= max_x; ++x, ++row) {
                        if ((w0 | w1 | w2) >= 0 && z > *row)
                            *row = z;
                        w0 += dw0_dx32;
                        w1 += dw1_dx32;
                        w2 += dw2_dx32;
                        z += dz_dx;
                    }
                    w0_row32 += dw0_dy32;
                    w1_row32 += dw1_dy32;
                    w2_row32 += dw2_dy32;
                    z_row += dz_dy;
                }
                return;
            }
#if RENDER_ENGINE_HAS_AVX2
            const __m256i v8_dw0_step = _mm256_set1_epi32(dw0_dx32 * 8);
            const __m256i v8_dw1_step = _mm256_set1_epi32(dw1_dx32 * 8);
            const __m256i v8_dw2_step = _mm256_set1_epi32(dw2_dx32 * 8);
            const __m256i v8_dw0_lane = _mm256_set_epi32(dw0_dx32 * 7, dw0_dx32 * 6, dw0_dx32 * 5, dw0_dx32 * 4, dw0_dx32 * 3, dw0_dx32 * 2, dw0_dx32, 0);
            const __m256i v8_dw1_lane = _mm256_set_epi32(dw1_dx32 * 7, dw1_dx32 * 6, dw1_dx32 * 5, dw1_dx32 * 4, dw1_dx32 * 3, dw1_dx32 * 2, dw1_dx32, 0);
            const __m256i v8_dw2_lane = _mm256_set_epi32(dw2_dx32 * 7, dw2_dx32 * 6, dw2_dx32 * 5, dw2_dx32 * 4, dw2_dx32 * 3, dw2_dx32 * 2, dw2_dx32, 0);
            const __m256 v8_dz_step = _mm256_set1_ps(dz_dx * 8.0f);
            const __m256 v8_dz_lane = _mm256_set_ps(dz_dx * 7.0f, dz_dx * 6.0f, dz_dx * 5.0f, dz_dx * 4.0f, dz_dx * 3.0f, dz_dx * 2.0f, dz_dx, 0.0f);
            const __m256i v8_zero_i = _mm256_setzero_si256();


            for (int y = min_y; y <= max_y; ++y) {
                float* row = zbuf + (size_t)y * (size_t)S + (size_t)min_x;
                int w0 = w0_row32, w1 = w1_row32, w2 = w2_row32;
                float z = z_row;
                int x = min_x;
                const int x_start_8 = x;
                __m256i vw0 = _mm256_add_epi32(_mm256_set1_epi32(w0), v8_dw0_lane);
                __m256i vw1 = _mm256_add_epi32(_mm256_set1_epi32(w1), v8_dw1_lane);
                __m256i vw2 = _mm256_add_epi32(_mm256_set1_epi32(w2), v8_dw2_lane);
                __m256 vz = _mm256_add_ps(_mm256_set1_ps(z), v8_dz_lane);
                for (; x + 7 <= max_x; x += 8, row += 8) {
                    __m256i v_or = _mm256_or_si256(_mm256_or_si256(vw0, vw1), vw2);
                    if (_mm256_movemask_ps(_mm256_castsi256_ps(v_or)) != 0xFF) {
                        __m256 v_zb = _mm256_loadu_ps(row);
                        __m256 v_out = _mm256_castsi256_ps(_mm256_cmpgt_epi32(v8_zero_i, v_or));
                        __m256 v_zpass = _mm256_cmp_ps(vz, v_zb, _CMP_GT_OQ);
                        __m256 v_pass = _mm256_andnot_ps(v_out, v_zpass);
                        if (_mm256_movemask_ps(v_pass) != 0)
                            _mm256_storeu_ps(row, _mm256_blendv_ps(v_zb, vz, v_pass));
                    }
                    vw0 = _mm256_add_epi32(vw0, v8_dw0_step);
                    vw1 = _mm256_add_epi32(vw1, v8_dw1_step);
                    vw2 = _mm256_add_epi32(vw2, v8_dw2_step);
                    vz = _mm256_add_ps(vz, v8_dz_step);
                }
                const int step_n = x - x_start_8;
                w0 += dw0_dx32 * step_n;
                w1 += dw1_dx32 * step_n;
                w2 += dw2_dx32 * step_n;
                z += dz_dx * (float)step_n;
                if (x + 3 <= max_x) {
                    const int x_start_4 = x;
                    __m128i vw0_4 = _mm_add_epi32(_mm_set1_epi32(w0), v_dw0_lane);
                    __m128i vw1_4 = _mm_add_epi32(_mm_set1_epi32(w1), v_dw1_lane);
                    __m128i vw2_4 = _mm_add_epi32(_mm_set1_epi32(w2), v_dw2_lane);
                    __m128 vz_4 = _mm_add_ps(_mm_set1_ps(z), v_dz_lane);
                    for (; x + 3 <= max_x; x += 4, row += 4) {
                        __m128i v_or = _mm_or_si128(_mm_or_si128(vw0_4, vw1_4), vw2_4);
                        if (_mm_movemask_ps(_mm_castsi128_ps(v_or)) != 0xF) {
                            __m128 v_zb = _mm_loadu_ps(row);
                            __m128 v_out = _mm_castsi128_ps(_mm_cmplt_epi32(v_or, v_zero_i));
                            __m128 v_zpass = _mm_cmpgt_ps(vz_4, v_zb);
                            __m128 v_pass = _mm_andnot_ps(v_out, v_zpass);
                            if (_mm_movemask_ps(v_pass) != 0)
                                _mm_storeu_ps(row, _mm_or_ps(_mm_and_ps(v_pass, vz_4), _mm_andnot_ps(v_pass, v_zb)));
                        }
                        vw0_4 = _mm_add_epi32(vw0_4, v_dw0_step);
                        vw1_4 = _mm_add_epi32(vw1_4, v_dw1_step);
                        vw2_4 = _mm_add_epi32(vw2_4, v_dw2_step);
                        vz_4 = _mm_add_ps(vz_4, v_dz_step);
                    }
                    const int step4 = x - x_start_4;
                    w0 += dw0_dx32 * step4;
                    w1 += dw1_dx32 * step4;
                    w2 += dw2_dx32 * step4;
                    z += dz_dx * (float)step4;
                }
                for (; x <= max_x; ++x, ++row) {
                    if ((w0 | w1 | w2) >= 0 && z > *row)
                        *row = z;
                    w0 += dw0_dx32;
                    w1 += dw1_dx32;
                    w2 += dw2_dx32;
                    z += dz_dx;
                }
                w0_row32 += dw0_dy32;
                w1_row32 += dw1_dy32;
                w2_row32 += dw2_dy32;
                z_row += dz_dy;
            }
#endif
#endif
        };

        for (size_t ti = 0; ti + 2 < in; ti += 3) {
            const int ia = idx[ti], ib = idx[ti + 1], ic = idx[ti + 2];
            if (ia < 0 || ib < 0 || ic < 0 ||
                (size_t)ia >= vn || (size_t)ib >= vn || (size_t)ic >= vn)
                continue;
            const unsigned ma = (unsigned)lverts[ia].w, mb = (unsigned)lverts[ib].w, mc = (unsigned)lverts[ic].w;
            if (ma & mb & mc)
                continue;
            const unsigned clip_planes = ma | mb | mc;
            const auto vertex = [&](int i, size_t j) {
                const Vec4& p = lverts[(size_t)i];
                const Vec2f uv = alpha_tex ? mesh.uvs[uv_per_idx ? j : (size_t)i] : Vec2f{};
                return ClipVertex{ p.x, p.y, p.z, uv.u, uv.v };
            };
            // A convex triangle gains at most one vertex per clipping plane.
            ClipVertex work[2][8];
            ClipVertex* in_poly = work[0];
            ClipVertex* out_poly = work[1];
            in_poly[0] = vertex(ia, ti);
            in_poly[1] = vertex(ib, ti + 1);
            in_poly[2] = vertex(ic, ti + 2);
            int n = 3;
            for (int j = 0; j < 3; ++j) {
                const auto& p = in_poly[j];
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    n = 0;
            }
            for (int plane = 0; plane < 5 && n >= 3; ++plane) {
                if (!(clip_planes & (1u << plane)))
                    continue;
                int count = 0;
                const ClipVertex* a = &in_poly[n - 1];
                double da = distance(*a, plane);
                for (int j = 0; j < n; ++j) {
                    const auto& b = in_poly[j];
                    const double db = distance(b, plane);
                    if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
                        const double t = da / (da - db);
                        auto lerp = [t](double x, double y) { return std::lerp(x, y, t); };
                        if (count == 8) { count = 0; break; }
                        auto& cut = out_poly[count++];
                        cut = { lerp(a->x, b.x), lerp(a->y, b.y), lerp(a->z, b.z),
                                lerp(a->u, b.u), lerp(a->v, b.v) };
                        if (plane == 0) cut.z = 1e-5;
                    }
                    if (db >= 0) {
                        if (count == 8) { count = 0; break; }
                        out_poly[count++] = b;
                    }
                    a = &b;
                    da = db;
                }
                std::swap(in_poly, out_poly);
                n = count;
            }
            if (n < 3)
                continue;
            const ClipVertex a = project(in_poly[0]);
            ClipVertex b = project(in_poly[1]);
            for (int j = 2; j < n; ++j) {
                const ClipVertex c = project(in_poly[j]);
                rasterize(a, b, c, ti);
                b = c;
            }
        }
    }
}

void
Renderer::render_shadow_map() {
    // Entries survive camera motion. Only changed lights enqueue work and all dirty
    // cube faces share one worker dispatch (no per-light barrier).
    const size_t count = meshes.empty() ? 0 : std::min(lights.size(), shadow_limit);
    shadow_caches.resize(count);
    shadow_views.resize(count);
    dirty_lights.clear();
    const int S = shadow_map.size;
    const Mat4 inv = build_inv_view_matrix();
    for (size_t i = 0; i < count; ++i) {
        auto& entry = shadow_caches[i];
        auto& map = entry.map;
        const auto& p = lights[i].pos;
        if (!entry.valid || entry.scene != hiz_scene_hash || map.size != S ||
            entry.pos.x != p.x || entry.pos.y != p.y || entry.pos.z != p.z) {
            entry.valid = false;
            entry.pos = p;
            entry.scene = hiz_scene_hash;
            map.size = S;
            map.depth.resize(6u * (size_t)S * S);
            dirty_lights.push_back(i);
        }
        map.enabled = map.cube = true;
        map.bias = shadow_map.bias;
        map.view_to_light = Mat4({1,0,0,-p.x}, {0,1,0,-p.y}, {0,0,1,-p.z}, {0,0,0,1}) * inv;
        shadow_views[i].shadow = &map;
        shadow_views[i].precompute_shadow();
    }
    if (dirty_lights.empty()) return;
    const int faces = (int)dirty_lights.size() * 6;
    const int workers_count = num_threads + 1;
    shadow_num_strips = faces * std::clamp((workers_count + faces - 1) / faces, 1, S / 8);
    if ((int)worker_geoms.size() < workers_count) worker_geoms.resize(workers_count);
    shadow_strip_idx.store(0, std::memory_order_relaxed);
    if (running && num_threads > 0)
        dispatch_phase(WorkerPhase::SHADOW_MAP, [&] { run_shadow_slice(num_threads); });
    else
        run_shadow_slice(0);
    for (size_t i : dirty_lights) shadow_caches[i].valid = true;
}
void Renderer::set_ssao(bool enabled, float radius, float strength, int samples) {
    radius = std::isfinite(radius) ? std::clamp(radius, 0.001f, 1e5f) : 1.5f;
    strength = std::isfinite(strength) ? std::clamp(strength, 0.0f, 4.0f) : 1.0f;
    samples = std::clamp(samples, 4, 32);
    enabled = enabled && strength > 0;
    if (ssao_enabled != enabled || radius != ao_radius || strength != ao_strength || samples != ao_samples)
        screen.reset_taa();
    ssao_enabled = enabled; ao_radius = radius; ao_strength = strength; ao_samples = samples;
    if (!enabled) { ao_visibility.clear(); ao_depth.clear(); ao_raw.clear(); ao_opacity.clear(); }
}

// Reuse this frame’s clipped triangles and tile bins. No extra vertex transform,
// history lag or reprojection holes; cutouts use their perspective-correct UV.
void Renderer::ao_depth_tile(int index) {
    const auto& t = tiles[index];
    const Tile clip{ t.x_start * frame_scale, t.x_end * frame_scale,
                     t.y_start * frame_scale, t.y_end * frame_scale };
    const int stride = frame_eff_w;
    for (int y = clip.y_start; y < clip.y_end; ++y) {
        std::fill_n(ao_depth.data() + (size_t)y * stride + clip.x_start, clip.x_end - clip.x_start, 0.0f);
        if (!ao_opacity.empty())
            std::fill_n(ao_opacity.data() + (size_t)y * stride + clip.x_start, clip.x_end - clip.x_start, 1.0f);
    }
    for (int part = 0; part < active_geom_slices; ++part) {
        const auto& g = worker_geoms[part];
        for (int id : g.tile_bins[index]) {
            const auto& d = g.tris.data[id];
            const auto& b = g.tris.batches[g.tris.batch_id[id]];
            RasterEdges e;
            if (!e.setup_bounds(clip, {d.x0,d.y0}, {d.x1,d.y1}, {d.x2,d.y2})) continue;
            const float a = d.iz0 * e.inv_area, b1 = d.iz1 * e.inv_area, c = d.iz2 * e.inv_area;
            const float dx = e.dw0_dx * a + e.dw1_dx * b1 + e.dw2_dx * c;
            const float dy = e.dw0_dy * a + e.dw1_dy * b1 + e.dw2_dy * c;
            float row = e.w0_row * a + e.w1_row * b1 + e.w2_row * c;
            const bool alpha = b.has_uv && b.tex && b.tex->has_alpha;
            const auto u0 = e.w0_row, u1 = e.w1_row, u2 = e.w2_row;
            e.bias_coverage();
            const auto bias0 = u0 - e.w0_row, bias1 = u1 - e.w1_row, bias2 = u2 - e.w2_row;
            for (int y = e.min_y; y <= e.max_y; ++y, row += dy) {
                float* z = ao_depth.data() + (size_t)y * stride;
                float* opacity = ao_opacity.empty() ? nullptr : ao_opacity.data() + (size_t)y * stride;
                auto w0 = e.w0_row, w1 = e.w1_row, w2 = e.w2_row;
                float iz = row;
                for (int x = e.min_x; x <= e.max_x; ++x, iz += dx, w0 += e.dw0_dx, w1 += e.dw1_dx, w2 += e.dw2_dx) {
                    if ((w0 | w1 | w2) < 0 || !(iz > z[x])) continue;
                    if (alpha) {
                        const float wa = (w0 + bias0) * a, wb = (w1 + bias1) * b1, wc = (w2 + bias2) * c;
                        float u = (wa * d.u0 + wb * d.u1 + wc * d.u2) / iz;
                        float v = (wa * d.v0 + wb * d.v1 + wc * d.v2) / iz;
                        if (d.tile_id >= 0 && b.has_atlas_tiles) {
                            u = ((d.tile_id & 255) + std::clamp(u - floorf(u), 0.001f, 0.999f)) * b.tile_u_scale;
                            v = ((d.tile_id >> 8) + std::clamp(v - floorf(v), 0.001f, 0.999f)) * b.tile_v_scale;
                        }
                        if (b.tex->sample_alpha_lod(u, v, 0) < b.tex->alpha_cutoff) continue;
                    }
                    z[x] = iz;
                    if (opacity) opacity[x] = d.ao_opacity * (1.0f / 255.0f);
                }
                e.w0_row += e.dw0_dy; e.w1_row += e.dw1_dy; e.w2_row += e.dw2_dy;
            }
        }
    }
}

void Renderer::build_ssao() {
    const int w = frame_eff_w, h = frame_eff_h;
    const size_t pixels = (size_t)w * h;
    ao_depth.resize(pixels); ao_raw.resize(pixels); ao_visibility.resize(pixels);
    const bool thin = std::any_of(visible_mesh_order.begin(), visible_mesh_order.end(),
        [&](int index) { return !meshes[index].face_ao_opacity.empty(); });
    if (thin) ao_opacity.resize(pixels);
    else ao_opacity.clear();
    parallel_rows((int)tiles.size(), [&](int first, int last) {
        for (int i = first; i < last; ++i) ao_depth_tile(i);
    });
    // A deterministic spiral in view-space units. Alternate its orientation to
    // decorrelate neighbouring pixels without introducing temporal noise.
    Vec2f kernel[32];
    for (int k = 0; k < ao_samples; ++k) {
        const float t = (k + 0.5f) / ao_samples;
        const float angle = k * 2.39996323f, r = 0.08f + 0.92f * t * t;
        kernel[k] = {r * cosf(angle), r * sinf(angle)};
    }
    const float fx = camera.n * w / camera.width, fy = camera.n * h;
    const float inv_fx = 1.0f / fx, inv_fy = 1.0f / fy;
    const float radius2 = ao_radius * ao_radius;
    auto slope = [](float minus, float q, float plus) {
        if (!(minus > 0)) return plus > 0 ? plus - q : 0.0f;
        if (!(plus > 0)) return q - minus;
        return fabsf(q - minus) < fabsf(plus - q) ? q - minus : plus - q;
    };
#if RENDER_ENGINE_HAS_AVX2
    // Eight adjacent pixels sample different depths. Mask gathers before reading;
    // clamp neither coordinates nor depth at a silhouette or at the image border.
    const auto v = [](float f) { return _mm256_set1_ps(f); };
    auto slope8 = [&](const __m256& left, const __m256& center, const __m256& right) {
        const auto l = _mm256_sub_ps(center, left), r = _mm256_sub_ps(right, center);
        const auto abs_l = _mm256_andnot_ps(v(-0.0f), l), abs_r = _mm256_andnot_ps(v(-0.0f), r);
        const auto diff = _mm256_blendv_ps(r, l, _mm256_cmp_ps(abs_l, abs_r, _CMP_LT_OQ));
        const auto has_left = _mm256_cmp_ps(left,v(0),_CMP_GT_OQ);
        const auto has_right = _mm256_cmp_ps(right,v(0),_CMP_GT_OQ);
        return _mm256_blendv_ps(_mm256_and_ps(has_right,r), _mm256_blendv_ps(l,diff,has_right), has_left);
    };
    auto sample8 = [&](int x, int y, size_t i) {
        const float* p = ao_depth.data() + i;
        const auto q = _mm256_loadu_ps(p);
        const auto live = _mm256_cmp_ps(q, v(0), _CMP_GT_OQ);
        if (!_mm256_movemask_ps(live)) { _mm256_storeu_ps(ao_raw.data()+i,v(1)); return; }
        const auto z = _mm256_div_ps(v(1),_mm256_max_ps(q,v(1e-20f)));
        const auto gx = slope8(_mm256_loadu_ps(p-1), q, _mm256_loadu_ps(p+1));
        const auto gy = slope8(_mm256_loadu_ps(p-w), q, _mm256_loadu_ps(p+w));
        const auto xx = _mm256_add_epi32(_mm256_set1_epi32(x), _mm256_setr_epi32(0,1,2,3,4,5,6,7));
        const auto rx = _mm256_mul_ps(_mm256_add_ps(_mm256_cvtepi32_ps(xx),v(0.5f-w*0.5f)),v(inv_fx));
        const auto ry = v((y+0.5f-h*0.5f)*inv_fy);
        const auto nx = _mm256_mul_ps(gx,v(fx)), ny = _mm256_mul_ps(gy,v(fy));
        const auto nz = _mm256_sub_ps(_mm256_sub_ps(q,_mm256_mul_ps(nx,rx)),_mm256_mul_ps(ny,ry));
        auto length2 = [](const __m256& a,const __m256& b,const __m256& c) {
            return _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(a,a), _mm256_mul_ps(b,b)), _mm256_mul_ps(c,c));
        };
        const auto inv_n = _mm256_rsqrt_ps(_mm256_add_ps(length2(nx,ny,nz),v(1e-20f)));
        const auto sx = _mm256_min_ps(_mm256_mul_ps(q,v(ao_radius*fx)),v(96));
        const auto sy = _mm256_min_ps(_mm256_mul_ps(q,v(ao_radius*fy)),v(96));
        auto sum = v(0);
        for (int k = 0; k < ao_samples; ++k) {
            const auto u = v(kernel[k].u), t = v(kernel[k].v);
            const auto dx = _mm256_cvtps_epi32(_mm256_mul_ps(sx, _mm256_blend_ps(u,_mm256_sub_ps(v(0),t),0xaa)));
            const auto dy = _mm256_cvtps_epi32(_mm256_mul_ps(sy, _mm256_blend_ps(t,u,0xaa)));
            const auto tx = _mm256_add_epi32(xx,dx), ty = _mm256_add_epi32(_mm256_set1_epi32(y),dy);
            auto valid = _mm256_and_si256(_mm256_cmpgt_epi32(_mm256_set1_epi32(w),tx),
                                          _mm256_cmpgt_epi32(_mm256_set1_epi32(h),ty));
            valid = _mm256_andnot_si256(_mm256_srai_epi32(_mm256_or_si256(tx,ty),31),valid);
            const auto idx = _mm256_add_epi32(tx,_mm256_mullo_epi32(ty,_mm256_set1_epi32(w)));
            const auto other = _mm256_mask_i32gather_ps(v(0),ao_depth.data(),idx,
                _mm256_and_ps(live,_mm256_castsi256_ps(valid)),4);
            const auto du = _mm256_cvtepi32_ps(dx), dv = _mm256_cvtepi32_ps(dy);
            const auto predicted = _mm256_add_ps(_mm256_add_ps(q,_mm256_mul_ps(du,gx)),_mm256_mul_ps(dv,gy));
            const auto elevation = _mm256_sub_ps(other,predicted);
            const auto higher = _mm256_cmp_ps(other,_mm256_max_ps(v(0),predicted),_CMP_GT_OQ);
            if (!_mm256_movemask_ps(higher)) continue;
            const auto zs = _mm256_div_ps(v(1),_mm256_max_ps(other,v(1e-20f)));
            const auto dz = _mm256_sub_ps(zs,z);
            const auto vx = _mm256_add_ps(_mm256_mul_ps(rx,dz),_mm256_mul_ps(_mm256_mul_ps(du,v(inv_fx)),zs));
            const auto vy = _mm256_add_ps(_mm256_mul_ps(ry,dz),_mm256_mul_ps(_mm256_mul_ps(dv,v(inv_fy)),zs));
            const auto d2 = length2(vx,vy,dz);
            const auto use = _mm256_and_ps(higher,_mm256_cmp_ps(d2,v(radius2),_CMP_LT_OQ));
            const auto inv_d = _mm256_rsqrt_ps(_mm256_add_ps(d2,v(1e-12f)));
            const auto cos_angle = _mm256_mul_ps(_mm256_mul_ps(elevation,zs),_mm256_mul_ps(inv_n,inv_d));
            const auto falloff = _mm256_sub_ps(v(1),_mm256_mul_ps(d2,v(1.0f/radius2)));
            auto contrib = _mm256_mul_ps(_mm256_max_ps(v(0),_mm256_sub_ps(cos_angle,v(0.035f))),falloff);
            if (thin) {
                const auto weight = _mm256_mask_i32gather_ps(v(0), ao_opacity.data(), idx, use, 4);
                contrib = _mm256_mul_ps(contrib, weight);
            }
            sum = _mm256_add_ps(sum,_mm256_and_ps(use,contrib));
        }
        const auto dark = _mm256_mul_ps(sum,v(2.4f*ao_strength/ao_samples));
        _mm256_storeu_ps(ao_raw.data()+i,_mm256_max_ps(v(0.12f),_mm256_sub_ps(v(1),dark)));
    };
#endif
    parallel_rows(h, [&](int first, int last) {
        for (int y = first; y < last; ++y) for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
#if RENDER_ENGINE_HAS_AVX2
            if (x > 0 && x + 8 < w && y > 0 && y + 1 < h && ((x ^ y) & 1) == 0) {
                sample8(x, y, i);
                x += 7;
                continue;
            }
#endif
            const float q = ao_depth[i];
            ao_raw[i] = 1.0f;
            if (!(q > 0) || !std::isfinite(q)) continue;
            const float z = 1.0f / q;
            const float rx = (x + 0.5f - w * 0.5f) * inv_fx, ry = (y + 0.5f - h * 0.5f) * inv_fy;
            // Inverse depth is affine on a projected plane. Use the closer of
            // the two one-sided derivatives to avoid crossing silhouettes.
            const float gx = slope(x ? ao_depth[i-1] : 0, q, x+1 < w ? ao_depth[i+1] : 0);
            const float gy = slope(y ? ao_depth[i-w] : 0, q, y+1 < h ? ao_depth[i+w] : 0);
            const float nx = gx * fx, ny = gy * fy, nz = q - nx * rx - ny * ry;
            const float inv_n = fast_rsqrt(nx*nx + ny*ny + nz*nz + 1e-20f);
            const float sx = std::min(ao_radius * fx * q, 96.0f);
            const float sy = std::min(ao_radius * fy * q, 96.0f);
            const bool rotate = (x ^ y) & 1;
            float sum = 0.0f;
            for (int k = 0; k < ao_samples; ++k) {
                const int dx = fast_round_to_int(sx * (rotate ? -kernel[k].v : kernel[k].u));
                const int dy = fast_round_to_int(sy * (rotate ?  kernel[k].u : kernel[k].v));
                if ((!dx && !dy) || (unsigned)(x+dx) >= (unsigned)w || (unsigned)(y+dy) >= (unsigned)h) continue;
                const size_t j = (size_t)(y+dy)*w + (x+dx);
                const float other = ao_depth[j];
                const float elevation = other - (q + dx * gx + dy * gy);
                if (!(other > 0 && elevation > 0)) continue;
                const float zs = 1.0f / other, dz = zs - z;
                const float vx = rx*dz + dx*inv_fx*zs, vy = ry*dz + dy*inv_fy*zs;
                const float dist2 = vx*vx + vy*vy + dz*dz;
                if (!(dist2 < radius2)) continue;
                const float cosine = elevation * zs * inv_n * fast_rsqrt(dist2 + 1e-12f);
                const float weight = thin ? ao_opacity[j] : 1.0f;
                sum += std::max(0.0f, cosine - 0.035f) * (1.0f - dist2 / radius2) * weight;
            }
            ao_raw[i] = std::max(0.12f, 1.0f - sum * (2.4f * ao_strength / ao_samples));
        }
    });
    // Depth-aware cross filter: never spread a dark contact over a sky pixel.
#if RENDER_ENGINE_HAS_AVX2
    auto filter8 = [&](size_t i) {
        const auto q = _mm256_loadu_ps(ao_depth.data() + i);
        const auto live = _mm256_cmp_ps(q, v(0), _CMP_GT_OQ);
        if (!_mm256_movemask_ps(live)) {
            _mm256_storeu_ps(ao_visibility.data() + i, v(1));
            return;
        }
        const auto range = _mm256_mul_ps(_mm256_mul_ps(v(0.18f * ao_radius), q), q);
        const auto inv_range = _mm256_div_ps(v(1), _mm256_max_ps(range, v(1e-12f)));
        auto total = _mm256_mul_ps(v(2), _mm256_loadu_ps(ao_raw.data() + i));
        auto weight = v(2);
        auto tap = [&](size_t j) {
            const auto depth = _mm256_loadu_ps(ao_depth.data() + j);
            const auto diff = _mm256_andnot_ps(v(-0.0f), _mm256_sub_ps(q, depth));
            const auto f = _mm256_max_ps(_mm256_sub_ps(v(1), _mm256_mul_ps(diff, inv_range)), v(0));
            const auto valid = _mm256_and_ps(f, _mm256_cmp_ps(depth, v(0), _CMP_GT_OQ));
            total = _mm256_add_ps(total, _mm256_mul_ps(valid, _mm256_loadu_ps(ao_raw.data() + j)));
            weight = _mm256_add_ps(weight, valid);
        };
        tap(i-1); tap(i+1); tap(i-w); tap(i+w);
        auto visibility = _mm256_div_ps(total, weight);
        if (thin) {
            const auto opacity = _mm256_loadu_ps(ao_opacity.data() + i);
            const auto attenuated = _mm256_sub_ps(v(1), _mm256_mul_ps(_mm256_sub_ps(v(1), visibility), opacity));
            visibility = _mm256_blendv_ps(visibility, attenuated, _mm256_cmp_ps(opacity, v(1), _CMP_LT_OQ));
        }
        _mm256_storeu_ps(ao_visibility.data() + i, _mm256_blendv_ps(v(1), visibility, live));
    };
#endif
    parallel_rows(h, [&](int first, int last) {
        for (int y = first; y < last; ++y) for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
#if RENDER_ENGINE_HAS_AVX2
            if (x > 0 && x + 8 < w && y > 0 && y + 1 < h) {
                filter8(i);
                x += 7;
                continue;
            }
#endif
            const float q = ao_depth[i];
            if (!(q > 0)) { ao_visibility[i] = 1.0f; continue; }
            float total = 2.0f * ao_raw[i], weight = 2.0f;
            const float inv_range = 1.0f / std::max(1e-12f, 0.18f * ao_radius * q * q);
            auto tap = [&](size_t j) {
                if (!(ao_depth[j] > 0)) return;
                const float f = std::max(0.0f, 1.0f - fabsf(q - ao_depth[j]) * inv_range);
                total += f * ao_raw[j]; weight += f;
            };
            if (x) tap(i-1);
            if (x+1 < w) tap(i+1);
            if (y) tap(i-w);
            if (y+1 < h) tap(i+w);
            const float visibility = total / weight;
            // Thin crossed foliage transmits ambient light even at ground contact.
            // Apply once after filtering so a solid neighbour cannot blacken the blade.
            ao_visibility[i] = thin && ao_opacity[i] < 1.0f
                ? 1.0f - (1.0f - visibility) * ao_opacity[i] : visibility;
        }
    });
    frame_fx.screen_ao = ao_visibility.data();
    frame_fx.ao_stride = w;
}

void
Renderer::render_frame() {
    if (screen.width <= 0 || screen.height <= 0) return;
    if (!(camera.n > 0 && camera.f > camera.n && camera.width > 0))
        throw std::invalid_argument("Expected 0 < camera.n < camera.f and positive camera.width");
    if (screen.width > 1048576 || screen.height > 1048576 ||
        (int64_t)screen.width * screen.height > std::numeric_limits<int>::max() / 4)
        throw std::length_error("Frame exceeds rasterizer limits");
    const size_t pc = (size_t)screen.width * (size_t)screen.height;
    const bool resized = prev_width != screen.width || prev_height != screen.height;
    if (pc != screen.buffer.size() || pc != screen.z_buffer.size()) {
        screen.buffer.resize(pc);
        screen.z_buffer.resize(pc);
    }
    const bool lens_changed = resized || camera.n != prev_near || camera.f != prev_far || camera.width != prev_aspect;
    const bool camera_changed = lens_changed || camera.pos.x != prev_cam_pos.x || camera.pos.y != prev_cam_pos.y ||
        camera.pos.z != prev_cam_pos.z || camera.a_x != prev_cam_ax || camera.a_y != prev_cam_ay;
    prev_width = screen.width; prev_height = screen.height;
    prev_cam_pos = camera.pos; prev_cam_ax = camera.a_x; prev_cam_ay = camera.a_y;
    prev_near = camera.n; prev_far = camera.f; prev_aspect = camera.width;
    // No previous-frame depth consumer when the camera moves without TAA or shadows.
    // In that case skip shared opacity-map hashing, but still refresh mutable geometry.
    const bool need_coverage_hash = shadow_map.enabled || aa_mode == AA::TAA || !camera_changed;
    const uint64_t current = compute_scene_hash(need_coverage_hash);
    const bool geometry_changed = current != hiz_scene_hash;
    hiz_scene_hash = current;
    // Jitter changes coverage even when the scene is static. Never reuse those depth cells.
    hiz_cam_static = !camera_changed && !geometry_changed && aa_mode != AA::TAA && !hiz_buffer.empty();
    track_motion = false;
    if (aa_mode == AA::TAA) {
        bool relit = prev_lights.size() != lights.size();
        prev_lights.resize(lights.size());
        for (size_t i = 0; i < lights.size(); ++i) {
            const auto& old = prev_lights[i];
            const auto& now = lights[i];
            relit |= old.pos.x != now.pos.x || old.pos.y != now.pos.y || old.pos.z != now.pos.z ||
                     old.intensity != now.intensity || !(old.color == now.color);
            prev_lights[i] = now;
        }
        if (lens_changed) screen.reset_taa();
        taa_relit = relit;
        if (!camera_changed && !geometry_changed && !lens_changed && !relit && screen.get_taa_frame_count() > 0)
            ++taa_static_frames;
        else
            taa_static_frames = 0;
        prev_meshes.resize(meshes.size());
        moving_positions.assign(meshes.size(), nullptr);
        // Project only moved objects into the previous view. Static geometry
        // uses the cheaper camera-only reprojection path.
        if (geometry_changed && screen.get_taa_frame_count()) {
            for (size_t i = 0; i < meshes.size(); ++i) {
                auto& old = prev_meshes[i];
                if (old.hash == meshes.geometry_hash(i) || old.positions.size() != meshes[i].vertices.size()) continue;
                for (auto& v : old.positions) {
                    v.w = 1;
                    v = taa_prev_view * v;
                }
                moving_positions[i] = old.positions.data();
                track_motion = true;
            }
        }
        if (track_motion) screen.motion_hits.assign(pc, nullptr);
        else screen.motion_hits.clear();
        taa_jitter = (taa_static_frames >= 16) ? Vec2f{} : Screen::halton_jitter(screen.get_taa_frame_count() % 16 + 1);
        camera.set_jitter(taa_jitter.u, taa_jitter.v);
    } else {
        taa_static_frames = 0;
        camera.set_jitter(0, 0);
    }

    using Clock = std::chrono::steady_clock;
    auto prof_now = [&]() -> Clock::time_point {
        return profiling_enabled ? Clock::now() : Clock::time_point{};
    };
    auto prof_ms = [&](Clock::time_point a, Clock::time_point b) -> double {
        return profiling_enabled ? std::chrono::duration<double, std::milli>(b - a).count() : 0.0;
    };
    if (profiling_enabled)
        last_profile = FrameProfile{};

    auto tp0 = prof_now();
    frame_vm = build_view_matrix();
    frustum_cull(frame_vm);
    prepare_frame(frame_vm);
    auto tp1 = prof_now();
    last_profile.cull_ms = prof_ms(tp0, tp1);
    if (shadow_map.enabled)
        render_shadow_map();
    auto tp2 = prof_now();
    last_profile.shadow_ms = prof_ms(tp1, tp2);

    // Precompute per-frame RenderEffects ONCE (instead of repeating per tile)
    frame_fx = RenderEffects{};
    frame_fx.fog = fog_cfg.enabled ? &fog_cfg : nullptr;
    if (!shadow_views.empty()) {
        frame_fx.shadow = shadow_views[0].shadow;
        frame_fx.shadow_views = shadow_views.data();
        frame_fx.shadow_count = shadow_views.size();
    }
    frame_fx.tone_mapping = tone_mapping_enabled;
    frame_fx.dithering = dithering_enabled;
    frame_fx.ibl = (ibl_enabled && ibl_env) ? ibl_env.get() : nullptr;
    frame_fx.exposure = hdr_exposure;
    frame_fx.set_view_matrix(frame_vm);
    frame_fx.precompute_fog();
    if (frame_fx.shadow)
        frame_fx.precompute_shadow();
    frame_fx_ptr = &frame_fx;

    frame_scale = screen.SSAA ? 2 : 1;
    frame_eff_w = screen.width * frame_scale;
    frame_eff_h = screen.height * frame_scale;

    if (cached_tile_w != screen.width || cached_tile_h != screen.height || tiles.empty()) {
        const int total_workers = num_threads + 1;
        const int target_tiles = std::clamp(total_workers * 16, 64, 512);
        float aspect = (float)screen.width / (float)screen.height;
        tile_cols = std::max(1, (int)ceilf(sqrtf((float)target_tiles * aspect)));
        tile_rows = std::max(1, (target_tiles + tile_cols - 1) / tile_cols);
        const int raw_tw = std::max(1, (screen.width + tile_cols - 1) / tile_cols);
        const int raw_th = std::max(1, (screen.height + tile_rows - 1) / tile_rows);
        // Align tiles to 8x8 Hi-Z cell boundaries so each tile builds its own Hi-Z cells in parallel with zero races!
        tile_w = std::max(8, (raw_tw + 7) & ~7);
        tile_h = std::max(8, (raw_th + 7) & ~7);
        tile_cols = (screen.width + tile_w - 1) / tile_w;
        tile_rows = (screen.height + tile_h - 1) / tile_h;
        tiles.clear();
        tiles.reserve((size_t)tile_cols * (size_t)tile_rows);
        for (int r = 0; r < tile_rows; ++r) {
            int y0 = r * tile_h, y1 = std::min(y0 + tile_h, screen.height);
            for (int c = 0; c < tile_cols; ++c) {
                int x0 = c * tile_w, x1 = std::min(x0 + tile_w, screen.width);
                tiles.push_back(Tile{ x0, x1, y0, y1 });
            }
        }
        cached_tile_w = screen.width;
        cached_tile_h = screen.height;
    }

    // Prepare Hi-Z buffer BEFORE tile rasterization so workers write disjoint 8x8 cells in parallel
    hiz_w = std::max(1, (screen.width + 7) / 8);
    hiz_h = std::max(1, (screen.height + 7) / 8);
    if (hiz_buffer.size() != (size_t)hiz_w * (size_t)hiz_h)
        hiz_buffer.assign((size_t)hiz_w * (size_t)hiz_h, 0.0f);

    // Build triangle-count-balanced Front-to-Back geometry slice boundaries
    auto build_geom_slices = [&](int slices) {
        geom_slice_bounds.resize((size_t)slices + 1);
        const int n_vis = (int)visible_mesh_order.size();
        geom_slice_bounds[0] = 0;
        geom_slice_bounds[(size_t)slices] = n_vis;
        if (slices <= 1 || n_vis == 0) {
            for (int s = 1; s < slices; ++s) geom_slice_bounds[(size_t)s] = n_vis;
            return;
        }
        size_t total_tris = 0;
        for (int mi : visible_mesh_order)
            total_tris += std::max<size_t>(1, meshes[(size_t)mi].indices.size() / 3);
        size_t cum = 0;
        int cur_s = 1;
        for (int i = 0; i < n_vis && cur_s < slices; ++i) {
            const size_t cost = std::max<size_t>(1, meshes[(size_t)visible_mesh_order[(size_t)i]].indices.size() / 3);
            while (cur_s < slices && cum + cost / 2 >= total_tris * (size_t)cur_s / (size_t)slices) {
                geom_slice_bounds[(size_t)cur_s++] = i;
            }
            cum += cost;
        }
        while (cur_s < slices) {
            geom_slice_bounds[(size_t)cur_s] = n_vis;
            ++cur_s;
        }
    };

    auto tp3 = prof_now();
    const int total_workers = num_threads + 1;
    split_single_mesh = num_threads > 0 && visible_mesh_order.size() == 1 &&
        meshes[(size_t)visible_mesh_order.front()].indices.size() / 3 >= 2048;
    active_geom_slices = (visible_mesh_order.size() >= 2 || split_single_mesh) ? total_workers : 1;
    if ((int)worker_geoms.size() < active_geom_slices) worker_geoms.resize(active_geom_slices);
    if (split_single_mesh) run_geom_slice(-1); // Project once before sharing the streams.
    else build_geom_slices(active_geom_slices);
    if (active_geom_slices > 1)
        dispatch_phase(WorkerPhase::GEOM_BIN, [&] { run_geom_slice(num_threads); });
    else
        run_geom_slice(0);
    auto tp4 = prof_now();
    last_profile.geom_bin_ms = prof_ms(tp3, tp4);
    if (ssao_enabled) build_ssao();
    auto raster_start = prof_now();
    last_profile.ssao_ms = ssao_enabled ? prof_ms(tp4, raster_start) : 0.0;
    if (num_threads > 0) {
        // Start dense tiles first: a heavy final tile would otherwise stall every worker.
        tile_queue.resize(tiles.size());
        for (size_t i = 0; i < tiles.size(); ++i) {
            size_t cost = 0;
            for (int j = 0; j < active_geom_slices; ++j)
                cost += worker_geoms[(size_t)j].tile_bins[i].size();
            tile_queue[i] = {cost, (int)i};
        }
        std::sort(tile_queue.begin(), tile_queue.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        tile_index.store(0, std::memory_order_relaxed);
        dispatch_phase(WorkerPhase::RASTERIZE, [&] {
            int ti;
            while ((ti = tile_index.fetch_add(1, std::memory_order_relaxed)) < (int)tiles.size())
                render_tile(tile_queue[ti].second, tiles[tile_queue[ti].second], main_ts);
        });
    } else {
        for (int ti = 0; ti < (int)tiles.size(); ++ti) render_tile(ti, tiles[ti], main_ts);
    }
    last_profile.raster_ms = prof_ms(raster_start, prof_now());
    last_profile.hiz_ms = 0.0; // Hi-Z is now built in parallel inside render_tile()

    composite_frame();
}

void
Renderer::frustum_cull(const Mat4& vm) {
    size_t n = meshes.size();
    visible_depth_order.clear();
    visible_mesh_order.clear();
    if (!n)
        return;
    visible_depth_order.reserve(n);
    const float cn = camera.n, cf = camera.f, asp = camera.width, i2n = 1.0f / (2.0f * cn);
    const float tan_x = asp * i2n;
    const float tan_y = i2n;
    const float sec_x = sqrtf(1.0f + tan_x * tan_x);
    const float sec_y = sqrtf(1.0f + tan_y * tan_y);

    // Precompute absolute world-space frustum plane normals for exact AABB-vs-frustum testing
    const Vec4& r0 = vm.row(0);
    const Vec4& r1 = vm.row(1);
    const Vec4& r2 = vm.row(2);
    const float azx = fabsf(r2.x), azy = fabsf(r2.y), azz = fabsf(r2.z);
    const float rx = fabsf(r0.x - tan_x * r2.x), ry = fabsf(r0.y - tan_x * r2.y), rz = fabsf(r0.z - tan_x * r2.z);
    const float lx = fabsf(-r0.x - tan_x * r2.x), ly = fabsf(-r0.y - tan_x * r2.y), lz = fabsf(-r0.z - tan_x * r2.z);
    const float tx = fabsf(r1.x - tan_y * r2.x), ty = fabsf(r1.y - tan_y * r2.y), tz = fabsf(r1.z - tan_y * r2.z);
    const float bx = fabsf(-r1.x - tan_y * r2.x), by = fabsf(-r1.y - tan_y * r2.y), bz = fabsf(-r1.z - tan_y * r2.z);

    for (size_t i = 0; i < n; i++) {
        const auto& m = meshes[i];
        float cz_sort = 0.0f;
        if (m.has_aabb && m.vx.size() == m.vertices.size()) {
            const float acx = 0.5f * (m.aabb_min.x + m.aabb_max.x);
            const float acy = 0.5f * (m.aabb_min.y + m.aabb_max.y);
            const float acz = 0.5f * (m.aabb_min.z + m.aabb_max.z);
            const float hx = 0.5f * (m.aabb_max.x - m.aabb_min.x);
            const float hy = 0.5f * (m.aabb_max.y - m.aabb_min.y);
            const float hz = 0.5f * (m.aabb_max.z - m.aabb_min.z);
            const float vcx = r0.x * acx + r0.y * acy + r0.z * acz + r0.w;
            const float vcy = r1.x * acx + r1.y * acy + r1.z * acz + r1.w;
            const float vcz = r2.x * acx + r2.y * acy + r2.z * acz + r2.w;
            const float ez = azx * hx + azy * hy + azz * hz;
            if (vcz + ez < cn || vcz - ez > cf)
                continue;
            if (vcx - vcz * tan_x > rx * hx + ry * hy + rz * hz)
                continue;
            if (-vcx - vcz * tan_x > lx * hx + ly * hy + lz * hz)
                continue;
            if (vcy - vcz * tan_y > tx * hx + ty * hy + tz * hz)
                continue;
            if (-vcy - vcz * tan_y > bx * hx + by * hy + bz * hz)
                continue;
            if (hiz_cam_static && m.bounding_radius > 0.0f) {
                const float r_box = sqrtf(hx * hx + hy * hy + hz * hz);
                if (hiz_test(vcx, vcy, vcz, r_box))
                    continue;
            }
            cz_sort = vcz;
        } else {
            Vec4 cc = vm * m.center;
            float cx = cc.x, cy = cc.y, cz = cc.z;
            float r = m.bounding_radius;
            if (r > 0.0f) {
                if (cz + r < cn || cz - r > cf)
                    continue;
                const float hw = cz * tan_x + r * sec_x;
                if (cx > hw || cx < -hw)
                    continue;
                const float hh = cz * tan_y + r * sec_y;
                if (cy > hh || cy < -hh)
                    continue;
                if (hiz_cam_static && hiz_test(cx, cy, cz, r))
                    continue;
            }
            cz_sort = cz;
        }
        if (std::isfinite(cz_sort)) visible_depth_order.emplace_back(cz_sort, (int)i);
    }
    // Front-to-Back sort for Early-Z rejection during tile rasterization
    std::sort(visible_depth_order.begin(), visible_depth_order.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    visible_mesh_order.reserve(visible_depth_order.size());
    for (const auto& kv : visible_depth_order)
        visible_mesh_order.push_back(kv.second);
}

void
Renderer::prepare_frame(const Mat4& vm) {
    frame_lights.resize(lights.size());
    for (size_t i = 0; i < lights.size(); ++i) {
        frame_lights[i] = lights[i];
        frame_lights[i].pos = vm * lights[i].pos;
    }
    if (ibl_enabled && !ibl_env) {
        for (int mi : visible_mesh_order) {
            if (meshes[(size_t)mi].material.pbr) {
                ibl_env = EnvironmentIBL::Studio(ibl_intensity);
                break;
            }
        }
    }
}

static inline Color
pack_rgb8(int r, int g, int b) {
    return ((Color)std::clamp(r, 0, 255) << 16) |
           ((Color)std::clamp(g, 0, 255) << 8) |
           (Color)std::clamp(b, 0, 255);
}

static inline Color
xray_heatmap(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    // Scientific 5-stop Turbo-inspired ramp: deep navy -> cyan -> emerald -> amber -> white-hot
    static constexpr float kStops[5][3] = {
        {  20.0f,  28.0f,  95.0f },
        {  32.0f, 185.0f, 225.0f },
        {  85.0f, 235.0f, 130.0f },
        { 250.0f, 190.0f,  45.0f },
        { 255.0f, 250.0f, 240.0f },
    };
    const float scaled = t * 4.0f;
    const int idx = std::min(3, (int)scaled);
    const float frac = scaled - (float)idx;
    return pack_rgb8(
        (int)(kStops[idx][0] + (kStops[idx + 1][0] - kStops[idx][0]) * frac),
        (int)(kStops[idx][1] + (kStops[idx + 1][1] - kStops[idx][1]) * frac),
        (int)(kStops[idx][2] + (kStops[idx + 1][2] - kStops[idx][2]) * frac));
}

void
Renderer::apply_debug_view() {
    const int w = screen.width, h = screen.height;
    if (w <= 0 || h <= 0 || screen.buffer.size() != (size_t)w * (size_t)h)
        return;

    switch (debug_view_mode) {
        case DebugView::Depth: {
            if (screen.z_buffer.size() != (size_t)w * (size_t)h) return;
            const float n = std::max(0.05f, camera.n);
            parallel_rows(h, [&](int a, int b) {
                for (int y = a; y < b; ++y) {
                    const float* zr = screen.z_buffer.data() + (size_t)y * (size_t)w;
                    Color* dst = screen.buffer.data() + (size_t)y * (size_t)w;
                    for (int x = 0; x < w; ++x) {
                        const float iz = zr[x];
                        if (!(iz > 0.0f)) { dst[x] = 0x0A0E16u; continue; }
                        const float norm = std::pow(std::clamp(iz * n * 1.4f, 0.0f, 1.0f), 0.42f);
                        dst[x] = xray_heatmap(norm);
                    }
                }
            });
            break;
        }
        case DebugView::SSAO: {
            const int sc = std::max(1, frame_scale);
            const int ao_w = std::max(1, frame_eff_w ? frame_eff_w : w * sc);
            const int ao_h = std::max(1, frame_eff_h ? frame_eff_h : h * sc);
            const bool valid_ao = ssao_enabled && ao_visibility.size() == (size_t)ao_w * (size_t)ao_h;
            const bool valid_z = screen.z_buffer.size() == (size_t)w * (size_t)h;
            parallel_rows(h, [&](int a, int b) {
                for (int y = a; y < b; ++y) {
                    Color* dst = screen.buffer.data() + (size_t)y * (size_t)w;
                    const float* zr = valid_z ? screen.z_buffer.data() + (size_t)y * (size_t)w : nullptr;
                    const int ay = std::clamp(y * sc, 0, ao_h - 1);
                    const float* ar = valid_ao ? ao_visibility.data() + (size_t)ay * (size_t)ao_w : nullptr;
                    for (int x = 0; x < w; ++x) {
                        if (zr && !(zr[x] > 0.0f)) { dst[x] = 0x101824u; continue; }
                        const float v = ar ? std::clamp(ar[std::min(ao_w - 1, x * sc)], 0.0f, 1.0f) : 1.0f;
                        // Boost contact contrast cleanly for terminal legibility
                        const float c = std::pow(v, 1.35f);
                        dst[x] = pack_rgb8((int)(c * 240.0f), (int)(c * 246.0f), (int)(c * 252.0f));
                    }
                }
            });
            break;
        }
        case DebugView::Motion: {
            const bool has_vel = (screen.velocity.size() == (size_t)w * (size_t)h);
            const bool has_z = (screen.z_buffer.size() == (size_t)w * (size_t)h);
            const size_t n = (size_t)w * (size_t)h;
            float alpha = 1.0f;
            if (has_vel) {
                const auto now = std::chrono::steady_clock::now();
                const bool reset_vis = (motion_vis_buf.size() != n ||
                                        motion_vis_time == std::chrono::steady_clock::time_point{} ||
                                        std::chrono::duration<float>(now - motion_vis_time).count() > 0.25f);
                if (reset_vis) {
                    motion_vis_buf.resize(n);
                } else {
                    const float dt = std::clamp(std::chrono::duration<float>(now - motion_vis_time).count(), 0.001f, 0.25f);
                    alpha = 1.0f - std::exp(-dt / 0.11f);
                }
                motion_vis_time = now;
            } else {
                motion_vis_buf.clear();
            }
            parallel_rows(h, [&](int a, int b) {
                for (int y = a; y < b; ++y) {
                    Color* dst = screen.buffer.data() + (size_t)y * (size_t)w;
                    const Vec2f* vr = has_vel ? screen.velocity.data() + (size_t)y * (size_t)w : nullptr;
                    Vec2f* mv = has_vel ? motion_vis_buf.data() + (size_t)y * (size_t)w : nullptr;
                    const float* zr = has_z ? screen.z_buffer.data() + (size_t)y * (size_t)w : nullptr;
                    for (int x = 0; x < w; ++x) {
                        if (!vr) {
                            dst[x] = (((x >> 2) ^ (y >> 2)) & 1) ? 0x262D3Du : 0x161B26u;
                            continue;
                        }
                        const Vec2f cur = vr[x];
                        const Vec2f sm = (alpha >= 0.999f)
                            ? cur
                            : Vec2f{ mv[x].u + (cur.u - mv[x].u) * alpha, mv[x].v + (cur.v - mv[x].v) * alpha };
                        mv[x] = sm;
                        const bool has_surf = (zr && zr[x] > 0.0f);
                        if (!has_surf) {
                            // Keep sky calm in Motion X-Ray even though TAA still tracks sky rotation
                            dst[x] = 0x0C1018u;
                            continue;
                        }
                        const float br = 34.0f, bg = 42.0f, bb = 58.0f;
                        const float mag = std::hypotf(sm.u, sm.v);
                        // Continuous deadzone [0.15, 1.95] px/frame eliminates mouse-jitter strobing
                        const float t = std::clamp((mag - 0.15f) / 1.80f, 0.0f, 1.0f);
                        const float mix = t * t * (3.0f - 2.0f * t);
                        if (mix <= 0.0f) {
                            dst[x] = pack_rgb8((int)br, (int)bg, (int)bb);
                            continue;
                        }
                        const float ang = std::atan2(sm.v, sm.u);
                        const float rf = (0.5f + 0.5f * std::cos(ang)) * 255.0f;
                        const float gf = (0.5f + 0.5f * std::cos(ang - 2.094395f)) * 255.0f;
                        const float bf = (0.5f + 0.5f * std::cos(ang + 2.094395f)) * 255.0f;
                        dst[x] = pack_rgb8(
                            (int)(br + (rf - br) * mix),
                            (int)(bg + (gf - bg) * mix),
                            (int)(bb + (bf - bb) * mix));
                    }
                }
            });
            break;
        }
        case DebugView::Edges: {
            if (screen.z_buffer.size() != (size_t)w * (size_t)h) return;
            const bool tall_px = (screen.protocol == TerminalProtocol::Ansi || screen.protocol == TerminalProtocol::AnsiFull);
            parallel_rows(h, [&](int a, int b) {
                for (int y = a; y < b; ++y) {
                    const int yp = std::min(h - 1, y + 1);
                    const float* z0 = screen.z_buffer.data() + (size_t)y * (size_t)w;
                    const float* zp = screen.z_buffer.data() + (size_t)yp * (size_t)w;
                    Color* dst = screen.buffer.data() + (size_t)y * (size_t)w;
                    for (int x = 0; x < w; ++x) {
                        const int xm = std::max(0, x - 1), xp = std::min(w - 1, x + 1);
                        const float c = z0[x];
                        // Match physical edge thickness (~2u under 1:2 ANSI subpixels, ~1u otherwise)
                        const float gx = tall_px
                            ? std::max(std::fabs(z0[xp] - z0[xm]), std::fabs(c - z0[xp]))
                            : std::fabs(c - z0[xp]);
                        const float gy = std::fabs(c - zp[x]);
                        const float denom = tall_px
                            ? std::max({ c, z0[xp], z0[xm], zp[x], 1e-4f })
                            : std::max({ c, z0[xp], zp[x], 1e-4f });
                        const float edge = std::clamp(((gx + gy) / denom) * 4.5f, 0.0f, 1.0f);
                        const float bg = (c > 0.0f) ? 26.0f : 12.0f;
                        dst[x] = pack_rgb8((int)(bg + edge * 20.0f), (int)(bg + edge * 228.0f), (int)(bg + 12.0f + edge * 218.0f));
                    }
                }
            });
            break;
        }
        case DebugView::ShadowMap: {
            const ShadowMap& sm = get_shadow_map(0);
            const int s = sm.size;
            if (!sm.enabled || s <= 0 || sm.depth.empty()) {
                std::fill(screen.buffer.begin(), screen.buffer.end(), 0x161A22u);
                break;
            }
            // Render unfolded 4x3 cubemap cross (+Y / -X +Z +X -Z / -Y) with aspect-matched faces and borders
            const bool tall_px = (screen.protocol == TerminalProtocol::Ansi || screen.protocol == TerminalProtocol::AnsiFull);
            const int cell_y = std::max(4, std::min(tall_px ? (w / 8) : (w / 4), h / 3));
            const int cell_x = tall_px ? (cell_y * 2) : cell_y;
            const int bx_px = tall_px ? 2 : 1;
            const int by_px = 1;
            const int ox = (w - cell_x * 4) / 2;
            const int oy = (h - cell_y * 3) / 2;
            const size_t face_stride = (size_t)s * (size_t)s;
            static constexpr int kFaceMap[3][4] = {
                { -1,  2, -1, -1 }, // +Y
                {  1,  4,  0,  5 }, // -X, +Z, +X, -Z
                { -1,  3, -1, -1 }, // -Y
            };
            parallel_rows(h, [&](int a, int b) {
                for (int y = a; y < b; ++y) {
                    Color* dst = screen.buffer.data() + (size_t)y * (size_t)w;
                    const int gy = (y >= oy) ? ((y - oy) / cell_y) : -1;
                    const int ly = (gy >= 0 && gy < 3) ? (y - oy - gy * cell_y) : -1;
                    for (int x = 0; x < w; ++x) {
                        const int gx = (x >= ox) ? ((x - ox) / cell_x) : -1;
                        const int lx = (gx >= 0 && gx < 4) ? (x - ox - gx * cell_x) : -1;
                        const int face = (gx >= 0 && gx < 4 && gy >= 0 && gy < 3) ? kFaceMap[gy][gx] : -1;
                        if (face < 0 || (!sm.cube && face != 0) || (size_t)(face + 1) * face_stride > sm.depth.size()) {
                            dst[x] = 0x10141Cu;
                            continue;
                        }
                        if (lx < bx_px || ly < by_px || lx >= cell_x - bx_px || ly >= cell_y - by_px) {
                            dst[x] = 0x485870u; // Equal-thickness face frame border
                            continue;
                        }
                        const int sx = std::clamp((lx * s) / cell_x, 0, s - 1);
                        const int sy = std::clamp((ly * s) / cell_y, 0, s - 1);
                        const float iz = sm.depth[(size_t)face * face_stride + (size_t)sy * (size_t)s + (size_t)sx];
                        if (!(iz > 0.0f)) { dst[x] = 0x161E2Au; continue; }
                        const float norm = std::pow(std::clamp(iz * 4.0f, 0.0f, 1.0f), 0.45f);
                        dst[x] = xray_heatmap(norm);
                    }
                }
            });
            break;
        }
        case DebugView::Shaded:
        default:
            break;
    }
}

void
Renderer::composite_layers() {
    screen.clear_overlay();
    if ((!screen.show_fps && hud_text.empty() && overlay_layers.empty()) ||
        screen.width <= 0 || screen.height <= 0 || screen.buffer.empty())
        return;

    if (!overlay_layers.empty()) {
        std::vector<const Layer2D*> sorted;
        sorted.reserve(overlay_layers.size());
        for (const Layer2D* l : overlay_layers)
            if (l && l->visible()) sorted.push_back(l);
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const Layer2D* a, const Layer2D* b) { return a->z() < b->z(); });
        for (const Layer2D* l : sorted)
            l->composite_overlay(screen);
    }

    if (!screen.show_fps && hud_text.empty())
        return;

    const bool tall_px = (screen.protocol == TerminalProtocol::Ansi || screen.protocol == TerminalProtocol::AnsiFull);
    const int scale_y = std::max(1, (int)std::lround((float)screen.height * 0.025f / 5.0f));
    const int scale_x = tall_px ? (scale_y * 2) : scale_y;
    const int ox = std::max(2, (int)(0.01f * (float)screen.width));
    const int oy = std::max(1, (int)(0.01f * (float)screen.height));
    const int glyph_h = 5 * scale_y;
    const int adv_x = 4 * scale_x; // 3px glyph + 1px gap, integer-scaled
    const Color fg_col = pack_color(Vec3(238, 242, 248));
    const Color sh_col = pack_color(Vec3(18, 22, 28));
    auto draw_str = [&](const std::string& text, int start_y) {
        const int sh_dx = std::max(1, scale_x / 2);
        const int sh_dy = std::max(1, scale_y / 2);
        auto blit_pass = [&](int off_x, int off_y, Color col_px) {
            for (size_t ci = 0; ci < text.size(); ++ci) {
                unsigned char c = (unsigned char)text[ci];
                if (c < 32 || c > 126) c = '?';
                const int cx = ox + (int)(ci * (size_t)adv_x) + off_x;
                for (int r = 0; r < 5; ++r) {
                    const uint8_t row_bits = s_font3x5[(c - 32) * 5 + r];
                    if (row_bits == 0) continue;
                    for (int col = 0; col < 3; ++col) {
                        if (!(row_bits & (0x80 >> col))) continue;
                        const int px0 = cx + col * scale_x;
                        const int py0 = start_y + r * scale_y + off_y;
                        for (int dy = 0; dy < scale_y; ++dy) {
                            const int py = py0 + dy;
                            if ((unsigned)py >= (unsigned)screen.height) continue;
                            for (int dx = 0; dx < scale_x; ++dx) {
                                const int px = px0 + dx;
                                if ((unsigned)px < (unsigned)screen.width)
                                    screen.set_overlay_pixel(px, py, col_px);
                            }
                        }
                    }
                }
            }
        };
        blit_pass(sh_dx, sh_dy, sh_col);
        blit_pass(0, 0, fg_col);
    };
    int next_y = oy;
    if (screen.show_fps) {
        draw_str(Screen::get_fps_display(), next_y);
        next_y += glyph_h + std::max(2, scale_y * 2);
    }
    if (!hud_text.empty()) {
        draw_str(hud_text, next_y);
    }
}

// Protected by io_mtx. Back off immediately on slow writes, recover gradually.
void Renderer::record_write(size_t bytes, double ms) {
    const double rate = std::clamp(bytes / std::max(0.05, ms), 128.0, 65536.0);
    io_bytes_per_ms = std::min(rate, io_bytes_per_ms * 1.25);
    if (ms > 3.0) refine_after = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
}

size_t Renderer::refinement_budget(size_t normal_bytes) {
    std::lock_guard<std::mutex> lock(io_mtx);
    if (io_writing || io_has_pending || std::chrono::steady_clock::now() < refine_after) return 0;
    // Only spend slack when the primary delta costs under 1 ms. Reserve a
    // margin for the extra absolute cursor moves in scattered corrections.
    if (normal_bytes >= io_bytes_per_ms) return 0;
    return (size_t)std::min(2048.0, io_bytes_per_ms * 0.75);
}

void
Renderer::wait_io_idle() {
    std::unique_lock<std::mutex> lock(io_mtx);
    io_done_cv.wait(lock, [&] { return (!io_has_pending && !io_writing) || !io_running; });
}

void
Renderer::composite_frame() {
    last_profile.refinement_bytes = 0;
    using Clock = std::chrono::steady_clock;
    auto prof_now = [&]() -> Clock::time_point {
        return profiling_enabled ? Clock::now() : Clock::time_point{};
    };
    auto prof_ms = [&](Clock::time_point a, Clock::time_point b) -> double {
        return profiling_enabled ? std::chrono::duration<double, std::milli>(b - a).count() : 0.0;
    };
    auto tc0 = prof_now();
    // Apply screen-space AA BEFORE compositing 2D HUD so text stays crisp
    switch (aa_mode) {
        case AA::FXAA:
            if (running && num_threads > 0 && screen.height >= 32) {
                if (screen.aa_scratch.size() != screen.buffer.size())
                    screen.aa_scratch.resize(screen.buffer.size());
                parallel_rows(screen.height, [&](int a, int b) { screen.apply_fxaa_band(a, b); });
                screen.buffer.swap(screen.aa_scratch);
            } else {
                screen.apply_fxaa();
            }
            break;
        case AA::TAA: {
            if (taa_static_frames >= 16 &&
                screen.taa_width == screen.width &&
                screen.taa_history.size() == screen.buffer.size()) {
                // Once all 16 Halton samples have converged on a truly static scene, hold the
                // settled TAA buffer verbatim so edges never shimmer and idle ANSI frames cost 0 bytes.
                screen.buffer = screen.taa_history;
                screen.velocity.assign(screen.buffer.size(), Vec2f{});
                screen.motion_hits.clear();
                taa_prev_view = frame_vm;
                taa_prev_jitter = taa_jitter;
                break;
            }
            const Mat4 to_previous = taa_prev_view * build_inv_view_matrix();
            screen.resolve_taa(&to_previous, screen.width * camera.n / camera.width, screen.height * camera.n,
                               taa_jitter, taa_prev_jitter, [&](auto rows) { parallel_rows(screen.height, rows); }, taa_relit);
            taa_relit = false;
            for (size_t i = 0; i < meshes.size(); ++i) {
                auto& old = prev_meshes[i];
                if (old.hash != meshes.geometry_hash(i) || old.positions.size() != meshes[i].vertices.size()) {
                    old.positions = meshes[i].vertices;
                    old.hash = meshes.geometry_hash(i);
                }
            }
            screen.motion_hits.clear();
            taa_prev_view = frame_vm;
            taa_prev_jitter = taa_jitter;
            break;
        }
        default:
            break;
    }
    if (debug_view_mode != DebugView::Shaded)
        apply_debug_view();
    composite_layers();
    if (output == Output::Offscreen) {
        screen.flatten_overlay_to_buffer();
        auto tc1 = prof_now();
        last_profile.fxaa_ms = prof_ms(tc0, tc1);
        last_profile.presentation_skipped = false;
        return;
    }
    auto tc1 = prof_now();
    last_profile.fxaa_ms = prof_ms(tc0, tc1);
    last_profile.presentation_skipped = false;
    if (skip_busy_frames && async_io_enabled) {
        // Single producer: after observing an empty slot only this thread can fill it.
        // Do not encode a skipped frame: draw_band_raw advances the delta baseline.
        std::lock_guard<std::mutex> lock(io_mtx);
        if (io_running && io_has_pending) {
            screen.output_buf.clear();
            last_profile.ansi_bytes = 0;
            last_profile.draw_band_ms = 0;
            last_profile.io_ms = io_last_write_ms.load(std::memory_order_relaxed);
            last_profile.presentation_skipped = true;
            return;
        }
    }
    std::string scroll_prefix;
    if (scroll_compensation_enabled && pres_cam_valid &&
        (screen.protocol == TerminalProtocol::Ansi ||
         screen.protocol == TerminalProtocol::AnsiHalf ||
         screen.protocol == TerminalProtocol::AnsiFull) &&
        screen.width > 0 && screen.height > 0 && camera.width > 0.01f &&
        screen.prev_width == screen.width && screen.prev_buffer.size() == screen.buffer.size() &&
        screen.prev_protocol == screen.protocol && screen.prev_tolerance == screen.ansi_tolerance) {
        const float fx = (float)screen.width * camera.n / std::max(0.01f, camera.width);
        const float fy = (float)screen.height * camera.n;
        const int cw = (screen.protocol == TerminalProtocol::Ansi) ? 2 : 1;
        const int ch = (screen.protocol == TerminalProtocol::AnsiFull) ? 1 : 2;
        const Mat4 cur_to_prev = pres_view * build_inv_view_matrix();
        auto flow = screen.estimate_motion_flow(cur_to_prev, fx, fy, fx, fy,
                                                screen.width, screen.height, cw, ch);
        if (flow.consensus >= 0.55f) {
            const int d_cols = (int)std::lround(-flow.med_dx_px / (float)cw);
            const int d_rows = (int)std::lround(-flow.med_dy_px / (float)ch);
            if (std::abs(d_cols) >= 2 || std::abs(d_rows) >= 1)
                screen.apply_terminal_scroll(d_cols, d_rows, scroll_prefix);
        }
    }
    pres_view = frame_vm;
    pres_cam_valid = true;

    const int draw_rows = screen.height / 2;
    const int cols = screen.width / 2;
    const int total_workers = num_threads + 1;
    const size_t cells = (size_t)cols * draw_rows;
    const bool match = screen.prev_width == screen.width && screen.prev_buffer.size() == screen.buffer.size() &&
                       screen.prev_tolerance == screen.ansi_tolerance && screen.prev_protocol == screen.protocol &&
                       screen.adaptive_encode_level >= screen.prev_encode_level;
    if (screen.protocol != TerminalProtocol::Ansi) {
        screen.draw();
        if (!scroll_prefix.empty() && screen.output_buf.size() >= 8 &&
            screen.output_buf.compare(0, 8, "\x1b[?2026h") == 0) {
            screen.output_buf.insert(8, scroll_prefix);
        }
    } else {
    // Trim unchanged borders before waking the pool. For large frames leave the
    // comparison to the bands to avoid a serial scan of several MiB.
    int first = 0, last = draw_rows;
    if (match && cells && cells <= 100000) {
        const size_t pitch = (size_t)screen.width * 2;
        const bool ov_cur = screen.has_overlay && screen.overlay_buffer.size() == screen.buffer.size();
        const bool ov_prev = screen.prev_has_overlay && screen.prev_overlay_buffer.size() == screen.buffer.size();
        auto same_row = [&](int y) {
            const size_t i = (size_t)y * pitch;
            if (std::memcmp(screen.buffer.data()+i, screen.prev_buffer.data()+i, pitch*sizeof(Color)) != 0)
                return false;
            const bool rn = ov_cur && (size_t)y < screen.overlay_row_active.size() && screen.overlay_row_active[(size_t)y] != 0;
            const bool rp = ov_prev && (size_t)y < screen.prev_overlay_row_active.size() && screen.prev_overlay_row_active[(size_t)y] != 0;
            if (rn != rp) return false;
            if (!rn) return true;
            return std::memcmp(screen.overlay_buffer.data()+i, screen.prev_overlay_buffer.data()+i, pitch*sizeof(Color)) == 0;
        };
        while (first < last && same_row(first)) ++first;
        while (last > first && same_row(last-1)) --last;
    }
    const int rows = last - first;
    const size_t work = (size_t)rows * cols;
    if (match && rows == 0 && scroll_prefix.empty()) {
        screen.output_buf.clear();
    } else if (running && num_threads > 0 && work >= 4096 && rows >= 8) {
        bool need_clear = false;
        draw_is_full = screen.prepare_draw(&need_clear);
        draw_first_row = first; draw_row_count = rows;
        // Size by cells, not by terminal height alone. Keep enough independent
        // bands to balance busy rows while amortizing SGR restarts and atomics.
        draw_num_chunks = std::min({rows, total_workers * 3, (int)((work + 511) / 512)});
        if ((int)draw_band_bufs.size() < draw_num_chunks)
            draw_band_bufs.resize((size_t)draw_num_chunks);
        draw_chunk_idx.store(0, std::memory_order_relaxed);
        dispatch_phase(WorkerPhase::DRAW_BANDS, [&] { run_draw_slice(num_threads); });
        screen.prev_encode_level = screen.adaptive_encode_level;
        screen.prev_has_overlay = screen.has_overlay && screen.overlay_buffer.size() == screen.buffer.size();
        size_t total_len = 32 + scroll_prefix.size();
        for (int i = 0; i < draw_num_chunks; ++i)
            total_len += draw_band_bufs[(size_t)i].len;
        screen.output_buf.clear();
        screen.output_buf.reserve(total_len);
        if (need_clear)
            screen.output_buf.append("\x1b[?2026h\x1b[2J\x1b[H");
        else if (draw_is_full)
            screen.output_buf.append("\x1b[?2026h\x1b[H");
        else {
            screen.output_buf.append("\x1b[?2026h");
            if (!scroll_prefix.empty()) screen.output_buf.append(scroll_prefix);
        }
        for (int i = 0; i < draw_num_chunks; ++i) {
            const auto& b = draw_band_bufs[(size_t)i];
            if (b.len > 0)
                screen.output_buf.append(b.data.get(), b.len);
        }
        if (screen.output_buf.size() == 8) screen.output_buf.clear();
        else screen.output_buf.append("\x1b[?2026l");
    } else {
        screen.draw();
        if (!scroll_prefix.empty() && screen.output_buf.size() >= 8 &&
            screen.output_buf.compare(0, 8, "\x1b[?2026h") == 0) {
            screen.output_buf.insert(8, scroll_prefix);
        }
        if (screen.output_buf.size() == 16 && scroll_prefix.empty()) screen.output_buf.clear();
    }
    if (adaptive_ansi_enabled && match && !screen.adaptive_encode_level && scroll_prefix.empty()) {
        const size_t budget = refinement_budget(screen.output_buf.size());
        if (budget) last_profile.refinement_bytes = screen.refine_ansi(budget);
    }
    }
    auto tc2 = prof_now();
    last_profile.draw_band_ms = prof_ms(tc1, tc2);
    last_profile.ansi_bytes = screen.output_buf.size();
    if (screen.output_buf.empty()) {
        last_profile.io_ms = 0.0;
        return;
    }
    bool handed_to_io = false;
    if (async_io_enabled) {
        std::unique_lock<std::mutex> lock(io_mtx);
        if (io_running) {
            // Never overwrite a pending delta: the next frame depends on it.
            if (!skip_busy_frames)
                io_done_cv.wait(lock, [&] { return !io_has_pending || !io_running; });
            if (io_running) {
                io_pending_buf.swap(screen.output_buf);
                io_has_pending = true;
                handed_to_io = true;
                io_cv.notify_one();
            }
        }
    }
    if (!handed_to_io) {
        wait_io_idle();
        const auto start = Clock::now();
        screen.show();
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        std::lock_guard<std::mutex> lock(io_mtx);
        record_write(screen.output_buf.size(), ms);
    }
    auto tc3 = prof_now();
    const double submit_io_ms = prof_ms(tc2, tc3);
    // Async presentation hands off the ANSI buffer to io_loop(); surface the latest measured write duration too.
    last_profile.io_ms = handed_to_io
        ? std::max(submit_io_ms, io_last_write_ms.load(std::memory_order_relaxed))
        : submit_io_ms;
}

void
Renderer::run_draw_slice(int) {
    const int chunks = std::max(1, draw_num_chunks);
    const int rows = draw_row_count;
    int cid;
    while ((cid = draw_chunk_idx.fetch_add(1, std::memory_order_relaxed)) < chunks) {
        const int y0 = draw_first_row + (int)((int64_t)rows * cid / chunks);
        const int y1 = draw_first_row + (int)((int64_t)rows * (cid + 1) / chunks);
        auto& b = draw_band_bufs[(size_t)cid];
        const size_t max_b = screen.draw_band_max_bytes(y0, y1);
        if (max_b > 0) {
            b.ensure(max_b);
            b.len = screen.draw_band_raw(y0, y1, draw_is_full, b.data.get());
        } else {
            b.len = 0;
        }
    }
}

void
Renderer::run_rows() {
    int chunk;
    while ((chunk = row_chunk_idx.fetch_add(1, std::memory_order_relaxed)) < row_chunks) {
        const int first = (int)((int64_t)row_count * chunk / row_chunks);
        const int last = (int)((int64_t)row_count * (chunk + 1) / row_chunks);
        row_task(row_context, first, last);
    }
}

void
Renderer::run_geom_slice(int worker_idx) {
    const int start = split_single_mesh ? 0 : geom_slice_bounds[(size_t)worker_idx];
    const int end = split_single_mesh ? 1 : geom_slice_bounds[(size_t)worker_idx + 1];
    auto& g = worker_geoms[(size_t)std::max(0, worker_idx)];
    auto& projection = split_single_mesh ? worker_geoms[0] : g;
    camera.project_mesh_range(meshes,
                                     visible_mesh_order.empty() ? nullptr : visible_mesh_order.data() + start,
                                     end - start,
                                     frame_vm,
                                     frame_lights,
                                     frame_eff_w,
                                     frame_eff_h,
                                     tile_cols,
                                     tile_rows,
                                     tile_w * frame_scale,
                                     tile_h * frame_scale,
                                     projection.proj_x,
                                     projection.proj_y,
                                     projection.proj_z,
                                     projection.proj_w,
                                     projection.proj_iw,
                                     projection.proj_sx,
                                     projection.proj_sy,
                                     projection.proj_clip,
                                     g.tris,
                                     g.lights,
                                     g.tile_bins,
                                     smooth_shading_enabled,
                                     split_single_mesh ? worker_idx : 0,
                                     split_single_mesh ? active_geom_slices : 1,
                                     track_motion ? moving_positions.data() : nullptr);
}

void
Renderer::render_tile(int tile_id, const Tile& tile, TileScreen& ts) {
    int tw = tile.x_end - tile.x_start, th = tile.y_end - tile.y_start;
    bool has_any = false;
    for (int w = 0; w < active_geom_slices; ++w) {
        if (!worker_geoms[(size_t)w].tile_bins[(size_t)tile_id].empty()) {
            has_any = true;
            break;
        }
    }
    const Color clear_col = fog_cfg.enabled ? pack_color(fog_cfg.color) : 0u;
    const RenderEffects* fx_ptr = frame_fx_ptr;
    const size_t rw = (size_t)screen.width;
    const int hx0 = tile.x_start >> 3;
    const int hx1 = (tile.x_end + 7) >> 3;
    const int hy0 = tile.y_start >> 3;
    const int hy1 = (tile.y_end + 7) >> 3;

    if (!has_any) {
        for (int y = 0; y < th; y++) {
            Color* row_c = &screen.buffer[(size_t)tile.x_start + (size_t)(tile.y_start + y) * rw];
            if (clear_col == 0u)
                std::memset(row_c, 0, (size_t)tw * sizeof(Color));
            else
                std::fill(row_c, row_c + tw, clear_col);
            std::memset(&screen.z_buffer[(size_t)tile.x_start + (size_t)(tile.y_start + y) * rw], 0, (size_t)tw * sizeof(float));
        }
        for (int hy = hy0; hy < hy1; ++hy)
            std::fill_n(hiz_buffer.data() + (size_t)hx0 + (size_t)hy * (size_t)hiz_w, hx1 - hx0, 0.0f);
        return;
    }

    // O(1) fast-reject Tile Early-Z using tracked first_zero_idx
    auto compute_tile_min_iz = [](const std::vector<float>& zb, size_t n, size_t& first_zero) -> float {
        if (n == 0)
            return 0.0f;
        const float* p = zb.data();
        if (first_zero < n && p[first_zero] <= 0.0f)
            return 0.0f;
        size_t i = first_zero;
        // First confirm no remaining uncovered (0.0f) pixels from first_zero onward
#if RENDER_ENGINE_HAS_AVX2
        if (i + 8 <= n) {
            const __m256 v_zero = _mm256_setzero_ps();
            for (; i + 7 < n; i += 8) {
                const int m = _mm256_movemask_ps(_mm256_cmp_ps(_mm256_loadu_ps(p + i), v_zero, _CMP_LE_OQ));
                if (m != 0) {
                    first_zero = i + (size_t)std::countr_zero((unsigned)m);
                    return 0.0f;
                }
            }
        }
#endif
        for (; i < n; ++i) {
            if (p[i] <= 0.0f) {
                first_zero = i;
                return 0.0f;
            }
        }
        first_zero = n;
        // Tile is 100% covered: compute full conservative minimum inv_z
        size_t j = 0;
        float m = p[0];
#if RENDER_ENGINE_HAS_AVX2
        if (n >= 8) {
            __m256 vm = _mm256_loadu_ps(p);
            for (j = 8; j + 7 < n; j += 8)
                vm = _mm256_min_ps(vm, _mm256_loadu_ps(p + j));
            const __m128 lo = _mm256_castps256_ps128(vm);
            const __m128 hi = _mm256_extractf128_ps(vm, 1);
            __m128 m4 = _mm_min_ps(lo, hi);
            m4 = _mm_min_ps(m4, _mm_movehl_ps(m4, m4));
            m4 = _mm_min_ps(m4, _mm_shuffle_ps(m4, m4, 1));
            m = _mm_cvtss_f32(m4);
        }
#elif RENDER_ENGINE_HAS_SSE2
        if (n >= 4) {
            __m128 vm = _mm_loadu_ps(p);
            for (j = 4; j + 3 < n; j += 4)
                vm = _mm_min_ps(vm, _mm_loadu_ps(p + j));
            vm = _mm_min_ps(vm, _mm_movehl_ps(vm, vm));
            vm = _mm_min_ps(vm, _mm_shuffle_ps(vm, vm, 1));
            m = _mm_cvtss_f32(vm);
        }
#endif
        for (; j < n; ++j)
            if (p[j] < m) m = p[j];
        return m;
    };

    auto reduce_hiz_from_z = [&](const float* zsrc, int z_stride, int local_x0, int local_y0) {
        for (int hy = hy0; hy < hy1; ++hy) {
            const int ly = (hy << 3) - local_y0;
            const int rows_in = std::min(8, th - ly);
            for (int hx = hx0; hx < hx1; ++hx) {
                const int lx = (hx << 3) - local_x0;
                const int cols_in = std::min(8, tw - lx);
                float min_iz = 1e30f;
#if RENDER_ENGINE_HAS_AVX2
                if (cols_in == 8 && rows_in == 8) {
                    const float* r = zsrc + (size_t)ly * (size_t)z_stride + (size_t)lx;
                    __m256 vm = _mm256_loadu_ps(r);
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride));
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride * 2));
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride * 3));
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride * 4));
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride * 5));
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride * 6));
                    vm = _mm256_min_ps(vm, _mm256_loadu_ps(r + z_stride * 7));
                    const __m128 lo = _mm256_castps256_ps128(vm);
                    const __m128 hi = _mm256_extractf128_ps(vm, 1);
                    __m128 m4 = _mm_min_ps(lo, hi);
                    m4 = _mm_min_ps(m4, _mm_movehl_ps(m4, m4));
                    m4 = _mm_min_ps(m4, _mm_shuffle_ps(m4, m4, 1));
                    min_iz = _mm_cvtss_f32(m4);
                } else
#endif
                {
                    for (int dy = 0; dy < rows_in && min_iz > 0.0f; ++dy) {
                        const float* r = zsrc + (size_t)(ly + dy) * (size_t)z_stride + (size_t)lx;
                        for (int dx = 0; dx < cols_in; ++dx) {
                            if (r[dx] < min_iz) {
                                min_iz = r[dx];
                                if (min_iz <= 0.0f) break;
                            }
                        }
                    }
                }
                hiz_buffer[(size_t)hx + (size_t)hy * (size_t)hiz_w] = (min_iz > 0.0f && min_iz < 1e29f) ? min_iz : 0.0f;
            }
        }
    };

    const int raster_w = tw * frame_scale, raster_h = th * frame_scale;
    const Tile bounds{tile.x_start * frame_scale, tile.x_end * frame_scale,
                      tile.y_start * frame_scale, tile.y_end * frame_scale};
    ts.resize_if_needed(frame_eff_w, frame_eff_h, bounds.x_start, bounds.y_start, raster_w, raster_h, clear_col);
    const size_t z_sz = ts.z_buffer.size();
    if (track_motion) ts.motion_hits.assign(z_sz, nullptr);
    else ts.motion_hits.clear();
    float tile_min_iz = 0.0f;
    size_t first_zero = 0;
    int drawn_since_check = 0;
    for (int w = 0; w < active_geom_slices; ++w) {
        const auto& g = worker_geoms[(size_t)w];
        const auto& bin = g.tile_bins[(size_t)tile_id];
        if (bin.empty())
            continue;
        const LightPrecomp* all_lights = g.lights.data();
        const float* max_iz_arr = g.tris.max_inv_z.data();
        for (int tri_idx : bin) {
            if (tile_min_iz > 0.0f && max_iz_arr[(size_t)tri_idx] <= tile_min_iz)
                continue;
            if (track_motion) {
                const auto& batch = g.tris.batches[g.tris.batch_id[tri_idx]];
                ts.current_motion = batch.moving ? &g.tris.motion[tri_idx] : nullptr;
            }
            Triangle::scan_draw_binned_soa(ts, g.tris, tri_idx, all_lights, &bounds, fx_ptr);
            if (++drawn_since_check >= 64) {
                tile_min_iz = compute_tile_min_iz(ts.z_buffer, z_sz, first_zero);
                drawn_since_check = 0;
            }
        }
    }
    if (screen.SSAA) {
        // Resolve both attachments in one pass; never write the downsampled tile twice.
        for (int y = 0; y < th; ++y) {
            size_t dest = (size_t)tile.x_start + (size_t)(tile.y_start + y) * rw;
            size_t sample = (size_t)(y * 2) * raster_w;
            for (int x = 0; x < tw; ++x, ++dest, sample += 2) {
                const Color* rgb = &ts.buffer[sample];
                const float* z = &ts.z_buffer[sample];
                screen.buffer[dest] = Screen::resolve_ssaa(rgb[0], rgb[1], rgb[raster_w], rgb[raster_w + 1]);
                screen.z_buffer[dest] = std::min(std::min(z[0], z[1]), std::min(z[raster_w], z[raster_w + 1]));
            }
        }
        reduce_hiz_from_z(&screen.z_buffer[(size_t)tile.x_start + (size_t)tile.y_start * rw], screen.width, tile.x_start, tile.y_start);
    } else {
        if (track_motion) {
            for (int y = 0; y < th; ++y)
                std::copy_n(ts.motion_hits.data() + (size_t)y * tw, tw,
                            screen.motion_hits.data() + (size_t)(y + tile.y_start) * rw + tile.x_start);
        }
        // Fused parallel Hi-Z reduction directly from L1-hot tile-local ts.z_buffer!
        reduce_hiz_from_z(ts.z_buffer.data(), tw, tile.x_start, tile.y_start);
        for (int y = 0; y < th; y++) {
            memcpy(&screen.buffer[(size_t)tile.x_start + (size_t)(tile.y_start + y) * rw],
                   &ts.buffer[(size_t)y * (size_t)tw],
                   (size_t)tw * sizeof(Color));
            memcpy(&screen.z_buffer[(size_t)tile.x_start + (size_t)(tile.y_start + y) * rw],
                   &ts.z_buffer[(size_t)y * (size_t)tw],
                   (size_t)tw * sizeof(float));
        }
    }
}

void
Renderer::worker_loop(int id) {
    TileScreen ts(0, 0, 0, 0, 0, 0);
    uint64_t my_epoch = 0;
    while (true) {
        int spin = 0;
        while (phase_epoch.load(std::memory_order_acquire) == my_epoch &&
               running.load(std::memory_order_acquire)) {
            if (++spin < 2048) {
                cpu_pause();
            } else {
                std::unique_lock<std::mutex> lock(mtx);
                sleeping_workers.fetch_add(1, std::memory_order_seq_cst);
                cv.wait(lock, [&] {
                    return !running.load(std::memory_order_seq_cst) ||
                           phase_epoch.load(std::memory_order_seq_cst) != my_epoch;
                });
                sleeping_workers.fetch_sub(1, std::memory_order_seq_cst);
                break;
            }
        }
        if (!running.load(std::memory_order_acquire))
            return;
        my_epoch = phase_epoch.load(std::memory_order_acquire);
        const WorkerPhase ph = (WorkerPhase)phase_kind.load(std::memory_order_relaxed);
        if (ph == WorkerPhase::GEOM_BIN) {
            run_geom_slice(id);
        } else if (ph == WorkerPhase::SHADOW_MAP) {
            run_shadow_slice(id);
        } else if (ph == WorkerPhase::DRAW_BANDS) {
            run_draw_slice(id);
        } else if (ph == WorkerPhase::ROWS) {
            run_rows();
        } else {
            int ti;
            while ((ti = tile_index.fetch_add(1, std::memory_order_relaxed)) < (int)tiles.size())
                render_tile(tile_queue[ti].second, tiles[tile_queue[ti].second], ts);
        }
        phase_done.fetch_add(1, std::memory_order_release);
    }
}

void
Renderer::io_loop() {
    while (true) {
        {
            std::unique_lock<std::mutex> lock(io_mtx);
            io_cv.wait(lock, [&] { return !io_running || io_has_pending; });
            if (!io_running && !io_has_pending) {
                io_done_cv.notify_all();
                return;
            }
            io_active_buf.swap(io_pending_buf);
            io_has_pending = false;
            io_writing = true;
            io_done_cv.notify_all();
        }
        double wms = 0.0;
        if (!io_active_buf.empty()) {
            auto wt0 = std::chrono::steady_clock::now();
            platform::console_write(io_active_buf.data(), io_active_buf.size());
            auto wt1 = std::chrono::steady_clock::now();
            wms = std::chrono::duration<double, std::milli>(wt1 - wt0).count();
            io_last_write_ms.store(wms, std::memory_order_relaxed);
            io_had_recent_write.store(true, std::memory_order_relaxed);
        }
        {
            std::lock_guard<std::mutex> lock(io_mtx);
            if (!io_active_buf.empty()) record_write(io_active_buf.size(), wms);
            io_writing = false;
            io_done_cv.notify_all();
        }
    }
}

void
Renderer::set_resolution(int width, int height) {
    screen.width = std::max(0, width);
    screen.height = std::max(0, height);
    camera.update_from(screen);
}

void
Renderer::toggle_fps() {
    screen.show_fps = !screen.show_fps;
}
void
Renderer::set_aa(AA aa) {
    if (aa_mode != aa) {
        screen.reset_taa();
        prev_meshes.clear();
        moving_positions.clear();
        hiz_clear();
    }
    aa_mode = aa;
    screen.SSAA = (aa == AA::SSAA);
}
void
Renderer::set_async_io(bool enabled) {
    if (!enabled)
        wait_io_idle();
    async_io_enabled = enabled;
}
void
Renderer::set_color_threshold(int threshold) {
    base_color_threshold = std::max(0, threshold);
    screen.color_diff_threshold = base_color_threshold;
}
void
Renderer::set_fog(bool enabled, Vec3 color, float start, float end) {
    if (fog_cfg.enabled != enabled || !(fog_cfg.color == color) || fog_cfg.start != start || fog_cfg.end != end) screen.reset_taa();
    fog_cfg.enabled = enabled;
    fog_cfg.color = color;
    fog_cfg.start = start;
    fog_cfg.end = std::max(start + 0.01f, end);
}
void
Renderer::set_shadows(bool enabled, int resolution, float bias) {
    if (shadow_map.enabled != enabled || shadow_map.size != resolution || shadow_map.bias != bias) screen.reset_taa();
    shadow_map.enabled = enabled;
    shadow_map.size = std::clamp(resolution, 64, 1024);
    shadow_map.bias = std::max(0.01f, bias);
    if (!enabled) {
        shadow_views.clear();
        shadow_caches.clear();
    }
}
void
Renderer::set_smooth_shading(bool enabled) {
    if (smooth_shading_enabled != enabled) screen.reset_taa();
    smooth_shading_enabled = enabled;
}
void
Renderer::set_tone_mapping(bool enabled) {
    if (tone_mapping_enabled != enabled) screen.reset_taa();
    tone_mapping_enabled = enabled;
}
void
Renderer::set_dithering(bool enabled) {
    if (dithering_enabled != enabled) screen.reset_taa();
    dithering_enabled = enabled;
}
void
Renderer::set_ibl(bool enabled, float intensity) {
    if (ibl_enabled != enabled || ibl_intensity != intensity) screen.reset_taa();
    ibl_enabled = enabled;
    ibl_intensity = std::max(0.0f, intensity);
    if (ibl_env) ibl_env->intensity = ibl_intensity;
}
void
Renderer::set_ibl_environment(std::shared_ptr<EnvironmentIBL> env) {
    if (ibl_env != env) screen.reset_taa();
    ibl_env = std::move(env);
    if (ibl_env) ibl_intensity = ibl_env->intensity;
}
void
Renderer::set_exposure(float exposure) {
    if (hdr_exposure != exposure) screen.reset_taa();
    hdr_exposure = std::max(0.01f, exposure);
}
void
Renderer::set_camera_pos(const Vec4& p) {
    camera.pos = p;
}
void
Renderer::launch() {
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (running)
            return;
        const int total_cores = (requested_threads > 0) ? requested_threads : hw_threads();
        num_threads = std::max(0, total_cores - 1);
        cached_tile_w = 0; // Recompute tiling when the thread count changes.
        phase_epoch.store(0, std::memory_order_relaxed);
        phase_done.store(0, std::memory_order_relaxed);
        sleeping_workers.store(0, std::memory_order_relaxed);
        running.store(true, std::memory_order_release);
    }
    for (int i = 0; i < num_threads; i++)
        workers.emplace_back(&Renderer::worker_loop, this, i);
    {
        std::lock_guard<std::mutex> ilock(io_mtx);
        if (output == Output::Console && !io_running) {
            io_last_write_ms.store(0.0, std::memory_order_relaxed);
            io_had_recent_write.store(false, std::memory_order_relaxed);
            io_running = true;
            io_has_pending = false;
            io_writing = false;
            io_thread = std::thread(&Renderer::io_loop, this);
        }
    }
}
void
Renderer::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (running)
            running.store(false, std::memory_order_release);
    }
    cv.notify_all();
    for (auto& w : workers)
        if (w.joinable())
            w.join();
    workers.clear();
    num_threads = 0;
    phase_epoch.store(0, std::memory_order_relaxed);
    phase_done.store(0, std::memory_order_relaxed);
    sleeping_workers.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> ilock(io_mtx);
        if (io_running)
            io_running = false;
    }
    io_cv.notify_all();
    io_done_cv.notify_all();
    if (io_thread.joinable())
        io_thread.join();
}

ID Renderer::add_meshes(const std::vector<Mesh>& ms) {
    return meshes.add(ms, next_group_id.fetch_add(1, std::memory_order_relaxed));
}
void Renderer::remove_meshes(ID id) { meshes.remove(id); }
void Renderer::clear_meshes() { meshes.clear(); }
std::vector<Mesh*> Renderer::get_meshes(ID id) { return meshes.get(id); }

ID Renderer::add_lights(const std::vector<Light>& ls) {
    return lights.add(ls, next_group_id.fetch_add(1, std::memory_order_relaxed));
}
void Renderer::remove_lights(ID id) { lights.remove(id); }
void Renderer::clear_lights() { lights.clear(); }
std::vector<Light*> Renderer::get_lights(ID id) { return lights.get(id); }

void
Renderer::controller() {
    camera.controller();
}

TerminalProtocol
Renderer::detect_terminal_protocol() {
    const char* term = std::getenv("TERM");
    if (std::getenv("KITTY_WINDOW_ID") || std::getenv("GHOSTTY_RESOURCES_DIR") ||
        (term && std::strstr(term, "kitty") != nullptr))
        return TerminalProtocol::Kitty;
    if (std::getenv("WEZTERM_EXECUTABLE") || std::getenv("WT_SESSION") ||
        (term && std::strstr(term, "sixel") != nullptr))
        return TerminalProtocol::Sixel;
    return TerminalProtocol::Ansi;
}
void
Renderer::hiz_clear() {
    hiz_buffer.clear();
    hiz_w = hiz_h = 0;
}
bool
Renderer::hiz_test(float cx, float cy, float cz, float r) const {
    const float z_near = cz - r;
    const float z_far = cz + r;
    if (z_near <= std::max(camera.n, 1e-3f) || hiz_w == 0 || hiz_h == 0 || camera.width <= 0.0f)
        return false;
    // Project bounding sphere conservatively using the exact Camera projection factors
    const float fx = (camera.n / camera.width) * (float)screen.width;
    const float fy = camera.n * (float)screen.height;
    const float min_xz = (cx - r) / ((cx - r) < 0.0f ? z_near : z_far);
    const float max_xz = (cx + r) / ((cx + r) > 0.0f ? z_near : z_far);
    const float min_yz = (cy - r) / ((cy - r) < 0.0f ? z_near : z_far);
    const float max_yz = (cy + r) / ((cy + r) > 0.0f ? z_near : z_far);
    const float sx0 = min_xz * fx + (float)screen.width * 0.5f;
    const float sx1 = max_xz * fx + (float)screen.width * 0.5f;
    const float sy0 = -max_yz * fy + (float)screen.height * 0.5f;
    const float sy1 = -min_yz * fy + (float)screen.height * 0.5f;
    if (!(sx0 >= 0 && sy0 >= 0 && sx1 < screen.width && sy1 < screen.height)) return false;
    int hx0 = (int)floorf(sx0 / 8.0f);
    int hy0 = (int)floorf(sy0 / 8.0f);
    int hx1 = (int)floorf(sx1 / 8.0f);
    int hy1 = (int)floorf(sy1 / 8.0f);
    if (hx0 < 0 || hy0 < 0 || hx1 >= hiz_w || hy1 >= hiz_h || hx0 > hx1 || hy0 > hy1)
        return false;
    // Only cull if ALL cells covered by the sphere have closer geometry (larger inv_z)
    const float test_iz = 1.0f / z_near;
    for (int hy = hy0; hy <= hy1; hy++)
        for (int hx = hx0; hx <= hx1; hx++) {
            if (test_iz >= hiz_buffer[hx + hy * hiz_w])
                return false;
        }
    return true;
}

#endif // RENDER_ENGINE_IMPLEMENTATION

