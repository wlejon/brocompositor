# Platform Backends & Test Suites

This document details `brocompositor`'s macOS shell backend, Linux Wayland
display server role, and per-platform test suites. For portable architecture,
crash recovery, threading, and the Vulkan surface contract, see
[architecture.md](architecture.md).

## macOS: Shell Role (`mac::ShellBackend`)

`mac::ShellBackend` manages other applications' windows over WindowServer,
within what macOS permits without SIP changes or private Spaces APIs:

- **Discovery** needs no permission: the window server's list (`CGWindowList`,
  normal layer, regular applications), polled on the backend's thread and
  re-read at once on Accessibility notifications (window created, destroyed,
  moved, resized, retitled, (de)minimized) and, in a host that runs its main
  run loop, on `NSWorkspace` launch / terminate / activate notifications. With
  Accessibility a window is reported once its application's AX facts are in, so
  it arrives with its title, subrole, and state; AppKit's helper windows (the
  fullscreen-transition window, a fullscreen window's title-bar strip:
  `AXUnknown`, untitled, no close button) are not reported. Without Screen
  Recording other applications' titles come from Accessibility, or are empty
  without it too.
- **Off-screen windows** (with Accessibility; without it a window that leaves
  the screen is simply removed): minimized windows stay, reported minimized; a
  fullscreen window stays while another Space is active; a window on another
  Space or of a hidden application is removed after 1 s (as a cloaked window on
  another virtual desktop is on Windows) unless the backend hid it, and comes
  back as a new window; a closed or ordered-out window is removed. AX tells
  these apart: minimized windows are in `AXWindows`, windows on an inactive
  Space are not but their elements still answer (and can be moved), closed /
  ordered-out ones answer `kAXErrorInvalidUIElement`. The window server's
  records of the last three are identical.
- **Operations** (place, hide/show, focus, close) need Accessibility. Each
  application gets a worker thread with its own run loop and `AXObserver`;
  every AX element the backend uses gets the messaging timeout (`ax_timeout`,
  1 s), so a hung application fails its own operations after a timeout and
  stalls nothing else. Without Accessibility every operation completes at once
  with `false` / `FocusResult::Unavailable`. An operation completes once the
  window server's list shows its result (at most 300 ms later), so `query()`
  agrees with it.
- **Workspaces** are emulated by parking off a display's bottom corner (see the
  measured limits below). The backend tries each display's bottom corners,
  reads back where the window went, and falls back to minimizing when more than
  64 x 64 pt stayed visible. Parked windows stay parked and journaled across
  Space switches. Fullscreen windows live in their own Space and are not hidden
  (refused).
- **Displays**: the display set, bounds, and scale (`dpi = 96 * pixels per
  point of the current mode`) come from `brodisplays` (CoreGraphics, kept
  current by its reconfiguration callback and topology poll, which wakes the
  tracking thread); the menu-bar / Dock insets of the work area come from
  `NSScreen.visibleFrame`. Coordinates are Quartz global points (see
  `geometry.h`). Edge reservations are virtual (the reported work area shrinks;
  other applications see no change); there is no appbar protocol on macOS.
- **Focus** is the frontmost application's key window (`AXFocusedWindow`;
  without Accessibility its front-most window in the window server's order).
  Focusing makes the application frontmost (`AXFrontmost`, then
  `NSRunningApplication` if that changed nothing) and raises the window. There
  are no `MoveSizeStarted`/`Ended` events.
- **Capture**: `mac::WindowCapture` streams one window with ScreenCaptureKit
  (Screen Recording permission) and copies each frame with a Metal blit into a
  `mac::SurfaceRing` of IOSurface-backed textures, signalling a
  `MTLSharedEvent` timeline; the Vulkan importer imports both through MoltenVK
  (`VK_EXT_metal_objects`). A `SurfaceRing` can be fed IOSurfaces directly.
  Frames are sRGB whatever the display's colour space. `closed()` is true once
  the stream stops, the window leaves the window server, or (with
  Accessibility) the window's AX element is gone (see below for why the last
  one is needed).
- **Permissions** are queried, never requested (`mac::query_permissions()` does
  not prompt or open System Settings). `responsible_path` names the binary
  `tccd` checks the grants against.

