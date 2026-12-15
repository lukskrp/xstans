# `xstans` Target Modular Architecture

This document defines the architectural charter and target modular design of **xstans** *(Latin `exstans` — "to stand out")*.

---

## 1. Confirmed Architectural Decisions (ADRs)

| ADR | Area | Decision |
|---|---|---|
| **ADR-001** | **Git History & Provenance** | Keep full upstream `X11Libre/xserver` git history on `main`, anchored by `fork-point/xlibre-2026-12` (`02176e3c`), with `upstream-xlibre` configured fetch-only (`--pushurl DISABLED`). |
| **ADR-002** | **Graphics & Driver ABI** | Break legacy Xorg DDX/SDK ABIs cleanly. Drop `legacy_nvidia_padding`, `legacy_nvidia_340x`, `sdksyms.sh`, `ProcVector` driver patching, and external Xorg video DDX loading. Standardize exclusively on **Linux DRM/KMS + GBM/EGL** (AMD `amdgpu`, Intel `xe`/`i915`, `nouveau`/NVK, VirtIO-GPU, modern NVIDIA `570+` open kernel modules). |
| **ADR-003** | **Implementation Language** | Refactor forked core, KMS, and render layers in **modern C17** (native Meson integration), reserving a clean **Rust staticlib (`extern "C"` C ABI)** seam for new security-critical subsystems (`xstans-cap` capability broker and new wire parsers) once Phase 2 establishes opaque module boundaries. |
| **ADR-004** | **Target OS Scope** | **Linux-only** first-class target (`DRM/KMS`, `libinput`, `xkbcommon`, `libseat`/`systemd-logind`, `dma-buf`, `syncobj`, `SCM_RIGHTS`, `SO_PEERCRED`, `pidfd`, `epoll`/`io_uring`, `cgroup v2`). All Windows, macOS, GNU/Hurd, Solaris, and BSD server trees are pruned in Phase 1. |
| **ADR-005** | **Compositor Ownership** | `xstans` owns the authoritative visual scene, compositor, color/HDR pipeline, and global DRM plane allocator; external WMs (`dwm`, `Ocimum`/Muffin, `SonicDE`/KWin) own desktop policy. Enforces two strictly mutually exclusive modes (`native` vs. `external`)—never split-brain. See `docs/adr/005-compositor-and-presentation-ownership.md`. |
| **ADR-006** | **Scene & Output Model** | Separates `xstans_window`, `xstans_surface`, `xstans_buffer`, `xstans_scene_node`, `xstans_output`, and `xstans_gpu`/`crtc`/`plane` inside `xstans_server_t` (no `ScreenRec`-as-monitor conflation and no file-static extension state). See `docs/adr/006-window-surface-buffer-scene-output-model.md`. |

---

## 2. Design Philosophy: Shared Display Server, Modular Internals, Opt-In Cooperation

`xstans` rejects a false binary in Linux desktop architecture:

- **Why not keep the Xorg/XLibre monolith?** Global mutable state (`screenInfo`, `ProcVector[]`, `clients[]`), braided 1980s software rasterization (`mi`/`fb`/`exa`), legacy DDX ABI locks, and ambient cross-client access make modern display features (HDR, fractional scaling, crash isolation, security) fragile and slow to evolve.
- **Why not adopt Wayland's per-DE compositor model?** Wayland collapses the display server, hardware KMS driver, input stack, compositor, window manager, and inter-app portal policy into every single desktop environment. Every DE ends up re-implementing KMS/HDR/VRR/portals, and legitimate cross-app tools (window switchers, bars, screen capture, global hotkeys, accessibility, developer automation) break inconsistently across compositors.

**The `xstans` principle:**
1. **One shared, modular Linux display server** owns hardware modesetting, GPU compositing, input, scaling, and capability mediation.
2. **Window managers and desktop shells remain pluggable clients** holding explicit `window.manage` capabilities — no DE has to maintain its own KMS/DRM compositor stack.
3. **Secure by default, simple when opted in:** Clients start isolated (no ambient keylogging, window snooping, or forged input), but applications and tools can request clear, typed capabilities over `xstans-cap` — mediated once at the display server so opted-in cross-app communication works identically across every desktop environment.

