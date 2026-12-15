# xstans

**xstans** *(from Latin `exstans` — "to stand out")* is a modular, Linux-first display server hard-forked from [X11Libre/xserver](https://github.com/X11Libre/xserver) (commit `02176e3c`, tagged `fork-point/xlibre-2026-12`).

> **Status: `v1.0.0` Production Release — Default display server (`-compositor native -cap-mode enforce`) for [TulsiOS 1.0](https://github.com/lukskrp/TulsiOS).**  
> All Phases 0–11 complete (`31/31` dual-backend tests PASS, `0` dynamic symbol exports, `0` raw non-bridge `screenInfo` refs, production fail-closed `XSTANS-LOCK` v1.0 lockers for Ocimum & SonicDE, NVIDIA `modesetting` + `nvidia-gbm` + PRIME standardization, and zero-collision `tulsi.display.server = "xlibre"` fallback).

---

## Why `xstans` Exists

Modern Linux graphics is caught between two structural extremes:

1. **The Xorg / XLibre Monolith:** A global-state codebase carrying multi-OS shims, legacy hardware emulators (`x86emu`, `int10`, `vgahw`, `fbdevhw`, `exa`), external DDX ABI locks, split-brain external compositing, and ambient cross-client trust.
2. **Wayland's Compositor Fragmentation:** Wayland solves real display problems (atomic KMS, explicit sync, HDR, VRR, fractional scaling, client isolation), but collapses the display server, KMS driver, input stack, compositor, window manager, and inter-app portal policy into every single desktop environment.

**`xstans` takes a third path:** **one shared, modular Linux display server** owns the visual scene, compositor, color/HDR pipeline, global DRM plane allocator, input stack, and default-deny capability broker (`xstans-cap`), while **window managers (`dwm`, `Ocimum`/Muffin, `SonicDE`/KWin) remain pluggable clients owning desktop policy**.

---

## Architectural Highlights (`v1.0.0` Production Release)

1. **Full Git History, Deep De-Monolithization:** Preserves upstream git history (`fork-point/xlibre-2026-12`) while eliminating `1,418 → 0` dynamically exported internal symbols, `77 → 0` mutable `ProcVector` tables, `11 → 0` loadable DDX `.so` modules, `312 → 0` non-bridge `screenInfo` global refs, and `>41%` C/H lines (direct-only GLX/GLXVND, zero `Xnamespace`/`DBE`/Indirect-GLX, `xstans/` directly owning `bin/xstans` + KMS/EGL/platform/input).
2. **Linux-Only Hardware Stack:** Built-in DRM/KMS `modesetting` + `glamor_egl`, built-in native `libinput`, `libdisplay-info` EDID/DisplayID/HDR/VRR parsing, Atomic KMS + VRR `auto`, explicit-sync pageflip state machine, RGBA16F HDR/WCG color pipeline, and `XSTANS-DISPLAY` v1.0 (`1/120` fractional scaling + HDR metadata).
3. **Default-Isolated Opt-In Capability Bus (`xstans-cap` ABI v3):** `std`-only offline Rust `staticlib` (with pure-C17 fallback `-Dcap_rust=false`) enforcing kernel-verified `SO_PEERCRED` + `cgroup v2` + `/proc/<pid>/exe` identity across `window.manage`, `display.configure`, `display.introspect`, `display.capture`, `input.hotkey`, `input.inject`, `selection.bridge`, and `session.lock`, with single-step owner `ShareObject` and non-blocking `AF_UNIX` `XSTANS_CAP_ASK` delegation (`7/7` cross-process attacks blocked vs. `0/7` on `xlibre-xserver` at `<1 µs` p50 overhead).
4. **Native Scene Compositor & Modern Desktop Stack:** Zero-copy `PresentPixmap` → `xstans_buffer_t` explicit-sync pipeline (`EGL_ANDROID_native_fence_sync` + `SYNC_IOC_MERGE`), multi-plane Atomic KMS direct scanout + kernel 32-byte `HDR_OUTPUT_METADATA` + `VRR_ENABLED` + CRTC `OUT_FENCE_PTR`, mixed-DPI input scaling & Pixman software compositor fallback, `XSTANS-INPUT` v1.0 + `XSTANS-LOCK` v1.0, and `bin/xstans-screencast` (`org.freedesktop.impl.portal.ScreenCast` v4 + `libpipewire-0.3` zero-copy DMA-BUF).
5. **Side-by-Side Coexistence & Tooling:** Zero-collision `bin/xstans`, `bin/xstans-headless`, `bin/xstans-ctl`, `bin/xstans-screencast`, `bin/xstans-starah-bridge`, `share/xdg-desktop-portal/portals/xstans.portal`, public C17 headers (`include/xstans/*.h`), `xstans.pc`, and reproducible benchmark harnesses (`tools/bench-compare.py`, `tools/bench-v07.py`).

---

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — Modular subsystem architecture, C17/Rust C-ABI seam, and `xstans-cap` model.
- [`docs/adr/005-compositor-and-presentation-ownership.md`](docs/adr/005-compositor-and-presentation-ownership.md) — ADR-005: Native vs. Legacy External compositor ownership & WM boundaries.
- [`docs/adr/006-window-surface-buffer-scene-output-model.md`](docs/adr/006-window-surface-buffer-scene-output-model.md) — ADR-006: `window` → `surface` → `buffer` → `scene_node` → `output` → `gpu/crtc/plane` lifecycle.
- [`docs/CAPABILITY_BUS.md`](docs/CAPABILITY_BUS.md) — `XSTANS-CAP` v1.0 wire protocol, capability taxonomy, and `XSTANS_CAP_ASK` delegation.
- [`docs/SURFACE_PROTOCOL_V2.md`](docs/SURFACE_PROTOCOL_V2.md) — Narrow `XSTANS-SURFACE` v2.0 wire protocol (viewports, presentation hints, HDR metadata, and scanout feedback).
- [`docs/BENCHMARKS_V07.md`](docs/BENCHMARKS_V07.md) — Measured `v0.7.0` `-compositor external` vs. `-compositor native` benchmarks and TulsiOS `dwm` KVM evaluation.
- [`docs/BENCHMARKS_V08.md`](docs/BENCHMARKS_V08.md) — Phase 8 (`v0.8.0`) multi-desktop native-mode evaluation (`dwm`, `SonicDE`, `Ocimum`), input/lock latency & security verification.
- [`docs/UPSTREAM_SONIC_WIN_POLICY_MODE.md`](docs/UPSTREAM_SONIC_WIN_POLICY_MODE.md) — Standalone zero-dependency upstream hand-off patch and integration guide for `Sonic-DE/sonic-win`.
- [`docs/UPSTREAM_QT6_XSTANS_SCALING.md`](docs/UPSTREAM_QT6_XSTANS_SCALING.md) — Standalone zero-rebuild Qt 6 `QGenericPlugin` (`xstans-qt6-scale`) guide for live per-monitor fractional scaling via `XSTANS-DISPLAY`.
- [`docs/BENCHMARKS_V05.md`](docs/BENCHMARKS_V05.md) — Measured `v0.5.0` head-to-head benchmarks against `xlibre-xserver` and TulsiOS KVM VM results.
- [`docs/ROADMAP.md`](docs/ROADMAP.md) — Completed Phases 0–11 (`v1.0.0` Production Release).
- [`docs/BENCHMARKS_V10.md`](docs/BENCHMARKS_V10.md) — `xstans v1.0.0` head-to-head benchmarks, dual-backend CI matrix, and TulsiOS 1.0 verification.
- [`docs/XLIBRE_ANALYSIS.md`](docs/XLIBRE_ANALYSIS.md) & [`docs/PRUNING_AUDIT.md`](docs/PRUNING_AUDIT.md) — Fork-point audit and Phase 1 pruning manifest.

---

## Building & Testing (Linux / Meson / Nix)

```bash
# Enter reproducible dev shell (or use host meson/ninja/rustc/cargo)
nix develop

# Configure with Rust capability broker and zero-collision coexistence layout
meson setup build \
  -Dcap_rust=true \
  -Dxorg_compat_symlink=false \
  -Dxkb_bin_dir="$XSTANS_XKB_BIN" \
  -Dxkb_dir="$XSTANS_XKB_DIR" \
  -Ddocs=false

ninja -C build

# Run full xstans test suite (isolated /tmp/.X11-unix namespace)
unshare -Urm bash -c 'mount -t tmpfs tmpfs /tmp/.X11-unix && chmod 1777 /tmp/.X11-unix && meson test -C build --suite xstans --print-errorlogs'

# Run Rust capability broker unit tests offline
cargo test --offline --manifest-path crates/xstans-cap/Cargo.toml
```

---

## License & Provenance

`xstans` inherits the MIT/X11 license of XLibre and the X.Org Server (see [`COPYING`](COPYING)). All upstream commit history prior to `fork-point/xlibre-2026-12` is preserved intact.
