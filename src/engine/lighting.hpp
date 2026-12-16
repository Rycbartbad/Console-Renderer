// ============================================================
//  PBR Color-Space LUTs (IEC 61966-2-1 sRGB <-> Linear) & IBL
// ============================================================
struct PBRTables {
    float srgb_to_lin[256];
    float lin_to_srgb255[4097];

    PBRTables() {
        for (int i = 0; i < 256; ++i) {
            const float s = (float)i * (1.0f / 255.0f);
            srgb_to_lin[i] = (s <= 0.04045f) ? (s / 12.92f) : powf((s + 0.055f) / 1.055f, 2.4f);
        }
        for (int i = 0; i <= 4096; ++i) {
            const float x = (float)i * (1.0f / 4096.0f);
            const float s = (x <= 0.0031308f) ? (12.92f * x) : (1.055f * powf(x, 1.0f / 2.4f) - 0.055f);
            lin_to_srgb255[i] = std::clamp(s, 0.0f, 1.0f) * 255.0f;
        }
    }

    static inline const PBRTables& get() {
        static const PBRTables inst;
        return inst;
    }

    static inline float srgb_u8_to_linear(int c) {
        return get().srgb_to_lin[std::clamp(c, 0, 255)];
    }

    static inline float linear_to_srgb_255(float x) {
        if (!(x > 0.0f)) return 0.0f;
        if (!(x < 1.0f)) return 255.0f;
        const float f = x * 4096.0f;
        const int i = std::clamp((int)f, 0, 4095);
        const float t = f - (float)i;
        const auto& tbl = get().lin_to_srgb255;
        return tbl[i] + (tbl[i + 1] - tbl[i]) * t;
    }

    static inline float aces_filmic_linear(float x) {
        if (!(x > 0.0f)) return 0.0f;
        if (x >= 8.0f) return 1.0f; // already saturated; avoid inf / inf for extreme HDR
        const float num = x * (2.51f * x + 0.03f);
        const float den = x * (2.43f * x + 0.59f) + 0.14f;
        return std::clamp(num / den, 0.0f, 1.0f);
    }
};

inline void Texture::sample_linear_rgb(float u, float v, float& out_r, float& out_g, float& out_b) const {
    if (empty()) {
        out_r = out_g = out_b = 1.0f;
        return;
    }
    if (!std::isfinite(u)) u = 0.0f;
    if (!std::isfinite(v)) v = 0.0f;
    if (repeat) {
        u = u - floorf(u);
        v = v - floorf(v);
    } else {
        u = std::clamp(u, 0.0f, 1.0f);
        v = std::clamp(v, 0.0f, 1.0f);
    }
    const auto& s2l = PBRTables::get().srgb_to_lin;
    const bool has_lin = (lin_mip_count > 0 && mip_w[0] == width && mip_h[0] == height &&
                          lin_flat.size() >= (size_t)width * (size_t)height);
    if (!bilinear) {
        const int tx = std::clamp((int)(u * (float)width), 0, width - 1);
        const int ty = std::clamp((int)(v * (float)height), 0, height - 1);
        const size_t ti = (size_t)ty * (size_t)width + (size_t)tx;
        if (has_lin) {
            const uint32_t p = lin_flat[ti];
            out_r = (float)(p & 0x7FFu) * (1.0f / 2047.0f);
            out_g = (float)((p >> 11) & 0x7FFu) * (1.0f / 2047.0f);
            out_b = (float)(p >> 22) * (1.0f / 1023.0f);
        } else {
            const Color c = pixels[ti];
            out_r = s2l[(c >> 16) & 0xFF];
            out_g = s2l[(c >> 8) & 0xFF];
            out_b = s2l[c & 0xFF];
        }
        return;
    }
    const float fx = u * (float)width - 0.5f;
    const float fy = v * (float)height - 0.5f;
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    const float tx = fx - (float)x0;
    const float ty = fy - (float)y0;
    int x1 = x0 + 1;
    int y1 = y0 + 1;
    if (repeat) {
        x0 = ((x0 % width) + width) % width;
        x1 = ((x1 % width) + width) % width;
        y0 = ((y0 % height) + height) % height;
        y1 = ((y1 % height) + height) % height;
    } else {
        x0 = std::clamp(x0, 0, width - 1);
        x1 = std::clamp(x1, 0, width - 1);
        y0 = std::clamp(y0, 0, height - 1);
        y1 = std::clamp(y1, 0, height - 1);
    }
    if (has_lin) {
        const uint32_t* row0 = lin_flat.data() + (size_t)y0 * (size_t)width;
        const uint32_t* row1 = lin_flat.data() + (size_t)y1 * (size_t)width;
        const uint32_t p00 = row0[x0], p10 = row0[x1], p01 = row1[x0], p11 = row1[x1];
        const float otx = 1.0f - tx, oty = 1.0f - ty;
        const float w00 = otx * oty, w10 = tx * oty, w01 = otx * ty, w11 = tx * ty;
        out_r = (w00 * (float)(p00 & 0x7FFu) + w10 * (float)(p10 & 0x7FFu)
               + w01 * (float)(p01 & 0x7FFu) + w11 * (float)(p11 & 0x7FFu)) * (1.0f / 2047.0f);
        out_g = (w00 * (float)((p00 >> 11) & 0x7FFu) + w10 * (float)((p10 >> 11) & 0x7FFu)
               + w01 * (float)((p01 >> 11) & 0x7FFu) + w11 * (float)((p11 >> 11) & 0x7FFu)) * (1.0f / 2047.0f);
        out_b = (w00 * (float)(p00 >> 22) + w10 * (float)(p10 >> 22)
               + w01 * (float)(p01 >> 22) + w11 * (float)(p11 >> 22)) * (1.0f / 1023.0f);
        return;
    }
    const Color c00 = pixels[(size_t)y0 * (size_t)width + (size_t)x0];
    const Color c10 = pixels[(size_t)y0 * (size_t)width + (size_t)x1];
    const Color c01 = pixels[(size_t)y1 * (size_t)width + (size_t)x0];
    const Color c11 = pixels[(size_t)y1 * (size_t)width + (size_t)x1];
    const float w00 = (1.0f - tx) * (1.0f - ty);
    const float w10 = tx * (1.0f - ty);
    const float w01 = (1.0f - tx) * ty;
    const float w11 = tx * ty;
    out_r = w00 * s2l[(c00 >> 16) & 0xFF] + w10 * s2l[(c10 >> 16) & 0xFF]
          + w01 * s2l[(c01 >> 16) & 0xFF] + w11 * s2l[(c11 >> 16) & 0xFF];
    out_g = w00 * s2l[(c00 >> 8) & 0xFF]  + w10 * s2l[(c10 >> 8) & 0xFF]
          + w01 * s2l[(c01 >> 8) & 0xFF]  + w11 * s2l[(c11 >> 8) & 0xFF];
    out_b = w00 * s2l[c00 & 0xFF]         + w10 * s2l[c10 & 0xFF]
          + w01 * s2l[c01 & 0xFF]         + w11 * s2l[c11 & 0xFF];
}

inline void Texture::build_linear_cache() {
    lin_flat.clear();
    lin_mip_count = 0;
    lin_fast_avx2 = false;
    lin_cached_tw = atlas_tile_w;
    lin_cached_th = atlas_tile_h;
    if (empty()) return;
    const auto& s2l = PBRTables::get().srgb_to_lin;
    const int n_lvls = 1 + (int)std::min<size_t>(mips.size(), MAX_LIN_MIPS - 1);
    size_t total = 0;
    for (int lvl = 0; lvl < n_lvls; ++lvl) {
        const int w = (lvl == 0) ? width : mips[lvl - 1].w;
        const int h = (lvl == 0) ? height : mips[lvl - 1].h;
        const auto& src = (lvl == 0) ? pixels : mips[lvl - 1].pixels;
        if (!has_texels(w, h, src.size()) || (size_t)w * (size_t)h > INT32_MAX - total) break;
        mip_w[lvl] = w;
        mip_h[lvl] = h;
        mip_off[lvl] = (int32_t)total;
        const int tw = (atlas_tile_w > 0) ? std::max(1, atlas_tile_w >> lvl) : 0;
        const int th = (atlas_tile_h > 0) ? std::max(1, atlas_tile_h >> lvl) : 0;
        mip_tw_mask[lvl] = (tw > 0) ? ~(tw - 1) : 0;
        mip_tw_m1[lvl] = (tw > 0) ? (tw - 1) : 0;
        mip_th_mask[lvl] = (th > 0) ? ~(th - 1) : 0;
        mip_th_m1[lvl] = (th > 0) ? (th - 1) : 0;
        total += (size_t)w * (size_t)h;
        lin_mip_count = lvl + 1;
    }
    if (total == 0) return;
    lin_flat.resize(total);
    for (int lvl = 0; lvl < lin_mip_count; ++lvl) {
        const int w = mip_w[lvl], h = mip_h[lvl];
        const Color* src = (lvl == 0) ? pixels.data() : mips[lvl - 1].pixels.data();
        uint32_t* dst = lin_flat.data() + (size_t)mip_off[lvl];
        const size_t n = (size_t)w * (size_t)h;
        for (size_t i = 0; i < n; ++i) {
            const Color c = src[i];
            dst[i] = pack_lin_rgb111110(s2l[(c >> 16) & 0xFF], s2l[(c >> 8) & 0xFF], s2l[c & 0xFF]);
        }
    }
    auto is_pow2 = [](int v) { return v > 0 && (v & (v - 1)) == 0; };
    const bool atlas_ok = (atlas_tile_w > 0 && atlas_tile_h > 0 && is_pow2(atlas_tile_w) && is_pow2(atlas_tile_h));
    bool non_atlas_ok = (atlas_tile_w == 0 && atlas_tile_h == 0);
    if (non_atlas_ok && repeat) {
        for (int lvl = 0; lvl < lin_mip_count; ++lvl) {
            if (!is_pow2(mip_w[lvl]) || !is_pow2(mip_h[lvl])) { non_atlas_ok = false; break; }
        }
    }
    lin_fast_avx2 = (lin_mip_count == n_lvls) && (atlas_ok || non_atlas_ok);
}

