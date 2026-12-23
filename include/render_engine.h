// ─────────────────────────────────────────────────────────────────────────────
//  render_engine.h  —  Single-header console 3D render engine
//
//  Usage:
//    #define RENDER_ENGINE_IMPLEMENTATION
//    #include "render_engine.h"
//
//  Include WITHOUT the define to use declarations only (for multi-TU projects).
//
//  Dependencies: C++20, Windows (conio.h / windows.h) or Linux (termios, ioctl)
//  No external GPU/API required — renders to the console via ANSI escape codes.
// ─────────────────────────────────────────────────────────────────────────────
#pragma once

// ============================================================
//  System includes (consolidated from all original headers)
// ============================================================
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>
#include <mutex>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <conio.h>
#include <windows.h>
#if defined(_MSC_VER) && defined(_M_ARM64)
#include <intrin.h>
#endif
#else
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

#if !defined(RENDER_ENGINE_DISABLE_SIMD) && \
    (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define RENDER_ENGINE_HAS_SSE2 1
#include <emmintrin.h>
#else
#define RENDER_ENGINE_HAS_SSE2 0
#endif

// MinGW GCC can spill YMM registers to an under-aligned stack. Only enable
// the AVX2 path there with stack realignment (see CMakeLists) in optimized builds.
#if !defined(RENDER_ENGINE_DISABLE_SIMD) && defined(__AVX2__) && \
    (!defined(__MINGW32__) || defined(__clang__) || (defined(RENDER_ENGINE_ALIGNED_AVX2) && defined(__OPTIMIZE__)))
#define RENDER_ENGINE_HAS_AVX2 1
#include <immintrin.h>
#else
#define RENDER_ENGINE_HAS_AVX2 0
#endif

namespace render_engine {

inline void
cpu_pause() {
#if RENDER_ENGINE_HAS_SSE2
    _mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#elif defined(_MSC_VER) && defined(_M_ARM64)
    __yield();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#else
    std::this_thread::yield();
#endif
}

// ============================================================
//  Constants & Math utilities
// ============================================================
constexpr float pi = std::numbers::pi_v<float>;

template<typename T>
[[nodiscard]] constexpr T
clamp(const T& v, const T& lo, const T& hi) {
    return std::max(lo, std::min(v, hi));
}

template<typename T>
[[nodiscard]] constexpr T
lerp(const T& a, const T& b, float t) {
    return a + (b - a) * t;
}

// Fast inverse sqrt (SSE2 rsqrt + Newton step matches AVX2 rsqrt_nr full-float precision)
[[nodiscard]] inline float
fast_rsqrt(float x) {
#if RENDER_ENGINE_HAS_SSE2
    const __m128 vx = _mm_set_ss(x);
    const __m128 vy = _mm_rsqrt_ss(vx);
    const __m128 vhalf = _mm_mul_ss(_mm_set_ss(0.5f), vx);
    const __m128 vres = _mm_mul_ss(vy, _mm_sub_ss(_mm_set_ss(1.5f), _mm_mul_ss(vhalf, _mm_mul_ss(vy, vy))));
    return _mm_cvtss_f32(vres);
#else
    float h = 0.5f * x;
    uint32_t i = std::bit_cast<uint32_t>(x);
    i = 0x5f3759df - (i >> 1);
    x = std::bit_cast<float>(i);
    x *= (1.5f - h * x * x);
    x *= (1.5f - h * x * x);
    return x;
#endif
}

[[nodiscard]] inline int
fast_round_to_int(float v) {
#if RENDER_ENGINE_HAS_SSE2
    return _mm_cvtss_si32(_mm_set_ss(v));
#else
    return (int)std::lrintf(v);
#endif
}

#if RENDER_ENGINE_HAS_SSE2
inline __m128
sse2_linear_to_srgb_255(__m128 x) {
    const __m128 c = _mm_min_ps(_mm_max_ps(x, _mm_setzero_ps()), _mm_set1_ps(1.0f));
    const __m128 s1 = _mm_sqrt_ps(c), s2 = _mm_sqrt_ps(s1), s3 = _mm_sqrt_ps(s2);
    const __m128 approx = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_set1_ps(0.585122381f), s1), _mm_mul_ps(_mm_set1_ps(0.783140355f), s2)),
        _mm_mul_ps(_mm_set1_ps(-0.368262736f), s3));
    const __m128 lin = _mm_mul_ps(c, _mm_set1_ps(12.92f));
    const __m128 gt = _mm_cmpgt_ps(c, _mm_set1_ps(0.0031308f));
    return _mm_mul_ps(_mm_or_ps(_mm_and_ps(gt, approx), _mm_andnot_ps(gt, lin)), _mm_set1_ps(255.0f));
}

inline __m128
sse2_rsqrt_nr(__m128 x) {
    const __m128 half = _mm_set1_ps(0.5f);
    const __m128 one_half = _mm_set1_ps(1.5f);
    __m128 y = _mm_rsqrt_ps(x);
    return _mm_mul_ps(y, _mm_sub_ps(one_half, _mm_mul_ps(_mm_mul_ps(half, x), _mm_mul_ps(y, y))));
}

inline __m128
sse2_rcp_nr(__m128 x) {
    __m128 r = _mm_rcp_ps(x);
    return _mm_mul_ps(r, _mm_sub_ps(_mm_set1_ps(2.0f), _mm_mul_ps(x, r)));
}
#endif
#if RENDER_ENGINE_HAS_AVX2
inline __m256
avx2_rsqrt_nr(__m256 x) {
    const __m256 half = _mm256_set1_ps(0.5f);
    const __m256 one_half = _mm256_set1_ps(1.5f);
    __m256 y = _mm256_rsqrt_ps(x);
    return _mm256_mul_ps(y, _mm256_sub_ps(one_half, _mm256_mul_ps(_mm256_mul_ps(half, x), _mm256_mul_ps(y, y))));
}

inline __m256
avx2_rcp_nr(__m256 x) {
    __m256 r = _mm256_rcp_ps(x);
    return _mm256_mul_ps(r, _mm256_sub_ps(_mm256_set1_ps(2.0f), _mm256_mul_ps(x, r)));
}

inline __m256
avx2_fast_log2(__m256 x) {
    const __m256i xi = _mm256_castps_si256(x);
    const __m256 exp_val = _mm256_cvtepi32_ps(_mm256_sub_epi32(_mm256_srli_epi32(xi, 23), _mm256_set1_epi32(127)));
    const __m256 m = _mm256_castsi256_ps(_mm256_or_si256(_mm256_and_si256(xi, _mm256_set1_epi32(0x007FFFFF)),
                                                         _mm256_set1_epi32(0x3F800000)));
    const __m256 poly = _mm256_add_ps(
        _mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(-0.34484843f), m), _mm256_set1_ps(2.02466578f)), m),
        _mm256_set1_ps(-1.67487759f));
    return _mm256_add_ps(exp_val, poly);
}

inline __m256
avx2_linear_to_srgb_255(__m256 x) {
    const __m256 v_zero = _mm256_setzero_ps();
    const __m256 v_one = _mm256_set1_ps(1.0f);
    const __m256 c = _mm256_min_ps(_mm256_max_ps(x, v_zero), v_one);
    const __m256 s1 = _mm256_sqrt_ps(c);
    const __m256 s2 = _mm256_sqrt_ps(s1);
    const __m256 s3 = _mm256_sqrt_ps(s2);
    const __m256 approx = _mm256_add_ps(
        _mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(0.585122381f), s1),
                      _mm256_mul_ps(_mm256_set1_ps(0.783140355f), s2)),
        _mm256_mul_ps(_mm256_set1_ps(-0.368262736f), s3));
    const __m256 lin = _mm256_mul_ps(c, _mm256_set1_ps(12.92f));
    const __m256 gt = _mm256_cmp_ps(c, _mm256_set1_ps(0.0031308f), _CMP_GT_OQ);
    return _mm256_mul_ps(_mm256_blendv_ps(lin, approx, gt), _mm256_set1_ps(255.0f));
}
#endif

// ── Vec2 ──────────────────────────────────────────────────────
class Vec2 {
  public:
    Vec2()
      : x(0)
      , y(0) {}
    Vec2(int x, int y)
      : x(x)
      , y(y) {}
    Vec2 operator+(const Vec2& b) const { return { x + b.x, y + b.y }; }
    Vec2 operator-(const Vec2& b) const { return { x - b.x, y - b.y }; }
    Vec2 operator*(int b) const { return { x * b, y * b }; }
    int cross(const Vec2& b) const { return x * b.y - y * b.x; }
    int x, y;
};

// ── Vec3 (arithmetic type, also used for RGB computation) ─────
class Vec3 {
  public:
    Vec3()
      : x(0)
      , y(0)
      , z(0) {}
    Vec3(int x, int y, int z)
      : x(x)
      , y(y)
      , z(z) {}
    Vec3 operator+(const Vec3& b) const { return { x + b.x, y + b.y, z + b.z }; }
    Vec3 operator-(const Vec3& b) const { return { x - b.x, y - b.y, z - b.z }; }
    Vec3 operator*(int b) const { return { x * b, y * b, z * b }; }
    Vec3 operator*(float b) const {
        return { static_cast<int>(x * b), static_cast<int>(y * b), static_cast<int>(z * b) };
    }
    Vec3 operator/(int b) const { return { x / b, y / b, z / b }; }
    [[nodiscard]] Vec3 hadamard(const Vec3& b) const { return { x * b.x, y * b.y, z * b.z }; }
    int operator*(const Vec3& b) const { return x * b.x + y * b.y + z * b.z; }
    bool operator==(const Vec3& b) const { return x == b.x && y == b.y && z == b.z; }
    int x, y, z;
};

// ── Color (compact 4-byte storage, format: 0x00RRGGBB) ───────
using Color = uint32_t;
[[nodiscard]] inline Color
pack_color(const Vec3& v) {
    return ((uint32_t)clamp(v.x, 0, 255) << 16) | ((uint32_t)clamp(v.y, 0, 255) << 8) | (uint32_t)clamp(v.z, 0, 255);
}
[[nodiscard]] inline Vec3
unpack_color(Color c) {
    return Vec3((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

// ── Vec4 ───────────────────────────────────────────────────────
class Vec4 {
  public:
    Vec4()
      : x(0)
      , y(0)
      , z(0)
      , w(0) {}
    Vec4(float x, float y, float z, float w)
      : x(x)
      , y(y)
      , z(z)
      , w(w) {}
    Vec4 operator+(const Vec4& b) const { return { x + b.x, y + b.y, z + b.z, w + b.w }; }
    Vec4 operator-(const Vec4& b) const { return { x - b.x, y - b.y, z - b.z, w - b.w }; }
    Vec4 operator*(float b) const { return { x * b, y * b, z * b, w * b }; }
    float operator*(const Vec4& b) const { return x * b.x + y * b.y + z * b.z + w * b.w; }
    [[nodiscard]] float dot3(const Vec4& b) const { return x * b.x + y * b.y + z * b.z; }
    Vec3 to_vec3() const {
        return { static_cast<int>(std::round(x)), static_cast<int>(std::round(y)), static_cast<int>(std::round(z)) };
    }
    void normalize_xyz() {
        float sum = sqrtf(x * x + y * y + z * z);
        if (sum > 0.00001f) {
            x /= sum;
            y /= sum;
            z /= sum;
        }
    }
    void normalize() { normalize_xyz(); w = 0; } // legacy direction normalization
    [[nodiscard]] Vec4 cross3(const Vec4& b) const {
        return { y * b.z - z * b.y, z * b.x - x * b.z, x * b.y - y * b.x, 0 };
    }
    Vec4 operator/(float b) const { return { x / b, y / b, z / b, w / b }; }
    float x, y, z, w;
};

// ── Mat4 ───────────────────────────────────────────────────────
class Mat4 {
  public:
    Mat4()
      : mat{ Vec4(1, 0, 0, 0), Vec4(0, 1, 0, 0), Vec4(0, 0, 1, 0), Vec4(0, 0, 0, 1) } {}
    Mat4(const Vec4& x, const Vec4& y, const Vec4& z, const Vec4& w)
      : mat{ x, y, z, w } {}
    Vec4 operator*(const Vec4& b) const {
        return { mat[0].x * b.x + mat[0].y * b.y + mat[0].z * b.z + mat[0].w * b.w,
                 mat[1].x * b.x + mat[1].y * b.y + mat[1].z * b.z + mat[1].w * b.w,
                 mat[2].x * b.x + mat[2].y * b.y + mat[2].z * b.z + mat[2].w * b.w,
                 mat[3].x * b.x + mat[3].y * b.y + mat[3].z * b.z + mat[3].w * b.w };
    }
    Mat4 operator*(const Mat4& b) const {
        Mat4 t;
        for (int i = 0; i < 4; i++) {
            t.mat[i].x = mat[i].x * b.mat[0].x + mat[i].y * b.mat[1].x + mat[i].z * b.mat[2].x + mat[i].w * b.mat[3].x;
            t.mat[i].y = mat[i].x * b.mat[0].y + mat[i].y * b.mat[1].y + mat[i].z * b.mat[2].y + mat[i].w * b.mat[3].y;
            t.mat[i].z = mat[i].x * b.mat[0].z + mat[i].y * b.mat[1].z + mat[i].z * b.mat[2].z + mat[i].w * b.mat[3].z;
            t.mat[i].w = mat[i].x * b.mat[0].w + mat[i].y * b.mat[1].w + mat[i].z * b.mat[2].w + mat[i].w * b.mat[3].w;
        }
        return t;
    }

    const Vec4& row(int i) const { return mat[i]; }

  private:
    Vec4 mat[4];
};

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
                    if (is_linear_data) {
                        for (int k = 0; k < 4; ++k) {
                            r_sum += (float)((cs[k] >> 16) & 0xFF) * (1.0f / 255.0f);
                            g_sum += (float)((cs[k] >> 8) & 0xFF) * (1.0f / 255.0f);
                            b_sum += (float)(cs[k] & 0xFF) * (1.0f / 255.0f);
                        }
                    } else {
                        r_sum = g_sum = b_sum = 0.0f;
                        for (int k = 0; k < 4; ++k) {
                            r_sum += s2l[(cs[k] >> 16) & 0xFF];
                            g_sum += s2l[(cs[k] >> 8) & 0xFF];
                            b_sum += s2l[cs[k] & 0xFF];
                        }
                    }
                    w_sum = 4.0f;
                }
                const float inv_w = 1.0f / w_sum;
                float lr = r_sum * inv_w;
                float lg = g_sum * inv_w;
                float lb = b_sum * inv_w;
                const size_t dst_i = (size_t)y * (size_t)nw + (size_t)x;
                if (is_linear_data) {
                    // Re-normalize tangent-space normals after 2x2 averaging to avoid shortening bias
                    float nx = lr * 2.0f - 1.0f, ny = lg * 2.0f - 1.0f, nz = lb * 2.0f - 1.0f;
                    float nl2 = nx * nx + ny * ny + nz * nz;
                    if (nl2 > 1e-6f) {
                        float inl = 1.0f / sqrtf(nl2);
                        lr = nx * inl * 0.5f + 0.5f;
                        lg = ny * inl * 0.5f + 0.5f;
                        lb = nz * inl * 0.5f + 0.5f;
                    }
                    lvl_lin[dst_i] = pack_lin_rgb111110(lr, lg, lb);
                    int ir = std::clamp((int)(lr * 255.0f + 0.5f), 0, 255);
                    int ig = std::clamp((int)(lg * 255.0f + 0.5f), 0, 255);
                    int ib = std::clamp((int)(lb * 255.0f + 0.5f), 0, 255);
                    lvl.pixels[dst_i] = (Color)((ir << 16) | (ig << 8) | ib);
                } else {
                    lvl_lin[dst_i] = pack_lin_rgb111110(lr, lg, lb);
                    int ir = std::clamp((int)(PBRTables::linear_to_srgb_255(lr) + 0.5f), 0, 255);
                    int ig = std::clamp((int)(PBRTables::linear_to_srgb_255(lg) + 0.5f), 0, 255);
                    int ib = std::clamp((int)(PBRTables::linear_to_srgb_255(lb) + 0.5f), 0, 255);
                    lvl.pixels[dst_i] = (Color)((ir << 16) | (ig << 8) | ib);
                }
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
        const float eff_lod = alpha_nearest ? (lod * 0.5f) : lod;
        const int max_level = (int)std::min<size_t>(mips.size(), 31);
        const int idx = (int)std::min(eff_lod + 0.5f, (float)max_level) - 1;
        if (idx >= 0 && has_texels(mips[idx].w, mips[idx].h, mips[idx].alpha.size())) {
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

inline void Texture::sample_rgb01_lod(float u, float v, float lod, float& out_r, float& out_g, float& out_b) const {
    if (!mipmap_enabled || mips.empty() || empty()) {
        sample_rgb01(u, v, out_r, out_g, out_b);
        return;
    }
    if (!std::isfinite(u)) u = 0.0f;
    if (!std::isfinite(v)) v = 0.0f;
    if (!std::isfinite(lod)) lod = 0.0f;
    if (repeat) { u -= floorf(u); v -= floorf(v); }
    else { u = std::clamp(u, 0.0f, 1.0f); v = std::clamp(v, 0.0f, 1.0f); }
    const int max_l = (int)std::min<size_t>(mips.size(), 31);
    const float clamped = std::clamp(lod, 0.0f, (float)max_l);
    const int l0 = (int)clamped;
    const int l1 = std::min(l0 + 1, max_l);
    const float frac = clamped - (float)l0;
    constexpr float inv255 = 1.0f / 255.0f;
    auto sample_lvl = [&](int level, float& r, float& g, float& b) {
        int w = width, h = height;
        const Color* pix = pixels.data();
        if (level > 0) {
            const auto& m = mips[(size_t)level - 1];
            if (has_texels(m.w, m.h, m.pixels.size())) { w = m.w; h = m.h; pix = m.pixels.data(); }
        }
        if (!bilinear || (w == 1 && h == 1)) {
            int ix = std::clamp((int)(u * (float)w), 0, w - 1);
            int iy = std::clamp((int)(v * (float)h), 0, h - 1);
            Color c = pix[(size_t)iy * (size_t)w + (size_t)ix];
            r = (float)((c >> 16) & 0xFF) * inv255;
            g = (float)((c >> 8) & 0xFF) * inv255;
            b = (float)(c & 0xFF) * inv255;
            return;
        }
        float fx = u * (float)w - 0.5f, fy = v * (float)h - 0.5f;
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
        Color c00 = pix[(size_t)y0 * (size_t)w + (size_t)x0];
        Color c10 = pix[(size_t)y0 * (size_t)w + (size_t)x1];
        Color c01 = pix[(size_t)y1 * (size_t)w + (size_t)x0];
        Color c11 = pix[(size_t)y1 * (size_t)w + (size_t)x1];
        auto bilerp = [&](int shift) {
            float p00 = (float)((c00 >> shift) & 0xFF), p10 = (float)((c10 >> shift) & 0xFF);
            float p01 = (float)((c01 >> shift) & 0xFF), p11 = (float)((c11 >> shift) & 0xFF);
            float top = p00 + (p10 - p00) * tx;
            float bot = p01 + (p11 - p01) * tx;
            return (top + (bot - top) * ty) * inv255;
        };
        r = bilerp(16); g = bilerp(8); b = bilerp(0);
    };
    float r0, g0, b0;
    sample_lvl(l0, r0, g0, b0);
    if (l1 != l0 && frac > 0.01f) {
        float r1, g1, b1;
        sample_lvl(l1, r1, g1, b1);
        out_r = r0 + (r1 - r0) * frac;
        out_g = g0 + (g1 - g0) * frac;
        out_b = b0 + (b1 - b0) * frac;
    } else {
        out_r = r0; out_g = g0; out_b = b0;
    }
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
    (void)px; (void)py;
    sample_linear_rgb_lod(u, v, lod, out_r, out_g, out_b);
    return;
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

// ============================================================
//  Platform abstraction
// ============================================================
struct Stopwatch {
    std::chrono::high_resolution_clock::time_point start;
    Stopwatch()
      : start(std::chrono::high_resolution_clock::now()) {}
    [[nodiscard]] double elapsed_ms() const {
        auto end = std::chrono::high_resolution_clock::now();
        return std::chrono::duration<double, std::milli>(end - start).count();
    }
    void reset() { start = std::chrono::high_resolution_clock::now(); }
};

// Arrow-to-mouse look state (non-Windows; inline avoids multi-TU ODR violations)
inline int s_arrow_dx = 0;
inline int s_arrow_dy = 0;

namespace platform {

#ifdef _WIN32
inline UINT& orig_output_cp() {
    static UINT cp = 0;
    return cp;
}
inline DWORD& orig_console_mode() {
    static DWORD mode = 0;
    return mode;
}
inline std::atomic<bool>& console_state_saved() {
    static std::atomic<bool> saved{ false };
    return saved;
}
inline bool& orig_cursor_visible() {
    static bool visible = true;
    return visible;
}
#else
inline termios& orig_termios() {
    static termios t{};
    return t;
}
inline volatile std::sig_atomic_t& termios_saved() {
    static volatile std::sig_atomic_t saved = 0;
    return saved;
}
inline int& peeked_char() {
    static int ch = -1;
    return ch;
}
inline volatile std::sig_atomic_t cursor_hidden = 0;
#endif

inline void console_write(const char* data, size_t len);
inline void
console_restore() {
#ifdef _WIN32
    if (!console_state_saved().exchange(false))
        return;
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    const char* seq = orig_cursor_visible() ? "\x1b[0m\x1b[?25h" : "\x1b[0m";
    console_write(seq, std::strlen(seq));
    SetConsoleMode(hOut, orig_console_mode());
    if (orig_output_cp() != 0)
        SetConsoleOutputCP(orig_output_cp());
#else
    if (termios_saved()) {
        while (tcsetattr(STDIN_FILENO, TCSANOW, &orig_termios()) < 0 && errno == EINTR) {}
        termios_saved() = 0;
    }
    if (cursor_hidden) {
        const char seq[] = "\x1b[0m\x1b[?25h";
        console_write(seq, sizeof(seq) - 1);
        cursor_hidden = 0;
    }
#endif
}

#ifdef _WIN32
inline BOOL WINAPI
console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        console_restore();
    }
    return FALSE;
}
#else
inline void
console_signal_handler(int sig) {
    // SA_RESETHAND has already restored the default disposition. Keep this
    // path limited to async-signal-safe POSIX calls (no stdio or allocation).
    console_restore();
    raise(sig);
}
#endif

inline void
console_init() {
    static const bool registered = std::atexit(console_restore) == 0;
    if (!registered)
        return;
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (console_state_saved() || !GetConsoleMode(hOut, &mode))
        return; // Redirected stdout must not change the process console code page.
    orig_output_cp() = GetConsoleOutputCP();
    orig_console_mode() = mode;
    CONSOLE_CURSOR_INFO cursor{};
    orig_cursor_visible() = !GetConsoleCursorInfo(hOut, &cursor) || cursor.bVisible;
    static const BOOL handler_registered = SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    (void)handler_registered;
    console_state_saved() = true;
    if (orig_output_cp() != 0)
        SetConsoleOutputCP(CP_UTF8);
    SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#else
    const bool tty_out = isatty(STDOUT_FILENO) != 0;
    if (!tty_out && !isatty(STDIN_FILENO))
        return;
    for (int sig : { SIGINT, SIGTERM }) {
        struct sigaction sa{};
        // Do not replace application handlers or a deliberately ignored signal.
        if (sigaction(sig, nullptr, &sa) == 0 && sa.sa_handler == SIG_DFL) {
            sa.sa_handler = console_signal_handler;
            sigemptyset(&sa.sa_mask);
            sa.sa_flags = SA_RESETHAND;
            sigaction(sig, &sa, nullptr);
        }
    }
    if (!termios_saved() && tcgetattr(STDIN_FILENO, &orig_termios()) == 0) {
        termios t = orig_termios();
        t.c_lflag &= ~(ICANON | ECHO);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        termios_saved() = 1;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &t) < 0)
            termios_saved() = 0;
    }
    if (!tty_out || cursor_hidden)
        return;
    cursor_hidden = 1;
#endif
    const char hide[] = "\x1b[?25l";
    console_write(hide, sizeof(hide) - 1);
}

inline void
console_get_size(int& width, int& height, int scale_x = 2, int scale_y = 2) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO c;
    if (GetConsoleScreenBufferInfo(h, &c)) {
        const int cols = (int)(c.srWindow.Right - c.srWindow.Left + 1);
        const int rows = (int)(c.srWindow.Bottom - c.srWindow.Top + 1);
        if (cols > 0 && rows > 0) {
            width = cols * scale_x;
            height = rows * scale_y;
        }
    }
#else
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        width = ws.ws_col * scale_x;
        height = ws.ws_row * scale_y;
    }
#endif
}

inline void
console_get_pixel_size(int& width, int& height) {
    static int cached_cols = 0, cached_rows = 0, cached_w = 0, cached_h = 0;
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO c;
    if (GetConsoleScreenBufferInfo(h, &c)) {
        const int cols = (int)(c.srWindow.Right - c.srWindow.Left + 1);
        const int rows = (int)(c.srWindow.Bottom - c.srWindow.Top + 1);
        if (cols > 0 && rows > 0) {
            if (cols == cached_cols && rows == cached_rows && cached_w > 0 && cached_h > 0) {
                width = cached_w;
                height = cached_h;
                return;
            }
            int qw = 0, qh = 0;
            HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
            DWORD out_mode = 0, in_mode = 0;
            if (GetConsoleMode(h, &out_mode) && GetConsoleMode(hin, &in_mode)) {
                SetConsoleMode(hin, (in_mode | ENABLE_VIRTUAL_TERMINAL_INPUT) & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT));
                const char req[] = "\x1b[14t";
                console_write(req, sizeof(req) - 1);
                std::string resp;
                auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
                while (std::chrono::steady_clock::now() < deadline) {
                    DWORD avail = 0;
                    if (PeekNamedPipe(hin, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                        char buf[64];
                        DWORD got = 0;
                        if (ReadFile(hin, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) && got > 0)
                            resp.append(buf, got);
                    } else if (_kbhit()) {
                        resp.push_back((char)_getch());
                    } else {
                        Sleep(1);
                    }
                    auto p = resp.find("\x1b[4;");
                    if (p != std::string::npos) {
                        auto tpos = resp.find('t', p + 4);
                        if (tpos != std::string::npos) {
                            int rh = 0, rw = 0;
                            if (std::sscanf(resp.c_str() + p + 4, "%d;%d", &rh, &rw) == 2 && rw > 0 && rh > 0) {
                                qw = rw;
                                qh = rh;
                            }
                            break;
                        }
                    }
                }
                SetConsoleMode(hin, in_mode);
            }
            if (qw > 0 && qh > 0) {
                cached_cols = cols; cached_rows = rows;
                cached_w = qw & ~1; cached_h = qh & ~1;
            } else {
                CONSOLE_FONT_INFO fi{};
                COORD font = GetCurrentConsoleFont(h, FALSE, &fi) ? fi.dwFontSize : COORD{ 0, 0 };
                int fw = (font.X > 2 && font.X <= 64) ? (int)font.X : 10;
                int fh = (font.Y > 4 && font.Y <= 128) ? (int)font.Y : 20;
                cached_cols = cols; cached_rows = rows;
                cached_w = (cols * fw) & ~1;
                cached_h = (rows * fh) & ~1;
            }
            width = cached_w;
            height = cached_h;
        }
    }
#else
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        if (ws.ws_xpixel > 0 && ws.ws_ypixel > 0) {
            width = (int)ws.ws_xpixel & ~1;
            height = (int)ws.ws_ypixel & ~1;
        } else {
            (void)cached_cols; (void)cached_rows; (void)cached_w; (void)cached_h;
            width = (int)ws.ws_col * 10;
            height = (int)ws.ws_row * 20;
        }
    }
#endif
}

inline void
console_write(const char* data, size_t len) {
    if (!data || len == 0)
        return;
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    size_t offset = 0;
    while (offset < len) {
        // Do not split a UTF-8 block glyph across console writes. WriteFile also
        // works for redirected output, where WriteConsoleA always fails.
        DWORD chunk = (DWORD)std::min<size_t>(len - offset, 65536u);
        if (offset + chunk < len) {
            DWORD end = chunk;
            while (end && ((unsigned char)data[offset + end] & 0xc0) == 0x80)
                --end;
            if (end)
                chunk = end;
        }
        DWORD written = 0;
        if (!WriteFile(h, data + offset, chunk, &written, nullptr) || written == 0)
            break;
        offset += (size_t)written;
    }
#else
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = write(STDOUT_FILENO, data + offset, len - offset);
        if (n > 0) {
            offset += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
#endif
}

#ifndef _WIN32
// O_NONBLOCK belongs to the open file description: toggling it on stdin can
// also make terminal writes on dup-ed stdout fail spuriously with EAGAIN.
inline ssize_t
read_available(unsigned char* data, size_t len) {
    pollfd fd{ STDIN_FILENO, POLLIN, 0 };
    for (;;) {
        int ready = poll(&fd, 1, 0);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || !(fd.revents & POLLIN))
            return 0;
        ssize_t n = read(STDIN_FILENO, data, len);
        if (n >= 0 || errno != EINTR)
            return n;
    }
}
#endif

inline bool
kbhit() {
#ifdef _WIN32
    return _kbhit() != 0;
#else
    if (peeked_char() != -1)
        return true;
    unsigned char c = 0;
    if (read_available(&c, 1) == 1) {
        peeked_char() = (int)c;
        return true;
    }
    return false;
#endif
}

inline int
getch() {
#ifdef _WIN32
    return _getch();
#else
    if (peeked_char() != -1) {
        int c = peeked_char();
        peeked_char() = -1;
        return c;
    }
    unsigned char c = 0;
    while (true) {
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 1)
            return (int)c;
        if (n < 0 && errno == EINTR)
            continue;
        return -1;
    }
#endif
}

inline bool console_has_focus();

inline void
get_cursor_pos(int& x, int& y) {
#ifdef _WIN32
    POINT p{};
    if (console_has_focus() && GetCursorPos(&p)) {
        x = p.x;
        y = p.y;
    }
#else
    // Arrow key → mouse simulation (no decay: offset persists when released)
    x = s_arrow_dx * 8;
    y = s_arrow_dy * 8;
#endif
}

#ifdef _WIN32
inline bool
at_monitor_edge(POINT p, RECT bounds) {
    return p.x <= bounds.left || p.x >= bounds.right - 1 ||
           p.y <= bounds.top || p.y >= bounds.bottom - 1;
}

// Only warp during an explicit right-button drag. Uncaptured mouse look
// must not trap the cursor on the monitor or interfere with other apps.
inline void
continue_mouse_drag(int& x, int& y) {
    if (!console_has_focus() || !(GetAsyncKeyState(VK_RBUTTON) & 0x8000))
        return;
    POINT p{ x, y };
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfo(MonitorFromPoint(p, MONITOR_DEFAULTTONULL), &info) ||
        !at_monitor_edge(p, info.rcMonitor))
        return;
    const RECT& r = info.rcMonitor;
    if (SetCursorPos(r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2) && GetCursorPos(&p)) {
        x = p.x;
        y = p.y;
    }
}
#endif

inline bool
console_has_focus() {
#ifdef _WIN32
    HWND cw = GetConsoleWindow();
    HWND fg = GetForegroundWindow();
    if (!cw || !fg || IsIconic(cw) || IsIconic(fg) || !IsWindowVisible(fg))
        return false;
    HWND root = GetAncestor(cw, GA_ROOTOWNER);
    if (fg == cw || (root && root != cw && fg == root))
        return true;
    if (root && root != cw && IsWindowVisible(root))
        return false;
    // Some ConPTY hosts expose only a message-only HWND. Bind to one
    // matching host rather than accepting every foreground application.
    char cls[64]{};
    if (IsWindowVisible(cw) && (!GetClassNameA(cw, cls, (int)sizeof(cls)) ||
                                 std::strcmp(cls, "PseudoConsoleWindow") != 0))
        return false;
    static std::atomic<HWND> host{ nullptr };
    if (HWND bound = host.load())
        return fg == bound;
    if (!GetClassNameA(fg, cls, (int)sizeof(cls)))
        return false;
    if (std::strcmp(cls, "CASCADIA_HOSTING_WINDOW_CLASS") == 0 && std::getenv("WT_SESSION")) {
        host.store(fg);
        return true;
    }
    // Electron and browsers share a window class, so require the IDE process.
    const char* ide = std::getenv("VSCODE_PID");
    DWORD pid = 0;
    return ide && GetWindowThreadProcessId(fg, &pid) && pid && pid == std::strtoul(ide, nullptr, 10);
#else
    return true;
#endif
}

inline bool
key_down(int vk) {
#ifdef _WIN32
    if (!console_has_focus())
        return false;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
#else
    static bool state[256] = {};
    static std::chrono::steady_clock::time_point lt[256];
    static constexpr auto HOLD = std::chrono::milliseconds(150);
    static int esc_state = 0;
    static std::chrono::steady_clock::time_point esc_start;
    auto process_byte = [&](unsigned char b) {
        if (esc_state == 1) {
            if (b == '[' || b == 'O') { esc_state = 2; return; }
            esc_state = 0;
        } else if (esc_state == 2) {
            if (b == 'A')      s_arrow_dy -= 1;
            else if (b == 'B') s_arrow_dy += 1;
            else if (b == 'C') s_arrow_dx += 1;
            else if (b == 'D') s_arrow_dx -= 1;
            esc_state = 0;
            return;
        }
        if (b == 0x1b) {
            esc_start = std::chrono::steady_clock::now();
            esc_state = 1;
            return;
        }
        unsigned u = b;
        if (u >= 'a' && u <= 'z')
            u -= 32;
        if (u >= 32 && u <= 126) {
            lt[u] = std::chrono::steady_clock::now();
            state[u] = true;
        }
    };
    if (peeked_char() != -1) {
        unsigned char b = (unsigned char)peeked_char();
        peeked_char() = -1;
        process_byte(b);
    }
    unsigned char buf[64];
    ssize_t n;
    while ((n = read_available(buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; ++i)
            process_byte(buf[i]);
    }
    // Drain queued continuations first: rendering a frame can exceed the
    // timeout even when the terminal sent arrow bytes back to back.
    if (esc_state && std::chrono::steady_clock::now() - esc_start > std::chrono::milliseconds(40)) {
        if (esc_state == 1) {
            lt[0x1b] = std::chrono::steady_clock::now();
            state[0x1b] = true;
        }
        esc_state = 0;
    }
    unsigned u = (unsigned char)vk;
    if (u >= 'a' && u <= 'z')
        u -= 32;
    if (state[u] && std::chrono::steady_clock::now() - lt[u] > HOLD)
        state[u] = false;
    return state[u];
#endif
}

inline void
sleep_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

} // namespace platform

