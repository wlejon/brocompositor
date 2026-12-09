# brocompositor

[![CI](https://github.com/wlejon/brocompositor/actions/workflows/ci.yml/badge.svg)](https://github.com/wlejon/brocompositor/actions/workflows/ci.yml)
[![CodeQL](https://github.com/wlejon/brocompositor/actions/workflows/codeql.yml/badge.svg)](https://github.com/wlejon/brocompositor/actions/workflows/codeql.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

Window-management and compositing substrate in C++20: portable layout and
policy, native OS shell backends (Windows DWM, macOS WindowServer), and a full
Wayland display server (wlroots 0.18). Includes optional Vulkan surface import
and a Bronze JavaScript binding (`brocompositor_api`).

Part of the **[bro ecosystem](https://github.com/wlejon/bro/blob/main/docs/ecosystem.md)**.

## Platforms & Roles

| Platform | Role | Backend Summary |
|----------|------|-----------------|
| Windows  | **Shell** over DWM | Manages top-level windows, appbars/Winlogon shell, WGC capture, D3D11/Vulkan import |
| macOS    | **Shell** over WindowServer | Manages windows via CGWindowList + Accessibility, ScreenCaptureKit, MoltenVK import |
| Linux    | **Display server** (Wayland) | Owns outputs, input, XWayland, and shell protocols via wlroots 0.18; host renders |

All platforms share the portable core (`layout.h`, `window_manager.h`,
`events.h`, `commands.h`) and per-frame `SurfaceSource` contract. Shell
backends run window operations asynchronously on per-process workers and mirror
hidden windows and reservations in a crash-recovery journal.

## Quick Start

```cpp
auto shell = win::ShellBackend::create(cfg, &err);   // or mac::ShellBackend
WindowManager wm(wm_cfg);                            // pure, single-threaded

// On the host thread, whenever the queue's wake hook fires:
for (auto& e : shell->events().drain())
    shell->execute(wm.handle(e));                    // queued; never blocks on another process

shell->execute(wm.activate_workspace(ws));
Completion<FocusResult> f = shell->focus(id);        // wait, poll, or drop
```

Windows stay floating unless the host opts a workspace into a tiling layout
(`LayoutMode::Floating` is the default).

## Building

Requires CMake 3.24+ and a C++20 compiler. `brodisplays` (and `bronze` for the
JS API) is resolved automatically via `bro_dependency()`: existing target,
sibling `../brodisplays`, or fetched from GitHub at configure time.

```bash
# Linux (wlroots 0.18 for Wayland server; core + Vulkan build without it)
sudo apt install cmake ninja-build pkg-config libwlroots-0.18-dev wayland-protocols \
    libwayland-dev libxkbcommon-dev libpixman-1-dev libdrm-dev libgbm-dev \
    libvulkan-dev libxcb1-dev xwayland
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --parallel 4
ctest --test-dir build-release --output-on-failure
```

```powershell
# Windows (MSVC 2022)
cmake -B build -DCMAKE_PREFIX_PATH=<vcpkg>/installed/x64-windows
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

```bash
# macOS (Apple Clang 15+, macOS 12.3+ for ScreenCaptureKit)
brew install cmake ninja vulkan-loader molten-vk vulkan-headers
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/opt/homebrew
cmake --build build-release --parallel 4
ctest --test-dir build-release --output-on-failure
```

### Consuming in CMake

Link `brocompositor::brocompositor` for all available targets, or pick
individual targets (`brocompositor::core`, `brocompositor::win`, `brocompositor::mac`, `brocompositor::wayland`, `brocompositor::vulkan`):

```cmake
add_subdirectory(path/to/brocompositor)   # or bro_dependency(brocompositor)
target_link_libraries(my_app PRIVATE brocompositor::brocompositor)
```

Key CMake options: `BROCOMPOSITOR_WITH_WAYLAND`, `BROCOMPOSITOR_WITH_VULKAN`,
`BROCOMPOSITOR_ENABLE_API`, `BROCOMPOSITOR_BUILD_TESTS`,
`BROCOMPOSITOR_BUILD_TEST_CLIENTS`, `BROCOMPOSITOR_COVERAGE`, and
`BROCOMPOSITOR_VULKAN_INCLUDE_DIR`.

## Documentation

- [Architecture, Recovery & Surface Contract](docs/architecture.md) — role
  split, `brodisplays` integration, header tree, async shell workers, crash
  recovery journal, threading, Vulkan importer, and CMake options.
- [Platform Backends & Tests](docs/backends.md) — macOS shell details, measured
  macOS 26 quirks, SSH TCC permissions, Wayland server protocols, and test
  suites.

## License

[MIT](LICENSE)
