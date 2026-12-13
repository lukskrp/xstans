# Phase 1 Surgical Pruning Audit

All line counts below were measured empirically on `fork-point/xlibre-2026-12` (`02176e3c`: **501,933 C/H lines** / **604,803 total lines** across 1,828 files).

Pruning is organized into **three small, independently revertible waves** (`1A` -> `1B` -> `1C`). No wave is merged until the Linux Meson build (`xstans` KMS binary + `Xvfb` test server + `meson test`) compiles cleanly with zero regressions.

---

## Wave 1A — Non-Linux Platforms & Legacy DDX Servers

**Goal:** Enforce ADR-004 (Linux-only) and remove unused nested/terminal/framebuffer DDX servers (`Xvfb` is kept as the headless CI test harness until `xstans-headless` replaces it).

| Target Path | C/H Lines | All Lines | Rationale |
|---|---:|---:|---|
| `hw/xwin/` | 31,305 | 33,843 | Windows / MinGW32 / Cygwin XWin server |
| `hw/kdrive/` | 24,080 | 24,968 | Legacy `Xfbdev`, `Xfake`, `Xephyr`, `kdrive_{kbd,mouse,tslib}` |
| `hw/xquartz/` | 20,700 | 62,560 | macOS XQuartz server, Sparkle updater, `xpbproxy`, macOS bundles |
| `hw/xnest/` | 5,603 | 6,775 | Legacy nested X11 server |
| `miext/rootless/` | 5,459 | 5,798 | Rootless window layer used exclusively by `XWin`/`XQuartz` |
| `hw/xsixel/` | 1,897 | 2,622 | SIXEL terminal X server |
| `hw/xfree86/os-support/bsd/` | 1,774 | 1,774 | FreeBSD/NetBSD/OpenBSD/DragonFlyBSD OS support |
| `hw/xfree86/os-support/solaris/` | 1,706 | 1,706 | Solaris / SVR4 OS support |
| `hw/xfree86/os-support/hurd/` | 219 | 219 | GNU/Hurd OS support |
| `hw/xfree86/os-support/stub/` | 57 | 57 | Non-Linux stub OS layer |
| Non-Linux CI jobs in `.github/workflows/` | 0 | *(trimmed)* | Remove Hurd/MinGW32/FreeBSD/DragonFlyBSD/macOS CI bloat |
| **Wave 1A Subtotal** | **92,800** | **140,322** | **-18.5% of repo C/H** |

**Also cleaned in Wave 1A:** Remove `WIN32` (151), `*BSD` (109), `Solaris` (25), `Apple` (16), and `Hurd` (4) `#ifdef` guards from `meson.build`, `meson_options.txt`, `os/`, and `hw/xfree86/os-support/`.

---

## Wave 1B — Legacy Hardware Modules & Proprietary DDX ABI Shims

**Goal:** Enforce ADR-002 (Linux DRM/KMS + GBM/EGL only; drop legacy BIOS/VGA/2D acceleration and proprietary NVIDIA ABI locks).

| Target Path / Option | C/H Lines | All Lines | Rationale |
|---|---:|---:|---|
| `hw/xfree86/x86emu/` | 22,297 | 22,312 | Real-mode x86 CPU emulator for legacy VBIOS POST |
| `exa/` + `hw/xfree86/exa/` | 8,640 | 8,727 | Obsolete pre-Glamor 2D DDX acceleration framework |
| `hw/xfree86/int10/` | 3,990 | 4,359 | Legacy BIOS `INT 10h` video initialization |
| `hw/xfree86/vgahw/` | 2,009 | 2,017 | Legacy VGA register-banging module |
| `hw/xfree86/fbdevhw/` | 1,490 | 1,559 | Legacy `/dev/fb0` fbdev interface |
| `hw/xfree86/ramdac/` | 1,161 | 1,363 | Legacy hardware RAMDAC/cursor helpers (unused by `modesetting`) |
| `hw/xfree86/i2c/` | 812 | 822 | Legacy bit-banged userspace I2C bus (kernel DRM handles DDC/I2C) |
| `hw/xfree86/utils/` | 700 | 746 | Legacy `gtf` modeline utility |
| `hw/xfree86/compat/` | 310 | 473 | Legacy Xorg driver ABI compatibility shims |
| `hw/xfree86/xorg-wrapper.c` | 288 | 288 | Setuid-root wrapper (`suid_wrapper`); `libseat`/`logind` makes it obsolete |
| `hw/xfree86/shadowfb/` | 192 | 201 | Legacy `xf86` shadowfb wrapper (distinct from `miext/shadow` used by `modesetting` fallback) |
| `abi/` | 0 | 711 | XLibre DDX ABI compatibility check harness (replaced by internal `xstans` unit/ABI tests) |
| Meson options & `#ifdef`s | *(inline)* | *(inline)* | Delete `legacy_nvidia_padding`, `legacy_nvidia_340x`, `agp`, `linux_apm`, `hal`, `suid_wrapper`, `xf86-proc-vector-debug`, `xorg-sdk` |
| **Wave 1B Immediate Subtotal** | **41,889** | **43,578** | **-8.3% of repo C/H** |

