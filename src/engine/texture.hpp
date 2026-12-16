// ============================================================
//  Core data types
// ============================================================
struct Vec2f {
    float u = 0.0f;
    float v = 0.0f;
};

namespace detail {
struct CloseFile { void operator()(FILE* f) const { std::fclose(f); } };
using File = std::unique_ptr<FILE, CloseFile>;
}

struct Texture {
    static constexpr int MAX_LIN_MIPS = 16;
    static inline uint32_t pack_lin_rgb111110(float r, float g, float b) {
        auto quantize = [](float value, float scale) -> uint32_t {
            if (!(value > 0.0f)) return 0;
            return (uint32_t)(std::min(value, 1.0f) * scale + 0.5f);
        };
        const uint32_t qr = quantize(r, 2047.0f);
        const uint32_t qg = quantize(g, 2047.0f);
        const uint32_t qb = quantize(b, 1023.0f);
        return qr | (qg << 11) | (qb << 22);
    }
    int width = 0;
    int height = 0;
    std::vector<Color> pixels;
    // Flat contiguous R11G11B10 linear cache across level 0 + all mip levels (4 bytes/texel)
    std::vector<uint32_t> lin_flat;
    int32_t mip_w[MAX_LIN_MIPS]{};
    int32_t mip_h[MAX_LIN_MIPS]{};
    int32_t mip_off[MAX_LIN_MIPS]{};
    int32_t mip_tw_mask[MAX_LIN_MIPS]{};
    int32_t mip_tw_m1[MAX_LIN_MIPS]{};
    int32_t mip_th_mask[MAX_LIN_MIPS]{};
    int32_t mip_th_m1[MAX_LIN_MIPS]{};
    int lin_mip_count = 0;
    int lin_cached_tw = 0;
    int lin_cached_th = 0;
    bool lin_fast_avx2 = false;
    bool repeat = true;
    bool bilinear = true;
    struct MipLevel {
        int w = 0;
        int h = 0;
        std::vector<Color> pixels;
        std::vector<uint8_t> alpha;
    };
    std::vector<uint8_t> alpha;
    std::vector<MipLevel> mips;
    bool has_alpha = false;
    bool mipmap_enabled = false;
    float alpha_cutoff = 0.5f;
    int atlas_tile_w = 0;
    int atlas_tile_h = 0;
    bool mag_nearest = false;
    bool alpha_nearest = true;
    bool is_linear_data = false; // Set for linear-encoded maps (e.g. tangent-space normal maps)

  private:
    // Share bounded parsing and sample validation between color and opacity maps.
    struct Netpbm {
        detail::File fp;
        int width = 0, height = 0, maxval = 0, channels = 0;
        bool binary = false;

        explicit Netpbm(const char* path) : fp(path ? fopen(path, "rb") : nullptr) {}

        static bool space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

        bool number(int limit, int& value) {
            int c = fgetc(fp.get());
            while (space(c) || c == '#') {
                if (c == '#')
                    do { c = fgetc(fp.get()); } while (c != EOF && c != '\n' && c != '\r');
                c = fgetc(fp.get());
            }
            if (c < '0' || c > '9') return false;
            value = 0;
            do {
                value = value * 10 + (c - '0');
                if (value > limit) return false; // limit <= 65535, so the next multiply is safe
                c = fgetc(fp.get());
            } while (c >= '0' && c <= '9');
            if (c == EOF) return !ferror(fp.get());
            return (space(c) || c == '#') && ungetc(c, fp.get()) != EOF;
        }

        bool header() {
            if (!fp || fgetc(fp.get()) != 'P') return false;
            const int kind = fgetc(fp.get());
            if (kind != '2' && kind != '3' && kind != '5' && kind != '6') return false;
            channels = (kind == '2' || kind == '5') ? 1 : 3;
            binary = (kind == '5' || kind == '6');
            if (!space(fgetc(fp.get())) || !number(32768, width) || !width ||
                !number(32768, height) || !height || !number(65535, maxval) || !maxval)
                return false;
            if (!binary) return true;
            // Consume just the delimiter. A space, newline or # may be the first raster byte.
            const int sep = fgetc(fp.get());
            if (sep == '\r') {
                const int next = fgetc(fp.get());
                if (next != '\n' && next != EOF) ungetc(next, fp.get());
            }
            return space(sep);
        }