// ============================================================
//  Public Input & Event API
// ============================================================
enum class Key : int {
    None = 0,
    Backspace = 8,
    Tab = 9,
    Enter = 13,
    Shift = 16,
    Ctrl = 17,
    Alt = 18,
    Escape = 27,
    Space = 32,
    Left = 37,
    Up = 38,
    Right = 39,
    Down = 40,
    MouseLeft = 256,
    MouseRight = 257,
    MouseMiddle = 258,
};

enum class EventType {
    None = 0,
    KeyDown,
    KeyUp,
    MouseMove,
    MouseDown,
    MouseUp,
    Resize,
};

struct Event {
    EventType type = EventType::None;
    int key = 0;
    char ch = 0;
    int x = 0;
    int y = 0;
    int dx = 0;
    int dy = 0;
};

class InputState {
  public:
    static constexpr int MAX_KEYS = 260;

    void begin_frame() {
        std::memset(pressed, 0, sizeof(pressed));
        std::memset(released, 0, sizeof(released));
        mouse_dx = 0;
        mouse_dy = 0;
        resized_this_frame = false;
        events.clear();
        event_cursor = 0;
    }

    void feed_key(Key k, bool is_down, char ch = 0) { feed_key((int)k, is_down, ch); }

    void feed_key(int key, bool is_down, char ch = 0) {
        feed_raw_key(normalize_key(key), is_down, ch);
    }

    // Feed an unnormalized virtual-key / slot index directly (used by Win32 VK polling
    // so VK_NUMPAD1..VK_F11 [97..122] never collide with normalized ASCII 'a'..'z').
    void feed_raw_key(int idx, bool is_down, char ch = 0) {
        if (idx < 0 || idx >= MAX_KEYS) return;
        const bool was_down = down[idx];
        if (is_down && !was_down) {
            down[idx] = true;
            bool allow_press = true;
            if (debounce_ms_val > 0) {
                const auto now = std::chrono::steady_clock::now();
                const auto prev = last_keydown[idx];
                if (prev != std::chrono::steady_clock::time_point{} &&
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - prev).count() < debounce_ms_val) {
                    allow_press = false;
                } else {
                    last_keydown[idx] = now;
                }
            }
            if (allow_press) {
                pressed[idx] = true;
                Event ev;
                ev.type = (idx >= (int)Key::MouseLeft) ? EventType::MouseDown : EventType::KeyDown;
                ev.key = idx;
                ev.ch = ch;
                ev.x = mouse_x;
                ev.y = mouse_y;
                events.push_back(ev);
            }
        } else if (!is_down && was_down) {
            down[idx] = false;
            released[idx] = true;
            Event ev;
            ev.type = (idx >= (int)Key::MouseLeft) ? EventType::MouseUp : EventType::KeyUp;
            ev.key = idx;
            ev.x = mouse_x;
            ev.y = mouse_y;
            events.push_back(ev);
        }
    }

    void set_debounce_ms(int ms) { debounce_ms_val = ms > 0 ? ms : 0; }
    [[nodiscard]] int debounce_ms() const { return debounce_ms_val; }

    void feed_mouse_pos(int x, int y) {
        if (!has_mouse) {
            mouse_x = x;
            mouse_y = y;
            has_mouse = true;
            return;
        }
        const int dx = x - mouse_x;
        const int dy = y - mouse_y;
        if (dx != 0 || dy != 0) {
            mouse_x = x;
            mouse_y = y;
            mouse_dx += dx;
            mouse_dy += dy;
            Event ev;
            ev.type = EventType::MouseMove;
            ev.x = x;
            ev.y = y;
            ev.dx = dx;
            ev.dy = dy;
            events.push_back(ev);
        }
    }

    void feed_resize(int width, int height) {
        if (width <= 0 || height <= 0) return;
        if (width != last_width || height != last_height) {
            const bool had_prev = (last_width > 0 && last_height > 0);
            last_width = width;
            last_height = height;
            if (had_prev) {
                resized_this_frame = true;
                Event ev;
                ev.type = EventType::Resize;
                ev.x = width;
                ev.y = height;
                events.push_back(ev);
            }
        }
    }

    void poll_events() {
        begin_frame();
        int w = 0, h = 0;
        platform::console_get_size(w, h);
        if (w > 0 && h > 0) feed_resize(w, h);

#ifdef _WIN32
        if (!platform::console_has_focus()) {
            for (int i = 0; i < MAX_KEYS; ++i)
                if (down[i]) feed_raw_key(i, false);
            has_mouse = false;
            return;
        }
        feed_raw_key((int)Key::MouseLeft, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
        feed_raw_key((int)Key::MouseRight, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
        feed_raw_key((int)Key::MouseMiddle, (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
        for (int vk = 8; vk < 256; ++vk) {
            const bool is_down = (GetAsyncKeyState(vk) & 0x8000) != 0;
            char ch = (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == ' ' ? (char)vk : 0;
            feed_raw_key(vk, is_down, ch);
        }
        POINT p{};
        if (GetCursorPos(&p)) feed_mouse_pos((int)p.x, (int)p.y);
#else
        static constexpr auto HOLD = std::chrono::milliseconds(150);
        auto now = std::chrono::steady_clock::now();
        auto process_byte = [&](unsigned char b) {
            if (posix_esc_state == 1) {
                if (b == '[' || b == 'O') { posix_esc_state = 2; return; }
                posix_esc_state = 0;
            } else if (posix_esc_state == 2) {
                int arrow = 0;
                if (b == 'A')      { arrow = (int)Key::Up;    --s_arrow_dy; }
                else if (b == 'B') { arrow = (int)Key::Down;  ++s_arrow_dy; }
                else if (b == 'C') { arrow = (int)Key::Right; ++s_arrow_dx; }
                else if (b == 'D') { arrow = (int)Key::Left;  --s_arrow_dx; }
                if (arrow) {
                    posix_lt[arrow] = now;
                    feed_key(arrow, true);
                }
                posix_esc_state = 0;
                return;
            }
            if (b == 0x1b) {
                posix_esc_start = now;
                posix_esc_state = 1;
                return;
            }
            int k = (int)b;
            if (b == '\n' || b == '\r') k = (int)Key::Enter;
            else if (b == 127 || b == 8) k = (int)Key::Backspace;
            int idx = normalize_key(k);
            if (idx >= 0 && idx < 256) {
                posix_lt[idx] = now;
                char ch = (b >= 32 && b <= 126) ? (char)b : 0;
                feed_key(idx, true, ch);
            }
        };

        if (platform::peeked_char() != -1) {
            unsigned char b = (unsigned char)platform::peeked_char();
            platform::peeked_char() = -1;
            process_byte(b);
        }
        unsigned char buf[64];
        ssize_t n;
        while ((n = platform::read_available(buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; ++i)
                process_byte(buf[i]);
        }
        if (posix_esc_state && now - posix_esc_start > std::chrono::milliseconds(40)) {
            if (posix_esc_state == 1) {
                posix_lt[(int)Key::Escape] = now;
                feed_key((int)Key::Escape, true);
            }
            posix_esc_state = 0;
        }
        for (int i = 0; i < 256; ++i) {
            if (down[i] && now - posix_lt[i] > HOLD)
                feed_key(i, false);
        }
        feed_mouse_pos(s_arrow_dx * 8, s_arrow_dy * 8);
#endif
    }

    bool poll_event(Event& out) {
        if (event_cursor >= events.size()) return false;
        out = events[event_cursor++];
        return true;
    }

    [[nodiscard]] bool is_key_down(int key) const {
        int idx = normalize_key(key);
        return idx >= 0 && idx < MAX_KEYS && down[idx];
    }
    [[nodiscard]] bool is_key_down(Key k) const { return is_key_down((int)k); }

    [[nodiscard]] bool is_key_pressed(int key) const {
        int idx = normalize_key(key);
        return idx >= 0 && idx < MAX_KEYS && pressed[idx];
    }
    [[nodiscard]] bool is_key_pressed(Key k) const { return is_key_pressed((int)k); }

    [[nodiscard]] bool is_key_released(int key) const {
        int idx = normalize_key(key);
        return idx >= 0 && idx < MAX_KEYS && released[idx];
    }
    [[nodiscard]] bool is_key_released(Key k) const { return is_key_released((int)k); }

    [[nodiscard]] bool is_mouse_down(Key btn) const { return is_key_down((int)btn); }

    void mouse_pos(int& x, int& y) const { x = mouse_x; y = mouse_y; }
    void mouse_delta(int& dx, int& dy) const { dx = mouse_dx; dy = mouse_dy; }

    [[nodiscard]] bool was_resized(int& width, int& height) const {
        if (!resized_this_frame) return false;
        width = last_width;
        height = last_height;
        return true;
    }

    [[nodiscard]] int width() const { return last_width; }
    [[nodiscard]] int height() const { return last_height; }

  private:
    static int normalize_key(int key) {
        if (key >= 'a' && key <= 'z') return key - 32;
        return key;
    }

    bool down[MAX_KEYS]{};
    bool pressed[MAX_KEYS]{};
    bool released[MAX_KEYS]{};
    int debounce_ms_val = 0;
    std::chrono::steady_clock::time_point last_keydown[MAX_KEYS]{};
    int mouse_x = 0, mouse_y = 0;
    int mouse_dx = 0, mouse_dy = 0;
    bool has_mouse = false;
    int last_width = 0, last_height = 0;
    bool resized_this_frame = false;
    std::vector<Event> events;
    size_t event_cursor = 0;
#ifndef _WIN32
    std::chrono::steady_clock::time_point posix_lt[256]{};
    int posix_esc_state = 0;
    std::chrono::steady_clock::time_point posix_esc_start{};
#endif
};


// ============================================================
//  Tile partition helper
// ============================================================
inline std::vector<Tile>
partition_tiles(int width, int height, int num_tiles) {
    if (width <= 0 || height <= 0) return {};
    if (num_tiles <= 1)
        return { { 0, width, 0, height } };
    float aspect = (float)width / (float)height;
    int cols = (int)ceil(sqrt((float)num_tiles * aspect)), rows = (num_tiles + cols - 1) / cols;
    int tw = (width + cols - 1) / cols, th = (height + rows - 1) / rows;
    std::vector<Tile> tiles;
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int x0 = c * tw, y0 = r * th, x1 = std::min(x0 + tw, width), y1 = std::min(y0 + th, height);
            if (x1 > x0 && y1 > y0)
                tiles.emplace_back(Tile{ x0, x1, y0, y1 });
        }
    return tiles;
}

// ============================================================
//  Screen & TileScreen
// ============================================================
// Backward projection for a moving triangle. Previous-view positions are
// interpolated with the current frame’s perspective weights, even on clipped edges.
struct MotionTriangle {
    Vec4 a, b, c;
    int x0, y0, x1, y1, x2, y2;
    Vec4 previous_at(int x, int y) const {
        const int px = x * 16 + 8, py = y * 16 + 8;
        auto edge = [&](int ax, int ay, int bx, int by) {
            return (float)((int64_t)(ax - px) * (by - py) - (int64_t)(ay - py) * (bx - px));
        };
        const Vec4 q = a * edge(x1,y1,x2,y2) + b * edge(x2,y2,x0,y0) + c * edge(x0,y0,x1,y1);
        return q.w != 0 ? q / q.w : Vec4{};
    }
};

enum class TerminalProtocol {
    Ansi = 0,     // Default: Unicode quarter-blocks (2x2 per cell) + 24-bit ANSI
    AnsiHalf = 1, // Unicode half-blocks (1x2 per cell, '▀') + 24-bit ANSI
    AnsiFull = 2, // Full-block spaces (1x1 per cell) + 24-bit ANSI background
    Kitty = 3,    // Kitty Graphics Protocol (24-bit RGB Base64)
    Sixel = 4,    // DEC Sixel graphics (adaptive 256-color palette + RLE)
};

class Screen {
  public:
    Screen();
    virtual ~Screen() = default;
    static void init();
    void update();
    virtual void set_pixel(const int& x, const int& y, const Vec3& color, const float& z);
    [[nodiscard]] virtual bool depth_test(int x, int y, float z) const;
    void clear();
    void draw();
    // Append scattered exact corrections to the most recent ANSI draw, within a byte limit.
    size_t refine_ansi(size_t max_bytes);
    void draw_ansi_half();
    void draw_ansi_full();
    void draw_kitty();
    void draw_sixel();
    bool apply_terminal_scroll(int d_cols, int d_rows, std::string& out_prefix);
    struct MotionFlowStats {
        float med_dx_px = 0.0f;
        float med_dy_px = 0.0f;
        float mean_speed_cells = 0.0f;
        float consensus = 0.0f; // fraction of samples within +/- 1.5 cells of median
    };
    MotionFlowStats estimate_motion_flow(const Mat4& view_xform,
                                         float src_fx, float src_fy,
                                         float dst_fx, float dst_fy,
                                         int dst_w, int dst_h,
                                         int cell_w, int cell_h) const;
    [[nodiscard]] size_t draw_band_max_bytes(int y_start, int y_end) const {
        const int cols = width / 2;
        if (y_start < 0 || y_end > height / 2 || y_start >= y_end || cols <= 0) return 0;
        return (size_t)(y_end - y_start) * ((size_t)cols * 54u + 24u) + 16u;
    }
    size_t draw_band_raw(int y_start, int y_end, bool full, char* base_ptr);
    void draw_band(int y_start, int y_end, bool full, std::string& out);
    static void calculate_fps(double frame_time_ms);
    static int get_fps() { return fps; }
    static const std::string& get_fps_display() { return fps_display; }
    void show() const;
    static Color resolve_ssaa(Color a, Color b, Color c, Color d);
    void apply_ssaa();
    void apply_fxaa();
    void apply_fxaa_band(int y_start, int y_end);
    void apply_taa();
    void reset_taa() { taa_history.clear(); taa_depth.clear(); velocity.clear(); motion_hits.clear(); taa_frame_count = 0; }
    [[nodiscard]] int get_taa_frame_count() const { return taa_frame_count; }
    static Vec2f halton_jitter(int index);
    static Vec2 halton_sequence(int index);
    std::string output_buf;
    std::vector<Color> buffer;         // 3D Scene framebuffer (0x00RRGGBB)
    std::vector<Color> overlay_buffer; // Independent UI/Overlay plane (0 = transparent, 0xFF000000|rgb = opaque)
    std::vector<uint8_t> overlay_row_active; // Per-console-row activity flag (width/2 x height/2 grid)
    bool has_overlay = false;
    void clear_overlay();
    void set_overlay_pixel(int x, int y, Color rgb);
    void flatten_overlay_to_buffer();
    std::vector<float> z_buffer;
    // Optional per-tile visibility attachment. Write only lanes that actually
    // committed depth, so transparent texels cannot steal motion from behind.
  private:
    template<bool Half> void draw_ansi_blocks();
    std::vector<const MotionTriangle*> motion_hits;
    const MotionTriangle* current_motion = nullptr;
  public:
    void commit_motion(const float* z, unsigned mask = 1) {
        if (motion_hits.empty()) return;
        const size_t offset = (size_t)(z - z_buffer.data());
        for (; mask; mask &= mask - 1)
            motion_hits[offset + std::countr_zero(mask)] = current_motion;
    }
    // Unjittered motion in pixels: current sample minus previous sample.
    const std::vector<Vec2f>& motion_vectors() const { return velocity; }
    std::vector<Color> prev_buffer;
    int width = 0, height = 0;
    int color_diff_threshold = 0;
    int ansi_tolerance = 0; // Max per-channel deviation from a computed foreground/background color.
    int adaptive_tol_boost = 0; // Transient adaptive encoder tolerance (does not force \x1b[2J clear).
    int adaptive_encode_level = 0; // 0 = quarter (2x2), 1 = half-block (1x2), 2 = full-block (1x1) without changing resolution
    TerminalProtocol protocol = TerminalProtocol::Ansi;
    bool SSAA = false, show_fps = false;

  private:
    static int fps;
    static double fps_min, fps_max;
    static std::string fps_display;
    friend class Renderer;
    struct EncodedCell {
        Color fg = 0xFFFFFFFFu;
        Color bg = 0xFFFFFFFFu;
        uint8_t mask = 255;
        bool operator==(const EncodedCell&) const = default;
    };
    static EncodedCell exact_quad(Color c0, Color c1, Color c2, Color c3);
    uint32_t refine_cursor = 0;
    bool prepare_draw(bool* out_clear = nullptr);
    std::vector<char> draw_scratch;
    std::vector<EncodedCell> prev_cells;
    std::vector<Color> prev_overlay_buffer;
    std::vector<uint8_t> prev_overlay_row_active;
    bool prev_has_overlay = false;
    int prev_width = 0, taa_width = 0, prev_tolerance = 0, prev_encode_level = 0;
    TerminalProtocol prev_protocol = TerminalProtocol::Ansi;
    std::vector<Color> taa_history, aa_scratch;
    std::vector<float> taa_depth;
    std::vector<Vec2f> velocity;
    template<class RunRows>
    void resolve_taa(const Mat4* current_to_previous, float fx, float fy, Vec2f jitter, Vec2f previous_jitter, RunRows run, bool skip_history_blend = false);
    int taa_frame_count = 0;
};

class TileScreen : public Screen {
  public:
    int tile_x, tile_y, tile_w, tile_h;
    TileScreen(int gw, int gh, int tx, int ty, int tw, int th)
      : tile_x(tx)
      , tile_y(ty)
      , tile_w(tw)
      , tile_h(th) {
        width = gw;
        height = gh;
        buffer.assign(tw * th, 0);
        z_buffer.assign(tw * th, 0.0f);
    }
    void set_pixel(const int& x, const int& y, const Vec3& color, const float& z) override {
        if (x < tile_x || x >= tile_x + tile_w || y < tile_y || y >= tile_y + tile_h)
            return;
        const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
        size_t i = (size_t)(x - tile_x) + (size_t)(y - tile_y) * (size_t)tile_w;
        if (iz <= z_buffer[i])
            return;
        z_buffer[i] = iz;
        buffer[i] = pack_color(color);
    }
    [[nodiscard]] bool depth_test(int x, int y, float z) const override {
        if (x < tile_x || x >= tile_x + tile_w || y < tile_y || y >= tile_y + tile_h)
            return false;
        const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
        size_t i = (size_t)(x - tile_x) + (size_t)(y - tile_y) * (size_t)tile_w;
        return iz > z_buffer[i];
    }
    bool resize_if_needed(int gw, int gh, int tx, int ty, int tw, int th, Color clear_col = 0) {
        const size_t sz = (size_t)tw * (size_t)th;
        const bool same = (sz == buffer.size() && tile_w == tw && tile_h == th);
        tile_x = tx;
        tile_y = ty;
        tile_w = tw;
        tile_h = th;
        width = gw;
        height = gh;
        if (same) {
            std::fill(buffer.begin(), buffer.end(), clear_col);
            std::fill(z_buffer.begin(), z_buffer.end(), 0.0f);
            return true;
        }
        buffer.assign(sz, clear_col);
        z_buffer.assign(sz, 0.0f);
        return false;
    }
};

// ============================================================
//  Camera
// ============================================================
struct ScreenBounds {
    float mnx = 0, mxx = 0, mny = 0, mxy = 0;
    bool valid = false;
};

struct LightPrecomp;
struct ScreenTriangle;
struct TriBatch;
struct ScreenTriangleSoA;

class Camera {
  public:
    Camera();
    void update_from(const Screen& screen);
    void load(Screen& screen,
              const Mesh& mesh,
              const std::vector<Light>& lights,
              const Tile* clip_tile = nullptr,
              const Vec4* proj_verts = nullptr,
              const ScreenBounds* bounds = nullptr) const;
    void controller();
    void set_jitter(float jx, float jy);
    [[nodiscard]] Vec4 get_dir() const;
    void pre_project_verts(const std::vector<Mesh>& meshes, std::vector<Vec4>& out) const;
    void pre_project_visible(const std::vector<Mesh>& meshes,
                             const std::vector<bool>& visible,
                             const Mat4& vm,
                             int screen_w,
                             int screen_h,
                             std::vector<Vec4>& out_proj,
                             std::vector<size_t>& out_offsets,
                             std::vector<ScreenBounds>& out_bounds) const;
    void bin_visible_triangles(const std::vector<Mesh>& meshes,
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
                               std::vector<std::vector<int>>& out_tile_bins) const;
    void project_and_bin_slice(const std::vector<Mesh>& meshes,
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
                               bool smooth_shading = false) const;
    void project_and_bin_slice_soa(const std::vector<Mesh>& meshes,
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
                                   bool smooth_shading = false) const;
  private:
    friend class Renderer;
    template<class MeshRange>
    void project_mesh_range(const MeshRange& meshes,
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
                                   bool smooth_shading, int part, int parts, const Vec4* const* previous = nullptr) const;
  public:
    Vec4 pos;
    float a_x = 0, a_y = 0;
    int p1x = 0, p1y = 0, p2x = 0, p2y = 0;
    Vec4 dir;
    float width = 1, height = 1, n = 1, f = 100;

  private:
    std::chrono::steady_clock::time_point last_control{};
#ifdef _WIN32
    bool reset_mouse = true;
#endif
    float jitter_x = 0, jitter_y = 0;
};

// ============================================================
//  Graphics: Line & Triangle
// ============================================================
struct LightPrecomp {
    Vec4 pos;
    float intensity;
    float dr, dg, db;
    float sr, sg, sb;
};

struct ScreenTriangle {
    Vec2 p0, p1, p2;
    Vec4 v0, v1, v2;
    Vec4 normal;
    Vec3 ambient_col;
    Material mat;
    int light_offset = 0;
    int light_count = 0;
    float max_inv_z = 0.0f;
    Vec4 n0{ 0, 0, 0, 0 }, n1{ 0, 0, 0, 0 }, n2{ 0, 0, 0, 0 };
    bool smooth = false;
    Vec2f uv0{ 0.0f, 0.0f }, uv1{ 0.0f, 0.0f }, uv2{ 0.0f, 0.0f };
    const Texture* tex = nullptr;
    Vec4 t0{ 1, 0, 0, 1 }, t1{ 1, 0, 0, 1 }, t2{ 1, 0, 0, 1 };
    Vec3 base_color_srgb{ 255, 255, 255 };
    const Texture* normal_tex = nullptr;
    const Texture* mr_tex = nullptr;
    const Texture* ao_tex = nullptr;
    const Texture* emissive_tex = nullptr;
    bool has_uv = false;
    int16_t tile_id = -1;
    bool linear_lighting = false; // false for legacy, manually prelit triangles
};

struct TriBatch {
    Material mat;
    Vec3 base_color_srgb{ 255, 255, 255 };
    Vec3 ambient_col{ 0, 0, 0 };
    int light_offset = 0;
    int light_count = 0;
    const Texture* tex = nullptr;
    const Texture* normal_tex = nullptr;
    const Texture* mr_tex = nullptr;
    const Texture* ao_tex = nullptr;
    const Texture* emissive_tex = nullptr;
    bool smooth = false;
    bool has_uv = false;
    bool linear_lighting = false;
    bool moving = false;
    // Precomputed per-batch PBR invariants (computed once per batch instead of per triangle!)
    float base_lin_r = 1.0f, base_lin_g = 1.0f, base_lin_b = 1.0f;
    float f0_dielectric = 0.04f;
    float c_metal = 0.0f, c_rough = 0.5f, c_alpha = 0.25f, c_alpha2 = 0.0625f;
    float c_oma_vis = 0.75f, c_om_m = 1.0f, c_one_m_r = 0.5f;
    float em_r = 0.0f, em_g = 0.0f, em_b = 0.0f;
    const float* dfg_r0 = nullptr;
    const float* dfg_r1 = nullptr;
    const int32_t* dfg_r0_u32 = nullptr;
    const int32_t* dfg_r1_u32 = nullptr;
    float dfg_ty = 0.0f, dfg_oty = 1.0f;
    float tile_u_scale = 1.0f, tile_v_scale = 1.0f;
    float tex_tile_w_f = 0.0f, tex_tile_h_f = 0.0f;
    float tex_full_w_f = 0.0f, tex_full_h_f = 0.0f;
    float alpha_cut = 0.5f;
    bool const_mat = true;
    bool do_mip = false;
    bool do_alpha = false;
    bool has_atlas_tiles = false;
    bool albedo_avx2_fast = false;

    void precompute_pbr() {
        if (!mat.pbr) return;
        base_lin_r = PBRTables::srgb_u8_to_linear(base_color_srgb.x);
        base_lin_g = PBRTables::srgb_u8_to_linear(base_color_srgb.y);
        base_lin_b = PBRTables::srgb_u8_to_linear(base_color_srgb.z);
        const float ior_t = (mat.ior - 1.0f) / (mat.ior + 1.0f);
        f0_dielectric = ior_t * ior_t;
        c_metal = std::isfinite(mat.metallic) ? std::clamp(mat.metallic, 0.0f, 1.0f) : 0.0f;
        c_rough = std::isfinite(mat.roughness) ? std::clamp(mat.roughness, 0.045f, 1.0f) : 0.5f;
        c_alpha = c_rough * c_rough;
        c_alpha2 = c_alpha * c_alpha;
        c_oma_vis = 1.0f - c_alpha;
        c_om_m = 1.0f - c_metal;
        c_one_m_r = 1.0f - c_rough;
        em_r = mat.emissive_r * mat.emissive_strength;
        em_g = mat.emissive_g * mat.emissive_strength;
        em_b = mat.emissive_b * mat.emissive_strength;
        const bool valid_mr = (mr_tex && !mr_tex->empty());
        const bool valid_ao = (ao_tex && !ao_tex->empty());
        const_mat = (!valid_mr && !valid_ao);
        if (const_mat) {
            const float dv = c_rough * (float)(EnvironmentIBL::DFG_SIZE - 1);
            const int dy0 = std::clamp((int)dv, 0, EnvironmentIBL::DFG_SIZE - 1);
            const int dy1 = std::min(dy0 + 1, EnvironmentIBL::DFG_SIZE - 1);
            dfg_ty = dv - (float)dy0;
            dfg_oty = 1.0f - dfg_ty;
            const auto& dlut = EnvironmentIBL::dfg_lut();
            dfg_r0 = dlut.data + (size_t)dy0 * (size_t)EnvironmentIBL::DFG_SIZE * 2;
            dfg_r1 = dlut.data + (size_t)dy1 * (size_t)EnvironmentIBL::DFG_SIZE * 2;
            dfg_r0_u32 = reinterpret_cast<const int32_t*>(dlut.data_u32 + (size_t)dy0 * (size_t)EnvironmentIBL::DFG_SIZE);
            dfg_r1_u32 = reinterpret_cast<const int32_t*>(dlut.data_u32 + (size_t)dy1 * (size_t)EnvironmentIBL::DFG_SIZE);
        }
        const Texture* at = (tex && !tex->empty()) ? tex : nullptr;
        do_mip = (at && at->mipmap_enabled && has_uv);
        do_alpha = (at && at->has_alpha && has_uv);
        alpha_cut = at ? at->alpha_cutoff : 0.5f;
        has_atlas_tiles = (at && at->atlas_tile_w > 0 && at->atlas_tile_h > 0 && at->width > 0 && at->height > 0);
        tile_u_scale = has_atlas_tiles ? ((float)at->atlas_tile_w / (float)at->width) : 1.0f;
        tile_v_scale = has_atlas_tiles ? ((float)at->atlas_tile_h / (float)at->height) : 1.0f;
        tex_tile_w_f = has_atlas_tiles ? (float)at->atlas_tile_w : (at ? (float)at->width : 0.0f);
        tex_tile_h_f = has_atlas_tiles ? (float)at->atlas_tile_h : (at ? (float)at->height : 0.0f);
        tex_full_w_f = at ? (float)at->width : 0.0f;
        tex_full_h_f = at ? (float)at->height : 0.0f;
        albedo_avx2_fast = (at != nullptr && at->lin_fast_avx2 && at->valid_linear_cache() && at->bilinear &&
                            at->atlas_tile_w == at->lin_cached_tw && at->atlas_tile_h == at->lin_cached_th);
    }
};

struct ScreenTriangleSoA {
    // Compact cold per-triangle payload (120 bytes = 2 cache lines; replaces 27 scattered vectors!)
    struct TriData {
        int32_t x0, y0, x1, y1, x2, y2;
        float v0x, v0y, v0z, iz0;
        float v1x, v1y, v1z, iz1;
        float v2x, v2y, v2z, iz2;
        float nx, ny, nz;
        float u0, v0, u1, v1, u2, v2;
        int32_t smooth_idx;
        int32_t tan_idx;
        int16_t tile_id;
        uint8_t ao_opacity = 255;
    };
    struct SmoothNormals {
        float n0x, n0y, n0z, n1x, n1y, n1z, n2x, n2y, n2z;
    };
    struct TriTangents {
        float t0x, t0y, t0z, t0w, t1x, t1y, t1z, t1w, t2x, t2y, t2z, t2w;
    };

    std::vector<TriBatch> batches;
    // Hot Early-Z culling stream (4 bytes/tri -> 16 tris per cache line)
    std::vector<float> max_inv_z;
    // Compact batch id (4 bytes/tri)
    std::vector<uint32_t> batch_id;
    // Packed per-triangle geometry data (only fetched after Early-Z passes!)
    std::vector<TriData> data;
    // Optional side streams for smooth vertex normals & tangents (0 bytes when flat / no normal map)
    std::vector<SmoothNormals> smooth_normals;
    std::vector<TriTangents> tri_tangents;
    std::vector<MotionTriangle> motion;

    void clear() {
        batches.clear();
        max_inv_z.clear();
        batch_id.clear();
        data.clear();
        smooth_normals.clear();
        tri_tangents.clear();
        motion.clear();
    }
    inline size_t size() const { return max_inv_z.size(); }

    [[nodiscard]] ScreenTriangle unpack(size_t idx) const {
        const TriBatch& batch = batches[batch_id[idx]];
        const TriData& td = data[idx];
        const bool do_smooth = batch.smooth && td.smooth_idx >= 0;
        ScreenTriangle tri;
        tri.p0 = Vec2(td.x0, td.y0);
        tri.p1 = Vec2(td.x1, td.y1);
        tri.p2 = Vec2(td.x2, td.y2);
        tri.v0 = Vec4(td.v0x, td.v0y, td.v0z, td.iz0);
        tri.v1 = Vec4(td.v1x, td.v1y, td.v1z, td.iz1);
        tri.v2 = Vec4(td.v2x, td.v2y, td.v2z, td.iz2);
        tri.normal = Vec4(td.nx, td.ny, td.nz, 0.0f);
        tri.ambient_col = batch.ambient_col;
        tri.linear_lighting = batch.linear_lighting;
        tri.mat = batch.mat;
        tri.light_offset = batch.light_offset;
        tri.light_count = batch.light_count;
        tri.max_inv_z = max_inv_z[idx];
        tri.smooth = do_smooth;
        if (do_smooth) {
            const auto& sn = smooth_normals[(size_t)td.smooth_idx];
            tri.n0 = Vec4(sn.n0x, sn.n0y, sn.n0z, 0.0f);
            tri.n1 = Vec4(sn.n1x, sn.n1y, sn.n1z, 0.0f);
            tri.n2 = Vec4(sn.n2x, sn.n2y, sn.n2z, 0.0f);
        }
        tri.uv0 = { td.u0, td.v0 };
        tri.uv1 = { td.u1, td.v1 };
        tri.uv2 = { td.u2, td.v2 };
        tri.tex = batch.tex;
        tri.base_color_srgb = batch.base_color_srgb;
        tri.has_uv = batch.has_uv;
        tri.tile_id = td.tile_id;
        tri.normal_tex = batch.normal_tex;
        tri.mr_tex = batch.mr_tex;
        tri.ao_tex = batch.ao_tex;
        tri.emissive_tex = batch.emissive_tex;
        if (td.tan_idx >= 0) {
            const auto& t = tri_tangents[(size_t)td.tan_idx];
            tri.t0 = { t.t0x, t.t0y, t.t0z, t.t0w };
            tri.t1 = { t.t1x, t.t1y, t.t1z, t.t1w };
            tri.t2 = { t.t2x, t.t2y, t.t2z, t.t2w };
        }
        return tri;
    }
};

class Line {
  public:
    static void draw(Screen&, const Vec2& a, const Vec2& b, const Vec3& color);

  protected:
    static void fast_draw(Screen&,
                          const Vec2& a,
                          const Vec2& b,
                          const Material&,
                          const LightPrecomp* lights,
                          int light_count,
                          const Vec2* verts,
                          const Vec4* v,
                          const Vec4& normal,
                          const Vec3& ambient_col,
                          const Tile* scissor = nullptr);
};

class Triangle : public Line {
  public:
    static void scan_draw(Screen&,
                          const Vec2& a,
                          const Vec2& b,
                          const Vec2& c,
                          const Vec3& color,
                          const Material&,
                          const std::vector<Light>&,
                          const Vec4* v,
                          const Vec4& dir,
                          const Tile* scissor = nullptr);
    static void scan_draw_binned(Screen&,
                                 const ScreenTriangle& tri,
                                 const LightPrecomp* all_lights,
                                 const Tile* scissor,
                                 const RenderEffects* fx = nullptr);
    static void scan_draw_binned_soa(Screen&,
                                     const ScreenTriangleSoA& soa,
                                     int tri_idx,
                                     const LightPrecomp* all_lights,
                                     const Tile* scissor,
                                     const RenderEffects* fx = nullptr);
    static void scan_draw(Screen&, const Vec2& a, const Vec2& b, const Vec2& c, const Vec3& color);
};

// ============================================================
//  Transform
// ============================================================
class Transform {
  public:
    static void translate(Mesh&, const Vec4&);
    static void translate(Vec4&, const Vec4&);
    static void rotate(Mesh&, const Vec4& center, Vec4 axis, float angle);
    static void rotate(Mesh&, Vec4 axis, float angle);
    static void rotate(Vec4& dir, Vec4 axis, float angle);
    static void rotate(Vec3& point, Vec4 axis, float angle);
    static void scale(Mesh& mesh, float s);
};

// ============================================================
//  Layer2D
// ============================================================
class Layer2D {
  public:
    Layer2D(int width, int height, int z_order = 0);
    int width() const { return m_width; }
    int height() const { return m_height; }
    int z() const { return m_z; }
    void set_z(int z) { m_z = z; }
    void set_visible(bool v) { m_visible = v; }
    bool visible() const { return m_visible; }
    void clear(Vec3 bg = Vec3(0, 0, 0));
    // Stroke size (in layer pixels) used by draw_border, draw_line, and Button borders.
    void set_stroke(int sx, int sy);
    void set_stroke_for(TerminalProtocol proto, int base = 1);
    int stroke_x() const { return m_stroke_x; }
    int stroke_y() const { return m_stroke_y; }
    // Pixel coordinates: space paints bg; a character anchors a 3x5 bitmap at (x,y).
    void set_cell(int x, int y, char ch, Vec3 fg = Vec3(255, 255, 255), Vec3 bg = Vec3(0, 0, 0));
    void fill_rect(float nx, float ny, float nw, float nh, Vec3 bg);
    void draw_border(float nx, float ny, float nw, float nh, Vec3 color = Vec3(200, 200, 200));
    void draw_text(float nx,
                   float ny,
                   const std::string& text,
                   Vec3 fg = Vec3(255, 255, 255),
                   Vec3 bg = Vec3(0, 0, 0),
                   float scale = 1.0f);
    void draw_line(float nx0, float ny0, float nx1, float ny1, Vec3 color = Vec3(200, 200, 200));
    const Cell& cell(int x, int y) const { return m_cells[(size_t)x + (size_t)y * m_width]; }
    Cell& cell(int x, int y) { return m_cells[(size_t)x + (size_t)y * m_width]; }
    void composite_to(std::vector<Color>& target, int tw, int th) const;
    void composite_overlay(Screen& target) const;

  private:
    friend class Button;
    friend class Label;
    void text_pixels(int x, int y, const std::string& text, Vec3 fg, const Vec3* bg, int size, int right, int bottom);
    int m_width, m_height, m_z;
    int m_stroke_x = 1, m_stroke_y = 1;
    bool m_visible = true;
    std::vector<Cell> m_cells;
};

// ============================================================
//  TUI Widgets
// ============================================================
class Widget {
  public:
    Widget(float nx, float ny, float nw, float nh)
      : m_nx(nx)
      , m_ny(ny)
      , m_nw(nw)
      , m_nh(nh) {}
    virtual ~Widget() = default;
    virtual void draw(Layer2D&) = 0;
    virtual bool handle_click(float /*nmx*/, float /*nmy*/) { return false; }
    void set_pos(float nx, float ny) {
        m_nx = nx;
        m_ny = ny;
    }
    void set_size(float nw, float nh) {
        m_nw = nw;
        m_nh = nh;
        m_explicit_size = true;
    }

  protected:
    float m_nx, m_ny, m_nw, m_nh;
    bool m_explicit_size = false;
};

class Label : public Widget {
  public:
    Label(float nx, float ny, const std::string& text, Vec3 fg = Vec3(200, 200, 200), float font_scale = 0.03f);
    void draw(Layer2D&) override;
    void set_text(const std::string& t) { m_text = t; }

  private:
    std::string m_text;
    Vec3 m_fg;
    float m_scale;
};

class Button : public Widget {
  public:
    Button(float nx,
           float ny,
           const std::string& text,
           std::function<void()> cb,
           Vec3 bg = Vec3(60, 60, 60),
           Vec3 fg = Vec3(220, 220, 220),
           float font_scale = 0.03f);
    void draw(Layer2D&) override;
    bool handle_click(float nmx, float nmy) override;

  private:
    std::string m_text;
    std::function<void()> m_cb;
    Vec3 m_bg, m_fg;
    float m_scale;
    int m_layer_w = 0, m_layer_h = 0, m_button_w = 0, m_button_h = 0;
};

class TUI {
  public:
    void add(std::unique_ptr<Widget> w) { m_widgets.push_back(std::move(w)); }
    void draw(Layer2D& l) {
        for (auto& w : m_widgets)
            w->draw(l);
    }
    bool handle_click(float nmx, float nmy) {
        for (auto& w : m_widgets)
            if (w->handle_click(nmx, nmy))
                return true;
        return false;
    }

  private:
    std::vector<std::unique_ptr<Widget>> m_widgets;
};

// ============================================================
//  Renderer — main engine API
// ============================================================
enum class DebugView {
    Shaded = 0,   // Standard lit PBR + postprocessing
    Depth,        // Linearized inverse-Z depth heatmap
    SSAO,         // Real ambient occlusion visibility buffer
    Motion,       // TAA per-pixel optical flow vectors
    Edges,        // Depth-gradient geometric silhouettes
    ShadowMap,    // Light 0 unwrapped cubemap depth cross
};

class Renderer {
  public:
    enum class Output { Console, Offscreen };
    Renderer();
    explicit Renderer(Output output);
    ~Renderer();
    void launch();
    void shutdown();
    void update();
    void controller();

    void poll_events() { input_state.poll_events(); }
    bool poll_event(Event& ev) { return input_state.poll_event(ev); }
    InputState& input() { return input_state; }
    const InputState& input() const { return input_state; }

    void set_camera_pos(const Vec4& pos);
    void set_aa(AA mode);
    [[nodiscard]] AA get_aa() const { return aa_mode; }
    void set_async_io(bool enabled);
    // Interactive mode: when a frame is queued, skip presentation, not rendering.
    // The default remains lossless for callers that need every submitted frame.
    void set_skip_busy_frames(bool enabled) { skip_busy_frames = enabled; }
    void set_color_threshold(int threshold);
    void set_ansi_tolerance(int tolerance) {
        base_ansi_tolerance = std::clamp(tolerance, 0, 32);
        screen.ansi_tolerance = base_ansi_tolerance;
    }
    void set_terminal_protocol(TerminalProtocol proto) {
        base_protocol = proto;
        screen.protocol = proto;
    }
    [[nodiscard]] TerminalProtocol terminal_protocol() const { return base_protocol; }
    static TerminalProtocol detect_terminal_protocol();
    void set_scroll_compensation(bool enabled) { scroll_compensation_enabled = enabled; }
    [[nodiscard]] bool scroll_compensation() const { return scroll_compensation_enabled; }
    void set_adaptive_ansi(bool enabled) {
        adaptive_ansi_enabled = enabled;
        if (!enabled) {
            screen.adaptive_encode_level = 0;
            screen.adaptive_tol_boost = 0;
            screen.color_diff_threshold = base_color_threshold;
            smooth_motion_cps = 0.0f;
        }
    }
    [[nodiscard]] bool adaptive_ansi() const { return adaptive_ansi_enabled; }
    void set_fog(bool enabled, Vec3 color = Vec3(18, 22, 32), float start = 15.0f, float end = 65.0f);
    void set_shadows(bool enabled, int resolution = 512, float bias = 0.25f);
    void invalidate_shadow_map() { for (auto& e : shadow_caches) e.valid = false; }
    // First N lights cast shadows. Set to one for the previous memory budget.
    void set_shadow_light_limit(size_t count) {
        if (count > (size_t)INT32_MAX / (6 * 128)) throw std::length_error("Too many shadow lights");
        if (shadow_limit != count) screen.reset_taa();
        shadow_limit = count;
    }
    size_t shadow_light_count() const { return shadow_caches.size(); }
    const ShadowMap& get_shadow_map(size_t light = 0) const {
        return light < shadow_caches.size() ? shadow_caches[light].map : shadow_map;
    }
    void invalidate_history() { hiz_clear(); screen.reset_taa(); invalidate_shadow_map(); }
    // Radius is in world units. SSAO affects indirect light only; enabled by default.
    void set_ssao(bool enabled, float radius = 1.5f, float strength = 1.0f, int samples = 12);
    const std::vector<float>& get_ssao() const { return ao_visibility; }
    void set_smooth_shading(bool enabled);
    void set_tone_mapping(bool enabled);
    void set_dithering(bool enabled);
    void set_ibl(bool enabled, float intensity = 1.0f);
    void set_ibl_environment(std::shared_ptr<EnvironmentIBL> env);
    void set_exposure(float exposure);
    void set_debug_view(DebugView view) { debug_view_mode = view; }
    [[nodiscard]] DebugView debug_view() const { return debug_view_mode; }
    void toggle_fps();
    void set_hud_text(std::string text) { hud_text = std::move(text); }
    void add_layer(const Layer2D* layer) {
        if (layer && std::find(overlay_layers.begin(), overlay_layers.end(), layer) == overlay_layers.end())
            overlay_layers.push_back(layer);
    }
    void remove_layer(const Layer2D* layer) {
        overlay_layers.erase(std::remove(overlay_layers.begin(), overlay_layers.end(), layer), overlay_layers.end());
    }
    void clear_layers() { overlay_layers.clear(); }
    void set_target_fps(int fps);
    void set_thread_count(int total_threads);
    int get_thread_count() const { return num_threads + 1; }

    ID add_meshes(const std::vector<Mesh>& meshes);
    void remove_meshes(ID id);
    void clear_meshes();
    std::vector<Mesh*> get_meshes(ID id);
    size_t mesh_count() const { return meshes.size(); }

    ID add_lights(const std::vector<Light>& lights);
    void remove_lights(ID id);
    void clear_lights();
    std::vector<Light*> get_lights(ID id);
    size_t light_count() const { return lights.size(); }

    struct FrameProfile {
        double cull_ms = 0.0;
        double shadow_ms = 0.0;
        double geom_bin_ms = 0.0;
        double raster_ms = 0.0;
        double hiz_ms = 0.0;
        double ssao_ms = 0.0;
        double fxaa_ms = 0.0;
        double draw_band_ms = 0.0;
        size_t ansi_bytes = 0;
        double io_ms = 0.0;
        bool presentation_skipped = false;
        size_t refinement_bytes = 0;
    };
    void set_profiling(bool enabled) { profiling_enabled = enabled; }
    const FrameProfile& get_last_profile() const { return last_profile; }

    void set_resolution(int width, int height);
    void render_frame();

    Screen* get_screen() { return &screen; }
    Camera* get_camera() { return &camera; }

  private:
    Mat4 build_view_matrix() const;
    Mat4 build_inv_view_matrix() const;
    uint64_t compute_scene_hash(bool include_coverage);
    void render_shadow_map();
    void run_shadow_slice(int worker_idx);
    void run_shadow_strip(int strip_idx, std::vector<Vec4>& lverts);
    void run_draw_slice(int worker_idx);
    void run_rows();
    template<class Fn> void parallel_rows(int height, const Fn& fn) {
        if (!running || num_threads == 0 || height < 16) { fn(0, height); return; }
        row_count = height;
        row_chunks = std::min(height, (num_threads + 1) * 4);
        row_chunk_idx.store(0, std::memory_order_relaxed);
        // The phase barrier joins all row readers before fn goes out of scope.
        row_context = &fn;
        row_task = [](const void* ctx, int first, int last) { (*static_cast<const Fn*>(ctx))(first, last); };
        dispatch_phase(WorkerPhase::ROWS, [&] { run_rows(); });
        row_context = nullptr;
    }
    void prepare_frame(const Mat4& vm);
    void composite_frame();
    void wait_io_idle();
    struct alignas(64) WorkerGeom {
        std::vector<float> proj_x, proj_y, proj_z, proj_w, proj_iw;
        std::vector<int> proj_sx, proj_sy;
        std::vector<uint32_t> proj_clip;
        std::vector<Vec4> shadow_lverts;
        ScreenTriangleSoA tris;
        std::vector<LightPrecomp> lights;
        std::vector<std::vector<int>> tile_bins;
    };
    enum class WorkerPhase { GEOM_BIN, RASTERIZE, SHADOW_MAP, DRAW_BANDS, ROWS };
    void render_tile(int tile_id, const Tile& tile, TileScreen& ts);
    void run_geom_slice(int worker_idx);
    void worker_loop(int thread_id);
    void io_loop();
    void record_write(size_t bytes, double ms);
    size_t refinement_budget(size_t normal_bytes);
    void frustum_cull(const Mat4& vm);
    bool hiz_cam_static = false;
    uint64_t hiz_scene_hash = 0;
    void hiz_clear();
    bool hiz_test(float cx, float cy, float cz, float radius) const;
    void composite_layers();
    void apply_debug_view();

    const Output output;
    Camera camera;
    Screen screen;
    InputState input_state;
    // The indirection keeps returned addresses stable when unrelated groups move or grow.
    template<class T>
    class SceneObjects {
        struct Entry {
            uint64_t group;
            std::unique_ptr<T> object;
            bool exposed = false;
            uint64_t geometry_hash = 0, layout_hash = 0;
        };
        std::vector<Entry> entries;
        static bool matches(ID id, size_t index, uint64_t group) {
            return id.group_id ? id.group_id == group :
                id.begin >= 0 && id.end > id.begin && index >= (size_t)id.begin && index < (size_t)id.end;
        }
      public:
        size_t size() const { return entries.size(); }
        bool empty() const { return entries.empty(); }
        const T& operator[](size_t i) const { return *entries[i].object; }
        T& operator[](size_t i) { return *entries[i].object; }
        void clear() { entries.clear(); }
        ID add(const std::vector<T>& objects, uint64_t group) {
            const size_t start = size();
            if (objects.size() > (size_t)std::numeric_limits<int>::max() - start)
                throw std::length_error("Too many scene objects");
            try {
                for (const T& object : objects) {
                    auto value = std::make_unique<T>(object);
                    if constexpr (std::is_same_v<T, Mesh>) value->sync_soa_vertices();
                    entries.push_back({group, std::move(value)});
                }
            } catch (...) {
                entries.resize(start);
                throw;
            }
            return { (int)start, (int)size(), group };
        }
        bool exposed(size_t i) const { return entries[i].exposed; }
        uint64_t& geometry_hash(size_t i) { return entries[i].geometry_hash; }
        uint64_t& layout_hash(size_t i) { return entries[i].layout_hash; }
        uint64_t group(size_t i) const { return entries[i].group; }
        std::vector<T*> get(ID id) {
            std::vector<T*> result;
            for (size_t i = 0; i < size(); ++i)
                if (matches(id, i, entries[i].group)) {
                    entries[i].exposed = true;
                    result.push_back(entries[i].object.get());
                }
            return result;
        }
        void remove(ID id) {
            if (!id.group_id && id.end > (int)size()) return;
            size_t dst = 0;
            for (size_t i = 0; i < size(); ++i) {
                if (matches(id, i, entries[i].group)) continue;
                if (dst != i) entries[dst] = std::move(entries[i]);
                ++dst;
            }
            entries.resize(dst);
        }
    };
    inline static std::atomic<uint64_t> next_group_id{1};
    SceneObjects<Mesh> meshes;
    SceneObjects<Light> lights;
    std::vector<Light> frame_lights;
    std::vector<std::pair<float, int>> visible_depth_order;
    std::vector<int> visible_mesh_order;
    std::vector<int> geom_slice_bounds;
    bool split_single_mesh = false;
    std::vector<WorkerGeom> worker_geoms;
    int active_geom_slices = 1;
    struct ShadowCache {
        ShadowMap map;
        Vec4 pos;
        uint64_t scene = 0;
        bool valid = false;
    };
    size_t shadow_limit = 4;
    std::vector<ShadowCache> shadow_caches;
    std::vector<RenderEffects> shadow_views;
    std::vector<size_t> dirty_lights;
    bool draw_is_full = true;
    int draw_num_chunks = 1, draw_first_row = 0, draw_row_count = 0;
    std::atomic<int> draw_chunk_idx{ 0 };
    alignas(64) std::atomic<int> row_chunk_idx{ 0 };
    int row_chunks = 0, row_count = 0;
    const void* row_context = nullptr;
    void (*row_task)(const void*, int, int) = nullptr;
    struct alignas(64) RawBandBuf {
        std::unique_ptr<char[]> data;
        size_t cap = 0;
        size_t len = 0;
        void ensure(size_t n) {
            if (n > cap) {
                data.reset(new char[n]);
                cap = n;
            }
        }
    };
    std::vector<RawBandBuf> draw_band_bufs;
    int shadow_num_strips = 1;
    std::atomic<int> shadow_strip_idx{ 0 };
    int requested_threads = 0;
    Mat4 frame_vm, taa_prev_view;
    Vec2f taa_jitter{}, taa_prev_jitter{};
    RenderEffects frame_fx;
    const RenderEffects* frame_fx_ptr = nullptr;
    int frame_eff_w = 0, frame_eff_h = 0, frame_scale = 1;
    int tile_cols = 0, tile_rows = 0, tile_w = 1, tile_h = 1;
    std::vector<float> hiz_buffer;
    int hiz_w = 0, hiz_h = 0;
    int prev_width = 0, prev_height = 0;
    float prev_near = 0, prev_far = 0, prev_aspect = 0;
    std::vector<Light> prev_lights;
    struct MotionHistory {
        std::vector<Vec4> positions;
        uint64_t hash = 0;
    };
    std::vector<MotionHistory> prev_meshes;
    std::vector<const Vec4*> moving_positions;
    uint64_t previous_layout = 0;
    bool track_motion = false;
    bool taa_relit = false;
    int taa_static_frames = 0;
    std::vector<Vec2f> motion_vis_buf;
    std::chrono::steady_clock::time_point motion_vis_time{};
    Vec4 prev_cam_pos{ 1e9f, 1e9f, 1e9f, 1 };
    float prev_cam_ax = 1e9f, prev_cam_ay = 1e9f;
    bool scroll_compensation_enabled = false;
    bool adaptive_ansi_enabled = false;
    int base_ansi_tolerance = 0;
    int base_color_threshold = 0;
    TerminalProtocol base_protocol = TerminalProtocol::Ansi;
    bool pres_cam_valid = false;
    Mat4 pres_view;
    bool adapt_cam_valid = false;
    Mat4 adapt_inv_view;
    float adapt_fx = 0.0f, adapt_fy = 0.0f;
    float smooth_motion_cps = 0.0f;
    std::chrono::steady_clock::time_point adapt_last_time{};
    TileScreen main_ts{ 0, 0, 0, 0, 0, 0 };
    std::vector<std::thread> workers;
    std::mutex mtx;
    std::condition_variable cv;
    alignas(64) std::atomic<uint64_t> phase_epoch{ 0 };
    alignas(64) std::atomic<int> phase_done{ 0 };
    std::atomic<int> phase_kind{ 0 };
    std::atomic<int> sleeping_workers{ 0 };
    std::atomic<bool> running{ false };

    template<typename Fn>
    void dispatch_phase(WorkerPhase ph, Fn&& main_work) {
        phase_kind.store((int)ph, std::memory_order_relaxed);
        phase_done.store(0, std::memory_order_relaxed);
        phase_epoch.fetch_add(1, std::memory_order_seq_cst);
        if (sleeping_workers.load(std::memory_order_seq_cst) > 0) {
            std::lock_guard<std::mutex> lock(mtx);
            cv.notify_all();
        }
        main_work();
        int spin = 0;
        while (phase_done.load(std::memory_order_acquire) < num_threads) {
            if (++spin < 4096)
                cpu_pause();
            else
                std::this_thread::yield();
        }
    }
    int num_threads{ 0 };
    std::thread io_thread;
    std::mutex io_mtx;
    std::condition_variable io_cv;
    std::condition_variable io_done_cv;
    std::string io_pending_buf, io_active_buf;
    bool io_has_pending{ false };
    bool io_writing{ false };
    bool io_running{ false };
    bool async_io_enabled{ true };
    bool skip_busy_frames{ false };
    std::atomic<double> io_last_write_ms{ 0.0 };
    double io_bytes_per_ms = 1024.0;
    std::chrono::steady_clock::time_point refine_after{};
    std::atomic<bool> io_had_recent_write{ false };
    std::vector<Tile> tiles;
    int cached_tile_w = 0, cached_tile_h = 0;
    std::vector<std::pair<size_t, int>> tile_queue;
    alignas(64) std::atomic<int> tile_index{ 0 };
    AA aa_mode{ AA::NOAA };
    FogConfig fog_cfg;
    ShadowMap shadow_map;
    bool ssao_enabled = true;
    float ao_radius = 1.5f, ao_strength = 1.0f;
    int ao_samples = 12;
    std::vector<float> ao_depth, ao_raw, ao_visibility, ao_opacity;
    void build_ssao();
    void ao_depth_tile(int index);
    bool smooth_shading_enabled{ true };
    bool tone_mapping_enabled{ true };
    bool dithering_enabled{ true };
    bool ibl_enabled = true;
    float ibl_intensity = 1.0f;
    float hdr_exposure = 1.0f;
    std::shared_ptr<EnvironmentIBL> ibl_env = nullptr;
    std::string hud_text;
    std::vector<const Layer2D*> overlay_layers;
    DebugView debug_view_mode{ DebugView::Shaded };
    bool profiling_enabled = false;
    FrameProfile last_profile{};
    int m_target_fps = 0;
    std::chrono::steady_clock::time_point m_last_frame;
};

// ============================================================
//  ── IMPLEMENTATION ────────────────────────────────────────
//  Define RENDER_ENGINE_IMPLEMENTATION before including this
//  header in exactly ONE translation unit.
// ============================================================
#ifdef RENDER_ENGINE_IMPLEMENTATION

// ── 5×5 bitmap font (from saveData, 95 chars) ─────────────────
static const uint8_t s_font3x5[95*5] = {
    0x00,0x00,0x00,0x00,0x00,0x40,0x40,0x40,0x00,0x40,0xA0,0xA0,0x00,0x00,0x00,0xA0,0xE0,0xA0,0xE0,0xA0,
    0x40,0xE0,0x40,0xE0,0x40,0x80,0x20,0x40,0x80,0x20,0x40,0x20,0xC0,0xA0,0x40,0x40,0x40,0x00,0x00,0x00,
    0x40,0x80,0x80,0x80,0x40,0x40,0x20,0x20,0x20,0x40,0x00,0x40,0xA0,0x40,0x00,0x00,0x40,0xE0,0x40,0x00,
    0x00,0x00,0x00,0x40,0x40,0x00,0x00,0xE0,0x00,0x00,0x00,0x00,0x00,0x40,0x00,0x00,0x20,0x40,0x80,0x00,
    0xE0,0xA0,0xA0,0xA0,0xE0,0xC0,0x40,0x40,0x40,0xE0,0xE0,0x20,0xE0,0x80,0xE0,0xE0,0x20,0x60,0x20,0xE0,
    0xA0,0xA0,0xE0,0x20,0x20,0xE0,0x80,0xE0,0x20,0xE0,0xE0,0x80,0xE0,0xA0,0xE0,0xE0,0x20,0x20,0x20,0x20,
    0xE0,0xA0,0xE0,0xA0,0xE0,0xE0,0xA0,0xE0,0x20,0xE0,0x00,0x40,0x00,0x40,0x00,0x00,0x40,0x00,0x40,0x40,
    0x20,0x40,0x80,0x40,0x20,0x00,0xE0,0x00,0xE0,0x00,0x80,0x40,0x20,0x40,0x80,0xE0,0x20,0x40,0x00,0x40,
    0xE0,0xA0,0xA0,0x80,0xE0,0x40,0xA0,0xE0,0xA0,0xA0,0xC0,0xA0,0xC0,0xA0,0xE0,0xE0,0x80,0x80,0x80,0xE0,
    0xC0,0xA0,0xA0,0xA0,0xC0,0xE0,0x80,0xE0,0x80,0xE0,0xE0,0x80,0xE0,0x80,0x80,0xE0,0x80,0xA0,0xA0,0xE0,
    0xA0,0xA0,0xE0,0xA0,0xA0,0xE0,0x40,0x40,0x40,0xE0,0xE0,0x40,0x40,0x40,0xC0,0x80,0xE0,0x80,0xC0,0xA0,
    0x80,0x80,0x80,0x80,0xE0,0xA0,0xE0,0xE0,0xA0,0xA0,0xE0,0xA0,0xA0,0xA0,0xA0,0x40,0xA0,0xA0,0xA0,0x40,
    0xE0,0xA0,0xE0,0x80,0x80,0xE0,0xA0,0xE0,0x20,0x20,0x80,0xE0,0x80,0x80,0x80,0xE0,0x80,0x40,0x20,0xE0,
    0xE0,0x40,0x40,0x40,0x40,0xA0,0xA0,0xA0,0xA0,0xE0,0xA0,0xA0,0xA0,0xA0,0x40,0xA0,0xA0,0xE0,0xE0,0xA0,
    0xA0,0xA0,0x40,0xA0,0xA0,0xA0,0xA0,0xA0,0x40,0x40,0xE0,0x20,0x40,0x80,0xE0,0xC0,0x80,0x80,0x80,0xC0,
    0x00,0x80,0x40,0x20,0x00,0x60,0x20,0x20,0x20,0x60,0x40,0xA0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xE0,
    0x40,0x20,0x00,0x00,0x00,0xE0,0xA0,0xE0,0xA0,0xA0,0x80,0x80,0xE0,0xA0,0xE0,0xE0,0xA0,0x80,0x80,0xE0,
    0x20,0x20,0xE0,0xA0,0xE0,0xE0,0xA0,0xE0,0x80,0xE0,0xE0,0x80,0xC0,0x80,0x80,0xE0,0xA0,0xE0,0x20,0x60,
    0x80,0x80,0xE0,0xA0,0xA0,0x40,0x00,0x40,0x40,0x40,0x40,0x00,0x40,0x40,0xC0,0x80,0xA0,0xC0,0xA0,0xA0,
    0x40,0x40,0x40,0x40,0x60,0x00,0xA0,0xE0,0xA0,0xA0,0x00,0xE0,0xA0,0xA0,0xA0,0x00,0x40,0xA0,0xA0,0x40,
    0x00,0xE0,0xA0,0xE0,0x80,0x00,0xE0,0xA0,0xE0,0x20,0x00,0x80,0xC0,0x80,0x80,0x60,0x80,0x40,0x20,0xC0,
    0x40,0xE0,0x40,0x40,0x60,0x00,0xA0,0xA0,0xA0,0xE0,0x00,0xA0,0xA0,0xA0,0x40,0x00,0xA0,0xA0,0xE0,0xA0,
    0x00,0xA0,0x40,0xA0,0x00,0xA0,0xA0,0xE0,0x20,0xE0,0x00,0xE0,0x40,0x80,0xE0,0x20,0x40,0xC0,0x40,0x20,
    0x40,0x40,0x40,0x40,0x40,0x80,0x40,0x60,0x40,0x80,0x00,0x20,0xE0,0x80,0x00,
};

// ── auto_color & safe face-color helpers ───────────────────────
static std::vector<Vec3>
auto_color(const std::vector<Vec3>& colors, int size) {
    if (size <= 0)
        return {};
    if (colors.empty())
        return std::vector<Vec3>((size_t)size, Vec3(200, 200, 200));
    if (colors.size() == (size_t)size)
        return colors;
    if (colors.size() == 1)
        return std::vector<Vec3>((size_t)size, colors.front());
    const size_t stride = size % 6 == 0 && colors.size() == (size_t)size / 6 ? 6 : 3;
    std::vector<Vec3> c((size_t)size);
    for (size_t i = 0; i < c.size(); ++i)
        c[i] = colors[(i / stride) % colors.size()];
    return c;
}

// ── Mesh implementation ────────────────────────────────────────
Mesh
Mesh::Cube(const Vec4& center, float r, const std::vector<Vec3>& colors, const Material& material) {
    Mesh m;
    m.center = center;
    m.vertices = {
        { center.x - r, center.y - r, center.z - r, 1 }, { center.x + r, center.y - r, center.z - r, 1 },
        { center.x + r, center.y + r, center.z - r, 1 }, { center.x - r, center.y + r, center.z - r, 1 },
        { center.x - r, center.y - r, center.z + r, 1 }, { center.x + r, center.y - r, center.z + r, 1 },
        { center.x + r, center.y + r, center.z + r, 1 }, { center.x - r, center.y + r, center.z + r, 1 },
    };
    m.indices = { 0, 1, 2, 2, 3, 0, 1, 5, 6, 6, 2, 1, 5, 4, 7, 7, 6, 5,
                  4, 0, 3, 3, 7, 4, 3, 2, 6, 6, 7, 3, 1, 0, 4, 4, 5, 1 };
    m.uvs.reserve(36);
    for (int f = 0; f < 6; ++f) {
        m.uvs.push_back({ 0.0f, 1.0f });
        m.uvs.push_back({ 1.0f, 1.0f });
        m.uvs.push_back({ 1.0f, 0.0f });
        m.uvs.push_back({ 1.0f, 0.0f });
        m.uvs.push_back({ 0.0f, 0.0f });
        m.uvs.push_back({ 0.0f, 1.0f });
    }
    m.colors = auto_color(colors, (int)m.indices.size());
    m.material = material;
    m.bounding_radius = 1.7320508f * fabsf(r);
    return m;
}
void
Mesh::compute_smooth_normals() {
    normals.assign(vertices.size(), Vec4(0, 0, 0, 0));
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        int ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia < 0 || ib < 0 || ic < 0 ||
            (size_t)ia >= vertices.size() || (size_t)ib >= vertices.size() || (size_t)ic >= vertices.size())
            continue;
        Vec4 fn = (vertices[ic] - vertices[ia]).cross3(vertices[ib] - vertices[ia]);
        normals[ia] = normals[ia] + fn;
        normals[ib] = normals[ib] + fn;
        normals[ic] = normals[ic] + fn;
    }
    for (auto& n : normals) {
        n.w = 0.0f;
        n.normalize();
    }
}

static Vec4
mesh_fallback_tangent(const Vec4& n) {
    Vec4 t = fabsf(n.y) < 0.99f ? Vec4(n.z, 0, -n.x, 0) : Vec4(n.y, -n.x, 0, 0);
    const float len = sqrtf(t.dot3(t));
    if (!(len > 0.0f) || !std::isfinite(len)) return Vec4(1, 0, 0, 1);
    return Vec4(t.x / len, t.y / len, t.z / len, 1);
}

void
Mesh::compute_tangents() {
    const size_t vn = vertices.size();
    if (vn == 0) {
        tangents.clear();
        return;
    }
    if (normals.size() != vn)
        compute_smooth_normals();
    const bool uv_per_idx = (uvs.size() == indices.size() && !indices.empty());
    const bool uv_per_vert = !uv_per_idx && (uvs.size() == vn);
    tangents.assign(vn, Vec4(1, 0, 0, 1));
    if (!uv_per_idx && !uv_per_vert) {
        for (size_t i = 0; i < vn; ++i)
            tangents[i] = mesh_fallback_tangent(normals[i]);
        return;
    }
    std::vector<Vec4> tan1(vn, Vec4(0, 0, 0, 0));
    std::vector<Vec4> tan2(vn, Vec4(0, 0, 0, 0));
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const int ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia < 0 || ib < 0 || ic < 0 || (size_t)ia >= vn || (size_t)ib >= vn || (size_t)ic >= vn)
            continue;
        const Vec4& p0 = vertices[(size_t)ia];
        const Vec4& p1 = vertices[(size_t)ib];
        const Vec4& p2 = vertices[(size_t)ic];
        const Vec2f w0 = uv_per_idx ? uvs[i] : uvs[(size_t)ia];
        const Vec2f w1 = uv_per_idx ? uvs[i + 1] : uvs[(size_t)ib];
        const Vec2f w2 = uv_per_idx ? uvs[i + 2] : uvs[(size_t)ic];
        const float x1 = p1.x - p0.x, y1 = p1.y - p0.y, z1 = p1.z - p0.z;
        const float x2 = p2.x - p0.x, y2 = p2.y - p0.y, z2 = p2.z - p0.z;
        const float s1 = w1.u - w0.u, t1 = w1.v - w0.v;
        const float s2 = w2.u - w0.u, t2 = w2.v - w0.v;
        const float det = s1 * t2 - s2 * t1;
        if (fabsf(det) < 1e-8f) continue;
        const float r = 1.0f / det;
        const Vec4 sdir((t2 * x1 - t1 * x2) * r, (t2 * y1 - t1 * y2) * r, (t2 * z1 - t1 * z2) * r, 0.0f);
        const Vec4 tdir((s1 * x2 - s2 * x1) * r, (s1 * y2 - s2 * y1) * r, (s1 * z2 - s2 * z1) * r, 0.0f);
        tan1[(size_t)ia] = tan1[(size_t)ia] + sdir;
        tan1[(size_t)ib] = tan1[(size_t)ib] + sdir;
        tan1[(size_t)ic] = tan1[(size_t)ic] + sdir;
        tan2[(size_t)ia] = tan2[(size_t)ia] + tdir;
        tan2[(size_t)ib] = tan2[(size_t)ib] + tdir;
        tan2[(size_t)ic] = tan2[(size_t)ic] + tdir;
    }
    for (size_t i = 0; i < vn; ++i) {
        const Vec4& n = normals[i];
        const Vec4& t = tan1[i];
        // Gram-Schmidt orthogonalize
        const float ndt = n.x * t.x + n.y * t.y + n.z * t.z;
        float tx = t.x - n.x * ndt;
        float ty = t.y - n.y * ndt;
        float tz = t.z - n.z * ndt;
        const float l2 = tx * tx + ty * ty + tz * tz;
        if (l2 > 1e-10f && std::isfinite(l2)) {
            const float il = 1.0f / sqrtf(l2);
            tx *= il; ty *= il; tz *= il;
        } else {
            tangents[i] = mesh_fallback_tangent(n);
            continue;
        }
        // Compute bitangent handedness
        const float cx = n.y * tz - n.z * ty;
        const float cy = n.z * tx - n.x * tz;
        const float cz = n.x * ty - n.y * tx;
        const float handed = (cx * tan2[i].x + cy * tan2[i].y + cz * tan2[i].z < 0.0f) ? -1.0f : 1.0f;
        tangents[i] = Vec4(tx, ty, tz, handed);
    }
}

