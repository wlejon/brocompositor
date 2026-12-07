# brocompositor Architecture

This document covers `brocompositor`'s role split, `brodisplays` integration,
header layout, asynchronous shell model, crash recovery journal, threading,
surface contract, Vulkan importer, and build configuration. For platform-specific
backend behaviour and test suites, see [backends.md](backends.md).

## Role Split & `brodisplays` Integration

`brocompositor` plays two distinct roles depending on the platform:

| Platform | Role | What the backend does |
|----------|------|-----------------------|
| Windows  | **shell** over DWM | Manages top-level windows owned by other processes |
| macOS    | **shell** over WindowServer | Manages other applications' windows (window-server list + Accessibility) |
| Linux    | **display server** (Wayland, wlroots 0.18) | Owns clients, surfaces, and outputs; the host renders the outputs |

All roles share one portable core and one surface contract; the two shell
backends also share their asynchronous operation model and crash-recovery
journal (`shell.h`, `src/shell/`). Nothing else is pretended to be common.

Displays follow the same split through the sibling library
[brodisplays](https://github.com/wlejon/brodisplays):

- **Windows, macOS** — the OS owns the displays and `brocompositor` observes
  them. Which displays exist, their bounds, DPI / scale, which is primary, and
  when any of that changes come from `brodisplays` (its watcher window sees
  `WM_DISPLAYCHANGE` on Windows; the CoreGraphics reconfiguration callback plus
  a topology poll on macOS). The shells add only what is theirs: the work area
  (Windows `rcWork`, which appbars and the taskbar shape; macOS `NSScreen`'s
  menu-bar / Dock insets), the platform handle (`HMONITOR`), edge reservations,
  and stable `MonitorId`s. Sleeping and mirroring displays are not monitors.
- **Linux** — `brocompositor` *is* the display server: it owns its outputs
  (`configure_output()`, wlr-output-management) and publishes them (`wl_output`,
  `zwlr_output_management_v1`, `zwlr_gamma_control_v1`). It does not take its
  topology from `brodisplays`, which would only be asking itself. `brodisplays`
  is one of its clients, like `wlr-randr` or `wlsunset`: `test_wl_brodisplays`
  runs it against the server and checks that the outputs it lists are the
  server's, that a mode change and a test-then-revert made through it reach the
  outputs, and that its night light arrives as the server's gamma ramps
  (`gamma()` / `GammaChanged`) and is dropped when it lets go or disconnects.

## Header Tree & CMake Targets

```
include/brocompositor/
  geometry.h        Rect/Point/Size/Margins/Edge/Direction
  events.h          facts: WindowAdded/Removed/Changed, FocusChanged, MoveSize*, MonitorsChanged, ReservationChanged
  commands.h        decisions: PlaceWindow, SetWindowVisible, FocusWindow, CloseWindow
  event_queue.h     MPSC queue the host drains on its own thread
  layout.h          pure layouts: BSP (dwindle), master-stack, columns, grid; snapping
  window_manager.h  the policy core (monitors, workspaces, focus history, tiling)
  surface.h         SurfaceSource: shareable GPU images + sync, leased per frame
  shell.h           shell-role vocabulary: Completion<T>, FocusResult, RecoveryReport
  api.h             Bronze JavaScript API registration entry point (brocompositor_api)
  win/shell_backend.h   Windows shell backend
  win/capture.h         Windows.Graphics.Capture -> SurfaceSource
  mac/shell_backend.h   macOS shell backend, permission query
  mac/capture.h         ScreenCaptureKit -> SurfaceRing (IOSurface + MTLSharedEvent) -> SurfaceSource
  linux/server.h        Wayland server role (ServerBackend, ClientSurface, outputs, input routing)
  linux/server_events.h server-role events: output frames/presents, surface trees, layers, raw input
  linux/input_events.h  server-role input events: touch, tablet tools/pads, pointer constraints, shortcut inhibit
  linux/session_events.h server-role session events: XWayland, unmanaged surfaces, lock, idle, capture, gamma
  linux/cpu_mapping.h   CPU view of shm / LINEAR dmabuf images (tests, software hosts)
  vulkan/importer.h     optional Vulkan import: D3D11 handles (Windows), dmabuf + sync_file (Linux),
                        IOSurface + MTLSharedEvent via MoltenVK (macOS)
```

CMake targets:
- `brocompositor::core` — portable, pure layout and window-management policy
- `brocompositor::win` — Windows DWM shell backend (`WIN32`)
- `brocompositor::mac` — macOS WindowServer shell backend (`APPLE`)
- `brocompositor::wayland` — Linux Wayland display server (alias: `brocompositor_wayland`)
- `brocompositor::vulkan` — optional Vulkan external memory/sync importer
- `brocompositor_api` — optional Bronze JavaScript binding (`BROCOMPOSITOR_ENABLE_API=ON`)
- `brocompositor::brocompositor` — interface target linking all available components

The core never moves a window unless the host opts a workspace into a tiling
layout (`LayoutMode::Floating` is the default).

## Shell Role: Asynchronous by Construction

Every operation on another process's window can block on that process
(`SetWindowPos` and `ShowWindow` send messages the target's thread must answer;
every Accessibility call is served by the target app's main thread). The shell
backends therefore never run one on the caller's thread:

- `place`, `set_visible`, `focus`, and `close` queue the operation to a worker
  that serves only the target process and return a `Completion<T>`
  (`std::shared_future`) the host may wait on, poll, or drop.
- A hung application stalls its own worker and nothing else; operations on one
  process run in issue order; a later `focus()` supersedes an earlier one
  (`FocusResult::Superseded`).
- `execute(Command)` is the fire-and-forget form for the core's commands.
- On Windows, edge reservations are negotiated with Explorer on the shell
  thread and granted through `ReservationChanged`.

### Replacing Explorer as the Windows Desktop Shell

A host that replaces Explorer as the session's shell (a Winlogon shell) calls
`attach_desktop_shell(hwnd)` on its window's thread:
- The window becomes the shell window (`SetShellWindow`, then
  `SetTaskmanWindow`), stays beneath every application window, and is never
  activated by a click, until `set_shell_raised(true)` lifts it over them with
  the keyboard for an overlay (a launcher or panel).
- With no Explorer, `reserve_edge` sets the work area itself.
- Every backend listens to the shell hook as well: what it reports feeds the
  same window tracking as the WinEvent hooks, and `HSHELL_FLASH` becomes
  `WindowAttention`.
- In the Bronze JS API this is `isDesktopShell()`, `setShellOverlay(active)`,
  and the `windowAttention` event, supplied by the host through
  `api::setShellRole`.

## Crash Recovery Journal

State a shell backend changes outlives it: windows it parked off-screen or
minimized for a hidden workspace, and (Windows) appbar reservations held by
Explorer. The destructor undoes all of it (waiting at most `shutdown_timeout`
for unresponsive applications).

Against crashes and hard kills, each instance mirrors that state in a journal
file:
- Path: `<journal_dir>/<pid>-<start time>.journal`, rewritten atomically on
  every change and removed on a clean shutdown.
- Default directories: `%LOCALAPPDATA%\brocompositor\journal` (Windows),
  `~/Library/Application Support/brocompositor/journal` (macOS).
- A backend starting with `recover = true` claims the journals of dead
  instances (PID gone or reused: the start time is part of the name), puts each
  journaled window back if it is still the same window of the same process and
  still where the dead instance left it, removes leaked appbars, and reports the
  outcome via `recovery()`.

What a hard kill (`TerminateProcess`, `SIGKILL`, power loss) can and cannot
leave behind:
- **Parked / minimized windows** stay hidden until the next backend starts with
  the same journal directory; nothing undoes them sooner. If no backend ever
  starts again, `rescue_offscreen_windows()` (a heuristic for state no journal
  describes) or the user (Window > Move to Display, Win+Shift+Arrow) is the
  remedy.
- **Appbars / reservations**: On Windows, Explorer itself reclaims the screen
  strip of an appbar whose window died with its process (verified on Windows 11
  by `test_win_recovery`); the journal's `ABM_REMOVE` is the fallback for
  shells that do not. macOS reservations are virtual and die with the process.
- **Skipped / deferred entries**: A window that its application closed, or
  moved back on screen itself, since the kill is left alone (counted as
  skipped). A journal written by an instance without Accessibility (macOS)
  cannot be acted on and is handed back for a later instance that has it.
- **Pre-death cleanup**: Process-wide `win::emergency_release_reservations()`
  removes reservations from a console control handler or an unhandled-exception
  filter, before the process dies, where the platform still runs such code.

## Threading Model

- **Event delivery**: Backends push value snapshots into an `EventQueue` from
  their own threads; the host drains it on its thread. No callback runs host
  code except the queue's optional wake hook (and
  `WindowCapture::set_frame_callback`, which fires on a WGC thread-pool thread).
- **Windows**: One shell thread per `ShellBackend` owns the WinEvent hooks, the
  listener window (work-area broadcasts, and `brodisplays`' topology changes
  posted to it from `brodisplays`' watcher thread), and the appbar windows.
  Window operations run on per-process worker threads (per-monitor-v2 DPI);
  workers start on demand and exit when idle.
- **macOS**: One tracking thread per `ShellBackend` reads the window server's
  list; one worker thread per managed application runs a `CFRunLoop` with its
  `AXObserver` and the application's operation queue.
- **Linux**: One server thread per `ServerBackend` owns the `wl_display` and
  every wlroots object. Queries read a mutex-guarded mirror; mutations are
  posted to the server thread (an `eventfd` job queue) and synchronous ones
  wait for the result. Events arrive on two queues: `events()` (portable) and
  `server_events()` (server role).

## Surface Contract & Vulkan Importer

A `SurfaceSource` exposes a small set of OS-native shareable images
(`SharedImage`, imported once per `id`) and a sync primitive. Per frame the
host leases the newest frame (`acquire`), GPU-waits its sync, samples, and
`release`s once its GPU work completed. Leased images are never overwritten.

- **Windows**: D3D11 textures with `SHARED_NTHANDLE`, ordered by a shared
  `ID3D11Fence` imported in Vulkan as a timeline semaphore
  (`VK_KHR_external_memory_win32`, `VK_KHR_external_semaphore_win32`, Vulkan
  1.2 timeline semaphores). The producer device is created on the host's
  adapter by LUID.
- **Linux**: Each client buffer is a `SharedImage` — dmabuf planes + DRM FourCC
  + explicit modifier, or a `wl_shm` fd — with damage since the last acquire, a
  per-frame `sync_file` (the buffer's implicit fence), and buffer release when
  no lease remains. The Vulkan importer imports dmabufs with
  `VK_EXT_image_drm_format_modifier` (multi-plane, disjoint when planes are
  separate buffers), waits `sync_file`s as temporary `SYNC_FD` semaphores,
  exports render-done `sync_file`s, and reports `dmabuf_formats()` for the
  server to advertise. `shm` images are uploaded by the host.
- **macOS**: IOSurface-backed images (`ImageHandleType::IOSurface`) ordered by
  a `MTLSharedEvent` timeline (`SyncHandleType::MetalSharedEvent`), waited like
  the Windows fence. MoltenVK imports them with `VK_EXT_metal_objects`
  (`VkImportMetalIOSurfaceInfoEXT`, `VkImportMetalSharedEventInfoEXT`); there
  is no queue-family transfer (`VK_QUEUE_FAMILY_IGNORED`). Adapters match by
  `MTLDevice.registryID`, which MoltenVK reports in `deviceLUID`.

The Vulkan importer builds whenever Vulkan headers are found (`VULKAN_SDK`,
`CMAKE_PREFIX_PATH`, or `-DBROCOMPOSITOR_VULKAN_INCLUDE_DIR=<dir>`); it never
links a Vulkan loader.

## Dependencies & CMake Options

`brocompositor` depends on [brodisplays](https://github.com/wlejon/brodisplays):
- **Windows & macOS**: Required to query display bounds, DPI/scale, primary
  status, and listen for display hotplug events.
- **Linux**: Used for the `test_wl_brodisplays` client integration test
  (requires `libxcb-randr0-dev` and `libxau-dev`).

There are no git submodules: `brodisplays` (and `bronze`, for the JavaScript
API) is a `bro_dependency()` entry in `CMakeLists.txt`, resolved through
`cmake/bro_deps.cmake` in this order:
1. An existing CMake target (from a superbuild);
2. A working tree beside the top-level project (`../brodisplays`), or
   `-DFETCHCONTENT_SOURCE_DIR_BRODISPLAYS=<path>`;
3. The head of its `main` branch, fetched from GitHub at configure time.

### Build Options

- `-DBROCOMPOSITOR_WITH_WAYLAND=ON|OFF` (Linux, default `ON` when wlroots 0.18
  is found): build the Wayland display server role. Protocol headers are
  generated with `wayland-scanner` at build time. Without wlroots 0.18 (Ubuntu
  24.04 ships 0.17), Linux builds the portable core, shell plumbing, and Vulkan
  importer.
- `-DBROCOMPOSITOR_WITH_VULKAN=ON|OFF` (default `ON` when Vulkan headers are
  found): build the optional Vulkan surface importer (`brocompositor::vulkan`).
- `-DBROCOMPOSITOR_ENABLE_API=ON|OFF` (default `ON` when top-level): build the
  standalone Bronze JavaScript API (`brocompositor_api`; `bronze` from
  `../bronze` or the head of its `main` branch).
- `-DBROCOMPOSITOR_BUILD_TESTS=ON|OFF` (default `ON` when top-level): build
  test suites and test client binaries.
- `-DBROCOMPOSITOR_BUILD_TEST_CLIENTS=ON|OFF` (default `OFF`): build only the
  scripted Wayland test clients (`bc_wl_client`, `bc_wl_input_client`,
  `bc_wl_session_client`) for hosts driving them against their own server when
  `BROCOMPOSITOR_BUILD_TESTS=OFF`.
- `-DBROCOMPOSITOR_COVERAGE=ON|OFF` (default `OFF`): instrument GCC/Clang with
  `gcov` for code coverage.
- `-DBROCOMPOSITOR_VULKAN_INCLUDE_DIR=<dir>`: explicit path to Vulkan headers.