        template <typename Emit>
        bool decode(Emit emit) {
            const int bytes = maxval > 255 ? 2 : 1;
            std::vector<uint8_t> row(binary ? width * channels * bytes : 0);
            for (int y = 0; y < height; ++y) {
                if (binary && fread(row.data(), 1, row.size(), fp.get()) != row.size()) return false;
                size_t pos = 0;
                for (int x = 0; x < width; ++x) {
                    int rgb[3]{};
                    for (int i = 0; i < channels; ++i) {
                        int sample;
                        if (binary) {
                            sample = row[pos++];
                            if (bytes == 2) sample = (sample << 8) | row[pos++];
                            if (sample > maxval) return false;
                        } else if (!number(maxval, sample)) {
                            return false;
                        }
                        rgb[i] = sample * 255 / maxval;
                    }
                    emit(rgb[0], rgb[1], rgb[2]);
                }
            }
            return true;
        }
    };

    // Leave room for signed bilinear neighbor and repeat-mode index arithmetic.
    static bool has_texels(int w, int h, size_t count) {
        return w > 0 && h > 0 && w <= INT32_MAX / 2 && h <= INT32_MAX / 2 &&
               (uint64_t)w * (uint64_t)h <= count;
    }

  public:
    bool load_alpha_pgm(const char* path) {
        Netpbm image(path);
        if (!image.header() || image.width != width || image.height != height) return false;
        std::vector<uint8_t> tmp;
        if (!image.decode([&](int r, int, int) { tmp.push_back((uint8_t)r); })) return false;
        alpha = std::move(tmp);
        has_alpha = true;
        if (mipmap_enabled) generate_mipmaps(); // alpha also affects filtered RGB
        return true;
    }

    inline void build_linear_cache();
    [[nodiscard]] inline bool valid_linear_cache() const;
    inline void generate_mipmaps();
    inline float sample_alpha_lod(float u, float v, float lod) const;
    inline void sample_rgb01_lod(float u, float v, float lod, float& out_r, float& out_g, float& out_b) const;
    inline void sample_linear_rgb_lod(float u, float v, float lod, float& out_r, float& out_g, float& out_b) const;
    inline void sample_linear_rgb_lod_dither(float u, float v, float lod, int px, int py, float& out_r, float& out_g, float& out_b) const;
    inline void sample_linear_rgb_lod_dither_fast(float u, float v, float lod, int px, int py, float& out_r, float& out_g, float& out_b) const;

    [[nodiscard]] bool empty() const {
        return !has_texels(width, height, pixels.size());
    }

    inline Color fetch_clamped(int x, int y) const {
        if (empty()) return 0xFFFFFFu;
        if (repeat) {
            x %= width;
            if (x < 0) x += width;
            y %= height;
            if (y < 0) y += height;
        } else {
            x = std::clamp(x, 0, width - 1);
            y = std::clamp(y, 0, height - 1);
        }
        return pixels[(size_t)y * (size_t)width + (size_t)x];
    }

