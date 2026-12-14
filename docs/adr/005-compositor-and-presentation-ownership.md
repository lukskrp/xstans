# ADR-005: Compositor and Presentation Ownership

- **Status:** Accepted (`v0.6.0-dev`, Phase 6 Wave 6A)
- **Date:** 2026-12-14
- **Related:** `docs/ARCHITECTURE.md` (ADR-001..004), `docs/adr/006-window-surface-buffer-scene-output-model.md`

---

## Context

Classic X11 suffers from a structural **split-brain** between display presentation and scene compositing:

- The X server (`Xorg` / `XLibre`) owns DRM/KMS hardware, inputs, and the single flat root framebuffer.
- External compositors (`muffin`, `kwin_x11`, `picom`) redirect windows into offscreen pixmaps, composite the entire multi-monitor bounding box into one 8-bit `ScreenRec` framebuffer on a single vblank clock, and hand it back to the X server.

That split prevents true per-monitor independent refresh rates (`165 Hz + 60 Hz`), multi-monitor VRR, mixed SDR+HDR 10-bit/FP16 scanout, hardware DRM overlay plane promotion (`NV12`/`P010` video & fullscreen games), and crisp logical-vs-physical mixed-DPI fractional scaling.

Wayland eliminates the split by collapsing the display server, KMS backend, input stack, compositor, window manager, and inter-app portal policy into **every individual desktop environment**, causing ecosystem fragmentation and breaking cross-app display tooling.

---

## Decision

`xstans` adopts a distinct third architecture:

> **`xstans` owns the authoritative visual scene, compositor, color/HDR pipeline, global DRM plane allocator, atomic KMS presentation, input pipeline, and capability broker. External window managers are clients that own desktop policy.**

### 1. Division of Responsibilities

| Responsibility | Owner |
|---|---|
| Window placement, tiling/floating layout, focus, stacking order, workspaces, panels, decorations, desktop UX | **External WM / Desktop Shell** (`dwm`, `Ocimum`/Muffin, `SonicDE`/KWin, etc.) holding `window.manage` |
| Authoritative scene graph, damage tracking, visibility/occlusion culling, per-CRTC frame pacing | **`xstans` Scene Compositor** (distinct internal boundary inside `xstans-render`) |
| GPU compositing, DMA-BUF import, explicit sync, SDR↔HDR color transforms, fractional viewport resampling | **`xstans-render`** |
| Physical GPU/connector/CRTC/plane topology, device-level global atomic plane allocator, VRR, HDR metadata, pageflip retirement | **`xstans-kms`** |
| Capability mediation & client isolation (`window.manage`, `display.configure`, `display.capture`, `session.lock`, …) | **`xstans-cap`** |

### 2. Two Strictly Mutually Exclusive Operational Modes

To support smooth migration without ever recreating split-brain presentation, `xstans` defines **two strictly mutually exclusive compositor modes** (selected at startup via `-compositor external|native` and queryable via `XSTANS-SURFACE` v2 `QueryCompositorMode`):

1. **Legacy External Compositor Mode (`-compositor external`, default through Phase 6):**
   - An external compositor (`muffin`, `kwin_x11`, `picom`) owns `_NET_WM_CM_S0` and scene composition via `Composite` / `Damage` / `Present`.
   - `xstans` provides modular X11 compatibility, `xstans-cap` default-deny isolation, `XSTANS-DISPLAY`, and DRM/KMS scanout.
2. **Native `xstans` Compositor Mode (`-compositor native`, brought up in Phase 7):**
   - `xstans` itself owns the visual scene, per-CRTC atomic presentation, HDR/WCG compositing, mixed-DPI viewport scaling, and DRM overlay plane promotion.
   - `xstans` claims compositor authority and **rejects conflicting external root `CompositeRedirectSubwindows` ownership** so two compositors never compete for the same outputs.
   - **Desktop integration strategy (Phase 7 → 8):**
     - **`dwm` (first validation target):** Works unmodified in `native` mode with zero external compositor (`picom` unnecessary), automatically gaining tear-free per-CRTC refresh, VRR, HDR, overlays, and fractional scaling.
     - **`Ocimum Desktop` (`muffin` / `cinnamon` fork in `tulsipkgs`):** Decoupled in Phase 8 so Muffin runs in policy-only WM/shell mode while delegating compositing/scanout to `xstans`.
     - **`SonicDE` (`kwin_x11`):** Collaborated upstream-friendly policy-only WM integration + Qt platform support for `XSTANS-DISPLAY` / `XSTANS-SURFACE` v2 in Phase 8, retaining `external` mode as compatibility fallback.

### 3. Protocol Separation & Capability Boundaries

- **`XSTANS-DISPLAY` (`display.configure`):** Owns physical output discovery, per-output fractional scaling, HDR/color output modes, and hotplug notifications. Reconfiguring physical outputs requires **`display.configure`** (`cap_id = 7`), separated from **`window.manage`** (`cap_id = 1`) so a WM does not implicitly gain display-hardware authority.
- **`XSTANS-SURFACE` v2 (narrow):** Adds only what DRI3 / Present / Composite / Damage do not already express: logical-vs-physical viewport & fractional buffer scale, per-surface color metadata, presentation preferences (tearing/VRR/idle-inhibit), presentation feedback, atomic resize commit, and `QueryCompositorMode`.
- **Fail-safe KMS fallback:** Whenever the global DRM plane allocator's `DRM_MODE_ATOMIC_TEST_ONLY` check fails for an overlay or direct-scanout candidate, `xstans` deterministically demotes the candidate to GPU composition inside `xstans-render` rather than dropping frames or tearing.

---

## Consequences

- **Positive:** Every desktop environment on `xstans` inherits one shared, battle-tested atomic KMS / HDR / VRR / overlay / mixed-DPI engine without maintaining its own DRM compositor.
- **Positive:** Traditional non-compositing WMs (`dwm`, `i3`, `bspwm`, `awesome`) automatically become fully modern tear-free HDR/VRR desktops.
- **Trade-off:** Compositing WMs (`muffin`, `kwin_x11`) require an explicit policy-only integration path to take advantage of `native` mode; `external` mode preserves day-one compatibility during migration.