### Explicitly Deferred Dependencies (Do NOT Break `modesetting` in Wave 1B)
Empirical grep of `hw/xfree86/drivers/video/modesetting/` confirmed two modules must be retired in **Phase 2 / Phase 3** rather than blindly deleted in Wave 1B:
- **`hw/xfree86/loader/` (1,770 C/H lines) + `sdksyms.sh` (411 lines):** Retired in **Phase 2** as soon as `modesetting` and `glamor_egl` are linked directly into `xstans-kms` instead of loaded via `dlopen()`.
- **`hw/xfree86/ddc/` (EDID parser only; `ddc.c` removed in Wave 1B):** `modesetting` currently calls `xf86ParseEDID()`. Replaced cleanly in **Phase 3** by `libdisplay-info` (unlocking CTA-861 HDR static metadata & DisplayID 2.0 support).
- **`hw/xfree86/ramdac/` (`xf86CursorRD.c`, `xf86HWCurs.c` — 1,161 C/H lines):** Still used by `hw/xfree86/modes/` and `modesetting` for hardware cursor management; deferred to **Phase 2/3** (`xstans-kms`).
- **`miext/shadow/`:** Retained temporarily as `modesetting`'s software dumb-buffer fallback when `glamor` is unavailable.

---

## Wave 1C — Dead / Redundant X11 Extensions & Network Cruft

**Goal:** Eliminate legacy security-risk extensions, pre-DRI3 buffer protocols, and 1980s network display cruft while preserving everything modern Linux desktops (`OTK`, `GTK`, `Qt`, `SDL`, `Firefox`, `Chromium`, `Steam`/Proton, `Vulkan`/`OpenGL`) actually use.

| Target Path / Feature | C/H Lines | All Lines | Rationale |
|---|---:|---:|---|
| `Xext/panoramiX/` | 4,236 | 4,249 | Legacy Xinerama (RandR 1.5 monitors supersede it; XLibre already fixed `_VARIABLE_REFRESH` without it) |
| `Xext/dri2/` + `modesetting/dri2.c` | 3,499 | 3,512 | Superseded by DRI3 + DMA-BUF + explicit sync (`DRI3 1.4`) |
| `Xext/xv/` | 3,311 | 3,329 | Legacy XVideo + XvMC (major recurring CVE source; modern video uses VA-API/Vulkan/GL DMA-BUF) |
| `hw/xfree86/dri/` | 2,965 | 2,979 | Obsolete DRI1 |
| `Xext/xselinux/` | 2,638 | 2,649 | XSELinux extension (superseded by `xstans-cap`) |
| `hw/xfree86/xext/` | 1,750 | 1,755 | `XFree86-DGA` & `XFree86-VidMode` (superseded by RandR + modern input) |
| `os/xdmcp.c` + `os/xdmauth.c` | 1,986 | 1,986 | Unencrypted 1989 XDMCP remote display manager protocol |
| `Xext/security/` | 1,096 | 1,108 | Obsolete `XC-SECURITY` extension (superseded by `xstans-cap`) |
| `Xext/pseudoramiX/` | 349 | 354 | XQuartz/XWin Xinerama shim |
| `doc/dtrace/` | 0 | 796 | Solaris DTrace probes |
| `listen_tcp` & byte-swapped clients | *(inline)* | *(inline)* | Local Linux Unix sockets only; eliminate cross-endian wire swapping attack surface |
| **Wave 1C Subtotal** | **21,830** | **22,717** | **-4.3% of repo C/H** |

---

## Combined Phase 1 Impact Summary

| Phase / Wave | C/H Lines Removed | % of Baseline C/H (`501,933`) | Total Lines Removed | % of Baseline Total (`604,803`) |
|---|---:|---:|---:|---:|
| Wave 1A (Non-Linux & Legacy DDXs) | 92,800 | 18.5% | 140,322 | 23.2% |
| Wave 1B (Legacy HW & DDX Shims) | 41,889 | 8.3% | 43,578 | 7.2% |
| Wave 1C (Legacy Extensions & Cruft) | 21,830 | 4.3% | 22,717 | 3.8% |
| **Phase 1 Immediate Total** | **156,519** | **31.2%** | **206,617** | **34.2%** |
| Deferred to Phase 2/3 (`loader` + `ddc`) | 4,258 | 0.8% | 4,389 | 0.7% |
| **Cumulative Legacy Reduction** | **160,777** | **32.0%** | **211,006** | **34.9%** |

---

## Per-Wave Verification Gate

After each wave (`1A`, `1B`, `1C`), all four checks must pass before tagging/moving to the next wave:
1. Clean `meson setup` + `ninja` compile with `-Dc_std=gnu17` and zero new warnings.
2. `meson test` (`xserver:unit` with Nix `xkb_bin_dir`/`xkb_dir` configured) passes 100%.
3. `Xvfb` starts cleanly and accepts an X11 client connection in a Linux environment with writable `/tmp/.X11-unix` (or private socket dir).
4. Record updated LoC, Ninja target count, compile time, and binary size in the commit message against the Phase 0 baseline (`687` targets, `27 s`, `Xorg 16 MiB`).