// Validate public metadata before dispatching unchecked SIMD gathers for a batch.
inline bool Texture::valid_linear_cache() const {
    if (empty() || lin_mip_count <= 0 || lin_mip_count > MAX_LIN_MIPS ||
        (size_t)(lin_mip_count - 1) > mips.size()) return false;
    size_t total = 0;
    for (int i = 0; i < lin_mip_count; ++i) {
        const int w = i ? mips[i - 1].w : width;
        const int h = i ? mips[i - 1].h : height;
        if (mip_w[i] != w || mip_h[i] != h || mip_off[i] != (int32_t)total ||
            !has_texels(w, h, lin_flat.size() - total) || (size_t)w * (size_t)h > INT32_MAX - total)
            return false;
        if (atlas_tile_w > 0 && atlas_tile_h > 0) {
            const int dx = std::max(1, atlas_tile_w >> i) - 1;
            const int dy = std::max(1, atlas_tile_h >> i) - 1;
            if (mip_tw_mask[i] != ~dx || mip_th_mask[i] != ~dy || mip_tw_m1[i] != dx || mip_th_m1[i] != dy)
                return false;
        }
        total += (size_t)w * (size_t)h;
    }
    return true;
}

inline void Texture::generate_mipmaps() {
    mips.clear();
    mipmap_enabled = false;
    if (empty() || (width <= 1 && height <= 1)) {
        build_linear_cache();
        return;
    }
    const auto& s2l = PBRTables::get().srgb_to_lin;
    const bool use_a = has_alpha && alpha.size() == (size_t)width * (size_t)height;

    int pw = width, ph = height;
    int tw = atlas_tile_w, th = atlas_tile_h;
    const bool has_tile = (tw > 1 && th > 1);
    const Color* p_pix = pixels.data();
    const uint8_t* p_alp = use_a ? alpha.data() : nullptr;

    std::vector<std::vector<uint32_t>> mip_lin_tmp;
    while ((pw > 1 || ph > 1) && (!has_tile || tw > 1 || th > 1)) {
        if (has_tile) { tw = std::max(1, tw / 2); th = std::max(1, th / 2); }
        int nw = std::max(1, pw / 2);
        int nh = std::max(1, ph / 2);
        MipLevel lvl;
        lvl.w = nw;
        lvl.h = nh;
        lvl.pixels.resize((size_t)nw * (size_t)nh);
        if (use_a) lvl.alpha.resize((size_t)nw * (size_t)nh);
        std::vector<uint32_t> lvl_lin((size_t)nw * (size_t)nh);

        for (int y = 0; y < nh; ++y) {
            int y0 = std::min(y * 2, ph - 1);
            int y1 = std::min(y * 2 + 1, ph - 1);
            for (int x = 0; x < nw; ++x) {
                int x0 = std::min(x * 2, pw - 1);
                int x1 = std::min(x * 2 + 1, pw - 1);
                size_t i00 = (size_t)y0 * (size_t)pw + (size_t)x0;
                size_t i10 = (size_t)y0 * (size_t)pw + (size_t)x1;
                size_t i01 = (size_t)y1 * (size_t)pw + (size_t)x0;
                size_t i11 = (size_t)y1 * (size_t)pw + (size_t)x1;
                Color cs[4] = { p_pix[i00], p_pix[i10], p_pix[i01], p_pix[i11] };
                float r_sum = 0.0f, g_sum = 0.0f, b_sum = 0.0f, w_sum = 0.0f;
                if (use_a) {
                    float a_sum = 0.0f;
                    uint8_t as[4] = { p_alp[i00], p_alp[i10], p_alp[i01], p_alp[i11] };
                    for (int k = 0; k < 4; ++k) {
                        float ak = (float)as[k] * (1.0f / 255.0f);
                        a_sum += ak;
                        r_sum += s2l[(cs[k] >> 16) & 0xFF] * ak;
                        g_sum += s2l[(cs[k] >> 8) & 0xFF] * ak;
                        b_sum += s2l[cs[k] & 0xFF] * ak;
                        w_sum += ak;
                    }
                    lvl.alpha[(size_t)y * (size_t)nw + (size_t)x] = (uint8_t)std::clamp((int)(a_sum * 0.25f * 255.0f + 0.5f), 0, 255);
                }
                if (w_sum < 1e-4f) {
                    r_sum = g_sum = b_sum = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        r_sum += s2l[(cs[k] >> 16) & 0xFF];
                        g_sum += s2l[(cs[k] >> 8) & 0xFF];
                        b_sum += s2l[cs[k] & 0xFF];
                    }
                    w_sum = 4.0f;
                }
                const float inv_w = 1.0f / w_sum;
                const float lr = r_sum * inv_w;
                const float lg = g_sum * inv_w;
                const float lb = b_sum * inv_w;
                const size_t dst_i = (size_t)y * (size_t)nw + (size_t)x;
                lvl_lin[dst_i] = pack_lin_rgb111110(lr, lg, lb);
                int ir = std::clamp((int)(PBRTables::linear_to_srgb_255(lr) + 0.5f), 0, 255);
                int ig = std::clamp((int)(PBRTables::linear_to_srgb_255(lg) + 0.5f), 0, 255);
                int ib = std::clamp((int)(PBRTables::linear_to_srgb_255(lb) + 0.5f), 0, 255);
                lvl.pixels[dst_i] = (Color)((ir << 16) | (ig << 8) | ib);
            }
        }
        mips.push_back(std::move(lvl));
        mip_lin_tmp.push_back(std::move(lvl_lin));
        pw = mips.back().w;
        ph = mips.back().h;
        p_pix = mips.back().pixels.data();
        p_alp = use_a ? mips.back().alpha.data() : nullptr;
    }
    mipmap_enabled = !mips.empty();
    build_linear_cache();
    for (int lvl = 1; lvl < lin_mip_count && lvl - 1 < (int)mip_lin_tmp.size(); ++lvl) {
        const auto& src = mip_lin_tmp[lvl - 1];
        std::memcpy(lin_flat.data() + (size_t)mip_off[lvl], src.data(), src.size() * sizeof(uint32_t));
    }
}

inline float Texture::sample_alpha_lod(float u, float v, float lod) const {
    if (!has_alpha || !has_texels(width, height, alpha.size())) return 1.0f;
    if (!std::isfinite(u)) u = 0.0f;
    if (!std::isfinite(v)) v = 0.0f;
    if (!std::isfinite(lod)) lod = 0.0f;
    if (repeat) { u -= floorf(u); v -= floorf(v); }
    else { u = std::clamp(u, 0.0f, 1.0f); v = std::clamp(v, 0.0f, 1.0f); }
    int w = width, h = height;
    const uint8_t* data = alpha.data();
    if (mipmap_enabled && lod > 0.5f && !mips.empty()) {
        const int max_level = (int)std::min<size_t>(mips.size(), 31);
        const int idx = (int)std::min(lod + 0.5f, (float)max_level) - 1;
        if (has_texels(mips[idx].w, mips[idx].h, mips[idx].alpha.size())) {
            w = mips[idx].w;
            h = mips[idx].h;
            data = mips[idx].alpha.data();
        }
    }
    if (alpha_nearest || !bilinear) {
        int tx = std::clamp((int)(u * (float)w), 0, w - 1);
        int ty = std::clamp((int)(v * (float)h), 0, h - 1);
        return (float)data[(size_t)ty * (size_t)w + (size_t)tx] * (1.0f / 255.0f);
    }
    float fx = u * (float)w - 0.5f;
    float fy = v * (float)h - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - (float)x0, ty = fy - (float)y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    if (repeat) {
        x0 = ((x0 % w) + w) % w; x1 = ((x1 % w) + w) % w;
        y0 = ((y0 % h) + h) % h; y1 = ((y1 % h) + h) % h;
    } else {
        x0 = std::clamp(x0, 0, w - 1); x1 = std::clamp(x1, 0, w - 1);
        y0 = std::clamp(y0, 0, h - 1); y1 = std::clamp(y1, 0, h - 1);
    }
    float a00 = (float)data[(size_t)y0 * (size_t)w + (size_t)x0];
    float a10 = (float)data[(size_t)y0 * (size_t)w + (size_t)x1];
    float a01 = (float)data[(size_t)y1 * (size_t)w + (size_t)x0];
    float a11 = (float)data[(size_t)y1 * (size_t)w + (size_t)x1];
    float top = a00 + (a10 - a00) * tx;
    float bot = a01 + (a11 - a01) * tx;
    return (top + (bot - top) * ty) * (1.0f / 255.0f);
}