---

## 3. Six-Subsystem Modular Decomposition

`xstans` decomposes the legacy monolith into **six strictly layered subsystems** with an acyclic dependency graph enforced at the Meson link layer (strict `-fvisibility=hidden`, private headers sealed inside each subsystem, zero cross-subsystem global variable access):

```mermaid
flowchart TB
    subgraph Clients["Clients & Desktop Ecosystem"]
        NativeApp["Native / OTK / GTK / Qt / SDL Apps"]
        LegacyX11["Legacy X11 Apps"]
        WM["Pluggable WM / Panel / Shell"]
        Tools["Opted-In Tools (Capture, Hotkeys, A11y, Automation)"]
    end

    subgraph Protocol["Protocol & Translation Layer"]
        Proto["xstans-proto<br/>(Fractional Scale, HDR/Color, Cap-Gated IPC)"]
        Compat["xstans-compat-x11<br/>(Isolated X11 Wire Protocol + Extensions)"]
    end

    subgraph Core["Core Server Subsystems (Opaque C17 Handles)"]
        Bus["xstans-core<br/>(Async Event Loop, Object Graph, Resource Registry)"]
        Cap["xstans-cap<br/>(Capability Broker — Rust staticlib via C ABI)"]
        Input["xstans-input<br/>(Threaded libinput + xkbcommon Pipeline)"]
        Render["xstans-render<br/>(DMA-BUF + Explicit Sync + HDR Scene Pipeline)"]
    end

    subgraph Backend["Linux Hardware & Test Backends"]
        KMS["xstans-kms<br/>(Atomic DRM/KMS + GBM/EGL + VRR + libseat)"]
        Headless["xstans-headless<br/>(Virtual / CI Test Backend)"]
    end

    NativeApp --> Proto
    NativeApp --> Compat
    LegacyX11 --> Compat
    WM --> Proto
    WM --> Compat
    Tools -->|"Explicit Capabilities"| Cap
    Proto --> Bus
    Compat --> Bus
    Bus <--> Cap
    Bus <--> Input
    Bus <--> Render
    Render --> KMS
    Render --> Headless
    Input --> KMS
```

### Subsystem Responsibilities

1. **`xstans-core` (C17):**
   - Replaces scattered `dix/` + `os/` globals with an explicit `struct xstans_server *` root instance owning `xstans_output`, `xstans_surface`, `xstans_client`, and `xstans_seat` objects.
   - Linux `epoll` (with optional `io_uring` path) event loop, `SCM_RIGHTS` FD passing, and kernel-authenticated client identity via `SO_PEERCRED` + `/proc/<pid>/cgroup` (cgroup v2).
   - Static, immutable request dispatch tables — no runtime `ProcVector` monkey-patching.
2. **`xstans-kms` (C17):**
   - Direct Linux **DRM/KMS Atomic Modesetting** + **GBM/EGL** backend built by distilling `modesetting` and removing the `hw/xfree86` PCI/VGA/int10/loader layer.
   - Native `libseat` / `systemd-logind` VT & device-fd handoff (zero setuid root required).
   - Hardware cursor planes, VRR / adaptive sync, multi-GPU PRIME DMA-BUF import/export, hotplug resilience, `libdisplay-info` EDID/DisplayID 2.0 + CTA-861 HDR metadata parsing, and graceful GPU reset recovery.
