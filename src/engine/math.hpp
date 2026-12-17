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

