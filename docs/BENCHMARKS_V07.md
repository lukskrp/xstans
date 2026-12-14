# `xstans` `v0.7.0` — `-compositor external` vs. `-compositor native` Benchmarks & Live KVM Evaluation

This report documents the empirical **Phase 7 (`v0.7.0`)** evaluation comparing **`xstans` `-compositor external`** (default, external-compositor compatible) against **`xstans` `-compositor native`** (server-owned scene compositor, `XSTANS-SURFACE` v2.0, Glamor `RGBA16F` + 10-bit/FP16 scanout, and global DRM atomic plane allocation) using [`tools/bench-v07.py`](../tools/bench-v07.py), alongside real KVM NixOS VM verification on TulsiOS.

---

## 1. Test Environment

| Property | Value |
|---|---|
| Host Kernel | Linux `6.18.40.1-microsoft-standard-WSL2` (`x86_64`, 16 vCPUs, `/dev/kvm` enabled) |
| `xstans` Package | `xstans` `v0.7.0` (`-Dcap_rust=true`, `-Dxorg_compat_symlink=false`, `xstans-cap` ABI v3) |
| Measurement Harness | [`tools/bench-v07.py`](../tools/bench-v07.py) inside `unshare -Urm` (tmpfs `/tmp/.X11-unix`) |
| Measurement Date | `2026-12-14` |

---

## 2. Static Binary & Modularity Footprint (`v0.7.0`)

| Metric | `xstans` `v0.7.0` | Notes |
|---|---|---|
| Primary server ELF (`bin/xstans`) | `5.11 MiB` (`5,360,448 B`) | Embeds `xstans_compositor`, `glamor_xstans_scene`, `xstans_kms_present`, `xstans_plane_alloc`, `XSTANS-SURFACE` v2.0, `XSTANS-DISPLAY` v1.0, `XSTANS-CAP` ABI v3 (Rust `staticlib`), `modesetting`, `glamor_egl`, native `libinput` |
| Headless server ELF (`bin/xstans-headless`) | `4.38 MiB` (`4,594,032 B`) | Includes virtual multi-CRTC DRM topology & native presentation tick for CI |
| Exported dynamic symbols (`nm -D --defined-only`) | **`0`** | Zero internal ABI surface (`-fvisibility=hidden`, no `-Wl,--export-dynamic`) |
| Loadable DDX / extension `.so` modules | **`0`** | Fully self-contained static subsystem architecture |
| Dual-backend Meson suite (`-Dcap_rust=true` & `false`) | **`22/22` PASS** | Plus `4/4` offline Rust `cargo test` & `0` new compiler warnings |

---

## 3. Head-to-Head: `-compositor external` vs. `-compositor native`

| Metric | `-compositor external` | `-compositor native` | Delta / Notes |
|---|---:|---:|---|
| Cold startup latency (10-run median, `-displayfd`) | `23.04 ms` (`21.96–68.57`) | **`22.17 ms`** (`21.71–23.42`) | Within noise (`−0.87 ms`) |
| Idle memory footprint (`VmRSS`) | `17,376 KiB` | `17,404 KiB` | **`+28 KiB`** (`+0.16%`) for built-in scene compositor state |
| 50-window memory footprint (`VmRSS`) | `17,672 KiB` | `17,712 KiB` | **`+40 KiB`** (`+0.23%`) |
| Local X11 IPC RTT (`1,000× GetInputFocus`) — p50 | `39.56 µs` | `41.41 µs` | `+1.85 µs` |
| Local X11 IPC RTT (`1,000× GetInputFocus`) — p95 | `70.65 µs` | `71.43 µs` | `+0.78 µs` |
| Local X11 IPC RTT (`1,000× GetInputFocus`) — p99 | `84.16 µs` | `86.31 µs` | `+2.15 µs` |
| ADR-005 root `CompositeRedirectSubwindows(Manual)` | Allowed (`err = 0`) | **Blocked (`BadAccess = 10`)** | Strictly enforces zero split-brain ownership in `native` mode |
| `XSTANS-SURFACE` v2.0 30-frame feedback — first frame | N/A (external CM) | **`0.09 ms`** | Immediate first presentation tick |
| `XSTANS-SURFACE` v2.0 30-frame feedback — steady p50 / p95 | N/A | **`17.37 ms` / `17.47 ms`** | 60 Hz clock (`refresh_ns = 16,666,666`, `flags = 0x10` [`GPU_COMPOSED`]) |

---

## 4. Real KVM NixOS VM Evaluation (TulsiOS on `xstans` `v0.7.0`)

All three TulsiOS NixOS KVM tests were executed end-to-end against `xstans` `v0.7.0` with `xstans-cap` ABI v3 in `enforce` mode:

| KVM VM Test | Compositor Mode | Desktop Stack | Verified Assertions | Result |
|---|---|---|---|---|
| `checks.x86_64-linux.xstans-dwm-native` | **`native`** | `dwm` + `slstatus` + `dunst` + `xstans-starah-bridge` (**zero `picom`**) | `bin/xstans -compositor native` active; zero `Xlibre`/`Xorg`/`picom`; `xstans-ctl compositor-mode` (`mode=native`, `active_cm_pid=0`); ADR-005 external manual redirect rejected (`BadAccess = 10`); live `XSTANS-SURFACE` v2.0 `SetViewport(1.50x)` + `Commit(REQUEST_FEEDBACK)` delivers `XstansSurfacePresentationFeedbackEvent` (`GPU_COMPOSED`); live `XSTANS-DISPLAY` scale/HDR; `XSTANS-CAP` ABI v3 blocks unprivileged `GetImage` (`BadAccess = 10`); visually inspected crisp `xstans_dwm_native.png` | **PASS** |
| `checks.x86_64-linux.xstans-dwm-session` | `external` (default) | `dwm` + `slstatus` + `dunst` + `xstans-starah-bridge` | Regression check: `mode=external`, `abi=3 mode=enforce`, `GetImage` denied, live scaling/HDR, rendered screenshot | **PASS** |
| `checks.x86_64-linux.xstans-ocimum-desktop` | `external` (default) | `Ocimum Desktop` (Cinnamon + Muffin + grafted `GTK3-O`) | Regression check: Cinnamon `Main.runState == 2`, `nemo-desktop`, `Virtual-1` registered as `output[0]` prior to client connections (no stale `VIRTUAL-0`), `GTK3-O` live `1.50x` fractional scale (`gtk3o_scale=2`) | **PASS** |