inline void Texture::sample_linear_rgb_lod(float u, float v, float lod, float& out_r, float& out_g, float& out_b) const {
    if (empty()) {
        out_r = out_g = out_b = 1.0f;
        return;
    }
    if (!mipmap_enabled || mips.empty()) {
        sample_linear_rgb(u, v, out_r, out_g, out_b);
        return;
    }
    if (!std::isfinite(u)) u = 0.0f;
    if (!std::isfinite(v)) v = 0.0f;
    if (!std::isfinite(lod)) lod = 0.0f;
    if (repeat) { u -= floorf(u); v -= floorf(v); }
    else { u = std::clamp(u, 0.0f, 1.0f); v = std::clamp(v, 0.0f, 1.0f); }
    const auto& s2l = PBRTables::get().srgb_to_lin;
    const int max_l = (int)std::min<size_t>(mips.size(), 31);
    const float clamped_lod = std::clamp(lod, 0.0f, (float)max_l);
    const int l0 = (int)floorf(clamped_lod);
    const int l1 = std::min(l0 + 1, max_l);
    const float frac = clamped_lod - (float)l0;

    // Smooth Sharp-Bilinear when mag_nearest is enabled:
    // Keeps close-up Minecraft pixels crisp while smoothly anti-aliasing 1px texel edges
    // and relaxing continuously from sharpness=4.0 (lod<=0) to 1.0 (lod>=1) with zero pop.
    const float sharp0 = (mag_nearest && l0 == 0) ? (4.0f - 3.0f * std::clamp(clamped_lod, 0.0f, 1.0f)) : 1.0f;

    auto fast_floor_i = [](float x) -> int {
        int i = (int)x;
        return i - (x < (float)i);
    };
    auto sample_lvl = [&](int lvl, float sharpness, float& r, float& g, float& b) {
        const int w = (lvl == 0) ? width : mips[lvl - 1].w;
        const int h = (lvl == 0) ? height : mips[lvl - 1].h;
        if (lvl && !has_texels(w, h, mips[lvl - 1].pixels.size())) {
            sample_linear_rgb(u, v, r, g, b);
            return;
        }
        const Color* pix = (lvl == 0) ? pixels.data() : mips[lvl - 1].pixels.data();
        const float uf = u * (float)w;
        const float vf = v * (float)h;
        if (!bilinear) {
            int tx = std::clamp((int)uf, 0, w - 1);
            int ty = std::clamp((int)vf, 0, h - 1);
            Color c = pix[(size_t)ty * (size_t)w + (size_t)tx];
            r = s2l[(c >> 16) & 0xFF]; g = s2l[(c >> 8) & 0xFF]; b = s2l[c & 0xFF];
            return;
        }
        const float fx = uf - 0.5f;
        const float fy = vf - 0.5f;
        int x0 = fast_floor_i(fx), y0 = fast_floor_i(fy);
        float tx = fx - (float)x0, ty = fy - (float)y0;
        if (sharpness > 1.001f) {
            tx = std::clamp((tx - 0.5f) * sharpness + 0.5f, 0.0f, 1.0f);
            ty = std::clamp((ty - 0.5f) * sharpness + 0.5f, 0.0f, 1.0f);
        }
        int x1 = x0 + 1, y1 = y0 + 1;
        if (atlas_tile_w > 0 && atlas_tile_h > 0) {
            const int tw = std::max(1, (lvl < 31) ? (atlas_tile_w >> lvl) : 1);
            const int th = std::max(1, (lvl < 31) ? (atlas_tile_h >> lvl) : 1);
            const int px_c = std::clamp((int)uf, 0, w - 1);
            const int py_c = std::clamp((int)vf, 0, h - 1);
            const int tmin_x = ((tw & (tw - 1)) == 0) ? (px_c & ~(tw - 1)) : ((px_c / tw) * tw);
            const int tmax_x = std::min(tmin_x + tw - 1, w - 1);
            const int tmin_y = ((th & (th - 1)) == 0) ? (py_c & ~(th - 1)) : ((py_c / th) * th);
            const int tmax_y = std::min(tmin_y + th - 1, h - 1);
            x0 = std::clamp(x0, tmin_x, tmax_x);
            x1 = std::clamp(x1, tmin_x, tmax_x);
            y0 = std::clamp(y0, tmin_y, tmax_y);
            y1 = std::clamp(y1, tmin_y, tmax_y);
        } else if (repeat) {
            x0 = ((x0 % w) + w) % w; x1 = ((x1 % w) + w) % w;
            y0 = ((y0 % h) + h) % h; y1 = ((y1 % h) + h) % h;
        } else {
            x0 = std::clamp(x0, 0, w - 1); x1 = std::clamp(x1, 0, w - 1);
            y0 = std::clamp(y0, 0, h - 1); y1 = std::clamp(y1, 0, h - 1);
        }
        const Color* row0 = pix + (size_t)y0 * (size_t)w;
        const Color* row1 = pix + (size_t)y1 * (size_t)w;
        const Color c00 = row0[x0], c10 = row0[x1];
        const Color c01 = row1[x0], c11 = row1[x1];
        const float otx = 1.0f - tx, oty = 1.0f - ty;
        const float w00 = otx * oty, w10 = tx * oty, w01 = otx * ty, w11 = tx * ty;
        r = w00 * s2l[(c00 >> 16) & 0xFF] + w10 * s2l[(c10 >> 16) & 0xFF] + w01 * s2l[(c01 >> 16) & 0xFF] + w11 * s2l[(c11 >> 16) & 0xFF];
        g = w00 * s2l[(c00 >> 8) & 0xFF] + w10 * s2l[(c10 >> 8) & 0xFF] + w01 * s2l[(c01 >> 8) & 0xFF] + w11 * s2l[(c11 >> 8) & 0xFF];
        b = w00 * s2l[c00 & 0xFF] + w10 * s2l[c10 & 0xFF] + w01 * s2l[c01 & 0xFF] + w11 * s2l[c11 & 0xFF];
    };

    float r0, g0, b0;
    sample_lvl(l0, sharp0, r0, g0, b0);
    if (l1 != l0 && frac > 0.0f) {
        float r1, g1, b1;
        sample_lvl(l1, 1.0f, r1, g1, b1);
        out_r = r0 + (r1 - r0) * frac;
        out_g = g0 + (g1 - g0) * frac;
        out_b = b0 + (b1 - b0) * frac;
    } else {
        out_r = r0; out_g = g0; out_b = b0;
    }
}

