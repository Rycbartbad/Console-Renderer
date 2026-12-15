#include "render_engine.h"
#include <cassert>
#include <limits>
#include <filesystem>

static constexpr float huge = std::numeric_limits<float>::max();
static constexpr float invalid = std::numeric_limits<float>::quiet_NaN();

static void check_sampling() {
    float r, g, b;
    Texture t;
    assert(t.fetch_clamped(-1, 0) == 0xFFFFFFu);
    t.width = t.height = 2;
    t.pixels = {0xff0000};
    t.generate_mipmaps();
    assert(!t.valid_linear_cache());
    t.sample_linear_rgb_lod(invalid, huge, invalid, r, g, b);
    assert(r == 1 && g == 1 && b == 1);
    t.pixels.resize(4, 0xff0000);
    t.has_alpha = true;
    t.alpha = {0, 0, 255, 255};
    t.generate_mipmaps();
    assert(t.valid_linear_cache());
    assert(std::abs(t.sample_alpha_lod(0, 0, huge) - 128.0f / 255) < 1e-5f);
    for (bool filter : {true, false}) {
        t.bilinear = filter;
        t.sample_linear_rgb_lod_dither_fast(invalid, INFINITY, invalid, 0, 0, r, g, b);
        assert(r == 1 && g == 0 && b == 0);
        t.mip_off[1] = -1;
        assert(!t.valid_linear_cache());
        t.sample_linear_rgb_lod_dither_fast(-0.2f, -100, 1, 0, 0, r, g, b);
        assert(r == 1 && g == 0 && b == 0);
        t.mips[0].pixels.clear();
        t.build_linear_cache();
        assert(!t.lin_fast_avx2 && t.lin_mip_count == 1);
        t.sample_linear_rgb_lod(0, 0, 1, r, g, b);
        assert(r == 1 && g == 0 && b == 0);
        t.sample_linear_rgb_lod_dither_fast(0, 0, 1, 0, 0, r, g, b);
        assert(r == 1 && g == 0 && b == 0);
        t.generate_mipmaps();
    }
    t.width = 0;
    t.generate_mipmaps();
    assert(!t.lin_fast_avx2 && t.lin_flat.empty() && t.mips.empty());
    assert(!Texture::NormalMapFromHeight({1}, 2, 2));
    assert(Texture::pack_lin_rgb111110(invalid, huge, -huge) == (2047u << 11));
    assert(PBRTables::linear_to_srgb_255(invalid) == 0);
    assert(PBRTables::aces_filmic_linear(huge) == 1);
    EnvironmentIBL env;
    assert(env.sample_prefiltered(1, 0, 0, invalid).r == 0);
    const std::vector<EnvironmentIBL::RGBf> map = {{1,0,0},{0,1,0},{0,0,1}};
    auto c = env.sample_equirect_uv(map, 3, 1, huge, -huge);
    assert(c.r == 0.5f && c.g == 0 && c.b == 0.5f);
}

static void check_netpbm() {
    using namespace std::string_literals;
    const std::string name = "texture_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".pnm";
    auto fixture = [&](const std::string& bytes) {
        FILE* f = fopen(name.c_str(), "wb");
        if (!f) std::abort();
        const bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
        if (fclose(f) || !ok) std::abort();
        return name.c_str();
    };
    auto tex = Texture::LoadPPM(fixture("P6\r\n# comment\r\n2 1\r\n255\r\n\n #\xff\x00\x00"s));
    assert(tex && tex->pixels[0] == 0x0a2023 && tex->pixels[1] == 0xff0000);
    tex->generate_mipmaps();
    assert(tex->load_alpha_pgm(fixture("P5\r\n2 1\r\n65535\r\n\x00\x00\xff\xff"s)));
    assert(tex->alpha[0] == 0 && tex->alpha[1] == 255 && tex->mips[0].alpha[0] == 128);
    assert(tex->mips[0].pixels[0] == 0xff0000);
    assert(tex->load_alpha_pgm(fixture("P2\n2 1\n7\n7 # white\n0")));
    assert(!tex->load_alpha_pgm(fixture("P5\n2 1\n7\n\x00\x08"s)));
    assert(tex->alpha[0] == 255 && tex->alpha[1] == 0);
    auto rgb = Texture::LoadPPM(fixture("P6\n1 1\n1023\n\x03\xff\x02\x00\x00\x00"s));
    assert(rgb && rgb->pixels[0] == 0xff7f00);
    rgb = Texture::LoadPPM(fixture("P3\n1 1\n10\n0 10 5"));
    assert(rgb && rgb->pixels[0] == 0x00ff7f);
    assert(!Texture::LoadPPM(fixture("P3\n1 1\n255\n0 999999999999999999 1")));
    assert(!Texture::LoadPPM(fixture("P6\n1 1\n255Xabc")));
    assert(!Texture::LoadPPM(fixture("P6\n32768 32768\n255\n")));
    std::filesystem::remove(name);
}

int main() {
    check_sampling();
    check_netpbm();
    puts("Texture and Netpbm tests passed");
}