Mesh
Mesh::Plane(const Vec4& center, float r, const std::vector<Vec3>& colors, const Material& m) {
    Mesh mesh;
    mesh.center = center;
    mesh.vertices = { { center.x - r, center.y, center.z - r, 1 },
                      { center.x + r, center.y, center.z - r, 1 },
                      { center.x + r, center.y, center.z + r, 1 },
                      { center.x - r, center.y, center.z + r, 1 } };
    mesh.indices = { 0, 1, 2, 2, 3, 0 };
    mesh.uvs = { { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f } };
    mesh.colors = auto_color(colors, (int)mesh.indices.size());
    mesh.material = m;
    mesh.bounding_radius = 1.4142136f * fabsf(r);
    return mesh;
}

Mesh
Mesh::Sphere(const Vec4& center,
             float r,
             int stacks,
             int slices,
             const std::vector<Vec3>& colors,
             const Material& m) {
    stacks = std::max(4, stacks);
    slices = std::max(6, slices);
    Mesh mesh;
    mesh.center = center;
    mesh.material = m;
    mesh.bounding_radius = fabsf(r);
    // The renderer addresses both vertices and index offsets using signed int.
    if (stacks - 1 > INT32_MAX / 6 / slices)
        return mesh;
    const size_t count = ((size_t)stacks + 1) * ((size_t)slices + 1);
    mesh.vertices.reserve(count);
    mesh.normals.reserve(count);
    mesh.uvs.reserve(count);
    for (int i = 0; i <= stacks; ++i) {
        float phi = pi * (float)i / (float)stacks;
        float sp = sinf(phi), cp = cosf(phi);
        float vf = (float)i / (float)stacks;
        for (int j = 0; j <= slices; ++j) {
            float theta = 2.0f * pi * (float)j / (float)slices;
            float nx = sp * cosf(theta);
            float ny = cp;
            float nz = sp * sinf(theta);
            mesh.vertices.push_back({ center.x + nx * r, center.y + ny * r, center.z + nz * r, 1.0f });
            mesh.normals.push_back({ nx, ny, nz, 0.0f });
            mesh.uvs.push_back({ (float)j / (float)slices, vf });
        }
    }
    mesh.indices.reserve((size_t)(stacks - 1) * (size_t)slices * 6);
    const int ring = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            int a = i * ring + j;
            int b = a + 1;
            int c = (i + 1) * ring + j;
            int d = c + 1;
            if (i != 0) {
                mesh.indices.push_back(a);
                mesh.indices.push_back(c);
                mesh.indices.push_back(b);
            }
            if (i != stacks - 1) {
                mesh.indices.push_back(b);
                mesh.indices.push_back(c);
                mesh.indices.push_back(d);
            }
        }
    }
    mesh.colors = auto_color(colors, (int)mesh.indices.size());
    return mesh;
}