inline void Texture::sample_linear_rgb_lod_dither_fast(float u, float v, float lod, int px, int py, float& out_r, float& out_g, float& out_b) const {
    if (!mipmap_enabled || mips.empty() || empty()) {
        sample_linear_rgb(u, v, out_r, out_g, out_b);
        return;
    }
    if (!std::isfinite(u)) u = 0.0f;
    if (!std::isfinite(v)) v = 0.0f;
    if (!std::isfinite(lod)) lod = 0.0f;
    if (repeat) { u -= floorf(u); v -= floorf(v); }
    else { u = std::clamp(u, 0.0f, 1.0f); v = std::clamp(v, 0.0f, 1.0f); }
    const int max_l = (int)std::min<size_t>(mips.size(), 31);
    const float clamped_lod = std::clamp(lod, 0.0f, (float)max_l);
    const int l0 = (int)clamped_lod;
    const float frac = clamped_lod - (float)l0;
    static constexpr float DITHER2[4] = { 0.125f, 0.625f, 0.875f, 0.375f };
    const int lvl = (l0 < max_l && frac > DITHER2[(px & 1) | ((py & 1) << 1)]) ? (l0 + 1) : l0;
    const float sharpness = (mag_nearest && lvl == 0) ? (4.0f - 3.0f * std::clamp(clamped_lod, 0.0f, 1.0f)) : 1.0f;

    const int w = (lvl == 0) ? width : mips[lvl - 1].w;
    const int h = (lvl == 0) ? height : mips[lvl - 1].h;
    if (lvl && !has_texels(w, h, mips[lvl - 1].pixels.size())) {
        sample_linear_rgb(u, v, out_r, out_g, out_b);
        return;
    }
    const bool has_lin = (lvl < MAX_LIN_MIPS && lvl < lin_mip_count && mip_w[lvl] == w && mip_h[lvl] == h &&
                          mip_off[lvl] >= 0 && (size_t)mip_off[lvl] <= lin_flat.size() &&
                          (size_t)w * (size_t)h <= lin_flat.size() - (size_t)mip_off[lvl]);
    const float uf = u * (float)w;
    const float vf = v * (float)h;
    if (!bilinear) {
        const int tx = std::clamp((int)uf, 0, w - 1);
        const int ty = std::clamp((int)vf, 0, h - 1);
        const size_t ti = (size_t)ty * (size_t)w + (size_t)tx;
        if (has_lin) {
            const uint32_t p = lin_flat[(size_t)mip_off[lvl] + ti];
            out_r = (float)(p & 0x7FFu) * (1.0f / 2047.0f);
            out_g = (float)((p >> 11) & 0x7FFu) * (1.0f / 2047.0f);
            out_b = (float)(p >> 22) * (1.0f / 1023.0f);
        } else {
            const auto& s2l = PBRTables::get().srgb_to_lin;
            const Color* pix = (lvl == 0) ? pixels.data() : mips[lvl - 1].pixels.data();
            Color c = pix[ti];
            out_r = s2l[(c >> 16) & 0xFF]; out_g = s2l[(c >> 8) & 0xFF]; out_b = s2l[c & 0xFF];
        }
        return;
    }
    const float fx = uf - 0.5f;
    const float fy = vf - 0.5f;
    int x0 = (int)fx - (fx < (float)(int)fx);
    int y0 = (int)fy - (fy < (float)(int)fy);
    float tx = fx - (float)x0, ty = fy - (float)y0;
    if (sharpness > 1.001f) {
        tx = std::clamp((tx - 0.5f) * sharpness + 0.5f, 0.0f, 1.0f);
        ty = std::clamp((ty - 0.5f) * sharpness + 0.5f, 0.0f, 1.0f);
    }
    int x1 = x0 + 1, y1 = y0 + 1;
    if (atlas_tile_w > 0 && atlas_tile_h > 0) {
        const int tw = std::max(1, (lvl < 31) ? (atlas_tile_w >> lvl) : 1);
        const int th = std::max(1, (lvl < 31) ? (atlas_tile_h >> lvl) : 1);
        const int px_c = std::clamp((int)uf, 0, w - 1);
        const int py_c = std::clamp((int)vf, 0, h - 1);
        const int tmin_x = ((tw & (tw - 1)) == 0) ? (px_c & ~(tw - 1)) : ((px_c / tw) * tw);
        const int tmax_x = std::min(tmin_x + tw - 1, w - 1);
        const int tmin_y = ((th & (th - 1)) == 0) ? (py_c & ~(th - 1)) : ((py_c / th) * th);
        const int tmax_y = std::min(tmin_y + th - 1, h - 1);
        x0 = std::clamp(x0, tmin_x, tmax_x);
        x1 = std::clamp(x1, tmin_x, tmax_x);
        y0 = std::clamp(y0, tmin_y, tmax_y);
        y1 = std::clamp(y1, tmin_y, tmax_y);
    } else if (repeat) {
        if ((w & (w - 1)) == 0) { x0 &= (w - 1); x1 &= (w - 1); }
        else { x0 = ((x0 % w) + w) % w; x1 = ((x1 % w) + w) % w; }
        if ((h & (h - 1)) == 0) { y0 &= (h - 1); y1 &= (h - 1); }
        else { y0 = ((y0 % h) + h) % h; y1 = ((y1 % h) + h) % h; }
    } else {
        x0 = std::clamp(x0, 0, w - 1); x1 = std::clamp(x1, 0, w - 1);
        y0 = std::clamp(y0, 0, h - 1); y1 = std::clamp(y1, 0, h - 1);
    }
    if (has_lin) {
        const uint32_t* base = lin_flat.data() + (size_t)mip_off[lvl];
        const uint32_t* row0 = base + (size_t)y0 * (size_t)w;
        const uint32_t* row1 = base + (size_t)y1 * (size_t)w;
        const uint32_t p00 = row0[x0], p10 = row0[x1], p01 = row1[x0], p11 = row1[x1];
        const float otx = 1.0f - tx, oty = 1.0f - ty;
        const float w00 = otx * oty, w10 = tx * oty, w01 = otx * ty, w11 = tx * ty;
        out_r = (w00 * (float)(p00 & 0x7FFu) + w10 * (float)(p10 & 0x7FFu)
               + w01 * (float)(p01 & 0x7FFu) + w11 * (float)(p11 & 0x7FFu)) * (1.0f / 2047.0f);
        out_g = (w00 * (float)((p00 >> 11) & 0x7FFu) + w10 * (float)((p10 >> 11) & 0x7FFu)
               + w01 * (float)((p01 >> 11) & 0x7FFu) + w11 * (float)((p11 >> 11) & 0x7FFu)) * (1.0f / 2047.0f);
        out_b = (w00 * (float)(p00 >> 22) + w10 * (float)(p10 >> 22)
               + w01 * (float)(p01 >> 22) + w11 * (float)(p11 >> 22)) * (1.0f / 1023.0f);
        return;
    }
    const auto& s2l = PBRTables::get().srgb_to_lin;
    const Color* pix = (lvl == 0) ? pixels.data() : mips[lvl - 1].pixels.data();
    const Color* row0 = pix + (size_t)y0 * (size_t)w;
    const Color* row1 = pix + (size_t)y1 * (size_t)w;
    const Color c00 = row0[x0], c10 = row0[x1];
    const Color c01 = row1[x0], c11 = row1[x1];
    const float otx = 1.0f - tx, oty = 1.0f - ty;
    const float w00 = otx * oty, w10 = tx * oty, w01 = otx * ty, w11 = tx * ty;
    out_r = w00 * s2l[(c00 >> 16) & 0xFF] + w10 * s2l[(c10 >> 16) & 0xFF] + w01 * s2l[(c01 >> 16) & 0xFF] + w11 * s2l[(c11 >> 16) & 0xFF];
    out_g = w00 * s2l[(c00 >> 8) & 0xFF] + w10 * s2l[(c10 >> 8) & 0xFF] + w01 * s2l[(c01 >> 8) & 0xFF] + w11 * s2l[(c11 >> 8) & 0xFF];
    out_b = w00 * s2l[c00 & 0xFF] + w10 * s2l[c10 & 0xFF] + w01 * s2l[c01 & 0xFF] + w11 * s2l[c11 & 0xFF];
}

inline void Texture::sample_linear_rgb_lod_dither(float u, float v, float lod, int px, int py, float& out_r, float& out_g, float& out_b) const {
    sample_linear_rgb_lod_dither_fast(u, v, lod, px, py, out_r, out_g, out_b);
}

// Split-Sum Image-Based Lighting: Precomputed GGX DFG BRDF LUT + Diffuse Irradiance + Prefiltered Specular Mip Chain
struct EnvironmentIBL {
    struct RGBf { float r = 0.0f, g = 0.0f, b = 0.0f; };
    static constexpr int DFG_SIZE = 64;
    static constexpr int MIP_COUNT = 5;

    float intensity = 1.0f;
    int irr_w = 32, irr_h = 16;
    std::vector<RGBf> irradiance;
    RGBf sh_irr[9]{};
    bool has_sh = false;

    struct MipLevel {
        int w = 0, h = 0;
        std::vector<RGBf> data;
    };
    MipLevel prefilter[MIP_COUNT];

    struct DFGLut {
        float data[DFG_SIZE * DFG_SIZE * 2];
        uint32_t data_u32[DFG_SIZE * DFG_SIZE]; // Q1.15 packed: scale[15:0] | (bias[15:0] << 16)

        static inline float radical_inverse_vdc(uint32_t bits) {
            bits = (bits << 16u) | (bits >> 16u);
            bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
            bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
            bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
            bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
            return (float)bits * 2.3283064365386963e-10f;
        }

        DFGLut() {
            constexpr int SAMPLES = 64;
            constexpr float TWO_PI = 6.28318530718f;
            for (int ry = 0; ry < DFG_SIZE; ++ry) {
                const float rough = std::max(0.045f, ((float)ry + 0.5f) / (float)DFG_SIZE);
                const float alpha = rough * rough;
                const float alpha2 = alpha * alpha;
                for (int nx = 0; nx < DFG_SIZE; ++nx) {
                    const float NoV = std::max(0.005f, ((float)nx + 0.5f) / (float)DFG_SIZE);
                    const float Vx = sqrtf(std::max(0.0f, 1.0f - NoV * NoV));
                    const float Vz = NoV;
                    float A = 0.0f, B = 0.0f;
                    for (int i = 0; i < SAMPLES; ++i) {
                        const float xi1 = ((float)i + 0.5f) / (float)SAMPLES;
                        const float xi2 = radical_inverse_vdc((uint32_t)i);
                        const float phi = TWO_PI * xi1;
                        const float cosT = sqrtf(std::max(0.0f, (1.0f - xi2) / (1.0f + (alpha2 - 1.0f) * xi2)));
                        const float sinT = sqrtf(std::max(0.0f, 1.0f - cosT * cosT));
                        const float Hx = cosf(phi) * sinT;
                        const float Hz = cosT;
                        const float VoH = std::max(0.0f, Vx * Hx + Vz * Hz);
                        const float Lz = 2.0f * VoH * Hz - Vz;
                        const float NoL = std::max(0.0f, Lz);
                        const float NoH = std::max(0.0f, Hz);
                        if (NoL > 0.0f && NoH > 1e-5f) {
                            // Height-correlated Smith GGX visibility integration
                            const float gv = NoL * sqrtf(NoV * NoV * (1.0f - alpha2) + alpha2);
                            const float gl = NoV * sqrtf(NoL * NoL * (1.0f - alpha2) + alpha2);
                            const float w = (2.0f * VoH * NoL) / std::max(NoH * (gv + gl), 1e-6f);
                            const float omv = 1.0f - VoH;
                            const float omv2 = omv * omv;
                            const float Fc = omv2 * omv2 * omv;
                            A += (1.0f - Fc) * w;
                            B += Fc * w;
                        }
                    }
                    const size_t idx1 = (size_t)ry * (size_t)DFG_SIZE + (size_t)nx;
                    const size_t idx = idx1 * 2;
                    const float sc = A / (float)SAMPLES;
                    const float bi = B / (float)SAMPLES;
                    data[idx] = sc;
                    data[idx + 1] = bi;
                    const uint32_t qsc = (uint32_t)std::clamp((int)(sc * 32768.0f + 0.5f), 0, 65535);
                    const uint32_t qbi = (uint32_t)std::clamp((int)(bi * 32768.0f + 0.5f), 0, 65535);
                    data_u32[idx1] = qsc | (qbi << 16);
                }
            }
        }
    };