    inline void sample_rgb01(float u, float v, float& tr, float& tg, float& tb) const {
        if (empty()) {
            tr = tg = tb = 1.0f;
            return;
        }
        if (!std::isfinite(u)) u = 0.0f;
        if (!std::isfinite(v)) v = 0.0f;
        if (repeat) {
            u -= floorf(u);
            v -= floorf(v);
        } else {
            u = std::clamp(u, 0.0f, 1.0f);
            v = std::clamp(v, 0.0f, 1.0f);
        }
        constexpr float inv255 = 1.0f / 255.0f;
        if (!bilinear || (width == 1 && height == 1)) {
            int ix = std::clamp((int)(u * (float)width), 0, width - 1);
            int iy = std::clamp((int)(v * (float)height), 0, height - 1);
            Color c = pixels[(size_t)iy * (size_t)width + (size_t)ix];
            tr = (float)((c >> 16) & 0xFF) * inv255;
            tg = (float)((c >> 8) & 0xFF) * inv255;
            tb = (float)(c & 0xFF) * inv255;
            return;
        }
        float fx = u * (float)width - 0.5f;
        float fy = v * (float)height - 0.5f;
        int x0 = (int)floorf(fx);
        int y0 = (int)floorf(fy);
        float tx = fx - (float)x0;
        float ty = fy - (float)y0;
        Color c00 = fetch_clamped(x0, y0);
        Color c10 = fetch_clamped(x0 + 1, y0);
        Color c01 = fetch_clamped(x0, y0 + 1);
        Color c11 = fetch_clamped(x0 + 1, y0 + 1);
        auto bilerp = [&](int shift) -> float {
            float p00 = (float)((c00 >> shift) & 0xFF);
            float p10 = (float)((c10 >> shift) & 0xFF);
            float p01 = (float)((c01 >> shift) & 0xFF);
            float p11 = (float)((c11 >> shift) & 0xFF);
            float top = p00 + (p10 - p00) * tx;
            float bot = p01 + (p11 - p01) * tx;
            return (top + (bot - top) * ty) * inv255;
        };
        tr = bilerp(16);
        tg = bilerp(8);
        tb = bilerp(0);
    }

    static std::shared_ptr<Texture> Checkerboard(int w = 64,
                                                 int h = 64,
                                                 int cells = 8,
                                                 Vec3 c0 = Vec3(235, 235, 240),
                                                 Vec3 c1 = Vec3(45, 55, 72)) {
        auto tex = std::make_shared<Texture>();
        tex->width = std::max(1, w);
        tex->height = std::max(1, h);
        tex->pixels.resize((size_t)tex->width * (size_t)tex->height);
        int cw = std::max(1, tex->width / std::max(1, cells));
        int ch = std::max(1, tex->height / std::max(1, cells));
        Color p0 = pack_color(c0), p1 = pack_color(c1);
        for (int y = 0; y < tex->height; ++y)
            for (int x = 0; x < tex->width; ++x)
                tex->pixels[(size_t)y * (size_t)tex->width + (size_t)x] = (((x / cw) + (y / ch)) & 1) ? p1 : p0;
        return tex;
    }

    static std::shared_ptr<Texture> UVGrid(int w = 128, int h = 128, int cells = 8) {
        auto tex = std::make_shared<Texture>();
        tex->width = std::max(1, w);
        tex->height = std::max(1, h);
        tex->pixels.resize((size_t)tex->width * (size_t)tex->height);
        int cw = std::max(1, tex->width / std::max(1, cells));
        int ch = std::max(1, tex->height / std::max(1, cells));
        for (int y = 0; y < tex->height; ++y) {
            float vf = (float)y / (float)std::max(1, tex->height - 1);
            for (int x = 0; x < tex->width; ++x) {
                float uf = (float)x / (float)std::max(1, tex->width - 1);
                bool border = (x % cw == 0) || (y % ch == 0) || (x == tex->width - 1) || (y == tex->height - 1);
                bool dark = (((x / cw) + (y / ch)) & 1) != 0;
                int r = (int)(uf * 235.0f + 20.0f);
                int g = (int)((1.0f - vf) * 235.0f + 20.0f);
                int b = dark ? 90 : 185;
                if (border) { r = 250; g = 250; b = 250; }
                tex->pixels[(size_t)y * (size_t)tex->width + (size_t)x] = pack_color(Vec3(r, g, b));
            }
        }
        return tex;
    }

    static std::shared_ptr<Texture> Bricks(int w = 128, int h = 128) {
        auto tex = std::make_shared<Texture>();
        tex->width = std::max(1, w);
        tex->height = std::max(1, h);
        tex->pixels.resize((size_t)tex->width * (size_t)tex->height);
        const int bh = std::max(4, tex->height / 8);
        const int bw = std::max(8, tex->width / 4);
        for (int y = 0; y < tex->height; ++y) {
            int row = y / bh;
            int ly = y % bh;
            int xoff = (row & 1) ? (bw / 2) : 0;
            for (int x = 0; x < tex->width; ++x) {
                int lx = (x + xoff) % bw;
                bool mortar = (ly < 2) || (lx < 2);
                int shade = ((row * 37 + ((x + xoff) / bw) * 53) & 31) - 16;
                Vec3 col = mortar ? Vec3(185, 182, 175)
                                  : Vec3(std::clamp(185 + shade, 80, 235),
                                         std::clamp(82 + shade / 2, 40, 140),
                                         std::clamp(64 + shade / 2, 30, 120));
                tex->pixels[(size_t)y * (size_t)tex->width + (size_t)x] = pack_color(col);
            }
        }
        return tex;
    }