// ── Image Decoders (PNG, BMP, TGA, PPM) ──────────────────────────
namespace detail {

inline uint16_t read_u16_le(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
inline uint32_t read_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline int32_t read_i32_le(const uint8_t* p) {
    return (int32_t)read_u32_le(p);
}
inline uint32_t read_u32_be(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_count = 0;

    bool ensure(int n) {
        while (bit_count < n) {
            if (byte_pos >= size) return false;
            bit_buf |= (uint32_t)data[byte_pos++] << bit_count;
            bit_count += 8;
        }
        return true;
    }
    bool read_bits(int n, uint32_t& out) {
        if (!ensure(n)) return false;
        out = bit_buf & ((1u << n) - 1u);
        bit_buf >>= n;
        bit_count -= n;
        return true;
    }
    void align_byte() {
        int drop = bit_count & 7;
        bit_buf >>= drop;
        bit_count -= drop;
    }
    bool read_bytes(uint8_t* dst, size_t n) {
        align_byte();
        while (n > 0 && bit_count >= 8) {
            *dst++ = (uint8_t)(bit_buf & 0xFF);
            bit_buf >>= 8;
            bit_count -= 8;
            --n;
        }
        if (byte_pos + n > size) return false;
        if (n > 0) {
            std::memcpy(dst, data + byte_pos, n);
            byte_pos += n;
        }
        return true;
    }
};

struct HuffTree {
    static constexpr int MAX_BITS = 15;
    int counts[MAX_BITS + 1]{};
    int offsets[MAX_BITS + 1]{};
    std::vector<int> symbols;

    bool build(const int* lengths, int num_syms) {
        std::memset(counts, 0, sizeof(counts));
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] < 0 || lengths[i] > MAX_BITS) return false;
            if (lengths[i] > 0) counts[lengths[i]]++;
        }
        int total = 0;
        for (int b = 1; b <= MAX_BITS; ++b) {
            offsets[b] = total;
            total += counts[b];
        }
        symbols.assign((size_t)total, 0);
        int cur[MAX_BITS + 1]{};
        std::memcpy(cur, offsets, sizeof(offsets));
        for (int i = 0; i < num_syms; ++i) {
            int len = lengths[i];
            if (len > 0) symbols[(size_t)cur[len]++] = i;
        }
        return true;
    }

    bool decode(BitReader& br, int& sym) const {
        int code = 0;
        int first = 0;
        for (int len = 1; len <= MAX_BITS; ++len) {
            uint32_t bit = 0;
            if (!br.read_bits(1, bit)) return false;
            code |= (int)bit;
            int count = counts[len];
            if (code - count < first) {
                int idx = offsets[len] + (code - first);
                if (idx < 0 || (size_t)idx >= symbols.size()) return false;
                sym = symbols[(size_t)idx];
                return true;
            }
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

inline bool inflate_zlib(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out, size_t max_out) {
    if (!src || src_len < 6) return false;
    uint8_t cmf = src[0], flg = src[1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7) return false;
    if (((uint32_t)cmf * 256u + (uint32_t)flg) % 31u != 0) return false;
    if (flg & 0x20) return false; // FDICT not supported

    BitReader br{ src + 2, src_len - 2, 0, 0, 0 };
    static constexpr int len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int len_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int dist_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    out.clear();
    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (!br.read_bits(1, bfinal) || !br.read_bits(2, btype)) return false;
        if (btype == 0) {
            uint8_t hdr[4]{};
            if (!br.read_bytes(hdr, 4)) return false;
            uint16_t len = read_u16_le(hdr);
            uint16_t nlen = read_u16_le(hdr + 2);
            if ((uint16_t)(len ^ 0xFFFFu) != nlen) return false;
            if (out.size() + len > max_out) return false;
            size_t old_sz = out.size();
            out.resize(old_sz + len);
            if (!br.read_bytes(out.data() + old_sz, len)) return false;
        } else if (btype == 1 || btype == 2) {
            HuffTree lit_tree, dist_tree;
            if (btype == 1) {
                int ll[288]{}, dl[32]{};
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                if (!lit_tree.build(ll, 288) || !dist_tree.build(dl, 32)) return false;
            } else {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.read_bits(5, hlit) || !br.read_bits(5, hdist) || !br.read_bits(4, hclen)) return false;
                int nlit = (int)hlit + 257;
                int ndist = (int)hdist + 1;
                int ncl = (int)hclen + 4;
                if (nlit > 286 || ndist > 30) return false;
                int cl_lens[19]{};
                for (int i = 0; i < ncl; ++i) {
                    uint32_t v = 0;
                    if (!br.read_bits(3, v)) return false;
                    cl_lens[cl_order[i]] = (int)v;
                }
                HuffTree cl_tree;
                if (!cl_tree.build(cl_lens, 19)) return false;
                int all_lens[286 + 30]{};
                int total = nlit + ndist;
                int idx = 0;
                while (idx < total) {
                    int sym = 0;
                    if (!cl_tree.decode(br, sym)) return false;
                    if (sym < 16) {
                        all_lens[idx++] = sym;
                    } else {
                        int rep = 0, val = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.read_bits(2, extra)) return false;
                            val = all_lens[idx - 1];
                            rep = 3 + (int)extra;
                        } else if (sym == 17) {
                            if (!br.read_bits(3, extra)) return false;
                            rep = 3 + (int)extra;
                        } else if (sym == 18) {
                            if (!br.read_bits(7, extra)) return false;
                            rep = 11 + (int)extra;
                        } else {
                            return false;
                        }
                        if (idx + rep > total) return false;
                        for (int k = 0; k < rep; ++k) all_lens[idx++] = val;
                    }
                }
                if (!lit_tree.build(all_lens, nlit) || !dist_tree.build(all_lens + nlit, ndist)) return false;
            }

            while (true) {
                int sym = 0;
                if (!lit_tree.decode(br, sym)) return false;
                if (sym < 256) {
                    if (out.size() >= max_out) return false;
                    out.push_back((uint8_t)sym);
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    uint32_t lex = 0;
                    if (len_extra[lidx] > 0 && !br.read_bits(len_extra[lidx], lex)) return false;
                    int match_len = len_base[lidx] + (int)lex;
                    int dsym = 0;
                    if (!dist_tree.decode(br, dsym) || dsym < 0 || dsym >= 30) return false;
                    uint32_t dex = 0;
                    if (dist_extra[dsym] > 0 && !br.read_bits(dist_extra[dsym], dex)) return false;
                    size_t dist = (size_t)(dist_base[dsym] + (int)dex);
                    if (dist == 0 || dist > out.size() || out.size() + (size_t)match_len > max_out) return false;
                    for (int k = 0; k < match_len; ++k)
                        out.push_back(out[out.size() - dist]);
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);
    return true;
}

inline uint8_t paeth_predictor(int a, int b, int c) {
    int p = a + b - c;
    int pa = std::abs(p - a);
    int pb = std::abs(p - b);
    int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    if (pb <= pc) return (uint8_t)b;
    return (uint8_t)c;
}

inline bool png_unfilter(const uint8_t* src, size_t src_stride, size_t row_bytes, int h, int bpp, std::vector<uint8_t>& out) {
    if (src_stride != row_bytes + 1) return false;
    out.assign((size_t)h * row_bytes, 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t* in_row = src + (size_t)y * src_stride;
        uint8_t* cur = out.data() + (size_t)y * row_bytes;
        const uint8_t* prev = (y > 0) ? (out.data() + (size_t)(y - 1) * row_bytes) : nullptr;
        uint8_t ftype = in_row[0];
        const uint8_t* raw = in_row + 1;
        for (size_t i = 0; i < row_bytes; ++i) {
            uint8_t a = (i >= (size_t)bpp) ? cur[i - (size_t)bpp] : 0;
            uint8_t b = prev ? prev[i] : 0;
            uint8_t c = (prev && i >= (size_t)bpp) ? prev[i - (size_t)bpp] : 0;
            uint8_t val = raw[i];
            switch (ftype) {
                case 0: cur[i] = val; break;
                case 1: cur[i] = (uint8_t)(val + a); break;
                case 2: cur[i] = (uint8_t)(val + b); break;
                case 3: cur[i] = (uint8_t)(val + ((int)a + (int)b) / 2); break;
                case 4: cur[i] = (uint8_t)(val + paeth_predictor(a, b, c)); break;
                default: return false;
            }
        }
    }
    return true;
}

inline std::shared_ptr<Texture> decode_png(const uint8_t* data, size_t size) {
    static constexpr uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (size < 8 || std::memcmp(data, sig, 8) != 0) return nullptr;

    int width = 0, height = 0, bit_depth = 0, color_type = 0, interlace = 0;
    bool has_ihdr = false;
    std::vector<uint8_t> plte, trns, idat;
    size_t pos = 8;
    while (pos + 12 <= size) {
        uint32_t clen = read_u32_be(data + pos);
        const char* ctype = (const char*)(data + pos + 4);
        pos += 8;
        if ((uint64_t)pos + clen + 4 > size) return nullptr;
        const uint8_t* cdata = data + pos;
        if (std::memcmp(ctype, "IHDR", 4) == 0) {
            if (clen != 13) return nullptr;
            width = (int)read_u32_be(cdata);
            height = (int)read_u32_be(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            if (cdata[10] != 0 || cdata[11] != 0) return nullptr;
            interlace = cdata[12];
            if (width <= 0 || height <= 0 || width > 32768 || height > 32768) return nullptr;
            if ((bit_depth != 1 && bit_depth != 2 && bit_depth != 4 && bit_depth != 8 && bit_depth != 16) ||
                (interlace != 0 && interlace != 1)) return nullptr;
            if (color_type != 0 && color_type != 2 && color_type != 3 && color_type != 4 && color_type != 6) return nullptr;
            if (bit_depth < 8 && color_type != 0 && color_type != 3) return nullptr;
            if (color_type == 3 && bit_depth == 16) return nullptr;
            has_ihdr = true;
        } else if (std::memcmp(ctype, "PLTE", 4) == 0) {
            plte.assign(cdata, cdata + clen);
        } else if (std::memcmp(ctype, "tRNS", 4) == 0) {
            trns.assign(cdata, cdata + clen);
        } else if (std::memcmp(ctype, "IDAT", 4) == 0) {
            idat.insert(idat.end(), cdata, cdata + clen);
        } else if (std::memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += (size_t)clen + 4;
    }
    if (!has_ihdr || idat.empty()) return nullptr;
    if (color_type == 3 && plte.size() < 3) return nullptr;

    int channels = 1;
    if (color_type == 2) channels = 3;
    else if (color_type == 4) channels = 2;
    else if (color_type == 6) channels = 4;
    const int bpp = std::max(1, (channels * bit_depth + 7) / 8);

    const size_t full_row_bytes = ((size_t)width * (size_t)channels * (size_t)bit_depth + 7u) / 8u;
    const size_t max_raw = (size_t)height * (full_row_bytes + 16u) + 64u;
    std::vector<uint8_t> raw;
    if (!inflate_zlib(idat.data(), idat.size(), raw, max_raw)) return nullptr;

    auto tex = std::make_shared<Texture>();
    tex->width = width;
    tex->height = height;
    tex->pixels.resize((size_t)width * (size_t)height, 0);
    std::vector<uint8_t> alpha_buf((size_t)width * (size_t)height, 255);
    bool any_alpha = false;

    auto emit_sample = [&](int x, int y, const uint8_t* row_ptr, int px_idx) {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (bit_depth < 8) {
            const int bit_pos = px_idx * bit_depth;
            const int shift = 8 - bit_depth - (bit_pos & 7);
            const uint8_t mask = (uint8_t)((1u << bit_depth) - 1u);
            const uint8_t val = (row_ptr[bit_pos >> 3] >> shift) & mask;
            if (color_type == 0) {
                r = g = b = (uint8_t)((int)val * 255 / (int)mask);
                if (trns.size() >= 2 && val == trns[1]) a = 0;
            } else {
                size_t pidx = (size_t)val * 3;
                if (pidx + 2 < plte.size()) { r = plte[pidx]; g = plte[pidx + 1]; b = plte[pidx + 2]; }
                if (val < trns.size()) a = trns[val];
            }
        } else {
            const int step = bit_depth / 8;
            const uint8_t* px = row_ptr + (size_t)px_idx * (size_t)bpp;
            if (color_type == 0) {
                r = g = b = px[0];
                if (trns.size() >= 2 && step == 1 && px[0] == trns[1]) a = 0;
            } else if (color_type == 2) {
                r = px[0]; g = px[step]; b = px[2 * step];
                if (trns.size() >= 6 && step == 1 && r == trns[1] && g == trns[3] && b == trns[5]) a = 0;
            } else if (color_type == 3) {
                size_t pidx = (size_t)px[0] * 3;
                if (pidx + 2 < plte.size()) { r = plte[pidx]; g = plte[pidx + 1]; b = plte[pidx + 2]; }
                if (px[0] < trns.size()) a = trns[px[0]];
            } else if (color_type == 4) {
                r = g = b = px[0];
                a = px[step];
            } else if (color_type == 6) {
                r = px[0]; g = px[step]; b = px[2 * step]; a = px[3 * step];
            }
        }
        size_t idx = (size_t)y * (size_t)width + (size_t)x;
        tex->pixels[idx] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        alpha_buf[idx] = a;
        if (a < 255) any_alpha = true;
    };

    if (interlace == 0) {
        const size_t stride = full_row_bytes + 1u;
        if (raw.size() < stride * (size_t)height) return nullptr;
        std::vector<uint8_t> unfilt;
        if (!png_unfilter(raw.data(), stride, full_row_bytes, height, bpp, unfilt)) return nullptr;
        for (int y = 0; y < height; ++y) {
            const uint8_t* rptr = unfilt.data() + (size_t)y * full_row_bytes;
            for (int x = 0; x < width; ++x)
                emit_sample(x, y, rptr, x);
        }
    } else {
        static constexpr int x0[7] = { 0, 4, 0, 2, 0, 1, 0 };
        static constexpr int y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
        static constexpr int xs[7] = { 8, 8, 4, 4, 2, 2, 1 };
        static constexpr int ys[7] = { 8, 8, 8, 4, 4, 2, 2 };
        size_t offset = 0;
        for (int p = 0; p < 7; ++p) {
            int pw = (width - x0[p] + xs[p] - 1) / xs[p];
            int ph = (height - y0[p] + ys[p] - 1) / ys[p];
            if (pw <= 0 || ph <= 0) continue;
            size_t prow_bytes = ((size_t)pw * (size_t)channels * (size_t)bit_depth + 7u) / 8u;
            size_t stride = prow_bytes + 1u;
            size_t pass_bytes = stride * (size_t)ph;
            if (offset + pass_bytes > raw.size()) return nullptr;
            std::vector<uint8_t> unfilt;
            if (!png_unfilter(raw.data() + offset, stride, prow_bytes, ph, bpp, unfilt)) return nullptr;
            offset += pass_bytes;
            for (int py = 0; py < ph; ++py) {
                const uint8_t* rptr = unfilt.data() + (size_t)py * prow_bytes;
                for (int px = 0; px < pw; ++px)
                    emit_sample(x0[p] + px * xs[p], y0[p] + py * ys[p], rptr, px);
            }
        }
    }

    if (any_alpha) {
        tex->alpha = std::move(alpha_buf);
        tex->has_alpha = true;
    }
    return tex;
}

inline std::shared_ptr<Texture> decode_bmp(const uint8_t* data, size_t size) {
    if (size < 54 || data[0] != 'B' || data[1] != 'M') return nullptr;
    uint32_t data_off = read_u32_le(data + 10);
    uint32_t dib_size = read_u32_le(data + 14);
    if (dib_size < 40 || data_off > size) return nullptr;
    int32_t w = read_i32_le(data + 18);
    int32_t h_raw = read_i32_le(data + 22);
    uint16_t planes = read_u16_le(data + 26);
    uint16_t bpp = read_u16_le(data + 28);
    uint32_t comp = read_u32_le(data + 30);
    bool top_down = h_raw < 0;
    int32_t h = top_down ? -h_raw : h_raw;
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768 || planes != 1) return nullptr;
    if ((bpp != 24 && bpp != 32) || (comp != 0 && !(bpp == 32 && comp == 3))) return nullptr;

    size_t row_bytes = (((size_t)w * (size_t)(bpp / 8) + 3u) / 4u) * 4u;
    if ((uint64_t)data_off + (uint64_t)row_bytes * (uint64_t)h > size) return nullptr;

    auto tex = std::make_shared<Texture>();
    tex->width = w;
    tex->height = h;
    tex->pixels.resize((size_t)w * (size_t)h);
    std::vector<uint8_t> alpha_buf((size_t)w * (size_t)h, 255);
    bool any_alpha = false;
    const int ch = bpp / 8;

    for (int y = 0; y < h; ++y) {
        int dst_y = top_down ? y : (h - 1 - y);
        const uint8_t* row = data + data_off + (size_t)y * row_bytes;
        for (int x = 0; x < w; ++x) {
            uint8_t b = row[(size_t)x * ch + 0];
            uint8_t g = row[(size_t)x * ch + 1];
            uint8_t r = row[(size_t)x * ch + 2];
            uint8_t a = (ch == 4) ? row[(size_t)x * ch + 3] : 255;
            size_t idx = (size_t)dst_y * (size_t)w + (size_t)x;
            tex->pixels[idx] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            alpha_buf[idx] = a;
            if (a < 255) any_alpha = true;
        }
    }
    if (any_alpha) {
        tex->alpha = std::move(alpha_buf);
        tex->has_alpha = true;
    }
    return tex;
}

inline std::shared_ptr<Texture> decode_tga(const uint8_t* data, size_t size) {
    if (size < 18) return nullptr;
    uint8_t id_len = data[0];
    uint8_t cmap_type = data[1];
    uint8_t img_type = data[2];
    uint16_t cmap_len = read_u16_le(data + 5);
    uint8_t cmap_bpp = data[7];
    int w = (int)read_u16_le(data + 12);
    int h = (int)read_u16_le(data + 14);
    int bpp = data[16];
    uint8_t desc = data[17];
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return nullptr;
    if (img_type != 2 && img_type != 3 && img_type != 10 && img_type != 11) return nullptr;
    if (bpp != 8 && bpp != 24 && bpp != 32) return nullptr;

    size_t pos = 18 + (size_t)id_len;
    if (cmap_type == 1) pos += (size_t)cmap_len * (size_t)((cmap_bpp + 7) / 8);
    if (pos >= size) return nullptr;

    const size_t count = (size_t)w * (size_t)h;
    const int ch = bpp / 8;
    const bool rle = (img_type == 10 || img_type == 11);
    const bool top_down = (desc & 0x20) != 0;

    auto tex = std::make_shared<Texture>();
    tex->width = w;
    tex->height = h;
    tex->pixels.resize(count);
    std::vector<uint8_t> alpha_buf(count, 255);
    bool any_alpha = false;

    auto write_px = [&](size_t idx, const uint8_t* px) {
        int x = (int)(idx % (size_t)w);
        int y = (int)(idx / (size_t)w);
        int dst_y = top_down ? y : (h - 1 - y);
        size_t di = (size_t)dst_y * (size_t)w + (size_t)x;
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (ch == 1) { r = g = b = px[0]; }
        else { b = px[0]; g = px[1]; r = px[2]; if (ch == 4) a = px[3]; }
        tex->pixels[di] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        alpha_buf[di] = a;
        if (a < 255) any_alpha = true;
    };

    if (!rle) {
        if (pos + count * (size_t)ch > size) return nullptr;
        for (size_t i = 0; i < count; ++i)
            write_px(i, data + pos + i * (size_t)ch);
    } else {
        size_t idx = 0;
        while (idx < count) {
            if (pos >= size) return nullptr;
            uint8_t hdr = data[pos++];
            size_t run = (size_t)(hdr & 0x7F) + 1;
            if (idx + run > count) return nullptr;
            if (hdr & 0x80) {
                if (pos + (size_t)ch > size) return nullptr;
                for (size_t k = 0; k < run; ++k) write_px(idx++, data + pos);
                pos += (size_t)ch;
            } else {
                if (pos + run * (size_t)ch > size) return nullptr;
                for (size_t k = 0; k < run; ++k) {
                    write_px(idx++, data + pos);
                    pos += (size_t)ch;
                }
            }
        }
    }
    if (any_alpha) {
        tex->alpha = std::move(alpha_buf);
        tex->has_alpha = true;
    }
    return tex;
}

} // namespace detail

std::shared_ptr<Texture>
Texture::LoadFromMemory(const uint8_t* data, size_t size) {
    if (!data || size < 4) return nullptr;
    if (size >= 8 && data[0] == 137 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
        return detail::decode_png(data, size);
    if (data[0] == 'B' && data[1] == 'M')
        return detail::decode_bmp(data, size);
    if (data[0] == 'P' && (data[1] == '2' || data[1] == '3' || data[1] == '5' || data[1] == '6')) {
        // Netpbm from memory: write or parse via temp? Parse directly in-memory for P5/P6/P2/P3.
        const char* p = (const char*)data;
        const char* end = p + size;
        auto is_sp = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
        auto read_num = [&](int limit, int& val) -> bool {
            while (p < end && (is_sp(*p) || *p == '#')) {
                if (*p == '#') while (p < end && *p != '\n' && *p != '\r') ++p;
                else ++p;
            }
            if (p >= end || *p < '0' || *p > '9') return false;
            val = 0;
            while (p < end && *p >= '0' && *p <= '9') {
                val = val * 10 + (*p++ - '0');
                if (val > limit) return false;
            }
            return true;
        };
        char kind = p[1];
        p += 2;
        if (p >= end || !is_sp(*p)) return nullptr;
        int w = 0, h = 0, maxval = 0;
        if (!read_num(32768, w) || !w || !read_num(32768, h) || !h || !read_num(65535, maxval) || !maxval)
            return nullptr;
        int channels = (kind == '2' || kind == '5') ? 1 : 3;
        bool binary = (kind == '5' || kind == '6');
        if (binary) {
            if (p >= end || !is_sp(*p)) return nullptr;
            if (*p == '\r' && p + 1 < end && p[1] == '\n') p += 2;
            else ++p;
        }
        auto tex = std::make_shared<Texture>();
        tex->width = w;
        tex->height = h;
        tex->pixels.reserve((size_t)w * (size_t)h);
        int bytes = maxval > 255 ? 2 : 1;
        for (int i = 0; i < w * h; ++i) {
            int rgb[3]{};
            for (int c = 0; c < channels; ++c) {
                int s = 0;
                if (binary) {
                    if (p + bytes > end) return nullptr;
                    s = (uint8_t)*p++;
                    if (bytes == 2) s = (s << 8) | (uint8_t)*p++;
                    if (s > maxval) return nullptr;
                } else if (!read_num(maxval, s)) return nullptr;
                rgb[c] = s * 255 / maxval;
            }
            if (channels == 1) rgb[1] = rgb[2] = rgb[0];
            tex->pixels.push_back(pack_color(Vec3(rgb[0], rgb[1], rgb[2])));
        }
        return tex;
    }
    return detail::decode_tga(data, size);
}

std::shared_ptr<Texture>
Texture::Load(const char* path) {
    if (!path) return nullptr;
    detail::File fp(fopen(path, "rb"));
    if (!fp) return nullptr;
    if (fseek(fp.get(), 0, SEEK_END) != 0) return nullptr;
    long sz = ftell(fp.get());
    if (sz <= 0 || sz > 256L * 1024L * 1024L) return nullptr;
    rewind(fp.get());
    std::vector<uint8_t> buf((size_t)sz);
    if (fread(buf.data(), 1, buf.size(), fp.get()) != buf.size()) return nullptr;
    return LoadFromMemory(buf.data(), buf.size());
}

// ── OBJ + MTL loader ─────────────────────────────────────────────
//  Parses Wavefront .obj files with optional .mtl material library.
//  - Handles v/vt/vn and fan-triangulated faces, o/g grouping, mtllib / usemtl
//  - MTL: newmtl, Ka, Kd, Ks, Ns
//  - Returns one Mesh per (o/g) × (usemtl) combination.
//  - Vertex indices: 1-based → 0-based, negative = relative.
//
//  Usage:
//    auto meshes = Mesh::LoadOBJ("model.obj");
//    ID id = renderer.add_meshes(meshes);
//
struct MtlEntry {
    std::string name;
    Vec3 diffuse = Vec3(200, 200, 200);
    Material mat = Material{ 0.4f, 0.8f, 0.3f };
    bool has_ka = false, has_kd = false, has_ks = false, has_ns = false;
    bool has_ke = false, has_pm = false, has_pr = false;
    bool nearest_mag = false;
    std::string map_kd, map_bump, map_d, map_ke;
};

static bool
read_line_dynamic(FILE* fp, std::string& out) {
    out.clear();
    char buf[1024];
    bool any = false;
    while (fgets(buf, sizeof(buf), fp)) {
        any = true;
        out.append(buf);
        if (!out.empty() && out.back() == '\n')
            break;
    }
    return any;
}

static std::string
trim_ws_and_comment(const char* p) {
    while (*p == ' ' || *p == '\t') ++p;
    const char* end = p;
    while (*end && *end != '\r' && *end != '\n' && *end != '#') ++end;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
    return std::string(p, (size_t)(end - p));
}

// Parse exactly one numeric component, leaving any optional components to the caller.
static bool
obj_float(const char*& p, float& value) {
    char* end = nullptr;
    value = std::strtof(p, &end);
    if (end == p || (*end && !std::strchr(" \t\r\n#", *end))) return false;
    p = end;
    // Keep this check effective even in builds using -ffast-math.
    return (std::bit_cast<uint32_t>(value) & 0x7f800000u) != 0x7f800000u;
}

static bool
obj_float3(const char* p, float& x, float& y, float& z) {
    return obj_float(p, x) && obj_float(p, y) && obj_float(p, z);
}

static std::string
mtl_map_path(const char* p) {
    std::string s = trim_ws_and_comment(p);
    // If MTL map line includes flags (e.g. -bm 1.0 tex.png), keep the trailing path token.
    if (!s.empty() && s[0] == '-') {
        auto sp = s.find_last_of(" \t");
        if (sp != std::string::npos) s = s.substr(sp + 1);
    }
    for (char& ch : s) if (ch == '\\') ch = '/';
    return s;
}

static bool
kw_ieq(const char* kw, size_t kw_len, const char* target) {
    size_t tlen = std::strlen(target);
    if (kw_len != tlen) return false;
    for (size_t i = 0; i < kw_len; ++i) {
        char a = (kw[i] >= 'A' && kw[i] <= 'Z') ? (char)(kw[i] + 32) : kw[i];
        char b = (target[i] >= 'A' && target[i] <= 'Z') ? (char)(target[i] + 32) : target[i];
        if (a != b) return false;
    }
    return true;
}

// ── Parse a .mtl file ──────────────────────────────────────────
static std::vector<MtlEntry>
load_mtl(const char* path) {
    std::vector<MtlEntry> result;
    detail::File fp(fopen(path, "r"));
    if (!fp) return result;

    std::string line;
    MtlEntry cur;
    std::string cur_name;

    auto flush = [&]() {
        if (!cur_name.empty()) {
            cur.name = cur_name;
            result.push_back(cur);
            cur_name.clear();
        }
    };

    while (read_line_dynamic(fp.get(), line)) {
        const char* p = line.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#') continue;

        const char* kw = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        const size_t kw_len = (size_t)(p - kw);

        if (kw_len == 6 && strncmp(kw, "newmtl", 6) == 0) {
            flush();
            cur_name = trim_ws_and_comment(p);
            cur = MtlEntry();
        } else if (kw_len == 2 && strncmp(kw, "Ka", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                cur.mat.k_ambient = (float)(((double)r + g + b) / 3.0);
                cur.has_ka = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Kd", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                auto channel = [](float x) { return (int)(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f); };
                cur.diffuse = Vec3(channel(r), channel(g), channel(b));
                cur.has_kd = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Ks", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                cur.mat.k_specular = (float)(((double)r + g + b) / 3.0);
                cur.has_ks = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Ns", 2) == 0) {
            float ns;
            if (obj_float(p, ns)) {
                cur.mat.ns = ns;
                cur.has_ns = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Ke", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                cur.mat.emissive_r = std::max(0.0f, r);
                cur.mat.emissive_g = std::max(0.0f, g);
                cur.mat.emissive_b = std::max(0.0f, b);
                cur.mat.emissive_strength = (r > 0.0f || g > 0.0f || b > 0.0f) ? 1.0f : 0.0f;
                cur.has_ke = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Pm", 2) == 0) {
            float pm;
            if (obj_float(p, pm)) {
                cur.mat.metallic = std::clamp(pm, 0.0f, 1.0f);
                cur.mat.pbr = true;
                cur.has_pm = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Pr", 2) == 0) {
            float pr;
            if (obj_float(p, pr)) {
                cur.mat.roughness = std::clamp(pr, 0.045f, 1.0f);
                cur.mat.pbr = true;
                cur.has_pr = true;
            }
        } else if (kw_ieq(kw, kw_len, "map_Kd")) {
            cur.map_kd = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "map_Bump") || kw_ieq(kw, kw_len, "bump")) {
            cur.map_bump = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "map_d")) {
            cur.map_d = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "map_Ke")) {
            cur.map_ke = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "interpolateMode")) {
            std::string mode = trim_ws_and_comment(p);
            if (mode.find("NEAREST") != std::string::npos) cur.nearest_mag = true;
        }
    }
    flush();
    return result;
}

// Valid OBJ indices are nonzero and resolve relative to the current attribute count.
static bool
obj_read_index(const char*& p, size_t count, int& out) {
    const bool negative = *p == '-';
    if (negative || *p == '+') ++p;
    int value = 0;
    while (*p >= '0' && *p <= '9') {
        const int digit = *p++ - '0';
        if (value > (INT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (value == 0 || (size_t)value > count || count > INT32_MAX) return false;
    out = negative ? (int)count - value : value - 1;
    return true;
}

static std::string
obj_dir(const char* path) {
    std::string p(path);
    auto pos = p.find_last_of("/\\");
    if (pos != std::string::npos)
        p.resize(pos + 1);
    else
        p.clear();
    return p;
}

static const MtlEntry*
obj_find_mtl(const std::vector<MtlEntry>& lib, const std::string& name) {
    for (auto& e : lib)
        if (e.name == name) return &e;
    return nullptr;
}

std::vector<Mesh>
Mesh::LoadOBJ(const char* path, const std::vector<Vec3>& colors, const Material& material) {
    std::vector<Mesh> result;
    if (!path) return result;
    detail::File fp(fopen(path, "r"));
    if (!fp) return result;

    // ── Pass 1: load referenced .mtl files ──────────────────────
    std::vector<MtlEntry> mtl_lib;
    std::string base = obj_dir(path);
    std::string line;
    {
        while (read_line_dynamic(fp.get(), line)) {
            const char* p = line.c_str();
            while (*p == ' ' || *p == '\t') ++p;
            if (strncmp(p, "mtllib", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
                std::string mtl_rel = trim_ws_and_comment(p + 6);
                if (!mtl_rel.empty()) {
                    auto loaded = load_mtl((base + mtl_rel).c_str());
                    mtl_lib.insert(mtl_lib.end(), loaded.begin(), loaded.end());
                }
            }
        }
    }
    rewind(fp.get());

    // ── Pass 2: parse geometry ─────────────────────────────────
    std::vector<Vec4> verts;
    verts.reserve(4096);
    std::vector<Vec2f> texcoords;
    texcoords.reserve(4096);
    std::vector<Vec4> vnorms;
    vnorms.reserve(4096);
    struct Corner {
        int v = -1, vt = -1, vn = -1;
        bool operator==(const Corner&) const = default;
    };
    struct CornerHash {
        size_t operator()(const Corner& c) const {
            size_t h = (size_t)c.v;
            h ^= (size_t)c.vt + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h ^ ((size_t)c.vn + 0x9e3779b9u + (h << 6) + (h >> 2));
        }
    };
    // A position can have several hard normals or UV seams. Do not average them.
    std::unordered_map<Corner, int, CornerHash> remap;
    std::vector<Corner> face;
    Mesh mesh;
    bool mesh_has_vn = false, missing_vn = false;
    auto emit = [&](const Corner& c) {
        auto [it, inserted] = remap.try_emplace(c, (int)mesh.vertices.size());
        if (inserted) {
            mesh.vertices.push_back(verts[(size_t)c.v]);
            mesh_has_vn |= c.vn >= 0;
            missing_vn |= c.vn < 0;
        }
        if (c.vt >= 0 || !mesh.uvs.empty()) {
            if (mesh.uvs.empty()) mesh.uvs.resize(mesh.indices.size());
            mesh.uvs.push_back(c.vt >= 0 ? texcoords[(size_t)c.vt] : Vec2f{});
        }
        mesh.indices.push_back(it->second);
    };

    const Vec3 default_color = colors.empty() ? Vec3(200, 200, 200) : colors.front();
    Vec3 cur_color = default_color;
    Material cur_mat = material;
    std::shared_ptr<Texture> cur_tex, cur_normal_map, cur_emissive_map;
    std::unordered_map<std::string, std::shared_ptr<Texture>> tex_cache;
    auto load_cached_tex = [&](const std::string& rel) -> std::shared_ptr<Texture> {
        if (rel.empty()) return nullptr;
        auto it = tex_cache.find(rel);
        if (it != tex_cache.end()) return it->second;
        auto t = Texture::Load((base + rel).c_str());
        if (!t) t = Texture::Load(rel.c_str());
        tex_cache[rel] = t;
        return t;
    };
    std::unordered_map<std::string, std::shared_ptr<Texture>> bump_cache;
    auto load_cached_bump = [&](const std::string& rel) -> std::shared_ptr<Texture> {
        if (rel.empty()) return nullptr;
        auto it = bump_cache.find(rel);
        if (it != bump_cache.end()) return it->second;
        auto raw = load_cached_tex(rel);
        if (!raw || raw->empty()) { bump_cache[rel] = nullptr; return nullptr; }
        bool grayscale = true;
        const size_t step = std::max<size_t>(1, raw->pixels.size() / 256);
        for (size_t i = 0; i < raw->pixels.size(); i += step) {
            Color c = raw->pixels[i];
            if (((c >> 16) & 0xFF) != ((c >> 8) & 0xFF) || ((c >> 8) & 0xFF) != (c & 0xFF)) {
                grayscale = false;
                break;
            }
        }
        if (grayscale) {
            std::vector<float> h(raw->pixels.size());
            for (size_t i = 0; i < raw->pixels.size(); ++i)
                h[i] = (float)(raw->pixels[i] & 0xFF) / 255.0f;
            auto nm = Texture::NormalMapFromHeight(h, raw->width, raw->height, 2.5f);
            if (nm) nm->is_linear_data = true;
            bump_cache[rel] = nm;
            return nm;
        }
        raw->is_linear_data = true;
        bump_cache[rel] = raw;
        return raw;
    };
    auto flush = [&]() {
        if (mesh.indices.empty()) return;
        mesh.colors.assign(mesh.indices.size(), cur_color);
        mesh.material = cur_mat;
        mesh.texture = cur_tex;
        mesh.normal_map = cur_normal_map;
        mesh.emissive_map = cur_emissive_map;
        if (mesh_has_vn) {
            if (missing_vn) mesh.compute_smooth_normals();
            else mesh.normals.resize(mesh.vertices.size());
            for (const auto& [corner, index] : remap)
                if (corner.vn >= 0) mesh.normals[(size_t)index] = vnorms[(size_t)corner.vn];
        }
        if (mesh.normal_map && mesh.tangents.size() != mesh.vertices.size())
            mesh.compute_tangents();
        remap.clear();
        mesh_has_vn = missing_vn = false;

        // centroid
        Vec4 c{ 0, 0, 0, 0 };
        for (auto& v : mesh.vertices) c = c + v;
        if (!mesh.vertices.empty())
            c = c * (1.0f / (float)mesh.vertices.size());
        c.w = 1;
        mesh.center = c;

        float r = 0;
        for (auto& v : mesh.vertices) {
            float dx = v.x - c.x, dy = v.y - c.y, dz = v.z - c.z;
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > r) r = d;
        }
        mesh.bounding_radius = r;

        result.push_back(std::move(mesh));
        mesh = Mesh{};
    };

    while (read_line_dynamic(fp.get(), line)) {
        const char* p = line.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#') continue;

        const char* kw = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        const size_t kw_len = (size_t)(p - kw);

        if (kw_len == 1 && kw[0] == 'v') {
            float x, y, z;
            if (!obj_float3(p, x, y, z)) return {};
            verts.push_back({ x, y, z, 1 });
        } else if (kw_len == 2 && kw[0] == 'v' && kw[1] == 't') {
            float u = 0.0f, v = 0.0f;
            if (!obj_float(p, u)) return {};
            while (*p == ' ' || *p == '\t') ++p;
            if (*p && !std::strchr("\r\n#", *p) && !obj_float(p, v)) return {};
            texcoords.push_back({ u, 1.0f - v });
        } else if (kw_len == 2 && kw[0] == 'v' && kw[1] == 'n') {
            float nx = 0.0f, ny = 0.0f, nz = 0.0f;
            if (!obj_float3(p, nx, ny, nz)) return {};
            const float scale = std::max({ fabsf(nx), fabsf(ny), fabsf(nz) });
            Vec4 nrm(nx, ny, nz, 0.0f);
            if (scale > 0.0f) {
                nrm = nrm / scale;
                nrm.normalize();
            }
            vnorms.push_back(nrm);
        } else if (kw_len == 6 && strncmp(kw, "usemtl", 6) == 0) {
            flush();
            cur_color = default_color;
            cur_mat = material;
            cur_tex.reset();
            cur_normal_map.reset();
            cur_emissive_map.reset();
            std::string name = trim_ws_and_comment(p);
            auto* entry = obj_find_mtl(mtl_lib, name);
            if (entry) {
                if (entry->has_kd) cur_color = entry->diffuse;
                if (entry->has_ka) cur_mat.k_ambient = entry->mat.k_ambient;
                if (entry->has_ks) cur_mat.k_specular = entry->mat.k_specular;
                if (entry->has_ns) cur_mat.ns = entry->mat.ns;
                if (entry->has_ke) {
                    cur_mat.emissive_r = entry->mat.emissive_r;
                    cur_mat.emissive_g = entry->mat.emissive_g;
                    cur_mat.emissive_b = entry->mat.emissive_b;
                    cur_mat.emissive_strength = entry->mat.emissive_strength;
                }
                if (entry->has_pm) { cur_mat.metallic = entry->mat.metallic; cur_mat.pbr = true; }
                if (entry->has_pr) { cur_mat.roughness = entry->mat.roughness; cur_mat.pbr = true; }
                const std::string kd_key = entry->map_kd + "|" + entry->map_d + "|" + (entry->nearest_mag ? "N" : "L");
                auto cached = tex_cache.find(kd_key);
                if (cached != tex_cache.end()) {
                    cur_tex = cached->second;
                } else {
                    auto base_tex = load_cached_tex(entry->map_kd);
                    if (base_tex) {
                        if ((!entry->map_d.empty() && !base_tex->has_alpha) || entry->nearest_mag) {
                            auto copy_tex = std::make_shared<Texture>(*base_tex);
                            if (entry->nearest_mag) {
                                copy_tex->mag_nearest = true;
                                copy_tex->alpha_nearest = true;
                            }
                            if (!entry->map_d.empty() && !copy_tex->has_alpha) {
                                auto mask = load_cached_tex(entry->map_d);
                                if (mask && mask->width == copy_tex->width && mask->height == copy_tex->height) {
                                    copy_tex->alpha.resize(copy_tex->pixels.size());
                                    for (size_t i = 0; i < copy_tex->pixels.size(); ++i)
                                        copy_tex->alpha[i] = (uint8_t)((mask->pixels[i] >> 16) & 0xFF);
                                    copy_tex->has_alpha = true;
                                }
                            }
                            cur_tex = copy_tex;
                        } else {
                            cur_tex = base_tex;
                        }
                    }
                    tex_cache[kd_key] = cur_tex;
                }
                cur_normal_map = load_cached_bump(entry->map_bump);
                cur_emissive_map = load_cached_tex(entry->map_ke);
            }
        } else if (kw_len == 1 && (kw[0] == 'o' || kw[0] == 'g')) {
            flush();
        } else if (kw_len == 1 && kw[0] == 'f') {
            // Validate the whole polygon before emitting anything: a bad corner
            // must not turn a malformed quad into an unrelated triangle.
            face.clear();
            bool valid = true;
            while (*p) {
                while (*p == ' ' || *p == '\t') ++p;
                if (!*p || std::strchr("\r\n#", *p)) break;
                Corner c;
                valid = obj_read_index(p, verts.size(), c.v);
                if (valid && *p == '/') {
                    ++p;
                    if (*p != '/') valid = obj_read_index(p, texcoords.size(), c.vt);
                    if (valid && *p == '/') {
                        ++p;
                        valid = obj_read_index(p, vnorms.size(), c.vn);
                        if (valid && vnorms[(size_t)c.vn].dot3(vnorms[(size_t)c.vn]) == 0.0f)
                            c.vn = -1; // A zero vector cannot define a normal.
                    }
                }
                if (!valid || (*p && !std::strchr(" \t\r\n#", *p))) {
                    valid = false;
                    break;
                }
                face.push_back(c);
            }
            if (!valid || face.size() < 3) continue;
            if (face.size() - 2 > (INT32_MAX - mesh.indices.size()) / 3) return {};

            // Reverse each fan triangle for the renderer's winding convention.
            for (size_t k = 1; k + 1 < face.size(); ++k) {
                emit(face[0]);
                emit(face[k + 1]);
                emit(face[k]);
            }
        }
    }
    flush();
    return result;
}

// ── glTF 2.0 (.gltf / .glb) loader ──────────────────────────────
namespace detail {

struct JsonVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JsonVal> arr;
    std::unordered_map<std::string, JsonVal> obj;

    const JsonVal* get(const char* key) const {
        if (type != Obj) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    double as_num(double def = 0.0) const { return type == Num ? num : def; }
    int as_int(int def = 0) const { return type == Num ? (int)num : def; }
    bool as_bool(bool def = false) const { return type == Bool ? b : def; }
    const std::string& as_str() const {
        static const std::string empty;
        return type == Str ? str : empty;
    }
};

struct JsonParser {
    const char* p = nullptr;
    const char* end = nullptr;

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    }
    bool parse_str(std::string& out) {
        if (p >= end || *p != '"') return false;
        ++p;
        out.clear();
        while (p < end) {
            char c = *p++;
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= end) return false;
                char e = *p++;
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (p + 4 > end) return false;
                        uint32_t cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = p[i];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (uint32_t)(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (uint32_t)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (uint32_t)(h - 'A' + 10);
                            else return false;
                        }
                        p += 4;
                        if (cp < 0x80) out.push_back((char)cp);
                        else if (cp < 0x800) {
                            out.push_back((char)(0xC0 | (cp >> 6)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (cp >> 12)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_val(JsonVal& out, int depth = 0) {
        if (depth > 64) return false;
        skip_ws();
        if (p >= end) return false;
        char c = *p;
        if (c == '"') {
            out = JsonVal{};
            out.type = JsonVal::Str;
            return parse_str(out.str);
        }
        if (c == '{') {
            ++p;
            out = JsonVal{};
            out.type = JsonVal::Obj;
            skip_ws();
            if (p < end && *p == '}') { ++p; return true; }
            while (p < end) {
                skip_ws();
                std::string key;
                if (!parse_str(key)) return false;
                skip_ws();
                if (p >= end || *p != ':') return false;
                ++p;
                JsonVal val;
                if (!parse_val(val, depth + 1)) return false;
                out.obj.emplace(std::move(key), std::move(val));
                skip_ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == '}') { ++p; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++p;
            out = JsonVal{};
            out.type = JsonVal::Arr;
            skip_ws();
            if (p < end && *p == ']') { ++p; return true; }
            while (p < end) {
                JsonVal val;
                if (!parse_val(val, depth + 1)) return false;
                out.arr.push_back(std::move(val));
                skip_ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == ']') { ++p; return true; }
                return false;
            }
            return false;
        }
        if (c == 't' && p + 4 <= end && std::memcmp(p, "true", 4) == 0) {
            p += 4; out = JsonVal{}; out.type = JsonVal::Bool; out.b = true; return true;
        }
        if (c == 'f' && p + 5 <= end && std::memcmp(p, "false", 5) == 0) {
            p += 5; out = JsonVal{}; out.type = JsonVal::Bool; out.b = false; return true;
        }
        if (c == 'n' && p + 4 <= end && std::memcmp(p, "null", 4) == 0) {
            p += 4; out = JsonVal{}; out.type = JsonVal::Null; return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* num_end = nullptr;
            double v = std::strtod(p, &num_end);
            if (num_end == p || num_end > end || !std::isfinite(v)) return false;
            p = num_end;
            out = JsonVal{};
            out.type = JsonVal::Num;
            out.num = v;
            return true;
        }
        return false;
    }
};

inline bool read_file_bytes(const char* path, std::vector<uint8_t>& out) {
    if (!path) return false;
    File fp(fopen(path, "rb"));
    if (!fp) return false;
    if (fseek(fp.get(), 0, SEEK_END) != 0) return false;
    long sz = ftell(fp.get());
    if (sz < 0 || sz > 512L * 1024L * 1024L) return false;
    rewind(fp.get());
    out.resize((size_t)sz);
    return sz == 0 || fread(out.data(), 1, out.size(), fp.get()) == out.size();
}

inline bool decode_base64(const char* s, size_t len, std::vector<uint8_t>& out) {
    auto b64_val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    out.reserve((len * 3) / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '=') break;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        int v = b64_val(c);
        if (v < 0) return false;
        buf = (buf << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)((buf >> bits) & 0xFF));
        }
    }
    return true;
}

inline bool decode_data_uri(const std::string& uri, std::vector<uint8_t>& out) {
    if (uri.compare(0, 5, "data:") != 0) return false;
    auto comma = uri.find(',');
    if (comma == std::string::npos) return false;
    if (uri.find(";base64", 5) == std::string::npos) return false;
    return decode_base64(uri.c_str() + comma + 1, uri.size() - comma - 1, out);
}

inline Mat4 mat4_from_trs(const JsonVal& node) {
    if (const auto* m = node.get("matrix"); m && m->type == JsonVal::Arr && m->arr.size() == 16) {
        auto at = [&](int r, int c) { return (float)m->arr[(size_t)r * 4 + (size_t)c].as_num(); };
        return Mat4(
            Vec4(at(0,0), at(0,1), at(0,2), at(0,3)),
            Vec4(at(1,0), at(1,1), at(1,2), at(1,3)),
            Vec4(at(2,0), at(2,1), at(2,2), at(2,3)),
            Vec4(at(3,0), at(3,1), at(3,2), at(3,3)));
    }
    Vec3 t(0, 0, 0), s(1, 1, 1);
    float qx = 0, qy = 0, qz = 0, qw = 1;
    if (const auto* tv = node.get("translation"); tv && tv->type == JsonVal::Arr && tv->arr.size() == 3)
        t = Vec3((float)tv->arr[0].as_num(), (float)tv->arr[1].as_num(), (float)tv->arr[2].as_num());
    if (const auto* sv = node.get("scale"); sv && sv->type == JsonVal::Arr && sv->arr.size() == 3)
        s = Vec3((float)sv->arr[0].as_num(1.0), (float)sv->arr[1].as_num(1.0), (float)sv->arr[2].as_num(1.0));
    if (const auto* rv = node.get("rotation"); rv && rv->type == JsonVal::Arr && rv->arr.size() == 4) {
        qx = (float)rv->arr[0].as_num(); qy = (float)rv->arr[1].as_num();
        qz = (float)rv->arr[2].as_num(); qw = (float)rv->arr[3].as_num(1.0);
    }
    const float xx = qx * qx, yy = qy * qy, zz = qz * qz;
    const float xy = qx * qy, xz = qx * qz, yz = qy * qz;
    const float wx = qw * qx, wy = qw * qy, wz = qw * qz;
    return Mat4(
        Vec4((1.0f - 2.0f * (yy + zz)) * s.x, (2.0f * (xy + wz)) * s.x, (2.0f * (xz - wy)) * s.x, 0.0f),
        Vec4((2.0f * (xy - wz)) * s.y, (1.0f - 2.0f * (xx + zz)) * s.y, (2.0f * (yz + wx)) * s.y, 0.0f),
        Vec4((2.0f * (xz + wy)) * s.z, (2.0f * (yz - wx)) * s.z, (1.0f - 2.0f * (xx + yy)) * s.z, 0.0f),
        Vec4(t.x, t.y, t.z, 1.0f));
}

inline Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    return a * b;
}

inline Vec4 mat4_mul_point(const Vec4& v, const Mat4& m) {
    const Vec4& r0 = m.row(0), &r1 = m.row(1), &r2 = m.row(2), &r3 = m.row(3);
    return Vec4(
        v.x * r0.x + v.y * r1.x + v.z * r2.x + r3.x,
        v.x * r0.y + v.y * r1.y + v.z * r2.y + r3.y,
        v.x * r0.z + v.y * r1.z + v.z * r2.z + r3.z,
        1.0f);
}

inline Vec4 mat4_mul_vec(const Vec4& v, const Mat4& m) {
    const Vec4& r0 = m.row(0), &r1 = m.row(1), &r2 = m.row(2);
    return Vec4(
        v.x * r0.x + v.y * r1.x + v.z * r2.x,
        v.x * r0.y + v.y * r1.y + v.z * r2.y,
        v.x * r0.z + v.y * r1.z + v.z * r2.z,
        0.0f);
}

inline float mat4_det3(const Mat4& m) {
    const Vec4& r0 = m.row(0), &r1 = m.row(1), &r2 = m.row(2);
    return r0.x * (r1.y * r2.z - r1.z * r2.y)
         - r0.y * (r1.x * r2.z - r1.z * r2.x)
         + r0.z * (r1.x * r2.y - r1.y * r2.x);
}

} // namespace detail

std::vector<Mesh>
Mesh::LoadGLTF(const char* path) {
    std::vector<Mesh> result;
    std::vector<uint8_t> file_bytes;
    if (!detail::read_file_bytes(path, file_bytes) || file_bytes.empty()) return result;

    const char* json_ptr = (const char*)file_bytes.data();
    size_t json_len = file_bytes.size();
    std::vector<uint8_t> glb_bin;
    bool is_glb = false;

    if (file_bytes.size() >= 12 && detail::read_u32_le(file_bytes.data()) == 0x46546C67u) {
        is_glb = true;
        uint32_t version = detail::read_u32_le(file_bytes.data() + 4);
        uint32_t total_len = detail::read_u32_le(file_bytes.data() + 8);
        if (version != 2 || total_len > file_bytes.size()) return result;
        size_t pos = 12;
        bool found_json = false;
        while (pos + 8 <= total_len) {
            uint32_t clen = detail::read_u32_le(file_bytes.data() + pos);
            uint32_t ctype = detail::read_u32_le(file_bytes.data() + pos + 4);
            pos += 8;
            if (pos + clen > total_len) return result;
            if (ctype == 0x4E4F534Au && !found_json) {
                json_ptr = (const char*)(file_bytes.data() + pos);
                json_len = clen;
                found_json = true;
            } else if (ctype == 0x004E4942u && glb_bin.empty()) {
                glb_bin.assign(file_bytes.data() + pos, file_bytes.data() + pos + clen);
            }
            pos += clen;
        }
        if (!found_json) return result;
    }

    detail::JsonParser jp{ json_ptr, json_ptr + json_len };
    detail::JsonVal root;
    if (!jp.parse_val(root) || root.type != detail::JsonVal::Obj) return result;

    std::string base = obj_dir(path);

    // Load buffers
    std::vector<std::vector<uint8_t>> buffers;
    if (const auto* bufs = root.get("buffers"); bufs && bufs->type == detail::JsonVal::Arr) {
        for (size_t i = 0; i < bufs->arr.size(); ++i) {
            std::vector<uint8_t> bdata;
            const auto* uri_v = bufs->arr[i].get("uri");
            if (!uri_v || uri_v->type != detail::JsonVal::Str) {
                if (is_glb && i == 0) bdata = glb_bin;
            } else if (!detail::decode_data_uri(uri_v->as_str(), bdata)) {
                detail::read_file_bytes((base + uri_v->as_str()).c_str(), bdata);
            }
            buffers.push_back(std::move(bdata));
        }
    }

    auto read_accessor = [&](int acc_idx, std::vector<float>& f_out, std::vector<uint32_t>& u_out,
                             int& num_comp, int& count) -> bool {
        const auto* accs = root.get("accessors");
        const auto* bvs = root.get("bufferViews");
        if (!accs || accs->type != detail::JsonVal::Arr || acc_idx < 0 || (size_t)acc_idx >= accs->arr.size())
            return false;
        const auto& acc = accs->arr[(size_t)acc_idx];
        const auto* bv_v = acc.get("bufferView");
        if (!bv_v || !bvs || bvs->type != detail::JsonVal::Arr) return false;
        int bv_idx = bv_v->as_int(-1);
        if (bv_idx < 0 || (size_t)bv_idx >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[(size_t)bv_idx];
        int buf_idx = bv.get("buffer") ? bv.get("buffer")->as_int(-1) : -1;
        if (buf_idx < 0 || (size_t)buf_idx >= buffers.size()) return false;
        const auto& buf = buffers[(size_t)buf_idx];

        const std::string& tstr = acc.get("type") ? acc.get("type")->as_str() : "";
        if (tstr == "SCALAR") num_comp = 1;
        else if (tstr == "VEC2") num_comp = 2;
        else if (tstr == "VEC3") num_comp = 3;
        else if (tstr == "VEC4") num_comp = 4;
        else return false;

        count = acc.get("count") ? acc.get("count")->as_int(0) : 0;
        int comp_type = acc.get("componentType") ? acc.get("componentType")->as_int(0) : 0;
        bool normalized = acc.get("normalized") ? acc.get("normalized")->as_bool(false) : false;
        if (count <= 0) return false;

        int comp_size = 0;
        if (comp_type == 5120 || comp_type == 5121) comp_size = 1;
        else if (comp_type == 5122 || comp_type == 5123) comp_size = 2;
        else if (comp_type == 5125 || comp_type == 5126) comp_size = 4;
        else return false;

        size_t bv_off = (size_t)std::max(0, bv.get("byteOffset") ? bv.get("byteOffset")->as_int(0) : 0);
        size_t acc_off = (size_t)std::max(0, acc.get("byteOffset") ? acc.get("byteOffset")->as_int(0) : 0);
        size_t stride = (size_t)std::max(0, bv.get("byteStride") ? bv.get("byteStride")->as_int(0) : 0);
        if (stride == 0) stride = (size_t)num_comp * (size_t)comp_size;
        size_t start = bv_off + acc_off;
        if (start + (size_t)(count - 1) * stride + (size_t)num_comp * (size_t)comp_size > buf.size())
            return false;

        f_out.resize((size_t)count * (size_t)num_comp);
        u_out.resize((size_t)count * (size_t)num_comp);
        for (int i = 0; i < count; ++i) {
            const uint8_t* elem = buf.data() + start + (size_t)i * stride;
            for (int c = 0; c < num_comp; ++c) {
                const uint8_t* cp = elem + (size_t)c * (size_t)comp_size;
                double fv = 0.0;
                uint32_t uv = 0;
                if (comp_type == 5126) {
                    float f = 0.0f;
                    std::memcpy(&f, cp, 4);
                    fv = f; uv = (uint32_t)std::max(0.0f, f);
                } else if (comp_type == 5125) {
                    uv = detail::read_u32_le(cp); fv = (double)uv;
                } else if (comp_type == 5123) {
                    uv = detail::read_u16_le(cp);
                    fv = normalized ? ((double)uv / 65535.0) : (double)uv;
                } else if (comp_type == 5121) {
                    uv = cp[0];
                    fv = normalized ? ((double)uv / 255.0) : (double)uv;
                } else if (comp_type == 5122) {
                    int16_t sv = (int16_t)detail::read_u16_le(cp);
                    fv = normalized ? std::max(-1.0, (double)sv / 32767.0) : (double)sv;
                    uv = (uint32_t)std::max(0, (int)sv);
                } else if (comp_type == 5120) {
                    int8_t sv = (int8_t)cp[0];
                    fv = normalized ? std::max(-1.0, (double)sv / 127.0) : (double)sv;
                    uv = (uint32_t)std::max(0, (int)sv);
                }
                size_t idx = (size_t)i * (size_t)num_comp + (size_t)c;
                f_out[idx] = (float)fv;
                u_out[idx] = uv;
            }
        }
        return true;
    };

    // Load images & textures
    std::vector<std::shared_ptr<Texture>> images;
    if (const auto* imgs = root.get("images"); imgs && imgs->type == detail::JsonVal::Arr) {
        for (const auto& img : imgs->arr) {
            std::shared_ptr<Texture> tex;
            if (const auto* uri_v = img.get("uri"); uri_v && uri_v->type == detail::JsonVal::Str) {
                std::vector<uint8_t> dec;
                if (detail::decode_data_uri(uri_v->as_str(), dec))
                    tex = Texture::LoadFromMemory(dec.data(), dec.size());
                else
                    tex = Texture::Load((base + uri_v->as_str()).c_str());
            } else if (const auto* bv_v = img.get("bufferView")) {
                const auto* bvs = root.get("bufferViews");
                int bv_idx = bv_v->as_int(-1);
                if (bvs && bvs->type == detail::JsonVal::Arr && bv_idx >= 0 && (size_t)bv_idx < bvs->arr.size()) {
                    const auto& bv = bvs->arr[(size_t)bv_idx];
                    int buf_idx = bv.get("buffer") ? bv.get("buffer")->as_int(-1) : -1;
                    size_t off = (size_t)std::max(0, bv.get("byteOffset") ? bv.get("byteOffset")->as_int(0) : 0);
                    size_t len = (size_t)std::max(0, bv.get("byteLength") ? bv.get("byteLength")->as_int(0) : 0);
                    if (buf_idx >= 0 && (size_t)buf_idx < buffers.size() && off + len <= buffers[(size_t)buf_idx].size())
                        tex = Texture::LoadFromMemory(buffers[(size_t)buf_idx].data() + off, len);
                }
            }
            images.push_back(std::move(tex));
        }
    }

    auto resolve_texture = [&](const detail::JsonVal* tex_info) -> std::shared_ptr<Texture> {
        if (!tex_info || tex_info->type != detail::JsonVal::Obj) return nullptr;
        const auto* idx_v = tex_info->get("index");
        const auto* texs = root.get("textures");
        if (!idx_v || !texs || texs->type != detail::JsonVal::Arr) return nullptr;
        int tid = idx_v->as_int(-1);
        if (tid < 0 || (size_t)tid >= texs->arr.size()) return nullptr;
        const auto* src_v = texs->arr[(size_t)tid].get("source");
        if (!src_v) return nullptr;
        int img_id = src_v->as_int(-1);
        if (img_id < 0 || (size_t)img_id >= images.size()) return nullptr;
        return images[(size_t)img_id];
    };

    auto emit_primitive = [&](const detail::JsonVal& prim, const Mat4& world_mat) {
        int mode = prim.get("mode") ? prim.get("mode")->as_int(4) : 4;
        if (mode != 4) return; // TRIANGLES only
        const auto* attrs = prim.get("attributes");
        if (!attrs || attrs->type != detail::JsonVal::Obj) return;
        const auto* pos_acc = attrs->get("POSITION");
        if (!pos_acc) return;

        std::vector<float> pos_f, nrm_f, uv_f, tan_f, col_f;
        std::vector<uint32_t> tmp_u, idx_u;
        int nc = 0, vcount = 0;
        if (!read_accessor(pos_acc->as_int(-1), pos_f, tmp_u, nc, vcount) || nc != 3) return;

        bool has_nrm = false, has_uv = false, has_tan = false, has_col = false;
        int n_c = 0, n_cnt = 0;
        if (const auto* a = attrs->get("NORMAL"))
            has_nrm = read_accessor(a->as_int(-1), nrm_f, tmp_u, n_c, n_cnt) && n_c == 3 && n_cnt == vcount;
        if (const auto* a = attrs->get("TEXCOORD_0"))
            has_uv = read_accessor(a->as_int(-1), uv_f, tmp_u, n_c, n_cnt) && n_c == 2 && n_cnt == vcount;
        if (const auto* a = attrs->get("TANGENT"))
            has_tan = read_accessor(a->as_int(-1), tan_f, tmp_u, n_c, n_cnt) && n_c == 4 && n_cnt == vcount;
        if (const auto* a = attrs->get("COLOR_0"))
            has_col = read_accessor(a->as_int(-1), col_f, tmp_u, n_c, n_cnt) && (n_c == 3 || n_c == 4) && n_cnt == vcount;

        std::vector<uint32_t> raw_indices;
        if (const auto* idx_acc = prim.get("indices")) {
            std::vector<float> dummy_f;
            int ic = 0, icnt = 0;
            if (!read_accessor(idx_acc->as_int(-1), dummy_f, raw_indices, ic, icnt) || ic != 1) return;
        } else {
            raw_indices.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i) raw_indices[(size_t)i] = (uint32_t)i;
        }

        Mesh mesh;
        const bool flip_winding = detail::mat4_det3(world_mat) >= 0.0f;
        mesh.vertices.resize((size_t)vcount);
        for (int i = 0; i < vcount; ++i) {
            Vec4 p(pos_f[(size_t)i * 3 + 0], pos_f[(size_t)i * 3 + 1], pos_f[(size_t)i * 3 + 2], 1.0f);
            mesh.vertices[(size_t)i] = detail::mat4_mul_point(p, world_mat);
        }
        if (has_nrm) {
            mesh.normals.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i) {
                Vec4 n(nrm_f[(size_t)i * 3 + 0], nrm_f[(size_t)i * 3 + 1], nrm_f[(size_t)i * 3 + 2], 0.0f);
                n = detail::mat4_mul_vec(n, world_mat);
                n.normalize();
                mesh.normals[(size_t)i] = n;
            }
        }
        if (has_uv) {
            mesh.uvs.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i)
                mesh.uvs[(size_t)i] = Vec2f{ uv_f[(size_t)i * 2 + 0], uv_f[(size_t)i * 2 + 1] };
        }
        if (has_tan) {
            mesh.tangents.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i) {
                Vec4 t(tan_f[(size_t)i * 4 + 0], tan_f[(size_t)i * 4 + 1], tan_f[(size_t)i * 4 + 2], 0.0f);
                t = detail::mat4_mul_vec(t, world_mat);
                t.normalize();
                t.w = tan_f[(size_t)i * 4 + 3];
                mesh.tangents[(size_t)i] = t;
            }
        }

        mesh.indices.reserve(raw_indices.size());
        for (size_t i = 0; i + 2 < raw_indices.size(); i += 3) {
            uint32_t i0 = raw_indices[i], i1 = raw_indices[i + 1], i2 = raw_indices[i + 2];
            if (i0 >= (uint32_t)vcount || i1 >= (uint32_t)vcount || i2 >= (uint32_t)vcount) continue;
            mesh.indices.push_back((int)i0);
            if (flip_winding) {
                mesh.indices.push_back((int)i2);
                mesh.indices.push_back((int)i1);
            } else {
                mesh.indices.push_back((int)i1);
                mesh.indices.push_back((int)i2);
            }
        }
        if (mesh.indices.empty()) return;

        Vec3 base_rgb(255, 255, 255);
        mesh.material = Material::PBR(0.0f, 1.0f, 1.0f);
        if (const auto* mat_v = prim.get("material")) {
            const auto* mats = root.get("materials");
            int mid = mat_v->as_int(-1);
            if (mats && mats->type == detail::JsonVal::Arr && mid >= 0 && (size_t)mid < mats->arr.size()) {
                const auto& m = mats->arr[(size_t)mid];
                if (const auto* pbr = m.get("pbrMetallicRoughness")) {
                    if (const auto* bcf = pbr->get("baseColorFactor"); bcf && bcf->type == detail::JsonVal::Arr && bcf->arr.size() >= 3) {
                        auto lin_to_srgb = [](double lin) -> float {
                            lin = std::clamp(lin, 0.0, 1.0);
                            double s = (lin <= 0.0031308) ? (lin * 12.92) : (1.055 * std::pow(lin, 1.0 / 2.4) - 0.055);
                            return (float)(s * 255.0);
                        };
                        base_rgb = Vec3(lin_to_srgb(bcf->arr[0].as_num(1.0)),
                                        lin_to_srgb(bcf->arr[1].as_num(1.0)),
                                        lin_to_srgb(bcf->arr[2].as_num(1.0)));
                    }
                    if (const auto* mf = pbr->get("metallicFactor"))
                        mesh.material.metallic = std::clamp((float)mf->as_num(1.0), 0.0f, 1.0f);
                    if (const auto* rf = pbr->get("roughnessFactor"))
                        mesh.material.roughness = std::clamp((float)rf->as_num(1.0), 0.045f, 1.0f);
                    mesh.texture = resolve_texture(pbr->get("baseColorTexture"));
                    mesh.metallic_roughness_map = resolve_texture(pbr->get("metallicRoughnessTexture"));
                }
                if (const auto* nt = m.get("normalTexture")) {
                    mesh.normal_map = resolve_texture(nt);
                    if (mesh.normal_map) mesh.normal_map->is_linear_data = true;
                    if (const auto* sc = nt->get("scale"))
                        mesh.material.normal_scale = (float)sc->as_num(1.0);
                }
                if (const auto* ot = m.get("occlusionTexture")) {
                    mesh.ao_map = resolve_texture(ot);
                    if (const auto* st = ot->get("strength"))
                        mesh.material.ao = std::clamp((float)st->as_num(1.0), 0.0f, 1.0f);
                }
                mesh.emissive_map = resolve_texture(m.get("emissiveTexture"));
                if (const auto* ef = m.get("emissiveFactor"); ef && ef->type == detail::JsonVal::Arr && ef->arr.size() >= 3) {
                    mesh.material.emissive_r = std::max(0.0f, (float)ef->arr[0].as_num());
                    mesh.material.emissive_g = std::max(0.0f, (float)ef->arr[1].as_num());
                    mesh.material.emissive_b = std::max(0.0f, (float)ef->arr[2].as_num());
                    if (mesh.material.emissive_r > 0.0f || mesh.material.emissive_g > 0.0f ||
                        mesh.material.emissive_b > 0.0f || mesh.emissive_map)
                        mesh.material.emissive_strength = 1.0f;
                }
                if (mesh.texture && m.get("alphaMode") && m.get("alphaMode")->as_str() == "MASK") {
                    if (const auto* ac = m.get("alphaCutoff"))
                        mesh.texture->alpha_cutoff = std::clamp((float)ac->as_num(0.5), 0.0f, 1.0f);
                }
            }
        }

        if (has_col) {
            mesh.colors.resize(mesh.indices.size(), base_rgb);
            for (size_t i = 0; i < mesh.indices.size(); ++i) {
                int vi = mesh.indices[i];
                int stride_c = n_cnt == vcount ? (int)(col_f.size() / (size_t)vcount) : 3;
                mesh.colors[i] = Vec3(col_f[(size_t)vi * stride_c + 0] * 255.0f,
                                      col_f[(size_t)vi * stride_c + 1] * 255.0f,
                                      col_f[(size_t)vi * stride_c + 2] * 255.0f);
            }
        } else {
            mesh.colors.assign(mesh.indices.size(), base_rgb);
        }

        if (!has_nrm) mesh.compute_smooth_normals();
        if (mesh.normal_map && !has_tan) mesh.compute_tangents();

        Vec4 c(0, 0, 0, 0);
        for (const auto& v : mesh.vertices) c = c + v;
        if (!mesh.vertices.empty()) c = c * (1.0f / (float)mesh.vertices.size());
        c.w = 1.0f;
        mesh.center = c;
        float r = 0.0f;
        for (const auto& v : mesh.vertices) {
            float dx = v.x - c.x, dy = v.y - c.y, dz = v.z - c.z;
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > r) r = d;
        }
        mesh.bounding_radius = r;
        result.push_back(std::move(mesh));
    };

    const auto* nodes = root.get("nodes");
    const auto* meshes_json = root.get("meshes");
    auto traverse_node = [&](auto& self, int node_idx, const Mat4& parent_mat, int depth) -> void {
        if (depth > 64 || !nodes || nodes->type != detail::JsonVal::Arr ||
            node_idx < 0 || (size_t)node_idx >= nodes->arr.size()) return;
        const auto& node = nodes->arr[(size_t)node_idx];
        Mat4 world = detail::mat4_mul(detail::mat4_from_trs(node), parent_mat);
        if (const auto* mid_v = node.get("mesh"); mid_v && meshes_json && meshes_json->type == detail::JsonVal::Arr) {
            int mid = mid_v->as_int(-1);
            if (mid >= 0 && (size_t)mid < meshes_json->arr.size()) {
                if (const auto* prims = meshes_json->arr[(size_t)mid].get("primitives"); prims && prims->type == detail::JsonVal::Arr) {
                    for (const auto& prim : prims->arr) emit_primitive(prim, world);
                }
            }
        }
        if (const auto* kids = node.get("children"); kids && kids->type == detail::JsonVal::Arr) {
            for (const auto& k : kids->arr) self(self, k.as_int(-1), world, depth + 1);
        }
    };

    Mat4 ident;

    const auto* scenes = root.get("scenes");
    int scene_idx = root.get("scene") ? root.get("scene")->as_int(0) : 0;
    if (scenes && scenes->type == detail::JsonVal::Arr && scene_idx >= 0 && (size_t)scene_idx < scenes->arr.size()) {
        if (const auto* rnodes = scenes->arr[(size_t)scene_idx].get("nodes"); rnodes && rnodes->type == detail::JsonVal::Arr) {
            for (const auto& rn : rnodes->arr) traverse_node(traverse_node, rn.as_int(-1), ident, 0);
        }
    } else if (meshes_json && meshes_json->type == detail::JsonVal::Arr) {
        for (const auto& m : meshes_json->arr) {
            if (const auto* prims = m.get("primitives"); prims && prims->type == detail::JsonVal::Arr)
                for (const auto& prim : prims->arr) emit_primitive(prim, ident);
        }
    }
    return result;
}
int Screen::fps = 0;
double Screen::fps_min = 1e9;
double Screen::fps_max = 0;
std::string Screen::fps_display = "FPS: 0/0";