    static inline const DFGLut& dfg_lut() {
        static const DFGLut lut;
        return lut;
    }

    static inline void sample_dfg(float NoV, float roughness, float& out_scale, float& out_bias) {
        if (!std::isfinite(NoV)) NoV = 0.0f;
        if (!std::isfinite(roughness)) roughness = 0.5f;
        const float u = std::clamp(NoV, 0.0f, 1.0f) * (float)(DFG_SIZE - 1);
        const float v = std::clamp(roughness, 0.0f, 1.0f) * (float)(DFG_SIZE - 1);
        const int x0 = std::clamp((int)u, 0, DFG_SIZE - 1);
        const int y0 = std::clamp((int)v, 0, DFG_SIZE - 1);
        const int x1 = std::min(x0 + 1, DFG_SIZE - 1);
        const int y1 = std::min(y0 + 1, DFG_SIZE - 1);
        const float tx = u - (float)x0;
        const float ty = v - (float)y0;
        const float* d = dfg_lut().data;
        const size_t i00 = ((size_t)y0 * DFG_SIZE + (size_t)x0) * 2;
        const size_t i10 = ((size_t)y0 * DFG_SIZE + (size_t)x1) * 2;
        const size_t i01 = ((size_t)y1 * DFG_SIZE + (size_t)x0) * 2;
        const size_t i11 = ((size_t)y1 * DFG_SIZE + (size_t)x1) * 2;
        const float w00 = (1.0f - tx) * (1.0f - ty);
        const float w10 = tx * (1.0f - ty);
        const float w01 = (1.0f - tx) * ty;
        const float w11 = tx * ty;
        out_scale = w00 * d[i00]     + w10 * d[i10]     + w01 * d[i01]     + w11 * d[i11];
        out_bias  = w00 * d[i00 + 1] + w10 * d[i10 + 1] + w01 * d[i01 + 1] + w11 * d[i11 + 1];
    }

    static inline float fast_atan2_unit(float y, float x) {
        // Max error < 0.005 rad; returns angle in [-PI, PI]
        constexpr float PI = 3.14159265359f;
        constexpr float HALF_PI = 1.57079632679f;
        const float ax = fabsf(x), ay = fabsf(y);
        float a;
        if (ax >= ay) {
            const float z = y / (x + (x >= 0.0f ? 1e-12f : -1e-12f));
            a = z / (1.0f + 0.28f * z * z);
            if (x < 0.0f) a += (y >= 0.0f) ? PI : -PI;
        } else {
            const float z = x / (y + (y >= 0.0f ? 1e-12f : -1e-12f));
            a = (y >= 0.0f ? HALF_PI : -HALF_PI) - z / (1.0f + 0.28f * z * z);
        }
        return a;
    }

    static inline float fast_acos_unit(float x) {
        // Abramowitz & Stegun fast acos approximation, max error < 0.003 rad
        const float ax = fabsf(x);
        float ret = ((-0.0187293f * ax + 0.0742610f) * ax - 0.2121144f) * ax + 1.5707288f;
        ret *= sqrtf(std::max(0.0f, 1.0f - ax));
        return (x < 0.0f) ? (3.14159265359f - ret) : ret;
    }

    static inline void dir_to_equirect_uv(float dx, float dy, float dz, float& u, float& v) {
        constexpr float INV_2PI = 0.15915494309f;
        constexpr float INV_PI  = 0.31830988618f;
        u = (dx * dx + dz * dz > 1e-6f) ? (fast_atan2_unit(dz, dx) * INV_2PI + 0.5f) : 0.5f;
        v = fast_acos_unit(std::clamp(dy, -1.0f, 1.0f)) * INV_PI;
    }

    static inline RGBf sample_equirect_uv(const std::vector<RGBf>& buf, int w, int h, float u, float v) {
        if (w <= 0 || h <= 0 || w > INT32_MAX / 2 || h > INT32_MAX / 2 || (uint64_t)w * (uint64_t)h > buf.size())
            return { 0.0f, 0.0f, 0.0f };
        if (!std::isfinite(u)) u = 0.5f;
        if (!std::isfinite(v)) v = 0.5f;
        if (u < 0.0f || u > 1.0f) u -= floorf(u);
        v = std::clamp(v, 0.0f, 1.0f);
        const float fx = u * (float)w - 0.5f;
        const float fy = v * (float)h - 0.5f;
        int x0 = (int)fx - (fx < (float)(int)fx);
        const int y0_raw = (int)fy - (fy < (float)(int)fy);
        const float tx = fx - (float)x0;
        const float ty = fy - (float)y0_raw;
        if ((w & (w - 1)) == 0) {
            x0 &= (w - 1);
        } else {
            x0 = ((x0 % w) + w) % w;
        }
        const int x1 = (x0 + 1 < w) ? (x0 + 1) : 0;
        const int y0 = std::clamp(y0_raw, 0, h - 1);
        const int y1 = std::clamp(y0_raw + 1, 0, h - 1);
        const RGBf* r0 = buf.data() + (size_t)y0 * (size_t)w;
        const RGBf* r1 = buf.data() + (size_t)y1 * (size_t)w;
        const RGBf& c00 = r0[x0];
        const RGBf& c10 = r0[x1];
        const RGBf& c01 = r1[x0];
        const RGBf& c11 = r1[x1];
        const float otx = 1.0f - tx, oty = 1.0f - ty;
        const float w00 = otx * oty;
        const float w10 = tx * oty;
        const float w01 = otx * ty;
        const float w11 = tx * ty;
        return {
            w00 * c00.r + w10 * c10.r + w01 * c01.r + w11 * c11.r,
            w00 * c00.g + w10 * c10.g + w01 * c01.g + w11 * c11.g,
            w00 * c00.b + w10 * c10.b + w01 * c01.b + w11 * c11.b
        };
    }

    static inline RGBf sample_equirect(const std::vector<RGBf>& buf, int w, int h, float dx, float dy, float dz) {
        float u, v;
        dir_to_equirect_uv(dx, dy, dz, u, v);
        return sample_equirect_uv(buf, w, h, u, v);
    }

