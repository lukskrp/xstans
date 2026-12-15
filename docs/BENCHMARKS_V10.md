# `xstans v1.0.0` — Production Release Benchmarks & Verification Matrix

> **Release:** **`xstans 1.0.0`** (Phases 0–11 Complete — TulsiOS 1.0 Production Default Display Server)
> **Upstream Fork Point:** `X11Libre/xserver` commit `02176e3c` (`fork-point/xlibre-2026-12`)
> **Measurement Hardware / Harness:** Linux x86_64, reproducible `tools/bench-v07.py` in isolated `unshare -Urm` namespace + NixOS KVM desktop/driver tests (Balanced CPU budget: `-j6` Ninja/Cargo, `--max-jobs 2 --cores 4` Nix)

---

## 1. Monolith Reduction & Architectural Invariants (`fork-point` → `v1.0.0`)

Every invariant below is enforced permanently on every build by `test/check-subsystem-boundaries.py` (`xstans:subsystem-boundaries`):

| Metric | XLibre Fork Point (`02176e3c`) | `xstans v0.5.0` | `xstans v0.10.0` | **`xstans v1.0.0`** |
|---|---:|---:|---:|---:|
| **Total C/H LOC** | 544,060 | 334,475 | 318,299 | **318,775** (`−41.4%`) |
| **`xstans/` Subsystem LOC** | 0 | 2,840 | 22,955 | **23,214** (owns `bin/xstans`, KMS, EGL, platform, input, render, cap) |
| **Quarantined `hw/xfree86/` LOC** | 124,000+ | 60,949 | 38,902 | **38,902** (`≤ 39,500` CI ceiling; VGA preserved) |
| **Dynamic `T` symbol exports (`nm -D`)** | 1,418 | 0 | 0 | **0** |
| **Mutable global `ProcVector` tables** | 77 | 0 | 0 | **0** (`.data.rel.ro` + immutable direct-only GLX switches) |
| **Non-bridge raw `screenInfo` refs** | 312 | 99 | 0 | **0** |
| **Loadable legacy DDX `.so` modules** | 11 | 0 | 0 | **0** (built-in `modesetting` + `libinput`) |
| **Removed legacy subsystems** | — | Non-Linux OSes, EXA/XAA/int10/vgahw | Indirect GLX, `Xnamespace`, `DBE`, SPARC SBus/APM/serial | **Enforced deleted in CI** |

---

## 2. Head-to-Head Runtime Benchmarks (`tools/bench-v07.py` on `v1.0.0`)

Measured on `xstans v1.0.0` (`-Dcap_rust=true -Dscreencast=true`, debug-info ELF sizes: `bin/xstans` = 21.4 MB unstripped / ~6.97 MB stripped in Nix, `bin/xstans-ctl` = 75 KB, `bin/xstans-screencast` = 217 KB):

| Benchmark | XLibre (`v0.5` baseline) | `xstans v1.0.0` (`-compositor external`) | **`xstans v1.0.0` (`-compositor native`)** | Native vs. External Delta |
|---|---:|---:|---:|---:|
| **Cold Headless Startup (median, 10 runs)** | 24.1 ms | 19.92 ms (`19.66–20.14`) | **19.83 ms** (`19.04–20.97`) | **−0.09 ms (−0.5%)** |
| **Idle Memory Footprint (`VmRSS`)** | ~18.9 MiB | 17,148 KiB | **17,172 KiB** | **+24 KiB (+0.14%)** |
| **50-Window Memory Footprint (`VmRSS`)** | ~19.4 MiB | 17,464 KiB | **17,480 KiB** | **+16 KiB (+0.09%)** |
| **Unix-Socket IPC RTT p50 (1,000x `GetInputFocus`)** | ~38.0 µs | 37.32 µs | **37.66 µs** | **+0.34 µs (+0.9%)** |
| **Unix-Socket IPC RTT p95 / p99** | — | 62.37 / 95.25 µs | **65.10 / 97.67 µs** | — |
| **ADR-005 Split-Brain Guard (`Manual` Redirect)** | Allowed (`0`) | Allowed (`0`) | **Blocked (`BadAccess` / `10`)** | Enforced |
| **`XSTANS-SURFACE` v2.0 30-Frame Feedback (60 Hz)** | N/A | N/A | **1st frame `0.08 ms`, p50 `17.31 ms`, p95 `17.41 ms`** | Hardware-paced |
| **Adversarial Cross-Client Isolation (`cap-isolation-unit`)** | 0 / 7 blocked | **7 / 7 blocked** | **7 / 7 blocked** | `<1 µs` broker overhead |

