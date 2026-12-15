#include "render_engine.h"
#include <cassert>
#include <limits>

static ScreenTriangle triangle(Vec2 a, Vec2 b, Vec2 c) {
    ScreenTriangle t{};
    t.p0 = a; t.p1 = b; t.p2 = c;
    t.v0 = t.v1 = t.v2 = {0, 0, 1, 1};
    t.normal = t.n0 = t.n1 = t.n2 = {0, 0, -1, 0};
    t.ambient_col = {100, 50, 20};
    t.mat.k_specular = 0;
    return t;
}

int main() {
    Texture tex;
    tex.width = tex.height = 1;
    tex.pixels = {0xffffff};
    tex.alpha = {255};
    tex.has_alpha = true;
    for (int n : {3, 7, 19}) {
        TileScreen s(n, n, 0, 0, n, n);
        const int e = 16 * n;
        // Shared diagonal passes through pixel centers; cover each pixel exactly once.
        auto first = triangle({0, 0}, {e, 0}, {e, e});
        auto second = triangle({0, 0}, {0, e}, {e, e});
        for (int mode = 0; mode < 3; ++mode) {
            first.mat.pbr = second.mat.pbr = mode == 2;
            first.tex = second.tex = mode ? &tex : nullptr;
            first.has_uv = second.has_uv = mode != 0;
            s.z_buffer.assign(n * n, 0);
            Triangle::scan_draw_binned(s, first, nullptr, nullptr);
            auto z = s.z_buffer;
            s.z_buffer.assign(n * n, 0);
            Triangle::scan_draw_binned(s, second, nullptr, nullptr);
            for (int i = 0; i < n * n; ++i) {
                assert((z[i] > 0) != (s.z_buffer[i] > 0));
                assert(std::abs(z[i] + s.z_buffer[i] - 1.0f) < 1e-5f);
            }
            if (mode) {
                tex.alpha[0] = 0;
                s.z_buffer.assign(n * n, 0);
                s.buffer.assign(n * n, 123);
                Triangle::scan_draw_binned(s, first, nullptr, nullptr);
                for (int i = 0; i < n * n; ++i)
                    assert(s.z_buffer[i] == 0 && s.buffer[i] == 123);
                tex.alpha[0] = 255;
            }
        }
    }

    TileScreen s(19, 2, 0, 0, 19, 2);
    const int hi = std::numeric_limits<int>::max();
    const int lo = std::numeric_limits<int>::min();
    auto bad = triangle({lo, lo}, {hi, lo}, {hi, hi});
    Triangle::scan_draw_binned(s, bad, nullptr, nullptr);
    ScreenTriangleSoA empty;
    Triangle::scan_draw_binned_soa(s, empty, -1, nullptr, nullptr);
    for (auto z : s.z_buffer) assert(z == 0);

    auto t = triangle({0, 0}, {640, 0}, {0, 640});
    t.light_count = 1;
    t.ambient_col = {0, 0, 0};
    LightPrecomp light{{0, 0, 0, 1}, 1, 10, 10, 10, 0, 0, 0};
    ShadowMap sm;
    sm.enabled = true; sm.size = 2; sm.half_extent = 0.01f; sm.bias = 0;
    sm.depth = {0, 2, 2, 0};
    sm.view_to_light = Mat4({1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1});
    RenderEffects fx;
    fx.shadow = &sm; fx.tone_mapping = fx.dithering = false;
    // Unprepared map: exactly half visible at the center, including SIMD tails.
    for (bool smooth : {false, true}) {
        t.smooth = smooth;
        s.z_buffer.assign(38, 0);
        Triangle::scan_draw_binned(s, t, &light, nullptr, &fx);
        for (auto color : s.buffer) assert((color & 255) == 24);
    }
    puts("Raster regression tests passed");
}