    inline RGBf sample_irradiance(float nx, float ny, float nz) const {
        if (has_sh) {
            if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz))
                return sh_irr[0];
            const float r = sh_irr[0].r + sh_irr[1].r * ny + sh_irr[2].r * nz + sh_irr[3].r * nx
                          + sh_irr[4].r * (nx * ny) + sh_irr[5].r * (ny * nz) + sh_irr[6].r * (3.0f * nz * nz - 1.0f)
                          + sh_irr[7].r * (nx * nz) + sh_irr[8].r * (nx * nx - ny * ny);
            const float g = sh_irr[0].g + sh_irr[1].g * ny + sh_irr[2].g * nz + sh_irr[3].g * nx
                          + sh_irr[4].g * (nx * ny) + sh_irr[5].g * (ny * nz) + sh_irr[6].g * (3.0f * nz * nz - 1.0f)
                          + sh_irr[7].g * (nx * nz) + sh_irr[8].g * (nx * nx - ny * ny);
            const float b = sh_irr[0].b + sh_irr[1].b * ny + sh_irr[2].b * nz + sh_irr[3].b * nx
                          + sh_irr[4].b * (nx * ny) + sh_irr[5].b * (ny * nz) + sh_irr[6].b * (3.0f * nz * nz - 1.0f)
                          + sh_irr[7].b * (nx * nz) + sh_irr[8].b * (nx * nx - ny * ny);
            return { std::max(0.0f, r), std::max(0.0f, g), std::max(0.0f, b) };
        }
        if (irr_w <= 0 || irr_h <= 0 || irradiance.size() < (size_t)irr_w * (size_t)irr_h)
            return { 0.15f, 0.15f, 0.15f };
        return sample_equirect(irradiance, irr_w, irr_h, nx, ny, nz);
    }

    inline RGBf sample_prefiltered(float rx, float ry, float rz, float roughness) const {
        if (!std::isfinite(roughness)) roughness = 0.5f;
        const float lod = std::clamp(roughness, 0.0f, 1.0f) * (float)(MIP_COUNT - 1);
        const int m0 = std::clamp((int)lod, 0, MIP_COUNT - 1);
        const int m1 = std::min(m0 + 1, MIP_COUNT - 1);
        const float t = lod - (float)m0;
        if (prefilter[m0].w <= 0 || prefilter[m0].h <= 0 ||
            prefilter[m0].data.size() < (size_t)prefilter[m0].w * (size_t)prefilter[m0].h)
            return { 0.0f, 0.0f, 0.0f };
        float u, v;
        dir_to_equirect_uv(rx, ry, rz, u, v);
        const RGBf c0 = sample_equirect_uv(prefilter[m0].data, prefilter[m0].w, prefilter[m0].h, u, v);
        if (m0 == m1 || t < 1e-4f || prefilter[m1].w <= 0 || prefilter[m1].h <= 0 ||
            prefilter[m1].data.size() < (size_t)prefilter[m1].w * (size_t)prefilter[m1].h)
            return c0;
        const RGBf c1 = sample_equirect_uv(prefilter[m1].data, prefilter[m1].w, prefilter[m1].h, u, v);
        return { c0.r + (c1.r - c0.r) * t, c0.g + (c1.g - c0.g) * t, c0.b + (c1.b - c0.b) * t };
    }

    template <typename EnvFn>
    static std::shared_ptr<EnvironmentIBL> BuildFromCallback(EnvFn&& env_radiance, float intensity_scale = 1.0f) {
        auto ibl = std::make_shared<EnvironmentIBL>();
        ibl->intensity = intensity_scale;
        constexpr float PI = 3.14159265359f;
        constexpr float TWO_PI = 6.28318530718f;

        auto make_basis = [](float nx, float ny, float nz,
                             float& tx, float& ty, float& tz,
                             float& bx, float& by, float& bz) {
            const float ux = (fabsf(ny) < 0.99f) ? 0.0f : 1.0f;
            const float uy = (fabsf(ny) < 0.99f) ? 1.0f : 0.0f;
            const float uz = 0.0f;
            tx = uy * nz - uz * ny;
            ty = uz * nx - ux * nz;
            tz = ux * ny - uy * nx;
            const float il = 1.0f / sqrtf(tx * tx + ty * ty + tz * tz + 1e-12f);
            tx *= il; ty *= il; tz *= il;
            bx = ny * tz - nz * ty;
            by = nz * tx - nx * tz;
            bz = nx * ty - ny * tx;
        };

        // 1. Convolve Diffuse Irradiance Map (cosine-weighted hemisphere integral)
        ibl->irradiance.resize((size_t)ibl->irr_w * (size_t)ibl->irr_h);
        constexpr int IRR_SAMPLES = 48;
        for (int y = 0; y < ibl->irr_h; ++y) {
            const float theta = ((float)y + 0.5f) / (float)ibl->irr_h * PI;
            const float st = sinf(theta), ct = cosf(theta);
            for (int x = 0; x < ibl->irr_w; ++x) {
                const float phi = (((float)x + 0.5f) / (float)ibl->irr_w - 0.5f) * TWO_PI;
                const float nx = st * cosf(phi), ny = ct, nz = st * sinf(phi);
                float tx, ty, tz, bx, by, bz;
                make_basis(nx, ny, nz, tx, ty, tz, bx, by, bz);
                float sr = 0.0f, sg = 0.0f, sb = 0.0f;
                for (int i = 0; i < IRR_SAMPLES; ++i) {
                    const float xi1 = ((float)i + 0.5f) / (float)IRR_SAMPLES;
                    const float xi2 = DFGLut::radical_inverse_vdc((uint32_t)i);
                    const float r = sqrtf(xi1);
                    const float a = TWO_PI * xi2;
                    const float lx = r * cosf(a), ly = r * sinf(a), lz = sqrtf(std::max(0.0f, 1.0f - xi1));
                    const float wx = tx * lx + bx * ly + nx * lz;
                    const float wy = ty * lx + by * ly + ny * lz;
                    const float wz = tz * lx + bz * ly + nz * lz;
                    const RGBf c = env_radiance(wx, wy, wz);
                    sr += c.r; sg += c.g; sb += c.b;
                }
                const float inv_n = 1.0f / (float)IRR_SAMPLES;
                ibl->irradiance[(size_t)y * (size_t)ibl->irr_w + (size_t)x] = { sr * inv_n, sg * inv_n, sb * inv_n };
            }
        }
        auto unify_poles = [](std::vector<RGBf>& buf, int w, int h) {
            if (w <= 0 || h <= 0) return;
            for (int row : { 0, h - 1 }) {
                float r = 0.0f, g = 0.0f, b = 0.0f;
                for (int x = 0; x < w; ++x) {
                    const auto& c = buf[(size_t)row * (size_t)w + (size_t)x];
                    r += c.r; g += c.g; b += c.b;
                }
                const float inv_w = 1.0f / (float)w;
                RGBf avg{ r * inv_w, g * inv_w, b * inv_w };
                for (int x = 0; x < w; ++x)
                    buf[(size_t)row * (size_t)w + (size_t)x] = avg;
            }
        };
        unify_poles(ibl->irradiance, ibl->irr_w, ibl->irr_h);

        // Project diffuse irradiance onto 9-coefficient L2 real spherical harmonics for O(1) SIMD eval
        {
            constexpr float c0 = 0.28209479f;
            constexpr float c1 = 0.48860251f;
            constexpr float c2 = 1.09254843f;
            constexpr float c3 = 0.31539157f;
            constexpr float c4 = 0.54627422f;
            const float basis_c[9] = { c0, c1, c1, c1, c2, c2, c3, c2, c4 };
            RGBf accum[9]{};
            double wsum = 0.0;
            for (int y = 0; y < ibl->irr_h; ++y) {
                const float theta = ((float)y + 0.5f) / (float)ibl->irr_h * PI;
                const float st = sinf(theta), ct = cosf(theta);
                for (int x = 0; x < ibl->irr_w; ++x) {
                    const float phi = (((float)x + 0.5f) / (float)ibl->irr_w - 0.5f) * TWO_PI;
                    const float nx = st * cosf(phi), ny = ct, nz = st * sinf(phi);
                    const RGBf& e = ibl->irradiance[(size_t)y * (size_t)ibl->irr_w + (size_t)x];
                    const float dw = st;
                    wsum += (double)dw;
                    const float b[9] = {
                        c0, c1 * ny, c1 * nz, c1 * nx,
                        c2 * nx * ny, c2 * ny * nz, c3 * (3.0f * nz * nz - 1.0f),
                        c2 * nx * nz, c4 * (nx * nx - ny * ny)
                    };
                    for (int k = 0; k < 9; ++k) {
                        const float wk = b[k] * dw;
                        accum[k].r += e.r * wk;
                        accum[k].g += e.g * wk;
                        accum[k].b += e.b * wk;
                    }
                }
            }
            const float norm_s = (wsum > 1e-8) ? (float)((4.0 * 3.14159265358979323846) / wsum) : 0.0f;
            for (int k = 0; k < 9; ++k) {
                const float s = norm_s * basis_c[k];
                ibl->sh_irr[k] = { accum[k].r * s, accum[k].g * s, accum[k].b * s };
            }
            ibl->has_sh = true;
        }

        // 2. Build Prefiltered Specular Mip Chain (GGX importance sampling per roughness mip)
        const int mip_ws[MIP_COUNT] = { 64, 32, 16, 8, 4 };
        const int mip_hs[MIP_COUNT] = { 32, 16, 8, 4, 2 };
        for (int m = 0; m < MIP_COUNT; ++m) {
            const int mw = mip_ws[m], mh = mip_hs[m];
            ibl->prefilter[m].w = mw;
            ibl->prefilter[m].h = mh;
            ibl->prefilter[m].data.resize((size_t)mw * (size_t)mh);
            const float rough = (float)m / (float)(MIP_COUNT - 1);
            const float alpha = std::max(0.02f, rough * rough);
            const float alpha2 = alpha * alpha;
            const int samples = (m == 0) ? 1 : 32;
            for (int y = 0; y < mh; ++y) {
                const float theta = ((float)y + 0.5f) / (float)mh * PI;
                const float st = sinf(theta), ct = cosf(theta);
                for (int x = 0; x < mw; ++x) {
                    const float phi = (((float)x + 0.5f) / (float)mw - 0.5f) * TWO_PI;
                    const float rx = st * cosf(phi), ry = ct, rz = st * sinf(phi);
                    if (m == 0) {
                        ibl->prefilter[m].data[(size_t)y * (size_t)mw + (size_t)x] = env_radiance(rx, ry, rz);
                        continue;
                    }
                    float tx, ty, tz, bx, by, bz;
                    make_basis(rx, ry, rz, tx, ty, tz, bx, by, bz);
                    float sr = 0.0f, sg = 0.0f, sb = 0.0f, wsum = 0.0f;
                    for (int i = 0; i < samples; ++i) {
                        const float xi1 = ((float)i + 0.5f) / (float)samples;
                        const float xi2 = DFGLut::radical_inverse_vdc((uint32_t)i);
                        const float p = TWO_PI * xi1;
                        const float cosT = sqrtf(std::max(0.0f, (1.0f - xi2) / (1.0f + (alpha2 - 1.0f) * xi2)));
                        const float sinT = sqrtf(std::max(0.0f, 1.0f - cosT * cosT));
                        const float hx_l = cosf(p) * sinT, hy_l = sinf(p) * sinT, hz_l = cosT;
                        const float hx = tx * hx_l + bx * hy_l + rx * hz_l;
                        const float hy = ty * hx_l + by * hy_l + ry * hz_l;
                        const float hz = tz * hx_l + bz * hy_l + rz * hz_l;
                        const float rdh = rx * hx + ry * hy + rz * hz;
                        const float lx = 2.0f * rdh * hx - rx;
                        const float ly = 2.0f * rdh * hy - ry;
                        const float lz = 2.0f * rdh * hz - rz;
                        const float NoL = rx * lx + ry * ly + rz * lz;
                        if (NoL > 0.0f) {
                            const RGBf c = env_radiance(lx, ly, lz);
                            sr += c.r * NoL;
                            sg += c.g * NoL;
                            sb += c.b * NoL;
                            wsum += NoL;
                        }
                    }
                    const float iw = (wsum > 1e-5f) ? (1.0f / wsum) : 0.0f;
                    ibl->prefilter[m].data[(size_t)y * (size_t)mw + (size_t)x] = { sr * iw, sg * iw, sb * iw };
                }
            }
        }
        // Ensure DFG LUT is initialized on main thread
        (void)dfg_lut();
        for (int m = 0; m < MIP_COUNT; ++m)
            unify_poles(ibl->prefilter[m].data, ibl->prefilter[m].w, ibl->prefilter[m].h);
        return ibl;
    }

    // Studio HDR environment: overhead softbox + warm key rim + cool fill + dark floor bounce
    static std::shared_ptr<EnvironmentIBL> Studio(float intensity_scale = 1.0f) {
        return BuildFromCallback([](float x, float y, float z) -> RGBf {
            // Sky-to-ground gradient
            const float up = std::clamp(y * 0.5f + 0.5f, 0.0f, 1.0f);
            float r = 0.06f + 0.16f * up;
            float g = 0.07f + 0.20f * up;
            float b = 0.09f + 0.28f * up;
            // Overhead studio softbox
            if (y > 0.65f) {
                const float sb = std::clamp((y - 0.65f) / 0.25f, 0.0f, 1.0f);
                const float s2 = sb * sb;
                r += 2.6f * s2; g += 2.5f * s2; b += 2.4f * s2;
            }
            // Warm key light panel (+X, +Y, -Z)
            const float key_dot = std::max(0.0f, x * 0.65f + y * 0.55f - z * 0.52f);
            const float key = powf(key_dot, 16.0f);
            r += 4.2f * key; g += 3.2f * key; b += 2.1f * key;
            // Cool rim light strip (-X, +Y, +Z)
            const float rim_dot = std::max(0.0f, -x * 0.72f + y * 0.35f + z * 0.60f);
            const float rim = powf(rim_dot, 12.0f);
            r += 1.2f * rim; g += 2.1f * rim; b += 3.6f * rim;
            return { r, g, b };
        }, intensity_scale);
    }

    // Outdoor physical sky + HDR sun disc + warm ground bounce
    static std::shared_ptr<EnvironmentIBL> OutdoorSky(float intensity_scale = 1.0f) {
        return BuildFromCallback([](float x, float y, float z) -> RGBf {
            if (y >= 0.0f) {
                const float h = powf(1.0f - y, 3.0f);
                float r = 0.16f + 0.52f * h;
                float g = 0.36f + 0.44f * h;
                float b = 0.78f + 0.16f * h;
                const float sun_dot = std::max(0.0f, x * 0.55f + y * 0.65f - z * 0.52f);
                const float sun_halo = powf(sun_dot, 24.0f) * 2.5f;
                const float sun_disc = (sun_dot > 0.992f) ? 14.0f : 0.0f;
                r += (sun_halo + sun_disc) * 1.05f;
                g += (sun_halo + sun_disc) * 0.95f;
                b += (sun_halo + sun_disc) * 0.78f;
                return { r, g, b };
            }
            const float gnd = std::clamp(-y, 0.0f, 1.0f);
            return { 0.18f - 0.10f * gnd, 0.15f - 0.08f * gnd, 0.11f - 0.06f * gnd };
        }, intensity_scale);
    }
};

