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

