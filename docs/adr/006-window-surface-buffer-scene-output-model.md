# ADR-006: Window, Surface, Buffer, Scene, and Output Object Model

- **Status:** Accepted (`v0.6.0-dev`, Phase 6 Wave 6A)
- **Date:** 2026-12-14
- **Related:** `docs/adr/005-compositor-and-presentation-ownership.md`, `include/xstans/{server,output,drm_topology,surface,buffer,scene}.h`

---

## Context

Early `xstans` prototypes (Phases 2–5) introduced initial placeholder structs (`include/xstans/surface.h` and `include/xstans/output.h`) and wired `Xext/xstans_display/xstans_display.c` directly to `ScreenInfo.numScreens` (`OUTPUT-0`) using file-static global arrays.

Two architectural defects arise if Phase 7's native scene compositor is built directly on those placeholders:

1. **An X11 `ScreenRec` is not a physical monitor:** Multi-monitor Linux desktops expose one X11 screen backed by multiple DRM connectors/CRTCs via RandR, and one CRTC may drive multiple cloned connectors simultaneously.
2. **An X11 `WindowRec` is not a GPU buffer or scene node:** A single window changes backing buffers every frame, may hold explicit-sync timelines that outlive the window until CRTC scanout finishes, and may be occluded, clipped, transformed, or spanned across outputs with different scales and color spaces.

---

## Decision

`xstans` models presentation state as **six distinct, server-owned object types** with strict ownership, refcounting, and destruction lifecycles (no ambient file-static globals):

```mermaid
flowchart LR
    WIN["xstans_window<br/>(X11 WindowRec identity,<br/>hierarchy, WM policy)"]
    SURF["xstans_surface<br/>(Pending/Committed visual state:<br/>viewport, scale_120, color, damage)"]
    BUF["xstans_buffer<br/>(Refcounted DMA-BUF / SHM:<br/>fourcc, modifier, syncobj)"]
    NODE["xstans_scene_node<br/>(Z-order, clip, visibility,<br/>output_mask, occlusion)"]
    OUT["xstans_output<br/>(Logical monitor:<br/>scale, color, RandR link)"]
    HW["xstans_gpu<br/>CRTCs · Connectors · Planes<br/>(Global Plane Allocator)"]

    WIN -->|"1:0..1"| SURF
    SURF -->|"refs"| BUF
    SURF -->|"0..1"| NODE
    NODE -->|"intersects"| OUT
    OUT -->|"binds connector/CRTC"| HW
```

### 1. Object Responsibilities & Ownership

| Object | Owner | Lifetime & Key Fields |
|---|---|---|
| **`xstans_window`** (bridged to X11 `WindowRec`) | `xstans-compat-x11` / DIX | X11 resource ID, client owner, parent/child tree, ICCCM/EWMH WM properties. Never owns DRM resources directly. |
| **`xstans_surface`** (`include/xstans/surface.h`) | `xstans_server_t` (attached via window private or native surface registry) | Opaque visual state split into **pending** and **committed** snapshots (`xstans_surface_state_t`): attached `xstans_buffer_t *`, source crop rect (16.16), destination logical size, `scale_120`, transform, damage rects, opaque region, alpha, `xstans_color_state_t`, tearing/VRR preferences, presentation feedback callbacks. Swapped atomically on `xstans_surface_commit()`. |
| **`xstans_buffer`** (`include/xstans/buffer.h`) | Refcounted (`xstans_buffer_ref` / `unref`) | Immutable pixel backing: storage kind (`DMABUF`, `SHM`, `PIXMAP`), pixel dimensions, DRM FourCC + modifier, plane FDs/strides/offsets, explicit-sync `acquire_syncobj` / `release_syncobj` timelines + points, and retirement callback invoked only when refcount reaches zero (after CRTC scanout finishes). |
| **`xstans_scene_node`** (`include/xstans/scene.h`) | `xstans_scene_t` (owned by `xstans_server_t`) | Tree node (`ROOT`, `OUTPUT_LAYER`, `SURFACE`, `SOLID_RECT`, `CURSOR`) carrying logical placement, Z-order, clip rect, visibility/occlusion flags, and intersecting `output_mask`. |
| **`xstans_output`** (`include/xstans/output.h`) | `xstans_server_t` output registry | Logical display output with human connector name (`DP-1`, `HDMI-A-1`, `VIRTUAL-0`), `gpu_id`, `connector_id`, `crtc_id`, RandR `rr_output_id`, `cloned_group_id`, physical mm, logical/physical geometry, `scale_120`, `xstans_color_state_t`, VRR/HDR flags, and driver commit callbacks (`commit_color_fn`, `commit_vrr_fn`). |
| **`xstans_gpu` / `crtc` / `connector` / `plane`** (`include/xstans/drm_topology.h`) | `xstans_server_t` / `xstans-kms` | Kernel DRM device topology: primary/overlay/cursor planes with `possible_crtcs` bitmasks and `(fourcc, modifier)` lists, CRTC modes + `xstans_pageflip_state_t`, and connector EDID/HDR metadata. Consumed by the **DRM-device-level Global Atomic Plane Allocator** (`include/xstans/plane_alloc.h`). |

### 2. Synchronization & Destruction Lifecycles

1. **Buffer safety across client disconnect:** When a client destroys a window or disconnects mid-frame, `xstans_window` → `xstans_scene_node` → `xstans_surface` are detached and freed immediately, while any `xstans_buffer_t` currently queued or scanning out on a CRTC remains alive via its reference held by `xstans_pageflip_state_t` until the CRTC flip completes and invokes buffer retirement (`xstans_buffer_unref`).
2. **Hotplug & cloned CRTCs:** Unplugging a connector marks its `xstans_output_t` disconnected, notifies `XSTANS-DISPLAY` listeners via server-owned listener lists, and triggers scene output-mask recomputation. Cloned connectors share one `crtc_id` (and one presentation clock) while preserving distinct per-connector EDID/HDR capabilities.
3. **Zero file-static extension state:** Extension state (`XSTANS-DISPLAY` outputs and listeners, `XSTANS-SURFACE` registries) lives inside `xstans_server_t` rather than module-local static arrays, preserving clean subsystem boundaries and deterministic teardown.

---

## Consequences

- **Positive:** Multi-monitor single-X-screen desktops expose real per-monitor outputs, scales, refresh rates, and HDR states through `XSTANS-DISPLAY`.
- **Positive:** Phase 7's native scene compositor and DRM global plane allocator operate directly on `xstans_scene_t`, `xstans_buffer_t`, and `xstans_gpu_t` with zero X11 wire-struct leakage into `xstans-kms` or `xstans-render`.
- **Positive:** Headless CI (`xstans-headless`) constructs virtual `xstans_output_t` objects (`VIRTUAL-0..N`), enabling deterministic multi-monitor testing without physical GPUs.