struct Material {
    float k_ambient = 0.2f, k_diffuse = 0.8f, k_specular = 0.2f;
    float ns = 32.0f;              // specular exponent (shininess), MTL Ns
    // Full PBR Metallic-Roughness workflow (opt-in via pbr = true or Material::PBR(...))
    bool pbr = false;
    float metallic = 0.0f;         // [0, 1]
    float roughness = 0.5f;        // [0.045, 1]
    float ao = 1.0f;               // [0, 1]
    float ior = 1.5f;              // Dielectric index of refraction (1.5 -> F0 = 0.04)
    float normal_scale = 1.0f;     // Tangent-space normal map strength
    float emissive_strength = 0.0f;// HDR emissive radiance multiplier
    float emissive_r = 0.0f, emissive_g = 0.0f, emissive_b = 0.0f; // Linear RGB emissive

    static inline Material PBR(float metallic = 0.0f,
                               float roughness = 0.5f,
                               float ao = 1.0f,
                               float ior = 1.5f,
                               float normal_scale = 1.0f,
                               Vec3 emissive_srgb = Vec3(0, 0, 0),
                               float emissive_strength = 0.0f) {
        Material m;
        m.k_ambient = 0.2f;
        m.k_diffuse = 0.8f;
        m.k_specular = 0.2f;
        m.ns = 32.0f;
        m.pbr = true;
        m.metallic = std::clamp(metallic, 0.0f, 1.0f);
        m.roughness = std::clamp(roughness, 0.045f, 1.0f);
        m.ao = std::clamp(ao, 0.0f, 1.0f);
        m.ior = std::max(1.0f, ior);
        m.normal_scale = normal_scale;
        m.emissive_strength = std::max(0.0f, emissive_strength);
        m.emissive_r = PBRTables::srgb_u8_to_linear(emissive_srgb.x);
        m.emissive_g = PBRTables::srgb_u8_to_linear(emissive_srgb.y);
        m.emissive_b = PBRTables::srgb_u8_to_linear(emissive_srgb.z);
        return m;
    }
};

struct Light {
    Vec4 pos;
    Vec3 color;
    float intensity{};
};

struct Mesh {
    Vec4 center;
    std::vector<Vec4> vertices;
    std::vector<int> indices;
    std::vector<Vec3> colors;
    Material material;
    float bounding_radius = 0;
    std::vector<Vec4> normals;
    std::vector<Vec2f> uvs;
    std::shared_ptr<Texture> texture = nullptr;
    std::vector<Vec4> tangents{};
    std::shared_ptr<Texture> normal_map = nullptr;
    std::shared_ptr<Texture> metallic_roughness_map = nullptr;
    std::shared_ptr<Texture> ao_map = nullptr;
    std::shared_ptr<Texture> emissive_map = nullptr;
    std::vector<int16_t> face_tiles{}; // optional per-triangle tile id: (row<<8)|col for tile-local repeat, -1 = standard atlas UV
    // Pure SoA vertex position streams for AVX2 8-wide projection + tight world AABB
    std::vector<float> vx{}, vy{}, vz{};
    Vec4 aabb_min{ 0, 0, 0, 1 }, aabb_max{ 0, 0, 0, 1 };
    bool has_aabb = false;
    // Optional per-face SSAO opacity (255 = solid). Does not affect color, depth or shadows.
    std::vector<uint8_t> face_ao_opacity;
    void sync_soa_vertices() {
        const size_t n = vertices.size();
        vx.resize(n); vy.resize(n); vz.resize(n);
        if (n == 0) {
            has_aabb = false;
            return;
        }
        float mnx = vertices[0].x, mxx = mnx;
        float mny = vertices[0].y, mxy = mny;
        float mnz = vertices[0].z, mxz = mnz;
        for (size_t i = 0; i < n; ++i) {
            const float x = vertices[i].x;
            const float y = vertices[i].y;
            const float z = vertices[i].z;
            vx[i] = x; vy[i] = y; vz[i] = z;
            if (x < mnx) mnx = x;
            if (x > mxx) mxx = x;
            if (y < mny) mny = y;
            if (y > mxy) mxy = y;
            if (z < mnz) mnz = z;
            if (z > mxz) mxz = z;
        }
        aabb_min = Vec4(mnx, mny, mnz, 1.0f);
        aabb_max = Vec4(mxx, mxy, mxz, 1.0f);
        has_aabb = true;
    }
    void compute_smooth_normals();
    void compute_tangents();
    static Mesh Cube(const Vec4& center, float r, const std::vector<Vec3>& colors, const Material& material);
    static Mesh Plane(const Vec4& center, float r, const std::vector<Vec3>& colors, const Material& material);
    static Mesh Sphere(const Vec4& center,
                       float r,
                       int stacks,
                       int slices,
                       const std::vector<Vec3>& colors,
                       const Material& material);
    static std::vector<Mesh> LoadOBJ(const char* path,
                                     const std::vector<Vec3>& colors = {Vec3(200, 200, 200)},
                                     const Material& material = Material{0.4f, 0.8f, 0.3f});
    static std::vector<Mesh> LoadGLTF(const char* path);
};

inline Vec3
mesh_face_color(const Mesh& mesh, int ti) {
    const size_t n = mesh.colors.size();
    if (n == 0)
        return Vec3(255, 255, 255);
    if (n == 1) return mesh.colors.front();
    const size_t count = mesh.indices.size();
    const size_t offset = (size_t)ti;
    if (offset >= count) return mesh.colors.front();
    if (n == count) return mesh.colors[offset];
    if (count % 3 == 0 && n == count / 3) return mesh.colors[offset / 3];
    if (count % 6 == 0 && n == count / 6) return mesh.colors[offset / 6];
    return mesh.colors[(offset / 3) % n];
}