---

## 3. Dual-Backend Unit & Integration Suite (`v1.0.0`)

| Check | `-Dcap_rust=true` (Rust `staticlib`) | `-Dcap_rust=false` (Pure C17) |
|---|---|---|
| Rust `xstans-cap v1.0.0` (`cargo test --offline -j6`) | **4 / 4 PASS** (`0.00s`) | N/A |
| Meson `xstans:*` suite (`meson test --suite xstans`) | **31 / 31 PASS** (2 external XTS skips) | **31 / 31 PASS** (2 external XTS skips) |
| Compiler warnings in `xstans` subsystems | **0** | **0** |
| Dynamic `T` exports (`nm -D xstans/xstans`) | **0** | **0** |
| Subsystem boundary invariants (`check-subsystem-boundaries.py`) | **8 / 8 PASS** | **8 / 8 PASS** |

Key protocol & hardware suites included in `31/31`:
- **`xstans:present-buffer`:** Zero-copy `PresentPixmap` → `xstans_buffer_t` + explicit sync fence lifecycle.
- **`xstans:mixed-dpi-input`:** Per-output `1.50x` fractional coordinate scaling (`(450, 300)` → `(300, 200)`).
- **`xstans:input-proto`:** `XSTANS-INPUT` v1.0 pointer lock/confine + focus/disconnect auto-release.
- **`xstans:lock-proto` & `xstans:lock-proto-deny`:** `XSTANS-LOCK` v1.0 multi-monitor lock-owner authorization, hard capture denial, `SIGKILL` → fail-closed `DEAD_LOCKED`, and replacement recovery.
- **`xstans:screencast-unit` & `xstans:screencast-deny`:** Foreign DRI3 / `CompositeNameWindowPixmap` hardening + `xstans-screencast` (`org.freedesktop.impl.portal.ScreenCast` v4 + `libpipewire-0.3`).
- **`xstans:glx-direct-only`:** Direct-only GLX/GLXVND 256-opcode control dispatch + `DBE`/`Xnamespace` absence.
- **`xstans:nvidia-kms-policy`:** Strict `DRM_FORMAT_MOD_NVIDIA_16BX2_BLOCK` matching, cross-GPU PRIME fallback to Glamor GPU composite, and `DRM_SYNCOBJ` fence retirement.

---

## 4. Production Desktop, Screen Locker & NVIDIA Verification Matrix (TulsiOS 1.0)

| Component | Integration | Verification |
|---|---|---|
| **dwm** | Native non-compositing WM (zero `picom`) on `xstans -compositor native` | `dwm-session` + `xstans-dwm-native` KVM **PASS** |
| **Ocimum Desktop (Cinnamon + Muffin 6.8.1)** | Zero-dep `XSTANS-SURFACE` XShape-clipped shell-stage + `GTK3-O` `XSTANS-DISPLAY` fractional scale + isolated `cinnamon-screensaver-bin` (`XSTANS-LOCK` v1.0) | `ocimum-desktop` + `ocimum-greeter` + `xstans-ocimum-native` KVM **PASS** |
| **SonicDE (`sonic-win` + `kscreenlocker` 6.8.2)** | Zero-dep `XSTANS-SURFACE` policy-only mode + zero-rebuild `xstans-qt6-scale` (`QGenericPlugin`) + `kscreenlocker_greet` fail-closed `XSTANS-LOCK` v1.0 | Live `kscreenlocker_greet` `LOCKED` → `SIGKILL` → `dead-locked` **PASS** + `xstans-sonic-native` |
| **NVIDIA Proprietary (`production` 620.x)** | Built-in `modesetting` + `nvidia-drm.modeset=1` + `nvidia-drm.fbdev=1` + `nvidia-gbm` + `GlxVendorLibrary "nvidia"` + `AutoAddGPU "true"` (zero `nvidia_drv.so`; `legacy_470` gated) | `drivers-nvidia` KVM **PASS** (25s) |
| **Side-by-Side XLibre Fallback** | Explicit `tulsi.display.server = "xlibre"` opt-out (`0` file collisions) | `xlibre-fallback` KVM **PASS** |