### Measured macOS 26 Behaviour (26.6.2, M2 Pro)

These were established live with `BROCOMPOSITOR_TRACE=1` (the backend's
decisions on `stderr`) and throwaway probes; the tests pin the parts the
backend relies on.

- **Parking.** A window can't be placed entirely off the displays. A requested
  position that leaves any part of the window on a display is kept horizontally
  (1 pt is enough); one entirely beyond them is pulled back so 40 pt remain.
  Vertically the title bar is kept inside the display's visible frame: never
  above the menu bar, never below a bottom Dock's top edge (on a 1496 x 967 pt
  display with a bottom Dock the lowest top edge is `y = 876`). So the best
  park leaves a 1 pt column from the title bar to the display's bottom
  (1 x 91 pt there). Not measured here: multiple displays (the Mac has one; the
  candidates avoid corners whose window would cover another display, and the
  read-back + minimize fallback covers whatever the window server does), a side
  Dock, and Stage Manager (off on this Mac; untested).
- **Fullscreen.** Entering fullscreen moves the window to its own Space and
  switches to it. For the length of the animation AppKit shows an extra
  normal-layer window covering the display (`AXUnknown`, untitled), and the
  window itself is briefly on an inactive Space. Windows left on the desktop
  Space are then off screen in `CGWindowList` and missing from `AXWindows`, yet
  their AX elements still work.
- **Minimize / close.** A minimized window stays in `CGWindowList`, off screen,
  with its old bounds, and in `AXWindows` (subrole `AXDialog` while minimized).
  AX destroys and re-creates a window's element when it is deminiaturized (same
  `CGWindowID`), so notifications must be re-subscribed per element. AppKit
  ignores `close` (and moves) while the Dock's (de)miniaturize animation runs.
  A closed window stays in `CGWindowList`, off screen (next bullet).
- **Closed windows stay in the window server.** After `-[NSWindow close]` (also
  with `releasedWhenClosed` and every reference dropped) the window stays in
  `CGWindowList`, off screen, with its id, bounds, and title, and in
  `SCShareableContent` (`onScreen` 0), for as long as its process lives
  (measured for 15 s); nothing in either tells it from an ordered-out window.
  Only AX does: the element turns invalid. When the process exits the window
  leaves the list and its ScreenCaptureKit stream stops
  (`SCFrameStatusStopped`, then `didStopWithError` `-3815`).
- **ScreenCaptureKit and windows that are not displayed.** A
  desktop-independent window stream captures the whole window wherever it is:
  parked with a 1 x 91 pt sliver on screen it keeps delivering full frames with
  new content (on Windows, DWM instead stops composing a fully off-screen
  window and the last frame stays). Closed or ordered out, the stream delivers
  the window's fade-out (frames darkening to black), then `SCFrameStatusIdle`,
  then `SCFrameStatusSuspended`, and keeps running; minimized, it goes straight
  to `Suspended`. Displayed again, it resumes with `Complete` frames. By
  default frames are in the display's colour space (on this Mac's panel sRGB
  `20B040` arrives as `54AD4F`); `colorSpaceName = kCGColorSpaceSRGB` returns
  the window's sRGB values exactly. The first frames of a just-created window
  come from its opening animation (316 x 198 pt for a 320 x 200 pt window).
- **The window server's list trails AX** by a few frames after a move.
- **Titles without Screen Recording.** `CGWindowList` omits other processes'
  window names; AX titles work with Accessibility alone.
- **AX messaging timeouts are per element**: an element copied out of another
  (a window out of the application) starts at the system default (measured
  ~1.5 s, documented 6 s), not the parent's timeout.
- **Frontmost application.** Without a running main run loop,
  `NSWorkspace.frontmostApplication` and `NSRunningApplication.active` never
  change and `NSWorkspace` notifications never arrive. `GetFrontProcess`
  (deprecated, not removed) is current and answers in ~1 ms even when the
  frontmost application hangs; the supported AX route (system-wide
  `AXFocusedApplication`) is current but blocks for the whole timeout on a hung
  frontmost application. The backend uses `GetFrontProcess`.