    static std::shared_ptr<Texture> LoadPPM(const char* path) {
        Netpbm image(path);
        if (!image.header() || image.channels != 3) return nullptr;
        auto tex = std::make_shared<Texture>();
        tex->width = image.width;
        tex->height = image.height;
        if (!image.decode([&](int r, int g, int b) { tex->pixels.push_back(pack_color(Vec3(r, g, b))); }))
            return nullptr;
        return tex;
    }

    // Unified image loader (PNG, BMP, TGA, PPM/PGM) from file or memory.
    static std::shared_ptr<Texture> Load(const char* path);
    static std::shared_ptr<Texture> LoadFromMemory(const uint8_t* data, size_t size);

    // Sample in linear RGB space (sRGB -> Linear via IEC 61966-2-1 LUT, bilinear in linear space)
    inline void sample_linear_rgb(float u, float v, float& out_r, float& out_g, float& out_b) const;

    // Procedural normal map from grayscale height field (Sobel gradient -> tangent-space RGB)
    static std::shared_ptr<Texture> NormalMapFromHeight(const std::vector<float>& h, int w, int h_px, float strength = 2.5f) {
        if (!has_texels(w, h_px, h.size()) || !std::isfinite(strength)) return nullptr;
        auto tex = std::make_shared<Texture>();
        tex->width = w;
        tex->height = h_px;
        tex->pixels.resize((size_t)w * (size_t)h_px);
        tex->bilinear = true;
        auto sample_h = [&](int x, int y) -> float {
            x = ((x % w) + w) % w;
            y = ((y % h_px) + h_px) % h_px;
            return h[(size_t)y * (size_t)w + (size_t)x];
        };
        for (int y = 0; y < h_px; ++y) {
            for (int x = 0; x < w; ++x) {
                const float tl = sample_h(x - 1, y - 1), tc = sample_h(x, y - 1), tr = sample_h(x + 1, y - 1);
                const float ml = sample_h(x - 1, y),                              mr = sample_h(x + 1, y);
                const float bl = sample_h(x - 1, y + 1), bc = sample_h(x, y + 1), br = sample_h(x + 1, y + 1);
                const float dx = (tr + 2.0f * mr + br) - (tl + 2.0f * ml + bl);
                const float dy = (bl + 2.0f * bc + br) - (tl + 2.0f * tc + tr);
                float nx = -dx * strength;
                float ny = -dy * strength;
                if (!std::isfinite(nx) || !std::isfinite(ny)) return nullptr;
                float nz = 1.0f;
                const float inv_l = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
                nx *= inv_l; ny *= inv_l; nz *= inv_l;
                const int cr = std::clamp((int)((nx * 0.5f + 0.5f) * 255.0f + 0.5f), 0, 255);
                const int cg = std::clamp((int)((ny * 0.5f + 0.5f) * 255.0f + 0.5f), 0, 255);
                const int cb = std::clamp((int)((nz * 0.5f + 0.5f) * 255.0f + 0.5f), 0, 255);
                tex->pixels[(size_t)y * (size_t)w + (size_t)x] = (Color)((cr << 16) | (cg << 8) | cb);
            }
        }
        return tex;
    }