3. **`xstans-render` (C17):**
   - Decoupled GPU-first compositing & buffer pipeline built around **DMA-BUF** + **explicit sync** (`DRI3 1.4` / DRM syncobj timelines) + **EGL/GLES3** (with a clean hook for future Vulkan composition).
   - First-class color-space and **HDR/WCG** pipeline (informed by XLibre's `Xext/iris/` frame-generation concepts, without DRI2 or MinGW32 coupling).
   - Minimal software fallback (`pixman` / dumb-buffer) isolated behind the backend vtable for headless CI and early bring-up, allowing legacy `mi`/`fb` software paths to be pared down over time.
4. **`xstans-input` (C17):**
   - Dedicated non-blocking `libinput` + `xkbcommon` thread decoupled from rendering and slow clients.
   - Capability-gated event delivery: unfocused clients cannot sniff raw keystrokes (`XI2` raw events / `Record` / `XTest` require explicit `xstans-cap` authorization), killing ambient X11 keylogging while preserving clean opted-in global hotkeys and accessibility.
5. **`xstans-proto` & `xstans-compat-x11` (C17):**
   - **`xstans-compat-x11`:** Isolates legacy X11 wire-protocol compatibility (`Core`, `RandR`, `Render`, `Composite`, `Damage`, `Present`, `DRI3`, `XFixes`, `XI2`, `XKB`, `SHM`, `Sync`, `GLX/DRI3`) onto the `xstans-core` object model using typed `rpcbuf` serialization. Legacy X11 clients continue to run without dictating internal server ABI.
   - **`xstans-proto`:** Clean modern extensions for:
     - **Per-output fractional scaling** (explicit logical geometry + per-surface physical scale factor + viewport presentation, eliminating blurry XRandR downscaling hacks).
     - **HDR / Color Management** (per-surface transfer function, primaries, mastering luminance, and output color state).
     - **Opt-in Inter-App Display Communication** (capability-gated window introspection, surface capture, global shortcuts, clipboard/DnD bridging, and synthetic input).
6. **`xstans-cap` (C17 interface, optional Rust staticlib implementation):**
   - Replaces static startup-only `Xnamespace` + `XACE` hooks with a dynamic, default-deny **capability broker**.

---

## 4. Opt-In Inter-App Capability Model (`xstans-cap`) & Rust C-ABI Seam

### Core Capability Taxonomy
Every connected client is stamped by the Linux kernel (`SO_PEERCRED` UID/PID + cgroup v2 path) and starts with only **self-surface** authority. Cross-client or privileged display operations require an explicit, typed capability:

| Capability | Scope | Typical Opted-In Consumer |
|---|---|---|
| `window.manage` | Global / Workspace | Pluggable window manager, desktop shell (layout, focus, stacking, reparenting, `GrantPeer`) |
| `display.introspect` | Global / App-filtered | Panels, docks, taskbars, window switchers, tiling helpers |
| `display.capture` | Output or specific Window ID | Screenshot tools, screen recorders, remote desktop, video calls |
| `input.hotkey` | Specific key chord | App launchers, push-to-talk, media controls, WM bindings |
| `input.inject` | Target Window or Global | Accessibility tools, on-screen keyboards, test automation |
| `selection.bridge` | Directional (`read`/`write`) | Clipboard managers, cross-sandbox drag-and-drop |
| `display.configure` | Global / Output ID | Display settings panels, `xstans-ctl`, `xrandr` (physical scale, HDR, color/output mode changes) |
| `session.lock` | Global | Screen lockers (`XSTANS-LOCK` server-enforced session locking) |

### C17 <-> Rust C-ABI Seam (`xstans-cap` ABI v3, Shipped in Phases 2/4/6)
`xstans-cap` is exposed to `xstans-core` exclusively through [`include/xstans/cap.h`](../include/xstans/cap.h) (`XSTANS_CAP_ABI_VERSION = 3`) backed by the `std`-only offline Rust `staticlib` (`crates/xstans-cap/`) with a parity pure-C17 fallback (`xstans/cap/cap_stub.c`, `-Dcap_rust=false`):

```c
/* include/xstans/cap.h — Opaque C ABI seam for xstans-cap */
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct xstans_cap_broker xstans_cap_broker_t;

typedef struct {
    uint32_t    client_uid;
    uint32_t    client_pid;
    const char *cgroup_path;      /* Linux cgroup v2 identity (nullable) */
    const char *capability;       /* e.g. "display.capture", "input.hotkey" */
    uint64_t    target_object_id; /* window/output handle, or 0 for global */
} xstans_cap_request_t;

typedef enum {
    XSTANS_CAP_DENY  = 0,
    XSTANS_CAP_ALLOW = 1,
    XSTANS_CAP_ASK   = 2,         /* Defer to host policy UI / external broker */
} xstans_cap_verdict_t;

xstans_cap_broker_t *xstans_cap_broker_new(const char *policy_path);
void                 xstans_cap_broker_free(xstans_cap_broker_t *broker);
xstans_cap_verdict_t xstans_cap_check(xstans_cap_broker_t *broker,
                                      const xstans_cap_request_t *req);
```

### TulsiOS Integration (Optional, Distro-Agnostic)
`xstans` has **zero hard dependency on TulsiOS**, but aligns natively with two TulsiOS components:
- **`OTK` / `OSK` (ADR 0009):** `OTK` already tracks monitor connector names and scale factors and carries GTK 4's scene-kit renderer (`libosk-3`). `xstans`'s native per-output fractional scaling and HDR protocols fill the exact gap documented in TulsiOS `ADR 0009`.
- **`Starah` (Optional Policy Delegate):** When `xstans_cap_check()` returns `XSTANS_CAP_ASK` on TulsiOS, an optional D-Bus policy bridge can delegate agent/app display capability prompts directly to `starahd`, giving AI agents and desktop apps one unified human-approval surface. On other Linux distros, `xstans` uses its own standalone local policy file / prompt hook.

---

## 5. Deep De-Monolithization & Production Status (`v1.0.0`, Phases 0–11 Complete)

All architectural subsystems are owned directly by `xstans/` (`xstans/meson.build` builds `bin/xstans`), with the remaining legacy DDX/RandR12/xorg.conf compatibility layer quarantined in `hw/xfree86/libxstans_ddx_shim.a` and enforced continuously by `test/check-subsystem-boundaries.py` (`xstans:subsystem-boundaries`):

| Subsystem Archive | Responsibility |
|---|---|
| `libxstans_core.a` | Pure-C17 context/scene/buffer/topology handles (`include/xstans/*.h`, `xstans/core/`), DIX, OS event loop & `SO_PEERCRED` + `cgroup v2` socket identity |
| `libxstans_compat_x11.a` | X11 protocol extensions (`Xext/*`), Direct-Only GLX/GLXVND, `XSTANS-{CAP,DISPLAY,SURFACE,INPUT,LOCK}` (zero Indirect GLX, zero `Xnamespace`, zero `DBE`) |
| `libxstans_render.a` | Native scene compositor (`xstans/render/{color,compositor,sw_scene}`), `glamor` `RGBA16F` linear HDR/SDR pass, `mi`, `fb`, `miext/{damage,sync,shadow}` |
| `xstans/kms/libxstans_kms.a` | Linux DRM/KMS `modesetting` (`xstans/kms/modesetting`), GBM/EGL bridge (`xstans/kms/egl`), seat/VT/logind/libseat platform (`xstans/kms/platform`), `libdisplay-info` EDID, pageflip & global atomic plane allocator |
| `xstans/input/libxstans_input.a` | Built-in native Linux `libinput` backend (gestures, tablets, raw motion) + `xstans/input/drivers/{inputtest,null}` |
| `xstans/cap/libxstans_cap.a` | Default-deny `xstans-cap` ABI v3 broker (offline `std`-only Rust `staticlib` or pure-C17 fallback) |
| `hw/xfree86/libxstans_ddx_shim.a` | Quarantined minimal DDX/RandR12/VGA-arbiter/xorg.conf compatibility shim (`≤ 39,500` LOC ceiling enforced in CI; zero DRM/EGL/seat/input/executable code) |
| `hw/vfb/libxstans_headless.a` | `xstans-headless` CI/testing backend |

### Monolith Coupling Progress (`02176e3c` → `v1.0.0`)
- **Dynamically exported internal symbols (`nm -D xstans/xstans`):** `1,418` (`_X_EXPORT`) → **`0`**.
- **Mutable global dispatch tables (`ProcVector` / `SwappedProcVector`):** `77` → **`0`** (`CoreProcVector[128]` and `InitialVector[3]` live in `.data.rel.ro`; GLX dispatch uses immutable direct-only C17 opcode switches).
- **Non-bridge raw `screenInfo` global references (C/H):** `312` (fork baseline) → `99` (Wave 2D) → **`0`** (strictly quarantined to `dix/globals.c`, `include/scrnintstr.h`, and `xstans/core/xstans_server.c`, enforced by CI).
- **Quarantined `hw/xfree86/` footprint:** `60,949` (`v0.9.0`) → **`38,897` LOC** (`−36.2%`, preserving VGA support); `xstans/` owns `22,955+` LOC and builds `bin/xstans` directly.

---

## 6. Shipped Subsystem Milestones (`v0.3.0` → `v0.5.0`) & Phase 6 Trajectory

- **Modern Linux Display Pipeline (`v0.3.0-dev`):**
  - `libdisplay-info` EDID 1.4 / DisplayID / CTA-861 HDR & VRR parser (`include/xstans/edid.h`, `xstans/kms/xstans_edid.c`) replacing legacy `hw/xfree86/ddc/print_edid.c`.
  - Default Atomic DRM/KMS & VRR `auto`, atomic HDR/Colorspace/max-bpc properties, deterministic pageflip/explicit-sync state machine (`include/xstans/pageflip.h`), and GL/EGL context-loss recovery (`glGetGraphicsResetStatus()`).
  - Pure-C17 HDR/color management engine (`include/xstans/color.h`, `xstans/render/xstans_color.c`, `glamor/glamor_color.{h,c}`) and native per-output fractional scaling protocol **`XSTANS-DISPLAY` v1.0** (`include/xstans/{proto,display_client}.h`, `Xext/xstans_display/`).
- **Opt-In Capability Bus & Default Isolation (`v0.4.0-dev` → `v0.6.0-dev`):**
  - `xstans-cap` C-ABI v3 (`include/xstans/cap.h`) implemented in both the `std`-only offline Rust `staticlib` (`crates/xstans-cap/`) and pure-C17 fallback (`xstans/cap/cap_stub.c`) with structured policy evaluation, monotonic TTL grants, atomic object revocation, 256-entry audit ring, and dedicated `display.configure` & `session.lock` capabilities.
  - Default cross-client isolation enforced across DIX/XACE, `MIT-SHM`, `Composite`, `XTEST`, `RECORD`, `XI2`, `Selection`, and `XSTANS-DISPLAY` (`Xext/xstans_cap/xstans_cap_enforce.c`), including `PR #4074` reparenting-WM `ProcQueryTree` projection.
  - Opt-in **`XSTANS-CAP` v1.0** wire extension (`include/xstans/{cap_proto,cap_client}.h`, `Xext/xstans_cap/xstans_cap_ext.c`) with single-step owner `ShareObject` and non-blocking `AF_UNIX` JSON-lines `XSTANS_CAP_ASK` delegation (`Xext/xstans_cap/xstans_cap_delegate.c` via `SetNotifyFd` + `OsTimerPtr`). See `docs/CAPABILITY_BUS.md`.
- **TulsiOS Side-by-Side Evaluation & Benchmarks (`v0.5.0`):**
  - Zero-collision side-by-side packaging in `tulsipkgs` (`xstans` + ABI-preserving `GTK3-O` `XSTANS-DISPLAY` scaling patch), opt-in `tulsi.display.server = "xstans"` NixOS module, verified KVM VM sessions for both `dwm` and `Ocimum Desktop` in `enforce` mode, and head-to-head benchmarks (`docs/BENCHMARKS_V05.md`: `0` exports, `0` DDX `.so` modules, `<1 µs` broker overhead, `7/7` adversarial attacks blocked).
- **Scene Ownership, Physical Output Topology & Global Plane Allocator (`v0.6.0-dev`, Phase 6):**
  - Introduces a clear logical **Scene Compositor** boundary inside `xstans-render` (`ADR-005`), physical GPU/connector/CRTC/plane/output topology (`ADR-006`), complete `window` → `surface` → `buffer` → `scene_node` object model, DRM-device-level global atomic plane allocator, and narrow `XSTANS-SURFACE` v2 protocol specification.
