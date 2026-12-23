cmake_minimum_required(VERSION 3.16)
project(Project)

set(CMAKE_CXX_STANDARD 20)

# Default to Release build for performance
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)

option(ENABLE_AVX2 "Enable AVX2/FMA 8-pixel SIMD rasterization on x86_64" ON)
if(ENABLE_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|AMD64|amd64)")
    if(MSVC)
        add_compile_options(/arch:AVX2)
    else()
        if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            # Stack realignment alone can still leave Win64 YMM spills misaligned.
            include(CheckCXXCompilerFlag)
            check_cxx_compiler_flag("-Wa,-muse-unaligned-vector-move" HAS_UNALIGNED_YMM_MOVES)
            if(HAS_UNALIGNED_YMM_MOVES)
                add_compile_options(-mavx2 -mfma -mstackrealign -Wa,-muse-unaligned-vector-move)
                add_compile_definitions(RENDER_ENGINE_ALIGNED_AVX2)
            else()
                message(WARNING "MinGW assembler lacks safe AVX spills; using SSE2")
            endif()
        else()
            add_compile_options(-mavx2 -mfma)
        endif()
    endif()
endif()

# Windows specific settings
if(WIN32)
    add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX)
    set(WIN32_LIBS kernel32 user32 gdi32 winspool shell32 ole32 oleaut32 uuid comdlg32 advapi32)
    if(MSVC)
        add_compile_options(/utf-8)
    endif()
endif()

# ── Single-header render engine ───────────────────────────────────
# Include this header in your project. Define RENDER_ENGINE_IMPLEMENTATION
# in exactly ONE translation unit before including it.
find_package(Python3 COMPONENTS Interpreter QUIET)
file(GLOB ENGINE_MODULE_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/*.hpp")
set(AMALGAMATED_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/include/render_engine.h")
if(Python3_Interpreter_FOUND AND ENGINE_MODULE_FILES)
    add_custom_command(
        OUTPUT "${AMALGAMATED_HEADER}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/amalgamate.py"
        DEPENDS ${ENGINE_MODULE_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/amalgamate.py"
        COMMENT "Amalgamating src/engine/*.hpp into include/render_engine.h"
        VERBATIM
    )
    add_custom_target(amalgamate_header DEPENDS "${AMALGAMATED_HEADER}")
endif()

# Main executable (stress test scene)
add_executable(Project src/main.cpp)

target_include_directories(Project PRIVATE include)
target_link_libraries(Project PRIVATE Threads::Threads ${WIN32_LIBS})
if(TARGET amalgamate_header)
    add_dependencies(Project amalgamate_header)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/village_demo.cpp")
    add_executable(VillageDemo EXCLUDE_FROM_ALL src/village_demo.cpp)
    target_include_directories(VillageDemo PRIVATE include)
    target_link_libraries(VillageDemo PRIVATE Threads::Threads ${WIN32_LIBS})
    if(TARGET amalgamate_header)
        add_dependencies(VillageDemo amalgamate_header)
    endif()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/example/xray_debugger.cpp")
    add_executable(XRayDebugger EXCLUDE_FROM_ALL example/xray_debugger.cpp)
    target_include_directories(XRayDebugger PRIVATE include)
    target_link_libraries(XRayDebugger PRIVATE Threads::Threads ${WIN32_LIBS})
    if(TARGET amalgamate_header)
        add_dependencies(XRayDebugger amalgamate_header)
    endif()
endif()

option(BUILD_TESTING "Build renderer regression tests" OFF)
if(BUILD_TESTING)
    enable_testing()
    if(Python3_Interpreter_FOUND)
        add_test(NAME amalgamate_check
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/amalgamate.py" --check)
    endif()
    add_library(test_engine STATIC tests/engine.cpp)
    if(TARGET amalgamate_header)
        add_dependencies(test_engine amalgamate_header)
    endif()
    target_include_directories(test_engine PUBLIC include)
    target_link_libraries(test_engine PUBLIC Threads::Threads ${WIN32_LIBS})
    if(MSVC)
        target_compile_options(test_engine PUBLIC /UNDEBUG)
    else()
        target_compile_options(test_engine PUBLIC -UNDEBUG)
        target_compile_definitions(test_engine PUBLIC _GLIBCXX_ASSERTIONS)
    endif()
    add_executable(io_bench EXCLUDE_FROM_ALL tests/io_bench.cpp)
    target_link_libraries(io_bench PRIVATE test_engine)
    if(WIN32)
        add_executable(console_bench EXCLUDE_FROM_ALL tests/console_bench.cpp)
        target_link_libraries(console_bench PRIVATE test_engine)
    endif()
    foreach(suite IN ITEMS renderer geometry texture parser raster screen shadow platform)
        add_executable(${suite}_test tests/${suite}_test.cpp)
        target_link_libraries(${suite}_test PRIVATE test_engine)
        add_test(NAME ${suite} COMMAND ${suite}_test)
        set_tests_properties(${suite} PROPERTIES TIMEOUT 40)
    endforeach()
endif()
