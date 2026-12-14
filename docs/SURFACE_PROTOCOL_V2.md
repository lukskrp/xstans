# `XSTANS-SURFACE` v2.0 — Narrow Surface & Presentation Protocol

- **Header:** [`include/xstans/surface_proto.h`](../include/xstans/surface_proto.h)
- **Related ADRs:** [`ADR-005`](adr/005-compositor-and-presentation-ownership.md), [`ADR-006`](adr/006-window-surface-buffer-scene-output-model.md)
- **Status:** Specification frozen (`v0.6.0`, Wave 6D); live server dispatch activated alongside the Native Scene Compositor in Phase 7 (`v0.7.0`).

---

## 1. Design Principle: Strictly Narrow, Zero Duplication

`XSTANS-SURFACE` v2.0 deliberately avoids reinventing mechanisms that Linux X11 clients, Mesa, Vulkan WSI, and toolkits already speak cleanly:

| Responsibility | Protocol Used |
|---|---|
| DMA-BUF import, modifiers & explicit syncobj timelines | **DRI3 1.4** (unchanged) |
| Vblank-synchronized buffer presentation | **Present 1.4** (unchanged) |
| Damage rectangles | **Damage** (unchanged) |
| Physical output discovery, per-output `1/120` scale, HDR output modes (`display.configure`) | **`XSTANS-DISPLAY` v1.0** |
| Opt-in cross-client permissions & `ShareObject` | **`XSTANS-CAP` v1.0** |
| **Viewport/fractional buffer scaling, per-surface HDR state, tearing/VRR/idle hints, presentation feedback, atomic commit & compositor-mode negotiation** | **`XSTANS-SURFACE` v2.0** |

---

## 2. Requests & Events

| Opcode | Request / Event | Purpose |
|---:|---|---|
| `0` | `QueryVersion` | Negotiates `XSTANS-SURFACE` `2.0`. |
| `1` | `QueryCompositorMode` | Returns `EXTERNAL (0)` or `NATIVE (1)`, supported `XSTANS_CM_CAP_*` flags (`PER_CRTC_REFRESH`, `OVERLAY_PLANES`, `HDR_SCANOUT`, `FRACTIONAL_VIEWPORT`, `ATOMIC_RESIZE`), and active external compositor PID (`0` in native mode). |
| `2` | `SetViewport` | Attaches 16.16 fixed-point buffer source crop, logical destination width/height, `1/120` buffer scale, and rotation/flip transform to the surface's **pending** state (`xstans_surface_state_t`). |
| `3` | `SetPresentation` | Sets pending tearing preference (`AUTO`, `PREFER_ASYNC`, `NEVER`), VRR hint, idle-inhibit flag, and presentation feedback subscription. |
| `4` | `SetColorState` | Sets pending primaries (`sRGB`, `P3-D65`, `BT.2020`), transfer (`sRGB`, `Linear`, `PQ`, `HLG`), tone-map intent, and mastering luminance. |
| `5` | `Commit` | Atomically promotes `pending` → `committed` (`xstans_surface_commit()`), optionally acknowledging a WM resize serial (`XSTANS_COMMIT_FLAG_RESIZE_ACK`) to eliminate resize flicker. |
| Event `0` | `PresentationFeedback` | Delivers `CLOCK_MONOTONIC` scanout timestamp (`presented_ns`), CRTC refresh interval (`refresh_ns`), output ID, and `XSTANS_PRESENT_FLAG_*` (`DIRECT_SCANOUT`, `OVERLAY`, `VRR`, `TEARING`, `GPU_COMPOSED`). |

---

## 3. Window Manager Integration Guide (Phase 7 → Phase 8)

All three TulsiOS desktop stacks consume `QueryCompositorMode` cleanly with **zero split-brain**:

1. **`dwm` (Phase 7 validation target):** Requires **zero patches**. Runs in `native` mode with no `picom`; `xstans` automatically composites windows per CRTC, promotes fullscreen games / YUV video to hardware planes, and applies fractional scaling & HDR tone-mapping.
2. **`Ocimum Desktop` (`muffin` / `cinnamon`, Phase 8):** Queries `QueryCompositorMode`; when `XSTANS_COMPOSITOR_MODE_NATIVE` is returned, Muffin disables its internal X11 GLX compositor and operates strictly as a policy WM + Cinnamon shell client, preserving all window placement, workspace, and applet behavior while `xstans` owns scanout.
3. **`SonicDE` (`kwin_x11`, Phase 8 upstream collaboration):** Same clean check—when `XSTANS_COMPOSITOR_MODE_NATIVE` is active, `kwin_x11` runs in policy-only WM mode (delegating scene composition, HDR, VRR, and fractional scaling to `xstans`), while retaining `XSTANS_COMPOSITOR_MODE_EXTERNAL` as full compatibility fallback.