Screen::Screen() {
    width = height = 0;
    SSAA = false;
    show_fps = false;
}
void
Screen::init() {
    platform::console_init();
}
void
Screen::update() {
    if (protocol == TerminalProtocol::Ansi)
        platform::console_get_size(width, height, 2, 2);
    else if (protocol == TerminalProtocol::AnsiHalf)
        platform::console_get_size(width, height, 1, 2);
    else if (protocol == TerminalProtocol::AnsiFull)
        platform::console_get_size(width, height, 1, 1);
    else
        platform::console_get_pixel_size(width, height);
}

void
Screen::set_pixel(const int& x, const int& y, const Vec3& color, const float& z) {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return;
    const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
    size_t i = (size_t)x + (size_t)y * (size_t)width;
    if (iz <= z_buffer[i])
        return;
    z_buffer[i] = iz;
    buffer[i] = pack_color(color);
}
bool
Screen::depth_test(int x, int y, float z) const {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return false;
    const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
    size_t i = (size_t)x + (size_t)y * (size_t)width;
    return iz > z_buffer[i];
}

void
Screen::clear() {
    const size_t count = width > 0 && height > 0 ? (size_t)width * (size_t)height : 0;
    buffer.assign(count, 0);
    z_buffer.assign(count, 0);
    clear_overlay();
}