struct FogConfig {
    bool enabled = false;
    Vec3 color{ 18, 22, 32 };
    float start = 15.0f;
    float end = 65.0f;
};

struct ShadowMap {
    bool enabled = false;
    int size = 256;
    float bias = 0.45f;
    float half_extent = 35.0f;
    Mat4 view_to_light;
    std::vector<float> depth;
    // Renderer point lights use six faces (+X,-X,+Y,-Y,+Z,-Z), storing 1/face depth.
    // Manually supplied orthographic maps keep the original linear depth convention.
    bool cube = false;

    static Vec4 face_coords(const Vec4& p, int face) {
        switch (face) {
            case 0: return { -p.z, -p.y,  p.x, 1 };
            case 1: return {  p.z, -p.y, -p.x, 1 };
            case 2: return {  p.x,  p.z,  p.y, 1 };
            case 3: return {  p.x, -p.z, -p.y, 1 };
            case 4: return {  p.x, -p.y,  p.z, 1 };
            default: return { -p.x, -p.y, -p.z, 1 };
        }
    }
};

struct RenderEffects {
    const FogConfig* fog = nullptr;
    const ShadowMap* shadow = nullptr;
    bool tone_mapping = true;
    bool dithering = true;
    // Precomputed shadow-map projection constants (avoids per-triangle setup)
    Vec4 sm_ur{ 0, 0, 0, 0 };
    Vec4 sm_vr{ 0, 0, 0, 0 };
    Vec4 sm_zr{ 0, 0, 0, 0 };
    float sm_norm_offset = 0.0f;
    int sm_size = 0;
    const float* sm_depth = nullptr;
    const EnvironmentIBL* ibl = nullptr;
    float exposure = 1.0f;
    // View-to-world 3x3 rotation (transpose of upper-left 3x3 of view matrix) for IBL sampling
    float iv00 = 1.0f, iv01 = 0.0f, iv02 = 0.0f;
    float iv10 = 0.0f, iv11 = 1.0f, iv12 = 0.0f;
    float iv20 = 0.0f, iv21 = 0.0f, iv22 = 1.0f;
    // Precomputed linear fog parameters (avoids per-triangle sRGB LUT & division)
    bool fog_ready = false;
    float fog_start_pre = 0.0f;
    float fog_inv_range_pre = 0.0f;
    float fog_lin_r = 0.0f, fog_lin_g = 0.0f, fog_lin_b = 0.0f;

    const float* screen_ao = nullptr;
    int ao_stride = 0;
    const float* ao_row(int x, int y) const { return screen_ao + (size_t)y * ao_stride + x; }
    const RenderEffects* shadow_views = nullptr;
    size_t shadow_count = 0;
    const RenderEffects* shadow_for(size_t light) const {
        if (shadow_views) return light < shadow_count ? shadow_views + light : nullptr;
        return light == 0 && sm_depth ? this : nullptr; // manual maps
    }
    float visibility(int light, float x, float y, float z, float nx, float ny, float nz) const {
        const auto* view = shadow_for((size_t)light);
        return view ? view->sample_shadow(x, y, z, nx, ny, nz) : 1.0f;
    }

    void precompute_fog() {
        if (fog && fog->enabled && fog->end > fog->start) {
            fog_ready = true;
            fog_start_pre = fog->start;
            fog_inv_range_pre = 1.0f / (fog->end - fog->start);
            fog_lin_r = PBRTables::srgb_u8_to_linear(fog->color.x);
            fog_lin_g = PBRTables::srgb_u8_to_linear(fog->color.y);
            fog_lin_b = PBRTables::srgb_u8_to_linear(fog->color.z);
        } else {
            fog_ready = false;
            fog_start_pre = fog_inv_range_pre = fog_lin_r = fog_lin_g = fog_lin_b = 0.0f;
        }
    }

    void set_view_matrix(const Mat4& vm) {
        const Vec4& r0 = vm.row(0);
        const Vec4& r1 = vm.row(1);
        const Vec4& r2 = vm.row(2);
        iv00 = r0.x; iv01 = r1.x; iv02 = r2.x;
        iv10 = r0.y; iv11 = r1.y; iv12 = r2.y;
        iv20 = r0.z; iv21 = r1.z; iv22 = r2.z;
    }

    void precompute_shadow() {
        sm_depth = nullptr;
        sm_size = 0;
        if (!shadow || !shadow->enabled || shadow->size < (shadow->cube ? 4 : 2))
            return;
        const size_t s = (size_t)shadow->size;
        if (shadow->depth.size() / s / s < (shadow->cube ? 6u : 1u))
            return;
        if (shadow->cube) {
            sm_size = shadow->size;
            sm_depth = shadow->depth.data();
            sm_ur = shadow->view_to_light.row(0);
            sm_vr = shadow->view_to_light.row(1);
            sm_zr = shadow->view_to_light.row(2);
            return;
        }
        if (!(shadow->half_extent > 1e-6f))
            return;
        const float sm_half_scale = 0.5f * (float)shadow->size / shadow->half_extent;
        const float sm_center = 0.5f * (float)shadow->size;
        const float sm_texel_world = 2.0f * shadow->half_extent / (float)shadow->size;
        const float sm_bias = std::max(shadow->bias, sm_texel_world * 0.75f);
        sm_norm_offset = sm_texel_world * 1.5f;
        sm_size = shadow->size;
        sm_depth = shadow->depth.data();
        const Vec4& r0 = shadow->view_to_light.row(0);
        const Vec4& r1 = shadow->view_to_light.row(1);
        const Vec4& r2 = shadow->view_to_light.row(2);
        const float cm = sm_center - 0.5f;
        sm_ur = { r0.x * sm_half_scale, r0.y * sm_half_scale, r0.z * sm_half_scale, r0.w * sm_half_scale + cm };
        sm_vr = { -r1.x * sm_half_scale, -r1.y * sm_half_scale, -r1.z * sm_half_scale, -r1.w * sm_half_scale + cm };
        sm_zr = { r2.x, r2.y, r2.z, r2.w - sm_bias };
    }

    float sample_shadow(float x, float y, float z, float nx, float ny, float nz) const {
        if (!shadow || !sm_depth || sm_size < 2)
            return 1.0f;
        const bool cube = shadow->cube;
        const float offset = cube ? 0.0f : sm_norm_offset;
        const Vec4 p{ x + offset * nx, y + offset * ny, z + offset * nz, 1 };
        Vec4 q{ sm_ur * p, sm_vr * p, sm_zr * p, 1 };
        const float* depth = sm_depth;
        if (cube) {
            // Size the normal offset to one local texel rather than the entire scene.
            const float scale = 0.5f * (float)(sm_size - 2);
            const float extent = std::max({ fabsf(q.x), fabsf(q.y), fabsf(q.z) });
            const Vec4 n{ nx, ny, nz, 0 };
            q = q + Vec4(sm_ur.dot3(n), sm_vr.dot3(n), sm_zr.dot3(n), 0) * (extent / scale);
            const float ax = fabsf(q.x), ay = fabsf(q.y), az = fabsf(q.z);
            const int face = ax >= ay && ax >= az ? (q.x < 0 ? 1 : 0) :
                             ay >= az ? (q.y < 0 ? 3 : 2) : (q.z < 0 ? 5 : 4);
            q = ShadowMap::face_coords(q, face);
            const float receiver = q.z - std::max(shadow->bias, 0.5f * extent / scale);
            if (!(receiver > 0.0f))
                return 1.0f;
            // One guard texel around each face keeps the full PCF footprint at seams.
            const float center = 0.5f * (float)(sm_size - 1);
            q.x = center + scale * (q.x / q.z);
            q.y = center + scale * (q.y / q.z);
            q.z = 1.0f / receiver;
            depth += (size_t)face * (size_t)sm_size * (size_t)sm_size;
        }
        if (!(q.x >= 0 && q.y >= 0 && q.x < (float)(sm_size - 1) && q.y < (float)(sm_size - 1)) ||
            !std::isfinite(q.z))
            return 1.0f;
        const int u = (int)q.x, v = (int)q.y;
        const float tx = q.x - (float)u, ty = q.y - (float)v;
        depth += (size_t)v * (size_t)sm_size + (size_t)u;
        auto visible = [&](float d) { return (cube ? q.z >= d : q.z <= d) ? 1.0f : 0.0f; };
        const float a = visible(depth[0]), b = visible(depth[1]);
        const float c = visible(depth[sm_size]), d = visible(depth[sm_size + 1]);
        const float top = a + (b - a) * tx, bottom = c + (d - c) * tx;
        return top + (bottom - top) * ty;
    }
};

struct Tile {
    int x_start, x_end, y_start, y_end;
};
struct ID {
    int begin = 0, end = 0;
    uint64_t group_id = 0;
};
enum class AA { SSAA, NOAA, FXAA, TAA };

struct Cell {
    Vec3 bg{ 0, 0, 0 }, fg{ 255, 255, 255 };
    char ch = ' ';
    bool transparent = false, has_text = false;
};

