# brocompositor — Agent Guide

## Role & API Surface
- **Role**: Cross-platform C++20 window-management and compositing substrate: pure portable layout/policy core, Windows DWM shell backend, macOS WindowServer shell backend, Linux Wayland display server (wlroots 0.18), and optional header-only Vulkan surface importer.
- **Namespace**: `brocompositor` (plus `brocompositor::win`, `::mac`, `::wl`, `::vk`).
- **JS API status**: Ships optional `brocompositor_api` (`BROCOMPOSITOR_ENABLE_API`, `ON` top-level / `OFF` embedded) via `<brocompositor/api.h>` and `src/api/`.
- **Consumers**: `bro` and desktop shells built on `bro`.

## Build & Test
```bash
# Linux / macOS (Ninja)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure

# Windows (MSVC / Visual Studio 2022)
cmake -B build
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```
- Portable core tests (`test_layout`, `test_window_manager`, `test_window_policy`, `test_window_interaction`, `test_event_queue`, `test_shell_common`) run on all platforms.
- Windows and macOS desktop-state tests are marked `RUN_SERIAL TRUE` in ctest and confine mutations to child test apps via `process_filter`.
- Linux `test_wl_drm` skips unless `BROCOMPOSITOR_DRM_DEVICE` names an unused KMS card (e.g. `vkms`) with a `libseat` backend.

## CMake Targets & Options
- **Targets**: `brocompositor::core`, `brocompositor::win`, `brocompositor::mac`, `brocompositor::wayland`, `brocompositor::vulkan`, `brocompositor_api`, and interface umbrella `brocompositor::brocompositor`.
- **Options**:
  - `BROCOMPOSITOR_BUILD_TESTS` (`ON` top-level / `OFF` embedded) — build tests and Wayland test clients.
  - `BROCOMPOSITOR_BUILD_TEST_CLIENTS` (`OFF`) — build scripted Wayland test clients (`bc_wl_*`) standalone.
  - `BROCOMPOSITOR_WITH_WAYLAND` (Linux, `ON` when wlroots-0.18 + wayland-protocols + wayland-scanner found).
  - `BROCOMPOSITOR_WITH_VULKAN` (`ON` when Vulkan headers are found; `VK_NO_PROTOTYPES`, never links a Vulkan loader).
  - `BROCOMPOSITOR_ENABLE_API` (`ON` top-level / `OFF` embedded) — build `brocompositor_api`.
  - `BROCOMPOSITOR_COVERAGE` (`OFF`) — atomic gcov instrumentation (GCC/Clang, top-level only).
  - `BROCOMPOSITOR_VULKAN_INCLUDE_DIR` — explicit Vulkan header search path.

## Dependencies
- Resolved via `cmake/bro_deps.cmake` (existing target → sibling `../<name>` → GitHub `main` head; no git submodules or commit pins):
  - `brodisplays` (`GITHUB wlejon/brodisplays`) — linked on Windows/macOS; Linux uses it only for `test_wl_brodisplays`.
  - `bronze` (`GITHUB wlejon/bronze`, pulling `brass`) — required when `BROCOMPOSITOR_ENABLE_API=ON`.
- System: Linux Wayland server needs `wlroots-0.18`, `wayland-server`, `wayland-client`, `wayland-protocols`, `wayland-scanner`, `xkbcommon`, `pixman-1`, `libdrm`, `gbm`; Windows needs Win32/D3D11/DXGI/C++/WinRT; macOS needs CoreGraphics/AppKit/Metal/IOSurface/ScreenCaptureKit (`OBJCXX` with `-fobjc-arc`).

## Directory Map
- `include/brocompositor/` — portable headers + `api.h`, `win/`, `mac/`, `linux/` (`server.h`, `server_events.h`, `input_events.h`, `session_events.h`, `cpu_mapping.h`), `vulkan/importer.h`.
- `src/` — `core/`, `shell/` (journal + serial workers), `win/`, `mac/`, `linux/`, `vulkan/`, and `api/`.
- `protocols/` — vendored wlr/input-method XML protocol specs.
- `tests/` — `core/`, `linux/`, `mac/`, `win/`, and `test_compositor_api.cpp`.
- `docs/` — `architecture.md` and `backends.md`.

## Invariants
- Keep every source and documentation file strictly under 1,000 lines; decompose oversized files.
- Edit sibling dependencies in `../brodisplays`, `../bronze`, or `../brass`, never inside `_deps/<name>-src`.
- Keep `brocompositor::core` pure (zero OS calls) and default workspaces to `LayoutMode::Floating`.
- Never block the host thread on foreign-process window operations; dispatch via per-process workers and mirror parked/reserved state to the crash-recovery journal.
- Never link a Vulkan loader into `brocompositor::vulkan` (keep `VK_NO_PROTOTYPES`); on Windows MSVC keep the DLL CRT (`/MD`/`/MDd`) for `brocompositor_api`.