void
Screen::clear_overlay() {
    if (!overlay_buffer.empty())
        std::fill(overlay_buffer.begin(), overlay_buffer.end(), 0);
    if (!overlay_row_active.empty())
        std::fill(overlay_row_active.begin(), overlay_row_active.end(), 0);
    has_overlay = false;
}

void
Screen::set_overlay_pixel(int x, int y, Color rgb) {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return;
    const size_t pc = (size_t)width * (size_t)height;
    if (overlay_buffer.size() != pc)
        overlay_buffer.assign(pc, 0);
    const size_t rows = (size_t)(height / 2);
    if (overlay_row_active.size() != rows)
        overlay_row_active.assign(rows, 0);
    overlay_buffer[(size_t)y * (size_t)width + (size_t)x] = 0xFF000000u | (rgb & 0xFFFFFFu);
    has_overlay = true;
    const size_t cy = (size_t)(y >> 1);
    if (cy < rows)
        overlay_row_active[cy] = 1;
}

void
Screen::flatten_overlay_to_buffer() {
    if (!has_overlay || overlay_buffer.size() != buffer.size())
        return;
    const size_t n = buffer.size();
    for (size_t i = 0; i < n; ++i) {
        const Color ov = overlay_buffer[i];
        if (ov & 0xFF000000u)
            buffer[i] = ov & 0xFFFFFFu;
    }
}

struct U8AnsiLut {
    uint32_t semi_word[256];
    uint8_t semi_len[256];
    uint32_t end_word[256];
    uint8_t end_len[256];
    uint32_t plain_word[256];
    uint8_t plain_len[256];
    U8AnsiLut() {
        for (int i = 0; i < 256; ++i) {
            char b[4] = { 0, 0, 0, 0 };
            int n = 0;
            if (i >= 100) {
                b[0] = (char)('0' + i / 100);
                b[1] = (char)('0' + (i / 10) % 10);
                b[2] = (char)('0' + i % 10);
                n = 3;
            } else if (i >= 10) {
                b[0] = (char)('0' + i / 10);
                b[1] = (char)('0' + i % 10);
                n = 2;
            } else {
                b[0] = (char)('0' + i);
                n = 1;
            }
            std::memcpy(&plain_word[i], b, 4);
            plain_len[i] = (uint8_t)n;
            b[n] = ';';
            std::memcpy(&semi_word[i], b, 4);
            semi_len[i] = (uint8_t)(n + 1);
            b[n] = 'm';
            std::memcpy(&end_word[i], b, 4);
            end_len[i] = (uint8_t)(n + 1);
        }
    }
    static inline const U8AnsiLut& get() {
        static const U8AnsiLut inst;
        return inst;
    }
};

static inline void
write_u8_raw(char*& dst, int v) {
    const auto& lut = U8AnsiLut::get();
    const int idx = v & 0xFF;
    std::memcpy(dst, &lut.plain_word[idx], 4);
    dst += lut.plain_len[idx];
}

static inline void
write_uint_raw(char*& dst, int v) {
    if (v < 256 && v >= 0) {
        write_u8_raw(dst, v);
        return;
    }
    char tmp[12];
    int n = 0;
    unsigned u = (unsigned)v;
    do {
        tmp[n++] = (char)('0' + (u % 10u));
        u /= 10u;
    } while (u);
    while (n > 0)
        *dst++ = tmp[--n];
}

static inline void
write_ansi_position(char*& dst, int row, int col, int cursor) {
    if (cursor == col) return;
    *dst++ = '\x1b'; *dst++ = '[';
    if (cursor < 0) {
        write_uint_raw(dst, row + 1);
        if (col) { *dst++ = ';'; write_uint_raw(dst, col + 1); }
        *dst++ = 'H';
    } else {
        if (col - cursor != 1) write_uint_raw(dst, col - cursor);
        *dst++ = 'C';
    }
}

static inline void
write_rgb_raw(char*& dst, Color c, bool more = false) {
    const auto& lut = U8AnsiLut::get();
    const unsigned r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    std::memcpy(dst, &lut.semi_word[r], 4); dst += lut.semi_len[r];
    std::memcpy(dst, &lut.semi_word[g], 4); dst += lut.semi_len[g];
    if (more) {
        std::memcpy(dst, &lut.semi_word[b], 4); dst += lut.semi_len[b];
    } else {
        std::memcpy(dst, &lut.end_word[b], 4); dst += lut.end_len[b];
    }
}

static inline void
write_spans_raw(char*& dst, int cnt) {
    if (cnt <= 0)
        return;
    std::memset(dst, ' ', (size_t)cnt);
    dst += cnt;
}

static inline uint64_t
load_u64_unaligned(const void* p) {
    uint64_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

static constexpr char kQuadGlyphs[16][4] = {
    "   ",          // 0000
    "\xE2\x96\x98", // 0001 ▘ TL
    "\xE2\x96\x9D", // 0010 ▝ TR
    "\xE2\x96\x80", // 0011 ▀ TL+TR
    "\xE2\x96\x96", // 0100 ▖ BL
    "\xE2\x96\x8C", // 0101 ▌ TL+BL
    "\xE2\x96\x9E", // 0110 ▞ TR+BL
    "\xE2\x96\x9B", // 0111 ▛ TL+TR+BL
    "\xE2\x96\x97", // 1000 ▗ BR
    "\xE2\x96\x9A", // 1001 ▚ TL+BR
    "\xE2\x96\x90", // 1010 ▐ TR+BR
    "\xE2\x96\x9C", // 1011 ▜ TL+TR+BR
    "\xE2\x96\x84", // 1100 ▄ BL+BR
    "\xE2\x96\x99", // 1101 ▙ TL+BL+BR
    "\xE2\x96\x9F", // 1110 ▟ TR+BL+BR
    "\xE2\x96\x88"  // 1111 █
};

static inline Color pack_avg(int sr, int sg, int sb, int cnt) {
    if (cnt == 1)
        return ((Color)sr << 16) | ((Color)sg << 8) | (Color)sb;
    if (cnt == 2)
        return ((Color)(sr >> 1) << 16) | ((Color)(sg >> 1) << 8) | (Color)(sb >> 1);
    // Exact integer division by 3 for 0..765: (sum * 21846) >> 16
    return ((Color)((sr * 21846) >> 16) << 16) |
           ((Color)((sg * 21846) >> 16) << 8) |
           (Color)((sb * 21846) >> 16);
}

Screen::EncodedCell Screen::exact_quad(Color c0, Color c1, Color c2, Color c3) {
    const Color cs[4] = { c0, c1, c2, c3 };
    Color fg = c0, bg = c0;
    bool has_second = false;
    bool two_colors = true;
    int mask = 1;
    for (int k = 1; k < 4; ++k) {
        if (cs[k] == fg) {
            mask |= (1 << k);
        } else if (!has_second) {
            bg = cs[k];
            has_second = true;
        } else if (cs[k] != bg) {
            two_colors = false;
            break;
        }
    }
    if (!two_colors) {
        const int r[4] = { (int)((c0 >> 16) & 0xFF), (int)((c1 >> 16) & 0xFF), (int)((c2 >> 16) & 0xFF), (int)((c3 >> 16) & 0xFF) };
        const int g[4] = { (int)((c0 >> 8) & 0xFF), (int)((c1 >> 8) & 0xFF), (int)((c2 >> 8) & 0xFF), (int)((c3 >> 8) & 0xFF) };
        const int b[4] = { (int)(c0 & 0xFF), (int)(c1 & 0xFF), (int)(c2 & 0xFF), (int)(c3 & 0xFF) };
        auto d2 = [&](int i, int j) -> int {
            const int dr = r[i] - r[j], dg = g[i] - g[j], db = b[i] - b[j];
            return dr * dr + dg * dg + db * db;
        };
        int dist[4][4];
        dist[0][0] = dist[1][1] = dist[2][2] = dist[3][3] = 0;
        dist[0][1] = dist[1][0] = d2(0, 1);
        dist[0][2] = dist[2][0] = d2(0, 2);
        dist[0][3] = dist[3][0] = d2(0, 3);
        dist[1][2] = dist[2][1] = d2(1, 2);
        dist[1][3] = dist[3][1] = d2(1, 3);
        dist[2][3] = dist[3][2] = d2(2, 3);

        int best_d = dist[0][1], ia = 0, ib = 1;
        if (dist[0][2] > best_d) { best_d = dist[0][2]; ia = 0; ib = 2; }
        if (dist[0][3] > best_d) { best_d = dist[0][3]; ia = 0; ib = 3; }
        if (dist[1][2] > best_d) { best_d = dist[1][2]; ia = 1; ib = 2; }
        if (dist[1][3] > best_d) { best_d = dist[1][3]; ia = 1; ib = 3; }
        if (dist[2][3] > best_d) { best_d = dist[2][3]; ia = 2; ib = 3; }

        int fr = r[ia], fg_c = g[ia], fb = b[ia], fc = 1;
        int br = r[ib], bg_c = g[ib], bb = b[ib], bc = 1;
        mask = (1 << ia);
        for (int k = 0; k < 4; ++k) {
            if (k == ia || k == ib) continue;
            if (dist[k][ia] <= dist[k][ib]) {
                mask |= (1 << k);
                fr += r[k]; fg_c += g[k]; fb += b[k]; ++fc;
            } else {
                br += r[k]; bg_c += g[k]; bb += b[k]; ++bc;
            }
        }
        fg = pack_avg(fr, fg_c, fb, fc);
        bg = pack_avg(br, bg_c, bb, bc);
    }
    if (fg == bg || mask == 0 || mask == 15) return {0, mask ? fg : bg, 0};
    return {fg, bg, (uint8_t)mask};
}

size_t
Screen::draw_band_raw(int y_start, int y_end, bool full, char* base_ptr) {
    const int w = width;
    const int cols = w / 2;
    const int thresh = std::clamp(color_diff_threshold, 0, 255);
    if (!base_ptr || !draw_band_max_bytes(y_start, y_end) || buffer.size() < (size_t)w * (size_t)height)
        return 0;
    // Standalone callers can request a delta without having allocated history.
    full = full || prev_buffer.size() != buffer.size();

    char* dst = base_ptr;

    Color last_fg = 0xFFFFFFFFu, last_bg = 0xFFFFFFFFu;
    auto emit_bg = [&](Color c) {
        if (c != last_bg) {
            std::memcpy(dst, "\x1b[48;2; ", 8);
            dst += 7;
            write_rgb_raw(dst, c);
            last_bg = c;
        }
    };
    auto emit_fg_bg = [&](Color fg, Color bg) {
        const bool ch_fg = (fg != last_fg);
        const bool ch_bg = (bg != last_bg);
        if (ch_fg && ch_bg) {
            std::memcpy(dst, "\x1b[38;2; ", 8);
            dst += 7;
            write_rgb_raw(dst, fg, true);
            std::memcpy(dst, "48;2;   ", 8);
            dst += 5;
            write_rgb_raw(dst, bg);
            last_fg = fg;
            last_bg = bg;
        } else if (ch_fg) {
            std::memcpy(dst, "\x1b[38;2; ", 8);
            dst += 7;
            write_rgb_raw(dst, fg);
            last_fg = fg;
        } else if (ch_bg) {
            emit_bg(bg);
        }
    };
    const int tolerance = std::clamp(ansi_tolerance + adaptive_tol_boost, 0, 32);
    auto near_color = [](Color a, Color b, int limit) {
        if (a == b) return true;
        if (!limit || b > 0xffffffu) return false;
        return std::abs(int(a >> 16) - int(b >> 16)) <= limit &&
               std::abs(int((a >> 8) & 255) - int((b >> 8) & 255)) <= limit &&
               std::abs(int(a & 255) - int(b & 255)) <= limit;
    };
    const bool use_cell_cache = (prev_cells.size() == (size_t)cols * (size_t)(height / 2));
    const bool ov_cur = has_overlay && overlay_buffer.size() == (size_t)w * (size_t)height;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == (size_t)w * (size_t)height;
    auto cell_is_solid = [](const EncodedCell& e) { return e.mask == 0 || e.mask == 15; };
    auto cell_solid_color = [](const EncodedCell& e) { return e.mask == 0 ? e.bg : e.fg; };
    auto cell_matches_tol = [&](const EncodedCell& a, const EncodedCell& b, int limit) {
        if (b.mask == 255) return false;
        if (cell_is_solid(a) && cell_is_solid(b))
            return near_color(cell_solid_color(a), cell_solid_color(b), limit);
        if (a.mask == b.mask)
            return near_color(a.fg, b.fg, limit) && near_color(a.bg, b.bg, limit);
        if (a.mask == (uint8_t)(b.mask ^ 15))
            return near_color(a.fg, b.bg, limit) && near_color(a.bg, b.fg, limit);
        return false;
    };
    auto avg4_color = [](Color c0, Color c1, Color c2, Color c3) -> Color {
        const int r = (int)((c0 >> 16) & 0xFF) + (int)((c1 >> 16) & 0xFF) + (int)((c2 >> 16) & 0xFF) + (int)((c3 >> 16) & 0xFF);
        const int g = (int)((c0 >> 8) & 0xFF) + (int)((c1 >> 8) & 0xFF) + (int)((c2 >> 8) & 0xFF) + (int)((c3 >> 8) & 0xFF);
        const int b = (int)(c0 & 0xFF) + (int)(c1 & 0xFF) + (int)(c2 & 0xFF) + (int)(c3 & 0xFF);
        return ((Color)(r >> 2) << 16) | ((Color)(g >> 2) << 8) | (Color)(b >> 2);
    };

    const bool resharpen = !full && (adaptive_encode_level < prev_encode_level);
    // A mask covers 32 console cells. Compute it once even when most of the row
    // changes, instead of probing the same vector again after each emitted glyph.
    for (int y = y_start; y < y_end; ++y) {
        const size_t offset = (size_t)(2 * y) * w;
        const size_t row_cell_off = (size_t)y * (size_t)cols;
        const Color* top = buffer.data() + offset;
        const Color* bottom = top + w;
        Color* old_top = prev_buffer.size() == buffer.size() ? prev_buffer.data() + offset : nullptr;
        Color* old_bottom = old_top ? old_top + w : nullptr;
        const bool row_ov_now = ov_cur && (size_t)y < overlay_row_active.size() && overlay_row_active[(size_t)y] != 0;
        const bool row_ov_prev = ov_prev && (size_t)y < prev_overlay_row_active.size() && prev_overlay_row_active[(size_t)y] != 0;
        const Color* ov_top = row_ov_now ? overlay_buffer.data() + offset : nullptr;
        const Color* ov_bot = ov_top ? ov_top + w : nullptr;
        Color* old_ov_top = prev_overlay_buffer.size() == buffer.size() ? prev_overlay_buffer.data() + offset : nullptr;
        Color* old_ov_bot = old_ov_top ? old_ov_top + w : nullptr;

        if (!full && !resharpen && old_top && std::memcmp(top, old_top, (size_t)w * 2 * sizeof(Color)) == 0) {
            if (!row_ov_now && !row_ov_prev) continue;
            if (row_ov_now && row_ov_prev && old_ov_top &&
                std::memcmp(ov_top, old_ov_top, (size_t)w * 2 * sizeof(Color)) == 0)
                continue;
        }
        int cursor = -1;
        auto position = [&](int col) {
            if (cursor == col) return;
            // Spaces beat CUF only when they exactly reproduce the displayed cells.
            if (!full && use_cell_cache && cursor >= 0 && col - cursor <= 3) {
                // A single cached glyph costs no more than ESC[C. Reuse it
                // only if both colors are already active, including inversion.
                if (col == cursor + 1) {
                    const auto& cell = prev_cells[row_cell_off + cursor];
                    int mask = -1;
                    if (cell_is_solid(cell)) {
                        if (cell_solid_color(cell) == last_fg && last_fg != last_bg) mask = 15;
                    } else if (cell.mask < 15) {
                        if (cell.fg == last_fg && cell.bg == last_bg) mask = cell.mask;
                        else if (cell.fg == last_bg && cell.bg == last_fg) mask = cell.mask ^ 15;
                    }
                    if (mask >= 0) {
                        std::memcpy(dst, kQuadGlyphs[mask], 4);
                        dst += 3;
                        cursor = col;
                        return;
                    }
                }
                int k = cursor;
                for (; k < col; ++k) {
                    const auto& cell = prev_cells[row_cell_off + k];
                    if (!cell_is_solid(cell) || cell_solid_color(cell) != last_bg) break;
                }
                if (k == col) {
                    write_spans_raw(dst, col - cursor);
                    cursor = col;
                    return;
                }
            }
            write_ansi_position(dst, y, col, cursor);
            cursor = col;
        };
        // Delay one dirty run so two neighbours can share an SGR. Only adjust
        // newly selected colors; never move a color already used by earlier cells.
        struct Run { EncodedCell cell; int col, len, tol; } pending{};
        auto flush = [&](const Run& next) {
            if (!pending.len) return;
            auto [cell, col, len, tol] = pending;
            const bool adjacent = next.len && next.col == col + len;
            const bool solid = cell.mask == 0;
            position(col);
            if (!solid) {
                const int keep = near_color(cell.fg, last_fg, tol) + near_color(cell.bg, last_bg, tol);
                const int flip = near_color(cell.fg, last_bg, tol) + near_color(cell.bg, last_fg, tol);
                if (flip > keep) {
                    std::swap(cell.fg, cell.bg);
                    cell.mask ^= 15;
                }
            }
            auto select = [&](Color c, Color active, Color other) {
                if (near_color(c, active, tol)) return active;
                if (!adjacent || !tol || !next.tol || adaptive_encode_level >= 2) return c;
                // Each channel midpoint lies inside both tolerance intervals.
                auto share = [&](Color target) {
                    return !near_color(target, other, next.tol) &&
                           near_color(c, target, 2 * std::min(tol, next.tol));
                };
                Color target = next.cell.bg;
                if (!share(target)) {
                    if (!next.cell.mask || !share(next.cell.fg)) return c;
                    target = next.cell.fg;
                }
                if (near_color(c, target, next.tol)) return c;
                return (c & target) + (((c ^ target) & 0xfefefeu) >> 1);
            };
            if (solid && len <= 7 && !near_color(cell.bg, last_bg, tol) && near_color(cell.bg, last_fg, tol)) {
                cell = {last_fg, 0, 15};
            } else {
                cell.bg = select(cell.bg, last_bg, last_fg);
                if (!solid) {
                    cell.fg = select(cell.fg, last_fg, cell.bg);
                    emit_fg_bg(cell.fg, cell.bg);
                } else if (adjacent && !next.cell.mask && next.len == 1 && cell.bg != last_bg &&
                           !near_color(next.cell.bg, cell.bg, next.tol) && !near_color(next.cell.bg, last_fg, next.tol)) {
                    // One combined SGR + space + full block costs the same bytes
                    // as two background changes, but needs only one command.
                    emit_fg_bg(next.cell.bg, cell.bg);
                } else {
                    emit_bg(cell.bg);
                }
            }
            if (!cell.mask) write_spans_raw(dst, len);
            else for (int k = 0; k < len; ++k) {
                std::memcpy(dst, kQuadGlyphs[cell.mask], 4);
                dst += 3;
            }
            cursor = col + len;
            if (use_cell_cache) std::fill_n(prev_cells.data() + row_cell_off + col, len, cell);
        };
        auto queue = [&](EncodedCell cell, int col, int len, int tol) {
            const Run next{cell, col, len, tol};
            flush(next);
            pending = next;
        };
        auto emit_solid_cells_tol = [&](Color c, int col_begin, int run, int tol) {
            const EncodedCell cell{0, c, 0};
            if (full || !use_cell_cache) {
                queue(cell, col_begin, run, tol);
                return;
            }
            const int end = col_begin + run;
            int first = col_begin;
            for (int col = col_begin; col < end; ++col) {
                const auto& old = prev_cells[row_cell_off + col];
                if (!cell_is_solid(old) || !near_color(cell_solid_color(old), c, tol)) continue;
                if (first < col) queue(cell, first, col - first, tol);
                first = col + 1;
            }
            if (first < end) queue(cell, first, end - first, tol);
        };
        auto emit_pair = [&](int col, Color fg, Color bg, int mask, int tol) {
            const EncodedCell cell{fg, bg, (uint8_t)mask};
            if (!full && use_cell_cache && cell_matches_tol(cell, prev_cells[row_cell_off + col], tol)) return;
            queue(cell, col, 1, tol);
        };
        auto emit_quad_ex = [&](int col, Color c0, Color c1, Color c2, Color c3, int enc_level, int tol) {
            if (enc_level >= 2) {
                emit_solid_cells_tol(avg4_color(c0, c1, c2, c3), col, 1, tol);
                return;
            }
            const int solid_tol = (enc_level == 1)
                ? std::max(24, tol * 3)
                : (tol > 0 ? std::min(18, tol * 2 + 2) : 0);
            if (enc_level == 1) {
                Color fg = pack_avg((int)((c0 >> 16) & 0xFF) + (int)((c1 >> 16) & 0xFF),
                                    (int)((c0 >> 8) & 0xFF) + (int)((c1 >> 8) & 0xFF),
                                    (int)(c0 & 0xFF) + (int)(c1 & 0xFF), 2);
                Color bg = pack_avg((int)((c2 >> 16) & 0xFF) + (int)((c3 >> 16) & 0xFF),
                                    (int)((c2 >> 8) & 0xFF) + (int)((c3 >> 8) & 0xFF),
                                    (int)(c2 & 0xFF) + (int)(c3 & 0xFF), 2);
                int mask = 3; // 0011: top two pixels (▀)
                if (fg == bg || (solid_tol && near_color(fg, bg, solid_tol))) {
                    emit_solid_cells_tol(avg4_color(c0, c1, c2, c3), col, 1, tol);
                    return;
                }
                emit_pair(col, fg, bg, mask, tol);
                return;
            }
            const auto [fg, bg, mask] = exact_quad(c0, c1, c2, c3);
            if (!mask) {
                emit_solid_cells_tol(bg, col, 1, tol);
                return;
            }
            if (solid_tol && near_color(fg, bg, solid_tol)) {
                emit_solid_cells_tol(avg4_color(c0, c1, c2, c3), col, 1, tol);
                return;
            }
            emit_pair(col, fg, bg, mask, tol);
        };
        auto emit_quad = [&](int col, Color c0, Color c1, Color c2, Color c3) {
            emit_quad_ex(col, c0, c1, c2, c3, adaptive_encode_level, tolerance);
        };
        auto emit_solid_cells = [&](Color c, int col_begin, int run) {
            emit_solid_cells_tol(c, col_begin, run, tolerance);
        };
        auto dirty_mask = [&](int start, int count) {
            uint32_t bits = 0;
            int k = 0;
#if RENDER_ENGINE_HAS_AVX2
            const __m256i limit = _mm256_set1_epi8((char)std::min(thresh, 255));
            for (; k + 4 <= count; k += 4) {
                const int px = 2 * (start + k);
                auto delta = [&](const Color* row, const Color* old) {
                    const auto a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + px));
                    const auto b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(old + px));
                    if (thresh == 0) return _mm256_xor_si256(a, b);
                    const auto d = _mm256_or_si256(_mm256_subs_epu8(a,b), _mm256_subs_epu8(b,a));
                    return _mm256_subs_epu8(d, limit);
                };
                const auto d = _mm256_or_si256(delta(top, old_top), delta(bottom, old_bottom));
                const auto same = _mm256_cmpeq_epi64(d, _mm256_setzero_si256());
                bits |= (uint32_t(15 ^ _mm256_movemask_pd(_mm256_castsi256_pd(same))) << k);
            }
#endif
            for (; k < count; ++k) {
                const int px = 2 * (start + k);
                const bool same = thresh == 0
                    ? load_u64_unaligned(top+px) == load_u64_unaligned(old_top+px) &&
                      load_u64_unaligned(bottom+px) == load_u64_unaligned(old_bottom+px)
                    : near_color(top[px], old_top[px], thresh) && near_color(top[px+1], old_top[px+1], thresh) &&
                      near_color(bottom[px], old_bottom[px], thresh) && near_color(bottom[px+1], old_bottom[px+1], thresh);
                if (!same) bits |= 1u << k;
            }
            return bits;
        };
        auto span = [&](int first, int end) {
            for (int col = first; col < end;) {
                const int px = 2 * col;
                const Color a = top[px], b = top[px+1], c = bottom[px], d = bottom[px+1];
                if ((a ^ b) | (a ^ c) | (a ^ d)) {
                    emit_quad(col, a, b, c, d);
                    ++col;
                } else {
                    const int begin = col++;
                    const uint64_t pair = uint64_t(a) * 0x100000001ULL;
                    while (col < end && load_u64_unaligned(top+col*2) == pair &&
                           load_u64_unaligned(bottom+col*2) == pair) ++col;
                    emit_solid_cells(a, begin, col - begin);
                }
            }
            if (!full && thresh > 0) {
                // Suppressed differences must accumulate against the last submitted frame.
                const size_t bytes = (size_t)(end-first) * 2 * sizeof(Color);
                std::memcpy(old_top + 2*first, top + 2*first, bytes);
                std::memcpy(old_bottom + 2*first, bottom + 2*first, bytes);
            }
        };
        if (row_ov_now || row_ov_prev) {
            for (int col = 0; col < cols; ++col) {
                const int px = 2 * col;
                const Color o0 = row_ov_now ? ov_top[px] : 0u;
                const Color o1 = row_ov_now ? ov_top[px + 1] : 0u;
                const Color o2 = row_ov_now ? ov_bot[px] : 0u;
                const Color o3 = row_ov_now ? ov_bot[px + 1] : 0u;
                const Color p0 = (row_ov_prev && old_ov_top) ? old_ov_top[px] : 0u;
                const Color p1 = (row_ov_prev && old_ov_top) ? old_ov_top[px + 1] : 0u;
                const Color p2 = (row_ov_prev && old_ov_bot) ? old_ov_bot[px] : 0u;
                const Color p3 = (row_ov_prev && old_ov_bot) ? old_ov_bot[px + 1] : 0u;
                const bool ov_same = (o0 == p0 && o1 == p1 && o2 == p2 && o3 == p3);
                const bool sc_same = (!full && !resharpen && old_top) && (thresh == 0
                    ? (load_u64_unaligned(top + px) == load_u64_unaligned(old_top + px) &&
                       load_u64_unaligned(bottom + px) == load_u64_unaligned(old_bottom + px))
                    : (near_color(top[px], old_top[px], thresh) && near_color(top[px + 1], old_top[px + 1], thresh) &&
                       near_color(bottom[px], old_bottom[px], thresh) && near_color(bottom[px + 1], old_bottom[px + 1], thresh)));
                if (!full && !resharpen && ov_same && sc_same)
                    continue;
                const Color a = top[px], b = top[px + 1], c = bottom[px], d = bottom[px + 1];
                if ((o0 | o1 | o2 | o3) & 0xFF000000u) {
                    const Color f0 = (o0 & 0xFF000000u) ? (o0 & 0xFFFFFFu) : a;
                    const Color f1 = (o1 & 0xFF000000u) ? (o1 & 0xFFFFFFu) : b;
                    const Color f2 = (o2 & 0xFF000000u) ? (o2 & 0xFFFFFFu) : c;
                    const Color f3 = (o3 & 0xFF000000u) ? (o3 & 0xFFFFFFu) : d;
                    emit_quad_ex(col, f0, f1, f2, f3, 0, 0);
                } else {
                    emit_quad(col, a, b, c, d);
                }
                if (!full && thresh > 0 && old_top) {
                    old_top[px] = a; old_top[px + 1] = b;
                    old_bottom[px] = c; old_bottom[px + 1] = d;
                }
            }
        } else if (full || resharpen) {
            span(0, cols);
        } else {
            int begin = -1;
            for (int col = 0; col < cols; col += 32) {
                const int count = std::min(32, cols - col);
                uint32_t dirty = dirty_mask(col, count);
                if (begin >= 0 && !(dirty & 1u)) { span(begin, col); begin = -1; }
                while (dirty) {
                    const int bit = std::countr_zero(dirty);
                    if (begin < 0) begin = col + bit;
                    const int end = bit + std::countr_one(dirty >> bit);
                    if (end == count) break;
                    span(begin, col + end);
                    begin = -1;
                    dirty &= ~0u << end;
                }
            }
            if (begin >= 0) span(begin, cols);
        }
        flush(Run{});
        if (old_top && (full || thresh == 0))
            std::memcpy(old_top, top, (size_t)w * 2 * sizeof(Color));
        if (old_ov_top && (full || row_ov_now || row_ov_prev)) {
            if (row_ov_now)
                std::memcpy(old_ov_top, ov_top, (size_t)w * 2 * sizeof(Color));
            else if (row_ov_prev)
                std::memset(old_ov_top, 0, (size_t)w * 2 * sizeof(Color));
        }
        if ((size_t)y < prev_overlay_row_active.size())
            prev_overlay_row_active[(size_t)y] = row_ov_now ? 1 : 0;
    }
    return (size_t)(dst - base_ptr);
}

void
Screen::draw_band(int y_start, int y_end, bool full, std::string& out) {
    const size_t max_b = draw_band_max_bytes(y_start, y_end);
    if (max_b == 0) {
        out.clear();
        return;
    }
    out.resize(max_b);
    const size_t len = draw_band_raw(y_start, y_end, full, out.data());
    out.resize(len);
}

size_t Screen::refine_ansi(size_t max_bytes) {
    const int cols = width / 2, rows = height / 2;
    const size_t count = (size_t)cols * rows;
    if (protocol != TerminalProtocol::Ansi || prev_protocol != protocol || adaptive_encode_level ||
        cols <= 0 || rows <= 0 || count > (1u << 30) || width != prev_width || prev_cells.size() != count ||
        buffer.size() != (size_t)width * height || prev_buffer.size() != buffer.size() || max_bytes < 80)
        return 0;
    const size_t initial = output_buf.size();
    if (initial && !output_buf.ends_with("\x1b[?2026l")) return 0;
    const bool overlay = has_overlay && overlay_buffer.size() == buffer.size();
    const uint32_t domain = std::bit_ceil((uint32_t)count);
    const uint32_t mask = domain - 1;
    const int shift = std::max(1, int(std::bit_width(mask)) / 2);
    const size_t limit = std::min<size_t>(64, (count + 31) / 32);
    size_t changed = 0, remaining = initial ? max_bytes : max_bytes - 16;
    for (uint32_t probe = 0; probe < std::min(domain, 512u) && changed < limit && remaining >= 64; ++probe) {
        // Odd multipliers and xor-shifts permute the power-of-two domain.
        // Skipping out-of-range indices visits every real cell once per cycle.
        uint32_t id = (refine_cursor++ + 0x9e3779b9u) & mask;
        id = ((id ^ (id >> shift)) * 0x7feb352du) & mask;
        id = ((id ^ (id >> shift)) * 0x846ca68bu) & mask;
        id ^= id >> shift;
        if (id >= count) continue;
        const int row = id / cols, col = id % cols;
        const size_t i = (size_t)row * 2 * width + col * 2, j = i + width;
        if (overlay && ((overlay_buffer[i] | overlay_buffer[i+1] | overlay_buffer[j] | overlay_buffer[j+1]) & 0xff000000u))
            continue;
        const auto exact = exact_quad(buffer[i], buffer[i+1], buffer[j], buffer[j+1]);
        auto& old = prev_cells[id];
        const bool same = exact.mask == 0
            ? ((old.mask == 0 && old.bg == exact.bg) || (old.mask == 15 && old.fg == exact.bg))
            : (old == exact || (old.mask == (exact.mask ^ 15) && old.bg == exact.fg && old.fg == exact.bg));
        if (!same) {
            char seq[64];
            char* dst = seq;
            write_ansi_position(dst, row, col, -1);
            if (exact.mask) {
                std::memcpy(dst, "\x1b[38;2;", 7); dst += 7;
                write_rgb_raw(dst, exact.fg, true);
                std::memcpy(dst, "48;2;", 5); dst += 5;
            } else {
                std::memcpy(dst, "\x1b[48;2;", 7); dst += 7;
            }
            write_rgb_raw(dst, exact.bg);
            if (exact.mask) { std::memcpy(dst, kQuadGlyphs[exact.mask], 3); dst += 3; }
            else *dst++ = ' ';
            if (!changed) {
                if (initial) output_buf.resize(initial - 8);
                else output_buf.append("\x1b[?2026h");
            }
            output_buf.append(seq, size_t(dst - seq));
            remaining -= size_t(dst - seq);
            old = exact;
            ++changed;
        }
        // The temporal threshold may have skipped these pixels entirely.
        prev_buffer[i] = buffer[i]; prev_buffer[i+1] = buffer[i+1];
        prev_buffer[j] = buffer[j]; prev_buffer[j+1] = buffer[j+1];
    }
    if (changed) output_buf.append("\x1b[?2026l");
    return output_buf.size() - initial;
}