    // Procedural tangent-space normal map matching Texture::Bricks
    static std::shared_ptr<Texture> BrickNormalMap(int w = 128, int h_px = 128, float strength = 3.0f) {
        if (!has_texels(w, h_px, SIZE_MAX / sizeof(float))) return nullptr;
        std::vector<float> height((size_t)w * (size_t)h_px, 0.0f);
        const int bw = std::max(8, w / 4);
        const int bh = std::max(6, h_px / 8);
        for (int y = 0; y < h_px; ++y) {
            const int row = y / bh;
            const int ly = y % bh;
            const int xoff = (row & 1) ? (bw / 2) : 0;
            for (int x = 0; x < w; ++x) {
                const int lx = (x + xoff) % bw;
                const bool mortar = (ly < 2 || lx < 2);
                float bevel = 1.0f;
                if (!mortar) {
                    const float ex = std::min((float)(lx - 2), (float)(bw - 1 - lx)) / 3.0f;
                    const float ey = std::min((float)(ly - 2), (float)(bh - 1 - ly)) / 3.0f;
                    bevel = std::clamp(std::min(ex, ey), 0.25f, 1.0f);
                } else {
                    bevel = 0.0f;
                }
                const float grain = 0.04f * sinf((float)x * 0.7f + (float)y * 1.3f);
                height[(size_t)y * (size_t)w + (size_t)x] = mortar ? 0.0f : (0.75f + 0.25f * bevel + grain);
            }
        }
        return NormalMapFromHeight(height, w, h_px, strength);
    }

    // Procedural brushed-metal Metallic-Roughness map (glTF 2.0 packing: R=AO, G=Roughness, B=Metallic)
    static std::shared_ptr<Texture> BrushedMetalMR(int w = 128, int h_px = 128,
                                                   float base_metallic = 0.95f,
                                                   float base_roughness = 0.25f) {
        if (!has_texels(w, h_px, SIZE_MAX / sizeof(float))) return nullptr;
        if (!std::isfinite(base_metallic) || !std::isfinite(base_roughness)) return nullptr;
        auto tex = std::make_shared<Texture>();
        tex->width = w;
        tex->height = h_px;
        tex->pixels.resize((size_t)w * (size_t)h_px);
        tex->bilinear = true;
        for (int y = 0; y < h_px; ++y) {
            const float streak = sinf((float)y * 1.9f) * 0.06f + sinf((float)y * 5.3f) * 0.03f;
            for (int x = 0; x < w; ++x) {
                const float fine = sinf((float)x * 0.15f + (float)y * 3.1f) * 0.025f;
                const float r_val = std::clamp(base_roughness + streak + fine, 0.05f, 1.0f);
                const float m_val = std::clamp(base_metallic, 0.0f, 1.0f);
                const float ao_val = std::clamp(0.92f - fabsf(streak) * 0.8f, 0.6f, 1.0f);
                const int cr = std::clamp((int)(ao_val * 255.0f + 0.5f), 0, 255);
                const int cg = std::clamp((int)(r_val * 255.0f + 0.5f), 0, 255);
                const int cb = std::clamp((int)(m_val * 255.0f + 0.5f), 0, 255);
                tex->pixels[(size_t)y * (size_t)w + (size_t)x] = (Color)((cr << 16) | (cg << 8) | cb);
            }
        }
        return tex;
    }

    // Procedural beveled sci-fi panel normal map
    static std::shared_ptr<Texture> PanelNormalMap(int w = 128, int h_px = 128, int tiles = 4, float strength = 2.5f) {
        if (!has_texels(w, h_px, SIZE_MAX / sizeof(float))) return nullptr;
        std::vector<float> height((size_t)w * (size_t)h_px, 0.0f);
        const int tw = std::max(8, w / std::max(1, tiles));
        const int th = std::max(8, h_px / std::max(1, tiles));
        for (int y = 0; y < h_px; ++y) {
            const int ly = y % th;
            for (int x = 0; x < w; ++x) {
                const int lx = x % tw;
                const int dx = std::min(lx, tw - 1 - lx);
                const int dy = std::min(ly, th - 1 - ly);
                const int d = std::min(dx, dy);
                float hv = (d < 2) ? 0.0f : (d < 5 ? (float)(d - 1) * 0.25f : 1.0f);
                // Corner rivets
                const int rx = (lx < tw / 2) ? (lx - 6) : (tw - 7 - lx);
                const int ry = (ly < th / 2) ? (ly - 6) : (th - 7 - ly);
                if ((int64_t)rx * rx + (int64_t)ry * ry <= 4) hv = 1.25f;
                height[(size_t)y * (size_t)w + (size_t)x] = hv;
            }
        }
        return NormalMapFromHeight(height, w, h_px, strength);
    }
};