- **Finder** showing only the desktop does not become frontmost through
  `AXFrontmost` (it reports success); `NSRunningApplication activate` works
  from a background process.
- **`NSScreen`** in a process that does not run `NSApplication`'s event loop
  keeps the configuration it first read: after a display mode change it still
  reported the old size, even after spinning the main run loop. CoreGraphics
  (`CGGetActiveDisplayList`, `CGDisplayBounds`, the mode's pixel / point ratio)
  is always current.
- **Screen lock / display sleep.** While the display sleeps the session reports
  `CGSSessionScreenIsLocked` (loginwindow shields the screen); on wake without
  a password requirement it clears.

### Permissions Over SSH

`tccd` attributes a process started over ssh to
`/usr/libexec/sshd-keygen-wrapper` (identifier
`com.apple.sshd-keygen-wrapper`, launchd's ssh `Program`), not to the
`/usr/libexec/sshd-session` process that runs the connection. `tccd`'s log
(`log show --process tccd`) shows that subject for every request, and
`mac::query_permissions()` reports it as `responsible_path`.

Accessibility and Screen Recording are both checked against it
(`kTCCServiceAccessibility`, `kTCCServiceScreenCapture`;
`CGPreflightScreenCaptureAccess` and ScreenCaptureKit consult the same grant).
`tccd` never prompts for a platform binary: a missing grant is a silent denial.

To grant permission:
1. Open **System Settings > Privacy & Security > Accessibility** or **Screen &
   System Audio Recording** (the upper list, "Screen & System Audio Recording",
   not "System Audio Recording Only").
2. Click **+**, press **Cmd-Shift-G**, enter
   `/usr/libexec/sshd-keygen-wrapper`, add it, and enable it.
3. Any process started afterwards sees the grant (a new ssh command is enough).

## Linux: Wayland Server Role (`wl::ServerBackend`)

`wl::ServerBackend` runs a Wayland display server on its own thread, using
wlroots 0.18 for protocols, backends (headless, nested Wayland / X11, DRM/KMS +
libinput + libseat session) and input devices only: no `wlr_renderer`, no
`wlr_scene`. The host renders.

- **Windows** — mapped `xdg_toplevel`s feed the portable core (`WindowAdded`
  with `app_id`, `title`, `pid`, `parent -> owner`; `WindowChanged`;
  `WindowRemoved`), and core commands act on them: `PlaceWindow -> configure`,
  `SetWindowVisible -> not drawn (and suspended)`, `FocusWindow -> keyboard
  focus + activated`, `CloseWindow -> xdg_toplevel.close`. Each window is a
  tree of `SurfaceNode`s (root, subsurfaces, popups) for the host to draw.
  `xdg-decoration` is negotiated (server-side preferred;
  `server_side_decoration(id)` tells the host whether to draw the frame).
- **Outputs** — every output's presentable images are allocated by the server
  (GBM dmabufs with host-importable modifiers, dumb buffers, or shm for nested
  backends). Per `OutputFrame` the host `acquire_output_image()`s, renders, and
  `present_output()`s with damage, a render-done `sync_file`, and the surfaces
  it drew (they get frame callbacks and presentation feedback);
  `OutputPresented` reports the kernel / backend timestamps. Outputs become
  `MonitorsChanged`; layer-shell exclusive zones and `reserve_edge()` become
  work areas and `ReservationChanged`; `wlr-output-management` (`wlr-randr`)
  and `configure_output()` change modes, scale, and position.
- **Input** — devices feed `PointerMotion`/`PointerButton`/`KeyboardKey`/...
  server events; the host hit-tests (`hit_test()`, `hit_test_layer()`) and
  routes with `pointer_route()` / `pointer_button()` / `keyboard_key()`. Keys
  carry the post-key modifier state so routed modifiers stay in order with
  routed keys. Virtual devices (`inject_*`) drive the same path.
- **XWayland** — started lazily on the first X11 connection (`XwaylandMode`).
  X11 windows join the same model: `WM_CLASS -> app_id`,
  `WM_TRANSIENT_FOR -> owner`, `_NET_WM_PID`, title, maximize / fullscreen
  states, focus, close via `WM_DELETE_WINDOW`; override-redirect windows
  (menus, tooltips) are `unmanaged_surfaces()`. X surfaces are
  `ClientSurface`s like any other. `CLIPBOARD` and `PRIMARY` are bridged to the
  Wayland selections. HiDPI: X windows live in layout coordinates 1:1 with
  scale-1 buffers, so on a scaled output the host scales them up (right size,
  soft) — X11 has no per-window scale; `GDK_SCALE` / `QT_SCALE_FACTOR` stay the
  user's choice.
- **Session** — `ext-session-lock`: while locked the server withholds every
  non-lock surface (hit tests, focus, frame callbacks, `window_surfaces()`),
  ends grabs, and sends `locked` only after each output presented a frame
  containing no client surface, so even a host that keeps drawing windows
  cannot leak them; only the lock client unlocks (a crashed locker leaves the
  session locked until a new locker takes over). Input that clients synthesize
  acts on nothing while locked: virtual keyboards / pointers (`wtype`,
  `wlrctl`, remote-desktop tools) are muted at the source, keys and buttons
  they produced just before the lock that the host routes after it are
  recognised and refused, and the input method is neither activated for the
  lock surface nor shown its text, and its commits go nowhere — unless the host
  allows a client (`ServerConfig::locked_virtual_input`,
  `set_locked_virtual_input()`, e.g. an on-screen keyboard). Input events carry
  `InputOrigin` (`Device` / `Host` / `Client` + `pid`).
- **Capture, Gamma, Idle & Foreign Toplevels** — Screen capture
  (`wlr-screencopy` v3, `ext-image-copy-capture` with output and toplevel
  sources) copies from host-presented output images, on the CPU when it can and
  otherwise as a `CaptureRequest` the host answers; damage-paced frames follow
  the host's present damage (`{Rect{}}` = nothing changed). Gamma control goes
  to the hardware LUT or, without one, to the host as `GammaChanged`. Idle
  notify + idle inhibit, foreign-toplevel list and management (taskbars:
  requests arrive as `WindowRequest`, `foreign = true`), and `xdg-activation`.
- **Supported Protocols** — `xdg-shell` (popups, wm capabilities, bounds),
  `subcompositor`, `wl_seat` (`xkbcommon`, touch), `tablet-v2` (tools, pads),
  `pointer-constraints` + `relative-pointer`, `keyboard-shortcuts-inhibit`,
  `text-input-v3` + `input-method-v2` (IME popups join the focused window's
  tree), `virtual-keyboard` / `virtual-pointer`, `data-device` /
  `primary-selection` / `data-control`, `layer-shell`, `xdg-decoration`,
  `viewporter`, `fractional-scale`, `presentation-time`, `linux-dmabuf` v4
  (feedback from the host's importable formats), `cursor-shape`,
  `xdg-activation`, `xdg-output`, `output-management`, `ext-session-lock`,
  `wlr-screencopy`, `ext-image-copy-capture` (+ output and foreign-toplevel
  capture sources), `ext-foreign-toplevel-list`,
  `wlr-foreign-toplevel-management`, `wlr-gamma-control`, `ext-idle-notify`,
  `idle-inhibit`.
- **Placement** — a new window opens centred in the work area; one larger than
  the work area is configured down to it (X11 and Wayland alike) unless its
  minimum size is larger, in which case it starts at the work area's corner.

## Test Suites

All tests are real `ctest` executables (failures counted in every
configuration, no `assert`).

### Portable Core & Bronze JS API (All Platforms)

| Test | Covers |
|------|--------|
| `test_layout` | Pure BSP/dwindle, master-stack, columns, grid layouts, and edge snapping |
| `test_window_manager` | Core window-manager state, monitors, workspaces, focus history, and tiling transitions |
| `test_window_policy` | Window placement, rules, floating/tiling policies, and workspace invariants |
| `test_window_interaction` | Interactive move/resize/snap state machine |
| `test_event_queue` | Thread-safe MPSC `EventQueue` push, drain, wait, and wake hook |
| `test_shell_common` | Portable crash-recovery journal atomic persistence and per-process serial workers |
| `brocompositor_test_api`, `brocompositor_test_api_gc_stress` | Bronze JS API bindings (`brocompositor_api`) and GC stress/poison pass (`BRONZE_GC_STRESS=1;BRONZE_GC_POISON=1`, when `BROCOMPOSITOR_ENABLE_API=ON` and `BRASS_HOST_BACKEND` is available) |

### Windows

The Windows tests drive the real OS against windows owned by `bc_test_app`, a
child process they spawn, with the backend's `process_filter` confined to it:
- The user's windows are never moved, hidden, or closed.
- Edge reservations are removed on every exit path (release, destructor,
  console control handler, unhandled exception) and the work area of every
  monitor is compared with its original at the end.
- The user's foreground window is restored; every Windows test uses a private
  journal directory.
- `test_win_lifecycle` verifies cross-process window discovery (`WindowAdded`,
  `WindowChanged`, `WindowRemoved`), geometry, DPI, and title tracking.
- `test_win_appbar` verifies Explorer edge reservations, stacking, work-area
  shrinking, and cleanup on release/teardown.
- `test_win_integration` exercises `WindowManager` policy end-to-end against
  `win::ShellBackend` and `bc_test_app` windows.
- `test_win_capture` exercises Windows.Graphics.Capture (`win::WindowCapture`)
  into shared D3D11 surfaces and frame callbacks.
- `test_win_shell` exercises desktop-shell role attachment, overlay raising, and
  shell-hook attention events.
- `test_vulkan_import` (when `BROCOMPOSITOR_WITH_VULKAN=ON`) imports shared
  D3D11 texture handles and `ID3D11Fence` timelines into Vulkan and verifies
  sampled pixels.
- `test_win_focus` skips (exit 77) while the input desktop is not the user's
  Default desktop (screen saver, lock screen), since nothing can take the
  foreground then; a focus step that fails while low-level hooks saw real
  (non-injected) user input in the same moment is retried after the user goes
  quiet, never counted as a pass, and skips with that reason if the user never
  does.
- `test_win_ops` hangs a test application and checks that host calls return at
  once, other processes' operations go ahead, teardown is bounded, and the hung
  window stays journaled.
- `test_win_recovery` `TerminateProcess`-es a shell host that parked a window
  and reserved an edge and checks the next backend's recovery.

### macOS

The macOS tests drive windows of `bc_mac_test_app` (an AppKit child) the same
way, confined by `process_filter`; the runner should hold a user-activity
assertion (`caffeinate -u`) so a sleeping display wakes. What they can prove
depends on the permissions of the *responsible* process (printed by every
test): without them, the tests that need them skip with the permission and the
binary to grant it to.

| Test | Needs | Covers |
|------|-------|--------|
| `test_mac_permissions` | — | Permission query, honest `Unavailable`/`false` results without Accessibility, nothing moves |
| `test_mac_lifecycle` | Awake display | `WindowAdded` identity/geometry/monitor/dpi, moves, titles (with a permission), focus tracking + hand-back (unlocked), minimize, close, `report_existing` |
| `test_mac_displays` | Awake display | Menu-bar/Dock work areas, dpi, virtual reservations stacking / renegotiating / invisible to others |
| `test_mac_recovery` | Awake display (+ Accessibility for the kill) | Stale journal handling; `SIGKILL`ed host's parked window restored by the next backend |
| `test_mac_ops` | Accessibility | Place, park/show (journaled), minimize hiding, close, teardown restore, hung application |
| `test_mac_focus` | Accessibility, unlocked | Focus, `AlreadyFocused`, `Superseded`, focus-none -> Finder, tracking |
| `test_mac_surface_vulkan` | MoltenVK | `IOSurface` -> `SurfaceRing` -> Vulkan pixel check, timeline, leases, resize, adapter match |
| `test_mac_capture` | Screen Recording, unlocked (+ Accessibility for park / close) | ScreenCaptureKit window -> Vulkan exact sRGB pixel check; whole frames with new content while parked; suspended but open across minimize; closed on window close (AX) and on application exit; refusal without the permission |

### Linux

The Linux tests run a `ServerBackend` with a test host
(`tests/linux/wl_harness`: `WindowManager` + hit-test routing + CPU compositor)
in a private `XDG_RUNTIME_DIR`, and drive real clients: `bc_wl_client` (a
scripted client that prints what it receives), plus `weston-simple-shm` /
`-damage` / `-dmabuf-egl`, `foot`, `wl-clipboard`, `wlr-randr`,
`gtk3-widget-factory`, a Qt 6 example, and `Xvfb` when installed (missing
programs are skipped, not failed).

| Test | Covers |
|------|--------|
| `test_wl_window` | Map/`WindowAdded`, content, subsurface + popup tree, place/tiling, workspace hide, close, viewporter, decorations |
| `test_wl_input` | Pointer/keyboard routing, focus, cursor clamping, typing a command into `foot` |
| `test_wl_clipboard` | `wl-clipboard` (data-control) and data-device clients, primary selection |
| `test_wl_layer` | Layer-shell exclusive zones, work area, `reserve_edge`, exclusive keyboard |
| `test_wl_outputs` | `wlr-randr`, scale / fractional scale, `add_output`, mode change, disable |
| `test_wl_frames` | Frame-callback pacing, presentation feedback, hidden windows, buffer reuse |
| `test_wl_clients` | `weston` demos, GTK 3, Qt 6: map, content, animation, close |
| `test_wl_nested` | Wayland-nested child server (content, input, resize, close); X11 under `Xvfb` |
| `test_wl_vulkan` | dmabuf client -> Vulkan import + pixel check (every capable device incl. lavapipe); Vulkan -> output image -> present |
| `test_wl_drm` | DRM/KMS on an unused card (`vkms`) via `libseat`; opt-in |
| `test_wl_lock` | Session lock vs a hostile victim (pointer/keyboard/popup/grab, pixels) with lock-aware and naive hosts, locker crash, takeover; `wtype` / `wlrctl` / IME commits and pre-lock client keys refused while locked, host allow-list; `swaylock` |
| `test_wl_xwayland` | X11 client (`WM_CLASS`, transient, override-redirect, states, focus, `WM_DELETE_WINDOW`), `xterm` typing, `xeyes`, GTK 3 on X11, oversize placement |
| `test_wl_xselection` | `xclip` / `xsel` <-> `wl-copy` / `wl-paste`, `CLIPBOARD` and `PRIMARY` |
| `test_wl_input_protocols` | Touch, tablet tool + pad, pointer lock/confine + relative pointer, shortcuts inhibit, `wtype`, `wlrctl` pointer |
| `test_wl_text_input` | `text-input-v3` <-> `input-method-v2`: preedit, commit, keyboard grab (bypassed while locked), IME popup, `foot` |
| `test_wl_capture` | `grim` (full + region) pixels, `ext-image-copy-capture` output frames paced by damage, toplevel source via the host, `host_capture_copies` |
| `test_wl_taskbar` | `ext-foreign-toplevel-list`, `wlrctl` toplevel list/find/focus/minimize/close, `xdg-activation` |
| `test_wl_session` | `swayidle` idle/resume, idle inhibitor, `wlsunset` gamma ramps + restore, oversize Wayland placement |
| `test_wl_brodisplays` | `brodisplays` as a client: outputs (names, modes, layout, primary) as the server has them, mode change and test-then-revert reaching the outputs, night light as gamma ramps, released on disable and on disconnect (built when `brodisplays` and its `xcb` / `xcb-randr` / `xau` dependencies are present) |

Notes on Linux test environment:
- XWayland tests set `XWAYLAND_NO_GLAMOR=1`: glamor cannot render into `LINEAR`
  dmabufs on NVIDIA, and software rendering is enough for the checks. They need
  XWayland in wlroots and `Xwayland` installed, else they skip.
- Extra clients exercised when installed: `xterm`, `xeyes`, `xclip`, `xsel`,
  `swaylock`, `grim`, `wtype`, `wlrctl`, `wlsunset`, `swayidle`,
  `dbus-run-session`.
- `test_wl_drm` needs DRM master, so it skips unless `BROCOMPOSITOR_DRM_DEVICE`
  names an unused KMS card (load `vkms` and use its card node) and a `libseat`
  backend is reachable (e.g. `seatd -g video` with the user in `video`, then
  `LIBSEAT_BACKEND=seatd`).