bool
Screen::prepare_draw(bool* out_clear) {
    // Equal pixel counts need not imply equal row strides after a resize.
    const size_t pc = (size_t)width * (size_t)height;
    const bool need_clear = prev_width != width || prev_buffer.size() != pc || prev_tolerance != ansi_tolerance;
    const bool full = need_clear || prev_protocol != protocol;
    if (out_clear) *out_clear = need_clear;
    prev_tolerance = ansi_tolerance;
    prev_protocol = protocol;
    prev_width = width;
    if (full) {
        prev_buffer.resize(pc);
        if (protocol == TerminalProtocol::Ansi)
            prev_cells.assign((size_t)(width / 2) * (size_t)(height / 2), EncodedCell{});
        else
            prev_cells.clear();
        prev_overlay_buffer.clear();
        prev_overlay_row_active.clear();
        prev_has_overlay = false;
    }
    if (has_overlay || prev_has_overlay) {
        if (prev_overlay_buffer.size() != pc) prev_overlay_buffer.assign(pc, 0);
        const size_t rows = (size_t)(height / 2);
        if (prev_overlay_row_active.size() != rows) prev_overlay_row_active.assign(rows, 0);
    }
    return full;
}

bool
Screen::apply_terminal_scroll(int d_cols, int d_rows, std::string& out_prefix) {
    out_prefix.clear();
    if (d_cols == 0 && d_rows == 0) return false;
    if (protocol != TerminalProtocol::Ansi &&
        protocol != TerminalProtocol::AnsiHalf &&
        protocol != TerminalProtocol::AnsiFull)
        return false;
    const size_t pc = (size_t)width * (size_t)height;
    if (prev_width != width || prev_buffer.size() != pc || buffer.size() != pc ||
        prev_tolerance != ansi_tolerance || prev_protocol != protocol)
        return false;
    const int cw = (protocol == TerminalProtocol::Ansi) ? 2 : 1;
    const int ch = (protocol == TerminalProtocol::AnsiFull) ? 1 : 2;
    const int cols = width / cw;
    const int rows = height / ch;
    if (cols < 4 || rows < 4 || std::abs(d_cols) >= cols / 2 || std::abs(d_rows) >= rows / 2)
        return false;

    char seq[32];
    out_prefix.append("\x1b[0m");
    if (d_rows < 0) {
        int len = std::snprintf(seq, sizeof(seq), "\x1b[%dS", -d_rows); // Scroll Up
        out_prefix.append(seq, (size_t)len);
    } else if (d_rows > 0) {
        int len = std::snprintf(seq, sizeof(seq), "\x1b[%dT", d_rows); // Scroll Down
        out_prefix.append(seq, (size_t)len);
    }
    if (d_cols != 0) {
        const int r0 = std::max(0, d_rows);
        const int r1 = std::min(rows, rows + d_rows);
        const char op = (d_cols < 0) ? 'P' : '@'; // DCH (shift left) / ICH (shift right)
        const int mag = std::abs(d_cols);
        for (int r = r0; r < r1; ++r) {
            int len = std::snprintf(seq, sizeof(seq), "\x1b[%d;1H\x1b[%d%c", r + 1, mag, op);
            out_prefix.append(seq, (size_t)len);
        }
    }

    // Shift prev_buffer pixels and prev_cells identically, invalidating newly exposed borders.
    const int dx_px = d_cols * cw;
    const int dy_px = d_rows * ch;
    std::vector<Color> next_prev(pc);
    for (int y = 0; y < height; ++y) {
        const int sy = y - dy_px;
        Color* dst_row = next_prev.data() + (size_t)y * (size_t)width;
        const Color* cur_row = buffer.data() + (size_t)y * (size_t)width;
        if (sy < 0 || sy >= height) {
            for (int x = 0; x < width; ++x) dst_row[x] = cur_row[x] ^ 0xFFFFFFu;
            continue;
        }
        const Color* src_row = prev_buffer.data() + (size_t)sy * (size_t)width;
        for (int x = 0; x < width; ++x) {
            const int sx = x - dx_px;
            dst_row[x] = (sx >= 0 && sx < width) ? src_row[sx] : (cur_row[x] ^ 0xFFFFFFu);
        }
    }
    prev_buffer.swap(next_prev);

    if (prev_cells.size() == (size_t)cols * (size_t)rows) {
        std::vector<EncodedCell> next_cells((size_t)cols * (size_t)rows);
        for (int r = 0; r < rows; ++r) {
            const int sr = r - d_rows;
            if (sr < 0 || sr >= rows) continue;
            for (int c = 0; c < cols; ++c) {
                const int sc = c - d_cols;
                if (sc >= 0 && sc < cols)
                    next_cells[(size_t)r * (size_t)cols + (size_t)c] =
                        prev_cells[(size_t)sr * (size_t)cols + (size_t)sc];
            }
        }
        prev_cells.swap(next_cells);
    }

    // Shift the previously presented Overlay plane cleanly along with the terminal scroll,
    // so stale scrolled UI smears are cleared and stationary UI redraws crisply in place.
    if (prev_has_overlay && prev_overlay_buffer.size() == pc) {
        std::vector<Color> next_ov(pc, 0);
        std::vector<uint8_t> next_ov_rows((size_t)rows, 0);
        for (int y = 0; y < height; ++y) {
            const int sy = y - dy_px;
            if (sy < 0 || sy >= height) continue;
            const Color* src_row = prev_overlay_buffer.data() + (size_t)sy * (size_t)width;
            Color* dst_row = next_ov.data() + (size_t)y * (size_t)width;
            bool row_active = false;
            for (int x = 0; x < width; ++x) {
                const int sx = x - dx_px;
                const Color v = (sx >= 0 && sx < width) ? src_row[sx] : 0u;
                dst_row[x] = v;
                if (v) row_active = true;
            }
            if (row_active && (size_t)(y / ch) < next_ov_rows.size())
                next_ov_rows[(size_t)(y / ch)] = 1;
        }
        prev_overlay_buffer.swap(next_ov);
        prev_overlay_row_active.swap(next_ov_rows);
    }
    return true;
}

Screen::MotionFlowStats
Screen::estimate_motion_flow(const Mat4& view_xform,
                             float src_fx, float src_fy,
                             float dst_fx, float dst_fy,
                             int dst_w, int dst_h,
                             int cell_w, int cell_h) const {
    MotionFlowStats stats{};
    if (width <= 0 || height <= 0 || dst_w <= 0 || dst_h <= 0 ||
        src_fx <= 0.0f || src_fy <= 0.0f || dst_fx <= 0.0f || dst_fy <= 0.0f ||
        cell_w <= 0 || cell_h <= 0 || z_buffer.size() != (size_t)width * (size_t)height)
        return stats;

    constexpr int GX = 16, GY = 8;
    float dxs[GX * GY];
    float dys[GX * GY];
    int n = 0;
    double speed_sum = 0.0;
    const float sx_scale = (float)dst_w / (float)width;
    const float sy_scale = (float)dst_h / (float)height;
    const float inv_cw = 1.0f / (float)cell_w;
    const float inv_ch = 1.0f / (float)cell_h;

    for (int gy = 0; gy < GY; ++gy) {
        const int y = (height * (gy * 2 + 1)) / (GY * 2);
        for (int gx = 0; gx < GX; ++gx) {
            const int x = (width * (gx * 2 + 1)) / (GX * 2);
            const float iz = z_buffer[(size_t)y * (size_t)width + (size_t)x];
            Vec4 p;
            if (iz > 0.0f) {
                const float z = 1.0f / iz;
                const float vx = ((float)x + 0.5f - (float)width * 0.5f) * z / src_fx;
                const float vy = ((float)height * 0.5f - (float)y - 0.5f) * z / src_fy;
                p = view_xform * Vec4(vx, vy, z, 1.0f);
            } else {
                const float vx = ((float)x + 0.5f - (float)width * 0.5f) / src_fx;
                const float vy = ((float)height * 0.5f - (float)y - 0.5f) / src_fy;
                p = view_xform * Vec4(vx, vy, 1.0f, 0.0f);
            }
            if (!(p.z > 1e-4f)) continue;
            const float u = (float)dst_w * 0.5f + dst_fx * p.x / p.z;
            const float v = (float)dst_h * 0.5f - dst_fy * p.y / p.z;
            if (!std::isfinite(u) || !std::isfinite(v)) continue;
            const float cur_x = ((float)x + 0.5f) * sx_scale;
            const float cur_y = ((float)y + 0.5f) * sy_scale;
            const float dx = u - cur_x;
            const float dy = v - cur_y;
            dxs[n] = dx;
            dys[n] = dy;
            speed_sum += std::hypotf(dx * inv_cw, dy * inv_ch);
            ++n;
        }
    }
    if (n == 0) return stats;
    stats.mean_speed_cells = (float)(speed_sum / (double)n);

    std::vector<float> sx(dxs, dxs + n);
    std::vector<float> sy(dys, dys + n);
    std::nth_element(sx.begin(), sx.begin() + n / 2, sx.end());
    std::nth_element(sy.begin(), sy.begin() + n / 2, sy.end());
    stats.med_dx_px = sx[(size_t)n / 2];
    stats.med_dy_px = sy[(size_t)n / 2];

    int agree = 0;
    const float tol_x = 1.5f * (float)cell_w;
    const float tol_y = 1.5f * (float)cell_h;
    for (int i = 0; i < n; ++i) {
        if (std::fabs(dxs[i] - stats.med_dx_px) <= tol_x &&
            std::fabs(dys[i] - stats.med_dy_px) <= tol_y)
            ++agree;
    }
    stats.consensus = (float)agree / (float)n;
    return stats;
}

void
Screen::draw_kitty() {
    if (width <= 0 || height <= 0 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const size_t pc = buffer.size();
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto ov_same = [&]() {
        if (ov_cur != ov_prev) return false;
        if (!ov_cur) return true;
        return std::memcmp(overlay_buffer.data(), prev_overlay_buffer.data(), pc * sizeof(Color)) == 0;
    };
    if (!full && std::memcmp(buffer.data(), prev_buffer.data(), pc * sizeof(Color)) == 0 && ov_same()) {
        output_buf.clear();
        return;
    }
    std::memcpy(prev_buffer.data(), buffer.data(), pc * sizeof(Color));
    if (ov_cur && prev_overlay_buffer.size() == pc)
        std::memcpy(prev_overlay_buffer.data(), overlay_buffer.data(), pc * sizeof(Color));
    else if (!prev_overlay_buffer.empty())
        std::fill(prev_overlay_buffer.begin(), prev_overlay_buffer.end(), 0);
    prev_has_overlay = ov_cur;

    // Pack 0x00RRGGBB -> tightly packed 24-bit RGB bytes (compositing Overlay over Scene)
    const size_t rgb_bytes = pc * 3u;
    if (draw_scratch.size() < rgb_bytes) draw_scratch.resize(rgb_bytes);
    uint8_t* dst = (uint8_t*)draw_scratch.data();
    for (size_t i = 0; i < pc; ++i) {
        const Color ov = ov_cur ? overlay_buffer[i] : 0u;
        Color c = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : buffer[i];
        dst[i * 3 + 0] = (uint8_t)((c >> 16) & 0xFF);
        dst[i * 3 + 1] = (uint8_t)((c >> 8) & 0xFF);
        dst[i * 3 + 2] = (uint8_t)(c & 0xFF);
    }

    static constexpr char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const size_t b64_len = ((rgb_bytes + 2u) / 3u) * 4u;
    constexpr size_t CHUNK = 4096u;
    output_buf.clear();
    output_buf.reserve(b64_len + (b64_len / CHUNK + 2u) * 32u + 64u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : "\x1b[?2026h\x1b[H");

    // Encode Base64 in 4096-byte chunks (3072 raw bytes -> 4096 Base64 chars)
    constexpr size_t RAW_PER_CHUNK = 3072u;
    char hdr[64];
    size_t off = 0;
    bool first = true;
    while (off < rgb_bytes) {
        const size_t take = std::min(RAW_PER_CHUNK, rgb_bytes - off);
        const bool more = (off + take) < rgb_bytes;
        int hlen = 0;
        if (first) {
            hlen = std::snprintf(hdr, sizeof(hdr), "\x1b_Ga=T,f=24,s=%d,v=%d,i=1,C=1,q=2,m=%d;",
                                 width, height, more ? 1 : 0);
            first = false;
        } else {
            hlen = std::snprintf(hdr, sizeof(hdr), "\x1b_Gm=%d;", more ? 1 : 0);
        }
        output_buf.append(hdr, (size_t)hlen);
        for (size_t i = 0; i < take; i += 3) {
            uint32_t v = (uint32_t)dst[off + i] << 16;
            if (i + 1 < take) v |= (uint32_t)dst[off + i + 1] << 8;
            if (i + 2 < take) v |= (uint32_t)dst[off + i + 2];
            char quad[4] = {
                b64[(v >> 18) & 63],
                b64[(v >> 12) & 63],
                (i + 1 < take) ? b64[(v >> 6) & 63] : '=',
                (i + 2 < take) ? b64[v & 63] : '='
            };
            output_buf.append(quad, 4);
        }
        output_buf.append("\x1b\\");
        off += take;
    }
    output_buf.append("\x1b[?2026l");
}

void
Screen::draw_sixel() {
    if (width <= 0 || height <= 0 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const size_t pc = (size_t)width * (size_t)height;
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto ov_same = [&]() {
        if (ov_cur != ov_prev) return false;
        if (!ov_cur) return true;
        return std::memcmp(overlay_buffer.data(), prev_overlay_buffer.data(), pc * sizeof(Color)) == 0;
    };
    if (!full && std::memcmp(buffer.data(), prev_buffer.data(), pc * sizeof(Color)) == 0 && ov_same()) {
        output_buf.clear();
        return;
    }
    std::memcpy(prev_buffer.data(), buffer.data(), pc * sizeof(Color));
    if (ov_cur && prev_overlay_buffer.size() == pc)
        std::memcpy(prev_overlay_buffer.data(), overlay_buffer.data(), pc * sizeof(Color));
    else if (!prev_overlay_buffer.empty())
        std::fill(prev_overlay_buffer.begin(), prev_overlay_buffer.end(), 0);
    prev_has_overlay = ov_cur;

    // Adaptive 256-color Median-Cut quantization over 5:5:5 RGB histogram + 4x4 Bayer dither.
    if (draw_scratch.size() < pc) draw_scratch.resize(pc);
    uint8_t* qidx = (uint8_t*)draw_scratch.data();

    struct HistBin { uint16_t rgb555; uint32_t count; };
    std::vector<uint32_t> hist(32768, 0);
    for (size_t i = 0; i < pc; ++i) {
        const Color ov = ov_cur ? overlay_buffer[i] : 0u;
        Color c = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : buffer[i];
        uint16_t k = (uint16_t)((((c >> 19) & 31u) << 10) | (((c >> 11) & 31u) << 5) | ((c >> 3) & 31u));
        hist[k]++;
    }

    std::vector<HistBin> bins;
    bins.reserve(1024);
    for (uint32_t k = 0; k < 32768; ++k) {
        if (hist[k]) bins.push_back({ (uint16_t)k, hist[k] });
    }

    struct ColorBox { size_t begin, end; uint32_t pop; uint8_t r_span, g_span, b_span; };
    auto make_box = [&](size_t begin, size_t end) -> ColorBox {
        uint8_t rmin = 31, rmax = 0, gmin = 31, gmax = 0, bmin = 31, bmax = 0;
        uint32_t pop = 0;
        for (size_t i = begin; i < end; ++i) {
            uint16_t k = bins[i].rgb555;
            uint8_t r = (uint8_t)((k >> 10) & 31), g = (uint8_t)((k >> 5) & 31), b = (uint8_t)(k & 31);
            rmin = std::min(rmin, r); rmax = std::max(rmax, r);
            gmin = std::min(gmin, g); gmax = std::max(gmax, g);
            bmin = std::min(bmin, b); bmax = std::max(bmax, b);
            pop += bins[i].count;
        }
        return { begin, end, pop, (uint8_t)(rmax - rmin), (uint8_t)(gmax - gmin), (uint8_t)(bmax - bmin) };
    };

    std::vector<ColorBox> boxes;
    boxes.reserve(256);
    if (!bins.empty()) boxes.push_back(make_box(0, bins.size()));
    while (boxes.size() < 256) {
        int best = -1;
        uint64_t best_score = 0;
        for (size_t i = 0; i < boxes.size(); ++i) {
            const auto& bx = boxes[i];
            if (bx.end - bx.begin < 2) continue;
            uint8_t mspan = std::max({ bx.r_span, bx.g_span, bx.b_span });
            uint64_t score = (uint64_t)mspan * (uint64_t)bx.pop;
            if (score > best_score) { best_score = score; best = (int)i; }
        }
        if (best < 0) break;
        ColorBox bx = boxes[(size_t)best];
        int axis = 0;
        if (bx.g_span >= bx.r_span && bx.g_span >= bx.b_span) axis = 1;
        else if (bx.b_span >= bx.r_span && bx.b_span >= bx.g_span) axis = 2;
        std::sort(bins.begin() + (ptrdiff_t)bx.begin, bins.begin() + (ptrdiff_t)bx.end,
                  [axis](const HistBin& a, const HistBin& b) {
                      int shift = (axis == 0) ? 10 : (axis == 1 ? 5 : 0);
                      return ((a.rgb555 >> shift) & 31) < ((b.rgb555 >> shift) & 31);
                  });
        uint32_t half = bx.pop / 2, acc = 0;
        size_t mid = bx.begin + 1;
        for (size_t i = bx.begin; i + 1 < bx.end; ++i) {
            acc += bins[i].count;
            mid = i + 1;
            if (acc >= half) break;
        }
        boxes[(size_t)best] = make_box(bx.begin, mid);
        boxes.push_back(make_box(mid, bx.end));
    }

    const int pal_count = (int)boxes.size();
    uint8_t pal_r[256]{}, pal_g[256]{}, pal_b[256]{};
    std::vector<int16_t> lut(32768, -1);
    for (int p = 0; p < pal_count; ++p) {
        uint64_t sr = 0, sg = 0, sb = 0, sp = 0;
        for (size_t i = boxes[(size_t)p].begin; i < boxes[(size_t)p].end; ++i) {
            uint16_t k = bins[i].rgb555;
            uint32_t c = bins[i].count;
            uint8_t r8 = (uint8_t)(((k >> 10) & 31) * 255 / 31);
            uint8_t g8 = (uint8_t)(((k >> 5) & 31) * 255 / 31);
            uint8_t b8 = (uint8_t)((k & 31) * 255 / 31);
            sr += (uint64_t)r8 * c;
            sg += (uint64_t)g8 * c;
            sb += (uint64_t)b8 * c;
            sp += c;
            lut[k] = (int16_t)p;
        }
        if (sp > 0) {
            pal_r[p] = (uint8_t)(sr / sp);
            pal_g[p] = (uint8_t)(sg / sp);
            pal_b[p] = (uint8_t)(sb / sp);
        }
    }

    static constexpr int bayer4[4][4] = {
        { -7,  1, -5,  3 },
        {  5, -3,  7, -1 },
        { -4,  4, -6,  2 },
        {  8,  0,  6, -2 }
    };
    for (int y = 0; y < height; ++y) {
        const Color* row = buffer.data() + (size_t)y * (size_t)width;
        const Color* ov_row = ov_cur ? overlay_buffer.data() + (size_t)y * (size_t)width : nullptr;
        uint8_t* qrow = qidx + (size_t)y * (size_t)width;
        const int* brow = bayer4[y & 3];
        for (int x = 0; x < width; ++x) {
            const Color ov = ov_row ? ov_row[x] : 0u;
            Color c = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : row[x];
            int d = brow[x & 3];
            int r = std::clamp((int)((c >> 16) & 0xFF) + d, 0, 255);
            int g = std::clamp((int)((c >> 8) & 0xFF) + d, 0, 255);
            int b = std::clamp((int)(c & 0xFF) + d, 0, 255);
            uint16_t dk = (uint16_t)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
            int16_t pid = lut[dk];
            if (pid < 0) {
                uint16_t sk = (uint16_t)((((c >> 19) & 31u) << 10) | (((c >> 11) & 31u) << 5) | ((c >> 3) & 31u));
                pid = lut[sk];
                if (pid < 0) pid = 0;
            }
            qrow[x] = (uint8_t)pid;
        }
    }

    output_buf.clear();
    output_buf.reserve(pc / 2 + 4096u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : "\x1b[?2026h\x1b[H");
    char hdr[64];
    int hlen = std::snprintf(hdr, sizeof(hdr), "\x1bP0;1;0q\"1;1;%d;%d", width, height);
    output_buf.append(hdr, (size_t)hlen);

    for (int idx = 0; idx < pal_count; ++idx) {
        int r100 = ((int)pal_r[idx] * 100 + 127) / 255;
        int g100 = ((int)pal_g[idx] * 100 + 127) / 255;
        int b100 = ((int)pal_b[idx] * 100 + 127) / 255;
        int plen = std::snprintf(hdr, sizeof(hdr), "#%d;2;%d;%d;%d", idx, r100, g100, b100);
        output_buf.append(hdr, (size_t)plen);
    }

    std::vector<uint8_t> band_masks((size_t)width);
    for (int y0 = 0; y0 < height; y0 += 6) {
        const int bh = std::min(6, height - y0);
        bool band_used[256]{};
        for (int dy = 0; dy < bh; ++dy) {
            const uint8_t* row = qidx + (size_t)(y0 + dy) * (size_t)width;
            for (int x = 0; x < width; ++x) band_used[row[x]] = true;
        }
        bool first_color = true;
        for (int idx = 0; idx < pal_count; ++idx) {
            if (!band_used[idx]) continue;
            if (!first_color) output_buf.push_back('$');
            first_color = false;
            int clen = std::snprintf(hdr, sizeof(hdr), "#%d", idx);
            output_buf.append(hdr, (size_t)clen);

            int last_nonzero = -1;
            for (int x = 0; x < width; ++x) {
                uint8_t m = 0;
                for (int dy = 0; dy < bh; ++dy) {
                    if (qidx[(size_t)(y0 + dy) * (size_t)width + (size_t)x] == idx)
                        m |= (uint8_t)(1u << dy);
                }
                band_masks[(size_t)x] = m;
                if (m) last_nonzero = x;
            }
            if (last_nonzero < 0) continue;
            int x = 0;
            while (x <= last_nonzero) {
                uint8_t m = band_masks[(size_t)x];
                int run = 1;
                while (x + run <= last_nonzero && band_masks[(size_t)(x + run)] == m) ++run;
                char ch = (char)(63 + m);
                if (run >= 4) {
                    int rlen = std::snprintf(hdr, sizeof(hdr), "!%d%c", run, ch);
                    output_buf.append(hdr, (size_t)rlen);
                } else {
                    output_buf.append((size_t)run, ch);
                }
                x += run;
            }
        }
        if (y0 + 6 < height) output_buf.push_back('-');
    }
    output_buf.append("\x1b\\\x1b[?2026l");
}

void Screen::draw_ansi_half() { draw_ansi_blocks<true>(); }
void Screen::draw_ansi_full() { draw_ansi_blocks<false>(); }

template<bool Half>
void Screen::draw_ansi_blocks() {
    constexpr int step = Half ? 2 : 1;
    const size_t pc = (size_t)width * height;
    if (width < 1 || height < step || buffer.size() != pc) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const int rows = height / step;
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto close_rgb = [](Color a, Color b, int lim) {
        if (a == b) return true;
        if (!lim || b > 0xffffffu) return false;
        return std::abs(int(a >> 16) - int(b >> 16)) <= lim &&
               std::abs(int((a >> 8) & 255) - int((b >> 8) & 255)) <= lim &&
               std::abs(int(a & 255) - int(b & 255)) <= lim;
    };
    output_buf.clear();
    output_buf.reserve((size_t)width * rows * (Half ? 16u : 12u) + 64u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : (full ? "\x1b[?2026h\x1b[H" : "\x1b[?2026h"));
    Color last_fg = ~0u, last_bg = ~0u;
    for (int r = 0; r < rows; ++r) {
        const size_t off = (size_t)r * step * width;
        if (!full && !ov_cur && !ov_prev &&
            std::memcmp(buffer.data()+off, prev_buffer.data()+off, (size_t)width * step * sizeof(Color)) == 0)
            continue;
        int cursor = -1;
        for (int c = 0; c < width; ++c) {
            const size_t i = off + c, j = Half ? i + width : i;
            const Color ot = ov_cur ? overlay_buffer[i] : 0;
            const Color ob = ov_cur ? overlay_buffer[j] : 0;
            const Color fg = (ot & 0xff000000u) ? ot & 0xffffffu : buffer[i];
            const Color bg = (ob & 0xff000000u) ? ob & 0xffffffu : buffer[j];
            const int tol = ((ot | ob) & 0xff000000u) ? 0 : ansi_tolerance;
            if (!full && ot == (ov_prev ? prev_overlay_buffer[i] : 0) &&
                ob == (ov_prev ? prev_overlay_buffer[j] : 0) &&
                ((ob & 0xff000000u) || close_rgb(bg, prev_buffer[j], tol)) &&
                (!Half || (ot & 0xff000000u) || close_rgb(fg, prev_buffer[i], tol)))
                continue;
            if (ov_cur || ov_prev) {
                prev_overlay_buffer[i] = ot;
                prev_overlay_buffer[j] = ob;
            }
            // CUP (24 bytes), combined truecolor SGR (36), UTF-8 glyph (3), LUT padding.
            char seq[72];
            char* dst = seq;
            write_ansi_position(dst, r, c, cursor);
            cursor = c + 1;
            const bool solid = !Half || fg == bg;
            const bool change_fg = !solid && !close_rgb(fg, last_fg, tol);
            const bool change_bg = !close_rgb(bg, last_bg, tol);
            if (change_fg) {
                std::memcpy(dst, "\x1b[38;2;", 7); dst += 7;
                write_rgb_raw(dst, fg, change_bg);
                last_fg = fg;
            }
            if (change_bg) {
                if (change_fg) { std::memcpy(dst, "48;2;", 5); dst += 5; }
                else { std::memcpy(dst, "\x1b[48;2;", 7); dst += 7; }
                write_rgb_raw(dst, bg);
                last_bg = bg;
            }
            if (solid) *dst++ = ' ';
            else { std::memcpy(dst, "\xE2\x96\x80", 3); dst += 3; }
            // Compare future deltas against displayed colors, not intermediate approximations.
            prev_buffer[i] = solid ? last_bg : last_fg;
            prev_buffer[j] = last_bg;
            output_buf.append(seq, size_t(dst - seq));
        }
    }
    prev_has_overlay = ov_cur;
    if (!full && output_buf.size() == 8) output_buf.clear();
    else output_buf.append("\x1b[?2026l");
}

void
Screen::draw() {
    if (protocol == TerminalProtocol::AnsiHalf) { draw_ansi_half(); return; }
    if (protocol == TerminalProtocol::AnsiFull) { draw_ansi_full(); return; }
    if (protocol == TerminalProtocol::Kitty) { draw_kitty(); return; }
    if (protocol == TerminalProtocol::Sixel) { draw_sixel(); return; }
    if (width < 2 || height < 2 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    const int rows = height / 2;
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    output_buf = need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : (full ? "\x1b[?2026h\x1b[H" : "\x1b[?2026h");
    const size_t capacity = draw_band_max_bytes(0, rows);
    if (capacity > draw_scratch.size()) draw_scratch.resize(capacity);
    const size_t written = draw_band_raw(0, rows, full, draw_scratch.data());
    prev_encode_level = adaptive_encode_level;
    prev_has_overlay = has_overlay && overlay_buffer.size() == (size_t)width * (size_t)height;
    output_buf.append(draw_scratch.data(), written);
    output_buf.append("\x1b[?2026l");
}
void
Screen::calculate_fps(double ft) {
    static int bc = 0;
    static double bm = 0.0;
    static auto lu = std::chrono::steady_clock::now();
    if (!(ft > 0.0) || !std::isfinite(ft))
        return;
    bm += ft;
    ++bc;
    auto now = std::chrono::steady_clock::now();
    const double dt_disp = std::chrono::duration<double>(now - lu).count();
    if (bc >= 10 || dt_disp >= 0.5) {
        const double avg_ms = bm / (double)bc;
        const double avg = 1000.0 / std::max(1e-6, avg_ms);
        fps = (int)std::lround(avg);
        if (avg < fps_min)
            fps_min = avg;
        if (avg > fps_max)
            fps_max = avg;
        if (dt_disp >= 1.0) {
            char buf[64];
            snprintf(buf, sizeof(buf), "FPS: %.0f/%.0f", fps_min, fps_max);
            fps_display = buf;
            fps_min = 1e9;
            fps_max = 0.0;
            lu = now;
        }
        bm = 0.0;
        bc = 0;
    }
}

// Filter in linear light, then round back to the display-referred sRGB buffer.
Color
Screen::resolve_ssaa(Color a, Color b, Color c, Color d) {
    if (a == b && a == c && a == d)
        return a;
    const auto& lin = PBRTables::get().srgb_to_lin;
    auto channel = [&](int shift) -> Color {
        const float sum = lin[(a >> shift) & 255] + lin[(b >> shift) & 255] +
                          lin[(c >> shift) & 255] + lin[(d >> shift) & 255];
        return (Color)(PBRTables::linear_to_srgb_255(sum * 0.25f) + 0.5f);
    };
    return (channel(16) << 16) | (channel(8) << 8) | channel(0);
}

void
Screen::apply_ssaa() {
    if (width < 2 || height < 2 || buffer.size() != (size_t)width * (size_t)height)
        return;
    const int nw = width / 2, nh = height / 2;
    aa_scratch.resize((size_t)nw * (size_t)nh);
    for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x) {
            const size_t s = (size_t)(x * 2) + (size_t)(y * 2) * (size_t)width;
            aa_scratch[(size_t)y * nw + x] = resolve_ssaa(buffer[s], buffer[s + 1],
                                                        buffer[s + width], buffer[s + width + 1]);
        }
    buffer.swap(aa_scratch);
    z_buffer.assign(buffer.size(), 0);
    width = nw;
    height = nh;
}

void
Screen::apply_fxaa_band(int y_start, int y_end) {
    const int w = width;
    const int h = height;
    if (w <= 0 || h <= 0 || buffer.size() != (size_t)w * (size_t)h || aa_scratch.size() != buffer.size())
        return;
    const Color* src = buffer.data();
    Color* dst = aa_scratch.data();
    auto fast_lum = [](Color c) -> int {
        return (((int)((c >> 16) & 0xFF) * 77 + (int)((c >> 8) & 0xFF) * 150 + (int)(c & 0xFF) * 29) >> 8);
    };
#if RENDER_ENGINE_HAS_AVX2
    const __m256i v_mff = _mm256_set1_epi32(0xFF);
    const __m256i v_c77 = _mm256_set1_epi32(77);
    const __m256i v_c150 = _mm256_set1_epi32(150);
    const __m256i v_c29 = _mm256_set1_epi32(29);
    const __m256i v_c21 = _mm256_set1_epi32(21);
    const __m256i v_c14 = _mm256_set1_epi32(14);
    const __m256i v_c256 = _mm256_set1_epi32(256);
    const __m256i v_c128 = _mm256_set1_epi32(128);
    const __m256 v_f25 = _mm256_set1_ps(2.5f);
    const __m256 v_f1 = _mm256_set1_ps(1.0f);
    const __m256 v_f045 = _mm256_set1_ps(0.45f);
    const __m256 v_f256 = _mm256_set1_ps(256.0f);
    const __m256 v_fhalf = _mm256_set1_ps(0.5f);
    const __m256 v_fzero = _mm256_setzero_ps();
    auto avx2_lum8 = [&](__m256i c) -> __m256i {
        const __m256i r = _mm256_and_si256(_mm256_srli_epi32(c, 16), v_mff);
        const __m256i g = _mm256_and_si256(_mm256_srli_epi32(c, 8), v_mff);
        const __m256i b = _mm256_and_si256(c, v_mff);
        return _mm256_srli_epi32(
            _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(r, v_c77), _mm256_mullo_epi32(g, v_c150)),
                             _mm256_mullo_epi32(b, v_c29)),
            8);
    };
#endif
    const int ys = std::max(0, y_start);
    const int ye = std::min(h, y_end);
    for (int y = ys; y < ye; ++y) {
        const Color* row = src + (size_t)y * (size_t)w;
        Color* out = dst + (size_t)y * (size_t)w;
        if (w <= 2 || y == 0 || y == h - 1) {
            std::memcpy(out, row, (size_t)w * sizeof(Color));
            continue;
        }
        const Color* row_up = row - w;
        const Color* row_dn = row + w;
        out[0] = row[0];
        out[w - 1] = row[w - 1];
        int x = 1;
#if RENDER_ENGINE_HAS_AVX2
        for (; x + 7 < w - 1; x += 8) {
            const __m256i v_cc = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x));
            const __m256i v_cl = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x - 1));
            const __m256i v_cr = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x + 1));
            const __m256i v_ct = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row_up + x));
            const __m256i v_cb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row_dn + x));
            // 4-instruction uniform-region fast skip (sky, flat walls, flat fog)
            const __m256i v_diff = _mm256_or_si256(
                _mm256_or_si256(_mm256_xor_si256(v_cc, v_cl), _mm256_xor_si256(v_cc, v_cr)),
                _mm256_or_si256(_mm256_xor_si256(v_cc, v_ct), _mm256_xor_si256(v_cc, v_cb)));
            if (_mm256_testz_si256(v_diff, v_diff)) {
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), v_cc);
                continue;
            }
            const __m256i v_lc = avx2_lum8(v_cc);
            const __m256i v_ll = avx2_lum8(v_cl);
            const __m256i v_lr = avx2_lum8(v_cr);
            const __m256i v_lt = avx2_lum8(v_ct);
            const __m256i v_lb = avx2_lum8(v_cb);
            const __m256i v_mn = _mm256_min_epi32(_mm256_min_epi32(v_lc, _mm256_min_epi32(v_ll, v_lr)),
                                                  _mm256_min_epi32(v_lt, v_lb));
            const __m256i v_mx = _mm256_max_epi32(_mm256_max_epi32(v_lc, _mm256_max_epi32(v_ll, v_lr)),
                                                  _mm256_max_epi32(v_lt, v_lb));
            const __m256i v_range = _mm256_sub_epi32(v_mx, v_mn);
            const __m256i v_minth = _mm256_max_epi32(v_c14, _mm256_srli_epi32(_mm256_mullo_epi32(v_mx, v_c21), 8));
            const __m256i v_edge = _mm256_cmpgt_epi32(v_range, v_minth);
            if (_mm256_testz_si256(v_edge, v_edge)) {
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), v_cc);
                continue;
            }
            const __m256 v_den = _mm256_max_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(v_minth), v_f25), v_f1);
            const __m256 v_blend = _mm256_min_ps(
                _mm256_max_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_sub_epi32(v_range, v_minth)), avx2_rcp_nr(v_den)), v_fzero),
                v_f045);
            const __m256i v_wi = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(v_blend, v_f256), v_fhalf));
            const __m256i v_iwi = _mm256_sub_epi32(v_c256, v_wi);
            const __m256i v_horiz = _mm256_cmpgt_epi32(
                _mm256_abs_epi32(_mm256_sub_epi32(v_ll, v_lr)),
                _mm256_abs_epi32(_mm256_sub_epi32(v_lt, v_lb)));
            const __m256i v_a = _mm256_blendv_epi8(v_cl, v_ct, v_horiz);
            const __m256i v_b = _mm256_blendv_epi8(v_cr, v_cb, v_horiz);
            const __m256i v_avg = _mm256_avg_epu8(v_a, v_b);
            const __m256i v_cr_c = _mm256_and_si256(_mm256_srli_epi32(v_cc, 16), v_mff);
            const __m256i v_cg_c = _mm256_and_si256(_mm256_srli_epi32(v_cc, 8), v_mff);
            const __m256i v_cb_c = _mm256_and_si256(v_cc, v_mff);
            const __m256i v_ar = _mm256_and_si256(_mm256_srli_epi32(v_avg, 16), v_mff);
            const __m256i v_ag = _mm256_and_si256(_mm256_srli_epi32(v_avg, 8), v_mff);
            const __m256i v_ab = _mm256_and_si256(v_avg, v_mff);
            const __m256i v_nr = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(v_cr_c, v_iwi), _mm256_mullo_epi32(v_ar, v_wi)), v_c128), 8);
            const __m256i v_ng = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(v_cg_c, v_iwi), _mm256_mullo_epi32(v_ag, v_wi)), v_c128), 8);
            const __m256i v_nb = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(v_cb_c, v_iwi), _mm256_mullo_epi32(v_ab, v_wi)), v_c128), 8);
            const __m256i v_blended = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(v_nr, 16), _mm256_slli_epi32(v_ng, 8)), v_nb);
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), _mm256_blendv_epi8(v_cc, v_blended, v_edge));
        }
