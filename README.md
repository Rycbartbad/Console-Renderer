# Console-Renderer

A **single-header C++20** 3D render engine that renders directly to the terminal console via ANSI escape codes. No GPU, no external graphics API — just CPU rasterization to an ANSI terminal or an offscreen color buffer.

## Features

- **Single header** — `#include "render_engine.h"` and you're done
- **Multi-threaded** — parallel geometry binning and dynamic tile assignment
- **Anti-aliasing** — SSAA, FXAA, TAA (Halton jitter, camera and per-object motion vectors, depth rejection)
- **Lighting** — linear-light Blinn-Phong, PBR, image-based lighting and multi-light cubemap shadows and optional SSAO
- **Triangle rasterization** — top-left coverage with perspective-correct interpolation
- **Z-buffer** — per-pixel depth test + hierarchical Z-buffer (Hi-Z) occlusion culling
- **OBJ + MTL & glTF 2.0 loader** — Wavefront `.obj`/`.mtl` (with texture map binding) and `.gltf`/`.glb` PBR scenes
- **Image formats** — built-in PNG, BMP, TGA, and PPM/PGM texture decoders
- **Terminal backends** — ANSI quarter-block (default), half-block (`--half`), full-block (`--full`), Sixel (`--sixel`), and Kitty Graphics Protocol (`--kitty`)
- **Input & Events** — `InputState` / `Event` polling API (`poll_events()`, `poll_event()`, `is_key_pressed()`) alongside FPS `controller()`
- **FPS camera** — WASD + QE movement, mouse look
- **2D overlay** — Layer2D with 3×5 bitmap font for UI/HUD
- **Rubik's Cube demo** — optional helper in `example/rubik_cube.h` (call `control` on the instance)

## Usage

```cpp
#define RENDER_ENGINE_IMPLEMENTATION
#include "render_engine.h"

int main() {
    Renderer r;
    r.set_camera_pos({ 0, 10, -20, 1 });
    r.set_aa(AA::SSAA);

    auto mesh = Mesh::Cube({ 0, 0, 0, 1 }, 5, { Vec3(200, 200, 200) },
                            Material{ 0.4f, 0.8f, 0.3f });
    r.add_meshes({ mesh });
    r.add_lights({ { { 0, 80, 0, 1 }, { 255, 255, 255 }, 1500 } });

    r.launch();
    while (true) {
        r.controller();
        r.update();
    }
}
```

Define `RENDER_ENGINE_IMPLEMENTATION` in exactly one translation unit. All other
translation units include the header without that definition. To use only the
`render_engine` namespace, define `RENDER_ENGINE_NO_GLOBAL_ALIASES` before
inclusion. The default aliases preserve `Renderer`, `Mesh`, `SSAA`, etc.; `AA`
is a scoped enum. Recompile all consumers when updating the header.

## Offscreen rendering

```cpp
render_engine::Renderer r(render_engine::Renderer::Output::Offscreen);
r.set_resolution(640, 320);
// Add meshes/lights, then optionally call r.launch() for parallel rendering.
r.render_frame();
const auto& rgb = r.get_screen()->buffer; // row-major 0x00RRGGBB
```

`render_frame()` uses the selected resolution. Offscreen mode skips terminal
initialization, ANSI encoding and I/O. `update()` additionally handles frame
pacing and FPS. A renderer has one owner: edit the scene only between frames.
Keep the IDs returned by `add_meshes` / `add_lights`. Pointers returned by
`get_meshes` / `get_lights` survive insertion and removal of unrelated groups,
but **not** deletion of their own object, clearing the collection or destruction
of the renderer. Hand-built index ranges are positional, not stable IDs.
After editing shared texture pixels, rebuild mipmaps and call `invalidate_history()`;
also invalidate history for direct material, normal or environment changes.

## Asynchronous presentation

`launch()` starts an output worker for console renderers. The default async mode
keeps one active write and one pending frame. It never waits for a terminal paint
acknowledgement, but a full queue normally blocks the next submission.

The interactive examples use `r.set_skip_busy_frames(true)`: when a frame is already
queued, finish rendering and postprocessing but skip ANSI encoding and submission.
The delta history remains at the last submitted image. `get_last_profile().presentation_skipped`
reports these skips. Keep rendering to present the latest state; for a guaranteed final
frame call `set_skip_busy_frames(false)` before rendering it. `shutdown()` and switching
to synchronous I/O drain queued writes. Rendering FPS is not terminal display FPS.

## ANSI encoding

`set_ansi_tolerance(0)` keeps exact terminal colors (engine default). Values from 1 to 32
allow reuse of the last emitted foreground or background within that many 8-bit levels
per channel. This does not modify the framebuffer. `set_color_threshold()` is a separate
temporal threshold: skipped differences accumulate against the last submitted pixels.
`get_last_profile().ansi_bytes` counts bytes before the I/O handoff; idle frames send none.
The interactive village uses `--ansi-tolerance 4` by default. For exact colors run
`VillageDemo --ansi-tolerance 0`. The offscreen benchmark skips ANSI output.

## Ambient occlusion, shadows and motion

```cpp
r.set_ssao(true, 1.5f, 1.0f, 12); // enable, world radius, strength, samples (4..32)
r.set_shadows(true, 256, 0.05f); // resolution per face and depth bias
r.set_shadow_light_limit(2);     // first N lights cast shadows (default 4)
r.set_aa(AA::TAA);
```

SSAO is **on by default**. Use `r.set_ssao(false)` to disable it.
It reuses the clipped triangle bins for a current-frame
depth pass, samples in view space, then filters across similar depths. It attenuates
ambient and image-based lighting, not the direct lights, emissive term, sky or HUD.
`get_ssao()` exposes visibility (1 = unoccluded) at raster resolution, which is twice
the width and height for SSAA. Screen-space effects cannot see off-screen occluders.

For thin cutouts set `Mesh::face_ao_opacity` per triangle (0 to 255; missing entries
are solid). The village gives short and tall grass a weight of 102/255 for both casting
and receiving SSAO. This setting does not change the alpha test, depth or shadow maps.

The cubemap cache is per light; one 512² shadow light costs 6 MiB of depth storage.
Use `get_shadow_map(i)` after rendering, or set the limit to 1 for the old memory budget.
TAA tracks vertex movement across frames, including deformations and clipped surfaces.
`get_screen()->motion_vectors()` is current minus previous position in pixels, without
Halton jitter. Keep vertex order stable; call `invalidate_history()` after a hard cut or
replacing the meaning of existing vertex indices.

## Camera Controls

| Key | Action |
|-----|--------|
| W/S | Move forward/backward |
| A/D | Strafe left/right |
| Q/E | Move up/down |
| Mouse / POSIX arrows | Look around; hold the right mouse button to keep turning at a Windows monitor edge |

## Build

```bash
cmake -B build
cmake --build build
```

When Python 3 is available, CMake automatically amalgamates the modular sources
under `src/engine/` into the single-header `include/render_engine.h` via
`scripts/amalgamate.py` before compiling. You can verify header sync manually
with `python scripts/amalgamate.py --check`.

Use `-DENABLE_AVX2=OFF` on CPUs without AVX2/FMA. For MinGW GCC, the CMake
build checks for unaligned vector moves and configures stack realignment. Unoptimized or unconfigured MinGW builds
use the SSE2 fallback. Define `RENDER_ENGINE_DISABLE_SIMD` for scalar rendering.
Terminal output requires ANSI escape codes / virtual terminal sequences.

```bash
cmake -S . -B build-tests -DBUILD_TESTING=ON
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
cmake --build build-tests --target VillageDemo
```

`VillageDemo` uses a local asset pack, not included in this repository. Place
`Big Village.obj`, `Big Village.mtl`, `village_atlas.ppm` and `village_alpha.pgm`
under `assets/big_village/`. The main executable and regression tests do not
require these files. Run `VillageDemo --bench` from the repository root to
measure rendering without terminal encoding or output.
Both the interactive scene and `--bench` enable SSAO by default. Pass `--no-ssao`
to disable it. The benchmark reports `ssao` separately in ms.
Pass `--sixel`, `--kitty`, `--half`, `--full`, `--quarter`, or `--auto-protocol`
to switch terminal output modes. `Project` and `VillageDemo` enable motion-adaptive
encoding by default in ANSI quarter-block mode. Pass `--no-adaptive` to disable
it or `--adaptive` to enable it explicitly.

When output is idle, adaptive ANSI progressively redraws scattered scene cells
using the zero-tolerance quarter-block encoder. Each frame adds at most 64 cells
and 2 KiB, scaled down using measured write throughput. Refinement pauses while
the writer is busy, during coarse motion encoding, and for 100 ms after writes
over 3 ms. `FrameProfile::refinement_bytes` is included in `ansi_bytes`.
On Windows, build the `console_bench` target with `BUILD_TESTING=ON` and run
`console_bench --refine` to measure correction latency in `console_refine.log`.

## Examples

| File | Description |
|------|-------------|
| `example/2048.cpp` | 2048 game rendered to console |
| `example/galaxy.cpp` | 500-planet galaxy simulation with orbital rotation |
| `example/stress_test.cpp` | Performance stress test with hundreds of cubes |