#endif
        for (; x < w - 1; ++x) {
            const Color cc = row[x];
            const Color cl = row[x - 1];
            const Color cr = row[x + 1];
            const Color ct = row_up[x];
            const Color cb = row_dn[x];
            const int lc = fast_lum(cc);
            const int ll = fast_lum(cl);
            const int lr = fast_lum(cr);
            const int lt = fast_lum(ct);
            const int lb = fast_lum(cb);
            int mn = lc, mx = lc;
            if (ll < mn) mn = ll; else if (ll > mx) mx = ll;
            if (lr < mn) mn = lr; else if (lr > mx) mx = lr;
            if (lt < mn) mn = lt; else if (lt > mx) mx = lt;
            if (lb < mn) mn = lb; else if (lb > mx) mx = lb;
            const int range = mx - mn;
            const int min_th = std::max(14, (mx * 21) >> 8); // ~0.082 * mx
            if (range <= min_th) {
                out[x] = cc;
                continue;
            }
            const float blend = std::min((float)(range - min_th) / std::max((float)min_th * 2.5f, 1.0f), 0.45f);
            const int w_i = (int)(blend * 256.0f + 0.5f);
            const int iw_i = 256 - w_i;
            const Color a = (std::abs(ll - lr) > std::abs(lt - lb)) ? ct : cl;
            const Color b = (std::abs(ll - lr) > std::abs(lt - lb)) ? cb : cr;
            const int cr_c = (int)((cc >> 16) & 0xFF), cg_c = (int)((cc >> 8) & 0xFF), cb_c = (int)(cc & 0xFF);
            const int avg_r = ((int)((a >> 16) & 0xFF) + (int)((b >> 16) & 0xFF) + 1) >> 1;
            const int avg_g = ((int)((a >> 8) & 0xFF) + (int)((b >> 8) & 0xFF) + 1) >> 1;
            const int avg_b = ((int)(a & 0xFF) + (int)(b & 0xFF) + 1) >> 1;
            const int nr = (cr_c * iw_i + avg_r * w_i + 128) >> 8;
            const int ng = (cg_c * iw_i + avg_g * w_i + 128) >> 8;
            const int nb = (cb_c * iw_i + avg_b * w_i + 128) >> 8;
            out[x] = (Color)((nr << 16) | (ng << 8) | nb);
        }
    }
}

void
Screen::apply_fxaa() {
    if (width <= 2 || height <= 2 || buffer.size() != (size_t)width * (size_t)height)
        return;
    if (aa_scratch.size() != buffer.size())
        aa_scratch.resize(buffer.size());
    apply_fxaa_band(0, height);
    buffer.swap(aa_scratch);
}

void
Screen::apply_taa() {
    resolve_taa(nullptr, 0, 0, {}, {}, [&](auto rows) { rows(0, height); });
}

template<class RunRows>
void
Screen::resolve_taa(const Mat4* current_to_previous, float fx, float fy, Vec2f jitter, Vec2f previous_jitter, RunRows run, bool skip_history_blend) {
    if (width <= 0 || height <= 0 || buffer.size() != (size_t)width * (size_t)height)
        return;
    const bool reproject = current_to_previous && fx > 0 && fy > 0 && z_buffer.size() == buffer.size();
    if (reproject) velocity.resize(buffer.size());
    else velocity.clear();
    if (taa_width != width || taa_history.size() != buffer.size() || (reproject && taa_depth.size() != buffer.size())) {
        if (reproject) taa_depth = z_buffer;
        else taa_depth.clear();
        taa_width = width;
        taa_history = buffer;
        taa_frame_count = 1;
        return;
    }
    aa_scratch.resize(buffer.size());
    const auto& lin = PBRTables::get().srgb_to_lin;
    auto blend = [&](int a, int b, float hist_w) -> int {
        if (a == b) return a;
        const float cur_w = 1.0f - hist_w;
        return (int)(PBRTables::linear_to_srgb_255(lin[a] * hist_w + lin[b] * cur_w) + 0.5f);
    };
    run([&](int first_row, int last_row) {
        for (int y = first_row; y < last_row; ++y) {
            for (int x = 0; x < width; x++) {
                size_t i = (size_t)x + (size_t)y * (size_t)width;
                const Color cur_px = buffer[i];
                float hist_w = 0.5f;
                int hx_r = 0, hx_g = 0, hx_b = 0;
                if (reproject) {
                    aa_scratch[i] = cur_px;
                    velocity[i] = {};
                    const bool is_fg = (z_buffer[i] > 0.0f);
                    const float z = is_fg ? (1.0f / z_buffer[i]) : 1.0f;
                    const float vx = (x + 0.5f - width * 0.5f - jitter.u * 0.6f) * z / fx;
                    const float vy = (height * 0.5f + jitter.v * 0.6f - y - 0.5f) * z / fy;
                    const MotionTriangle* motion = (is_fg && !motion_hits.empty()) ? motion_hits[i] : nullptr;
                    // Sky (z == 0) reprojects at infinity using pure camera rotation (w = 0)
                    const Vec4 p = motion
                        ? motion->previous_at(x, y)
                        : (*current_to_previous * Vec4(vx, vy, z, is_fg ? 1.0f : 0.0f));
                    if (!(p.z > 0.0f)) continue;
                    const float u = width * 0.5f + previous_jitter.u * 0.6f + fx * p.x / p.z;
                    const float v = height * 0.5f + previous_jitter.v * 0.6f - fy * p.y / p.z;
                    const float vel_u = x + 0.5f - u + (previous_jitter.u - jitter.u) * 0.6f;
                    const float vel_v = y + 0.5f - v + (previous_jitter.v - jitter.v) * 0.6f;
                    const float hx = x + 0.5f - vel_u;
                    const float hy = y + 0.5f - vel_v;
                    if (!(hx >= 0.0f && hx < (float)width && hy >= 0.0f && hy < (float)height)) continue;
                    velocity[i] = {vel_u, vel_v};

                    auto depth_ok = [&](size_t idx) -> bool {
                        const float td = taa_depth[idx];
                        if (!is_fg) return td <= 0.0f;
                        return td > 0.0f && fabsf(td * p.z - 1.0f) < 0.04f;
                    };

                    // Depth-aware bilinear sampling centered on unjittered (hx, hy)
                    const float gx = hx - 0.5f, gy = hy - 0.5f;
                    const int x0 = std::clamp((int)std::floor(gx), 0, width - 1);
                    const int y0 = std::clamp((int)std::floor(gy), 0, height - 1);
                    const int x1 = std::min(width - 1, x0 + 1);
                    const int y1 = std::min(height - 1, y0 + 1);
                    const float tx = std::clamp(gx - (float)x0, 0.0f, 1.0f);
                    const float ty = std::clamp(gy - (float)y0, 0.0f, 1.0f);
                    const size_t taps[4] = {
                        (size_t)y0 * (size_t)width + (size_t)x0,
                        (size_t)y0 * (size_t)width + (size_t)x1,
                        (size_t)y1 * (size_t)width + (size_t)x0,
                        (size_t)y1 * (size_t)width + (size_t)x1
                    };
                    const float wts[4] = {
                        (1.0f - tx) * (1.0f - ty), tx * (1.0f - ty),
                        (1.0f - tx) * ty,          tx * ty
                    };
                    float wsum = 0.0f, ar = 0.0f, ag = 0.0f, ab = 0.0f;
                    bool all_same_cur = true;
                    for (int t = 0; t < 4; ++t) {
                        if (!depth_ok(taps[t])) { all_same_cur = false; continue; }
                        const Color hc = taa_history[taps[t]];
                        if (hc != cur_px) all_same_cur = false;
                        ar += lin[(hc >> 16) & 255] * wts[t];
                        ag += lin[(hc >> 8) & 255] * wts[t];
                        ab += lin[hc & 255] * wts[t];
                        wsum += wts[t];
                    }
                    bool has_hist = false;
                    if (wsum > 1e-4f) {
                        if (skip_history_blend || all_same_cur) { aa_scratch[i] = cur_px; continue; }
                        const float inv_w = 1.0f / wsum;
                        hx_r = (int)(PBRTables::linear_to_srgb_255(ar * inv_w) + 0.5f);
                        hx_g = (int)(PBRTables::linear_to_srgb_255(ag * inv_w) + 0.5f);
                        hx_b = (int)(PBRTables::linear_to_srgb_255(ab * inv_w) + 0.5f);
                        has_hist = true;
                    } else if (is_fg) {
                        // 3x3 dilated foreground depth fallback at silhouette boundaries
                        const int cx = std::clamp((int)hx, 0, width - 1);
                        const int cy = std::clamp((int)hy, 0, height - 1);
                        float best_err = 0.05f;
                        size_t best_idx = 0;
                        bool found = false;
                        for (int dy = -1; dy <= 1; ++dy) {
                            const int ny = cy + dy;
                            if (ny < 0 || ny >= height) continue;
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int nx = cx + dx;
                                if (nx < 0 || nx >= width) continue;
                                const size_t ni = (size_t)ny * (size_t)width + (size_t)nx;
                                const float td = taa_depth[ni];
                                if (!(td > 0.0f)) continue;
                                const float err = fabsf(td * p.z - 1.0f);
                                if (err < best_err) { best_err = err; best_idx = ni; found = true; }
                            }
                        }
                        if (found) {
                            const Color hc = taa_history[best_idx];
                            if (skip_history_blend || hc == cur_px) { aa_scratch[i] = cur_px; continue; }
                            hx_r = (int)((hc >> 16) & 255);
                            hx_g = (int)((hc >> 8) & 255);
                            hx_b = (int)(hc & 255);
                            has_hist = true;
                        }
                    }
                    if (!has_hist) continue;
                    const float speed = std::fabs(vel_u) + std::fabs(vel_v);
                    hist_w = std::clamp(0.875f - speed * 0.12f, 0.50f, 0.875f);
                } else {
                    const Color hc = taa_history[i];
                    if (skip_history_blend || cur_px == hc) { aa_scratch[i] = cur_px; continue; }
                    hx_r = (int)((hc >> 16) & 255);
                    hx_g = (int)((hc >> 8) & 255);
                    hx_b = (int)(hc & 255);
                }
                Vec3 cur = unpack_color(cur_px);
                int mi[3] = { (int)cur.x, (int)cur.y, (int)cur.z };
                int ma[3] = { (int)cur.x, (int)cur.y, (int)cur.z };
                const float z_cur = reproject ? z_buffer[i] : 0.0f;
                const bool fg_cur = z_cur > 0.0f;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx, ny = y + dy;
                        if (nx < 0 || nx >= width || ny < 0 || ny >= height)
                            continue;
                        const size_t ni = (size_t)nx + (size_t)ny * (size_t)width;
                        if (reproject) {
                            // Never let background/sky or disjoint depths poison the foreground specular AABB
                            const float zn = z_buffer[ni];
                            if (fg_cur) {
                                if (!(zn > 0.0f) || fabsf(zn / z_cur - 1.0f) >= 0.08f) continue;
                            } else {
                                if (zn > 0.0f) continue;
                            }
                        }
                        Vec3 n = unpack_color(buffer[ni]);
                        if (n.x < mi[0]) mi[0] = n.x;
                        if (n.x > ma[0]) ma[0] = n.x;
                        if (n.y < mi[1]) mi[1] = n.y;
                        if (n.y > ma[1]) ma[1] = n.y;
                        if (n.z < mi[2]) mi[2] = n.z;
                        if (n.z > ma[2]) ma[2] = n.z;
                    }
                const int cr = std::clamp(hx_r, mi[0], ma[0]);
                const int cg = std::clamp(hx_g, mi[1], ma[1]);
                const int cb = std::clamp(hx_b, mi[2], ma[2]);
                if (reproject) {
                    const int max_d = std::max({ std::abs(cr - (int)cur.x), std::abs(cg - (int)cur.y), std::abs(cb - (int)cur.z) });
                    hist_w = std::max(0.45f, hist_w / (1.0f + (float)max_d * 0.015f));
                }
                aa_scratch[i] = pack_color(Vec3(blend(cr, (int)cur.x, hist_w),
                                                blend(cg, (int)cur.y, hist_w),
                                                blend(cb, (int)cur.z, hist_w)));
            }
        }
    });
    buffer.swap(aa_scratch);
    taa_history = buffer;
    if (reproject) taa_depth = z_buffer;
    else taa_depth.clear();
    taa_frame_count = skip_history_blend ? 1 : (taa_frame_count == INT32_MAX ? 16 : taa_frame_count + 1);
}

Vec2f
Screen::halton_jitter(int idx) {
    if (idx < 1)
        idx = 1;
    float f = 1.0f, x = 0.0f;
    int i = idx;
    while (i > 0) {
        f *= 0.5f;
        x += (float)(i & 1) * f;
        i >>= 1;
    }
    f = 1.0f;
    float y = 0.0f;
    i = idx;
    while (i > 0) {
        f /= 3.0f;
        y += (float)(i % 3) * f;
        i /= 3;
    }
    return { x - 0.5f, y - 0.5f };
}

// Retain the original fixed-point public API for existing clients.
Vec2
Screen::halton_sequence(int idx) {
    const auto j = halton_jitter(idx);
    return Vec2((int)(j.u * 1000000), (int)(j.v * 1000000));
}

void
Screen::show() const {
    if (!output_buf.empty())
        platform::console_write(output_buf.data(), output_buf.size());
}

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

// ── Transform implementation ───────────────────────────────────
void
Transform::translate(Mesh& m, const Vec4& t) {
    const size_t n = m.vertices.size();
    const bool has_soa = (m.vx.size() == n && m.vy.size() == n && m.vz.size() == n);
    for (size_t i = 0; i < n; ++i) {
        m.vertices[i].x += t.x;
        m.vertices[i].y += t.y;
        m.vertices[i].z += t.z;
        if (has_soa) {
            m.vx[i] = m.vertices[i].x;
            m.vy[i] = m.vertices[i].y;
            m.vz[i] = m.vertices[i].z;
        }
    }
    m.center.x += t.x;
    m.center.y += t.y;
    m.center.z += t.z;
    if (!has_soa || !m.has_aabb) {
        m.sync_soa_vertices();
    } else {
        m.aabb_min.x += t.x; m.aabb_min.y += t.y; m.aabb_min.z += t.z;
        m.aabb_max.x += t.x; m.aabb_max.y += t.y; m.aabb_max.z += t.z;
    }
}
void
Transform::translate(Vec4& p, const Vec4& t) {
    p.x += t.x;
    p.y += t.y;
    p.z += t.z;
}
void
Transform::rotate(Mesh& m, const Vec4& c, Vec4 axis, float a) {
    const Vec4 pivot = c; // c may alias m.center.
    translate(m, Vec4(-pivot.x, -pivot.y, -pivot.z, 0));
    rotate(m, axis, a);
    translate(m, pivot);
}
void
Transform::rotate(Mesh& m, Vec4 axis, float a) {
    axis.normalize();
    const float ca = cosf(a), sa = sinf(a), omc = 1.0f - ca;
    const size_t vn = m.vertices.size();
    const bool has_soa = (m.vx.size() == vn && m.vy.size() == vn && m.vz.size() == vn);
    float mnx = 1e30f, mny = 1e30f, mnz = 1e30f;
    float mxx = -1e30f, mxy = -1e30f, mxz = -1e30f;
    for (size_t idx = 0; idx < vn; ++idx) {
        auto& i = m.vertices[idx];
        i = i * ca + axis.cross3(i) * sa + axis * (axis.dot3(i) * omc);
        i.w = 1;
        if (has_soa) {
            m.vx[idx] = i.x;
            m.vy[idx] = i.y;
            m.vz[idx] = i.z;
        }
        if (i.x < mnx) mnx = i.x;
        if (i.x > mxx) mxx = i.x;
        if (i.y < mny) mny = i.y;
        if (i.y > mxy) mxy = i.y;
        if (i.z < mnz) mnz = i.z;
        if (i.z > mxz) mxz = i.z;
    }
    for (auto& n : m.normals) {
        n = n * ca + axis.cross3(n) * sa + axis * (axis.dot3(n) * omc);
        n.w = 0;
    }
    for (auto& t : m.tangents) {
        const float tw = t.w;
        t = t * ca + axis.cross3(t) * sa + axis * (axis.dot3(t) * omc);
        t.w = tw;
    }
    m.center = m.center * ca + axis.cross3(m.center) * sa + axis * (axis.dot3(m.center) * omc);
    m.center.w = 1;
    if (!has_soa || vn == 0) {
        m.sync_soa_vertices();
    } else {
        m.aabb_min = Vec4(mnx, mny, mnz, 1.0f);
        m.aabb_max = Vec4(mxx, mxy, mxz, 1.0f);
        m.has_aabb = true;
    }
}
void
Transform::rotate(Vec4& d, Vec4 axis, float a) {
    axis.normalize();
    const float ca = cosf(a), sa = sinf(a), omc = 1.0f - ca;
    d = d * ca + axis.cross3(d) * sa + axis * (axis.dot3(d) * omc);
    d.w = 0;
}
void
Transform::rotate(Vec3& p, Vec4 axis, float a) {
    axis.normalize();
    const float ca = cosf(a), sa = sinf(a), omc = 1.0f - ca;
    auto t = Vec4((float)p.x, (float)p.y, (float)p.z, 0);
    p = (t * ca + axis.cross3(t) * sa + axis * (axis.dot3(t) * omc)).to_vec3();
}
void
Transform::scale(Mesh& mesh, float s) {
    mesh.center.x *= s;
    mesh.center.y *= s;
    mesh.center.z *= s;
    const size_t vn = mesh.vertices.size();
    const bool has_soa = (mesh.vx.size() == vn && mesh.vy.size() == vn && mesh.vz.size() == vn);
    for (size_t i = 0; i < vn; ++i) {
        mesh.vertices[i].x *= s;
        mesh.vertices[i].y *= s;
        mesh.vertices[i].z *= s;
        if (has_soa) {
            mesh.vx[i] = mesh.vertices[i].x;
            mesh.vy[i] = mesh.vertices[i].y;
            mesh.vz[i] = mesh.vertices[i].z;
        }
    }
    if (s < 0.0f) {
        for (auto& n : mesh.normals) {
            n.x = -n.x;
            n.y = -n.y;
            n.z = -n.z;
        }
        for (auto& t : mesh.tangents) t = t * -1.0f;
        // A reflection reverses winding. Keep per-corner data attached to its index.
        for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
            if (mesh.uvs.size() == mesh.indices.size()) std::swap(mesh.uvs[i + 1], mesh.uvs[i + 2]);
            if (mesh.colors.size() == mesh.indices.size()) std::swap(mesh.colors[i + 1], mesh.colors[i + 2]);
        }
    }
    mesh.bounding_radius *= fabsf(s);
    if (!has_soa || !mesh.has_aabb) {
        mesh.sync_soa_vertices();
    } else {
        Vec4 lo(mesh.aabb_min.x * s, mesh.aabb_min.y * s, mesh.aabb_min.z * s, 1.0f);
        Vec4 hi(mesh.aabb_max.x * s, mesh.aabb_max.y * s, mesh.aabb_max.z * s, 1.0f);
        if (s < 0.0f) std::swap(lo, hi);
        mesh.aabb_min = lo;
        mesh.aabb_max = hi;
    }
}

// ── Layer2D implementation ─────────────────────────────────────
Layer2D::Layer2D(int w, int h, int z)
  : m_width(std::max(0, w))
  , m_height(std::max(0, h))
  , m_z(z)
  , m_cells((size_t)std::max(0, w) * (size_t)std::max(0, h)) {
    clear();
}
void
Layer2D::clear(Vec3 bg) {
    Cell e;
    e.bg = bg;
    e.fg = Vec3(255, 255, 255);
    e.ch = ' ';
    e.transparent = true;
    e.has_text = false;
    std::fill(m_cells.begin(), m_cells.end(), e);
}
void
Layer2D::set_cell(int x, int y, char ch, Vec3 fg, Vec3 bg) {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height)
        return;
    auto& c = cell(x, y);
    c.bg = bg;
    c.fg = fg;
    c.ch = ch;
    c.transparent = false;
    c.has_text = (ch != ' ');
    if (c.has_text) {
        // The anchor paints the whole glyph. Discard earlier pixels beneath it,
        // while allowing subsequent drawing to cover individual glyph pixels.
        for (int dy = 0; dy < std::min(5, m_height - y); ++dy)
            for (int dx = dy == 0 ? 1 : 0; dx < std::min(3, m_width - x); ++dx)
                cell(x + dx, y + dy).transparent = true;
    }
}
static int
n2x(float n, int dim) {
    if (!std::isfinite(n)) return 0;
    // Keep room for endpoint addition and the doubled Bresenham error.
    constexpr int limit = INT32_MAX / 8;
    return (int)std::clamp(n * dim, -(float)limit, (float)limit);
}
void
Layer2D::fill_rect(float nx, float ny, float nw, float nh, Vec3 bg) {
    int x = n2x(nx, m_width), y = n2x(ny, m_height), w = n2x(nw, m_width), h = n2x(nh, m_height);
    int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(m_width, x + w), y1 = std::min(m_height, y + h);
    for (int r = y0; r < y1; r++)
        for (int c = x0; c < x1; c++)
            set_cell(c, r, ' ', bg, bg);
}
void
Layer2D::set_stroke(int sx, int sy) {
    m_stroke_x = std::max(1, sx);
    m_stroke_y = std::max(1, sy);
}
void
Layer2D::set_stroke_for(TerminalProtocol proto, int base) {
    const int by = std::max(1, base);
    const bool tall = (proto == TerminalProtocol::Ansi || proto == TerminalProtocol::AnsiFull);
    set_stroke(tall ? by * 2 : by, by);
}
void
Layer2D::draw_border(float nx, float ny, float nw, float nh, Vec3 col) {
    int x = n2x(nx, m_width), y = n2x(ny, m_height), w = n2x(nw, m_width), h = n2x(nh, m_height);
    if (w <= 0 || h <= 0)
        return;
    const int tx = std::min(m_stroke_x, w);
    const int ty = std::min(m_stroke_y, h);
    const int x_end = std::min(m_width, x + w);
    const int y_end = std::min(m_height, y + h);
    for (int py = std::max(0, y); py < y_end; ++py) {
        const bool y_edge = (py < y + ty || py >= y + h - ty);
        if (y_edge) {
            for (int px = std::max(0, x); px < x_end; ++px)
                set_cell(px, py, ' ', col, col);
        } else {
            for (int px = std::max(0, x); px < std::min(x_end, x + tx); ++px)
                set_cell(px, py, ' ', col, col);
            for (int px = std::max(0, x + w - tx); px < x_end; ++px)
                set_cell(px, py, ' ', col, col);
        }
    }
}

// Advance one square per glyph: the first three of five columns carry ink.
static int
glyph_size(int height, float scale) {
    return std::max(5, n2x(scale, height));
}

static const uint8_t*
glyph_rows(unsigned char c) {
    if (c < 32 || c > 126) c = '?';
    return s_font3x5 + (c - 32) * 5;
}

void
Layer2D::draw_text(float nx, float ny, const std::string& text, Vec3 fg, Vec3 bg, float scale) {
    text_pixels(n2x(nx, m_width), n2x(ny, m_height), text, fg, &bg, glyph_size(m_height, scale), m_width, m_height);
}

void
Layer2D::text_pixels(int x, int y, const std::string& text, Vec3 fg, const Vec3* bg, int size, int right, int bottom) {
    right = std::min(right, m_width);
    bottom = std::min(bottom, m_height);
    if (y >= bottom || y + size <= 0) return;
    for (unsigned char c : text) {
        if (x >= right) break;
        const auto* rows = glyph_rows(c);
        for (int py = std::max(0, y); py < std::min(bottom, y + size); ++py) {
            const auto bits = rows[(int64_t)(py - y) * 5 / size];
            for (int px = std::max(0, x); px < std::min(right, x + size); ++px) {
                const int col = (int)((int64_t)(px - x) * 5 / size);
                const bool ink = (bits & (0x80 >> col)) != 0;
                if (!ink && !bg) continue;
                const Vec3 color = ink ? fg : *bg;
                set_cell(px, py, ' ', color, color);
            }
        }
        x += size;
    }
}
void
Layer2D::draw_line(float nx0, float ny0, float nx1, float ny1, Vec3 col) {
    int x0 = n2x(nx0, m_width), y0 = n2x(ny0, m_height), x1 = n2x(nx1, m_width), y1 = n2x(ny1, m_height);
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    const int ox = m_stroke_x / 2, oy = m_stroke_y / 2;
    while (true) {
        for (int bdy = 0; bdy < m_stroke_y; ++bdy)
            for (int bdx = 0; bdx < m_stroke_x; ++bdx)
                set_cell(x0 - ox + bdx, y0 - oy + bdy, ' ', col, col);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}
template<class Emit>
static void
layer2d_walk_pixels(const Cell* cells, int mw, int mh, int tw, int th, Emit&& emit) {
    const int w = std::min(mw, tw), h = std::min(mh, th);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto& c = cells[(size_t)x + (size_t)y * mw];
            if (c.transparent) continue;
            const Color bg = pack_color(c.bg);
            if (!c.has_text || c.ch == ' ') {
                emit(x, y, bg);
                continue;
            }
            const Color fg = pack_color(c.fg);
            const auto* rows = glyph_rows((unsigned char)c.ch);
            for (int dy = 0; dy < std::min(5, h - y); ++dy)
                for (int dx = 0; dx < std::min(3, w - x); ++dx)
                    emit(x + dx, y + dy, (rows[dy] & (0x80 >> dx)) ? fg : bg);
        }
}
void
Layer2D::composite_to(std::vector<Color>& t, int tw, int th) const {
    if (!m_visible || tw <= 0 || th <= 0 || t.size() < (size_t)tw * th)
        return;
    layer2d_walk_pixels(m_cells.data(), m_width, m_height, tw, th,
                        [&](int x, int y, Color col) { t[(size_t)y * tw + x] = col; });
}
void
Layer2D::composite_overlay(Screen& target) const {
    if (!m_visible || target.width <= 0 || target.height <= 0)
        return;
    layer2d_walk_pixels(m_cells.data(), m_width, m_height, target.width, target.height,
                        [&](int x, int y, Color col) { target.set_overlay_pixel(x, y, col); });
}

// ── TUI implementation ─────────────────────────────────────────
Label::Label(float nx, float ny, const std::string& text, Vec3 fg, float fs)
  : Widget(nx, ny, 0, 0)
  , m_text(text)
  , m_fg(fg)
  , m_scale(fs) {}
void
Label::draw(Layer2D& l) {
    if (l.width() <= 0 || l.height() <= 0) return;
    const int size = glyph_size(l.height(), m_scale);
    const int x = n2x(m_nx, l.width()), y = n2x(m_ny, l.height());
    const int right = m_explicit_size ? x + n2x(m_nw, l.width()) : l.width();
    const int bottom = m_explicit_size ? y + n2x(m_nh, l.height()) : l.height();
    l.text_pixels(x, y, m_text, m_fg, nullptr, size, right, bottom);
}
Button::Button(float nx, float ny, const std::string& text, std::function<void()> cb, Vec3 bg, Vec3 fg, float fs)
  : Widget(nx, ny, 0, 0)
  , m_text(text)
  , m_cb(cb)
  , m_bg(bg)
  , m_fg(fg)
  , m_scale(fs) {}
void
Button::draw(Layer2D& l) {
    m_layer_w = l.width();
    m_layer_h = l.height();
    if (m_layer_w <= 0 || m_layer_h <= 0) return;
    const int size = glyph_size(m_layer_h, m_scale);
    const int x = n2x(m_nx, m_layer_w), y = n2x(m_ny, m_layer_h);
    // One pixel of border and one pixel of padding on each side.
    const int padding = 2;
    m_button_w = m_explicit_size ? n2x(m_nw, m_layer_w) :
        (int)std::min<size_t>(m_text.size(), (INT32_MAX / 4) / size) * size + 2 * padding;
    m_button_h = m_explicit_size ? n2x(m_nh, m_layer_h) : size + 2 * padding;
    const int right = x + m_button_w, bottom = y + m_button_h;
    const int bx = std::min(l.m_stroke_x, std::max(1, m_button_w / 2));
    const int by = std::min(l.m_stroke_y, std::max(1, m_button_h / 2));
    for (int py = std::max(0, y); py < std::min(bottom, m_layer_h); ++py)
        for (int px = std::max(0, x); px < std::min(right, m_layer_w); ++px) {
            const bool edge = px < x + bx || px >= right - bx || py < y + by || py >= bottom - by;
            const Vec3 color = edge ? m_fg : m_bg;
            l.set_cell(px, py, ' ', color, color);
        }
    l.text_pixels(x + padding, y + padding, m_text, m_fg, nullptr, size, right - padding, bottom - padding);
}
bool
Button::handle_click(float nmx, float nmy) {
    if (m_layer_w <= 0 || m_layer_h <= 0 || !(nmx >= 0 && nmx < 1 && nmy >= 0 && nmy < 1))
        return false;
    const int dx = n2x(nmx, m_layer_w) - n2x(m_nx, m_layer_w);
    const int dy = n2x(nmy, m_layer_h) - n2x(m_ny, m_layer_h);
    if (dx < 0 || dx >= m_button_w || dy < 0 || dy >= m_button_h)
        return false;
    if (m_cb) m_cb();
    return true;
}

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

} // namespace render_engine

// Define RENDER_ENGINE_NO_GLOBAL_ALIASES before inclusion for a clean namespace.
#ifndef RENDER_ENGINE_NO_GLOBAL_ALIASES
namespace platform = render_engine::platform;
using render_engine::Vec2;
using render_engine::Vec2f;
using render_engine::Vec3;
using render_engine::Vec4;
using render_engine::Color;
using render_engine::Mat4;
using render_engine::Texture;
using render_engine::PBRTables;
using render_engine::EnvironmentIBL;
using render_engine::Material;
using render_engine::Mesh;
using render_engine::Light;
using render_engine::FogConfig;
using render_engine::ShadowMap;
using render_engine::RenderEffects;
using render_engine::Tile;
using render_engine::ID;
using render_engine::AA;
using render_engine::TerminalProtocol;
using render_engine::DebugView;
using render_engine::Cell;
using render_engine::Stopwatch;
using render_engine::Key;
using render_engine::EventType;
using render_engine::Event;
using render_engine::InputState;
using render_engine::Screen;
using render_engine::TileScreen;
using render_engine::ScreenBounds;
using render_engine::Camera;
using render_engine::LightPrecomp;
using render_engine::ScreenTriangle;
using render_engine::TriBatch;
using render_engine::ScreenTriangleSoA;
using render_engine::Line;
using render_engine::Triangle;
using render_engine::Transform;
using render_engine::Layer2D;
using render_engine::Widget;
using render_engine::Label;
using render_engine::Button;
using render_engine::TUI;
using render_engine::Renderer;
using render_engine::partition_tiles;
using render_engine::pack_color;
using render_engine::unpack_color;
using render_engine::pi;
using render_engine::clamp;
using render_engine::lerp;
using enum render_engine::AA;
#endif
