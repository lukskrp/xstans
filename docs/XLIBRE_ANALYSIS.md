# XLibre Upstream Baseline Analysis (`fork-point/xlibre-2026-12`)

This document captures the empirical state of `X11Libre/xserver` at the exact hard-fork point of `xstans`, reconciles XLibre's live engineering trajectory with `xstans`'s goals, and records baseline build/test measurements before any Phase 1 pruning begins.

---

## 1. Fork Baseline Identity

| Field | Value |
|---|---|
| Upstream repository | `https://github.com/X11Libre/xserver.git` (`master`) |
| Exact fork commit SHA | `02176e3c94d6ef6b1e4a77b1ac6c2a7ecaddd1c4` |
| Fork commit timestamp | `2026-12-12 21:44:14 -0400` |
| Fork tag in `xstans` | `fork-point/xlibre-2026-12` |
| Latest upstream releases at fork | `xlibre-xserver-25.2.4` (2026-12-09), `25.1.12` (2026-12-09), `25.0.0.27` (2026-12-08) |
| Upstream `meson.build` version | `25.2.0` (`c_std=gnu99`, `warning_level=1`) |
| Active upstream milestones | `25.3.0` (Winter Solstice 2026), `26.0.0` (ABI changes), `future` |

---

## 2. Empirical Codebase Inventory (Measured at `02176e3c`)

Total repository size at fork: **1,828 files / 604,803 total lines**, of which **1,309 files / 501,933 lines** are C/H/ObjC/Assembly source files.

### Top-Level Subsystem Breakdown

| Directory | C/H Files | C/H Lines | % of C/H | All Lines | Role in Upstream XLibre |
|---|---:|---:|---:|---:|---|
| `hw/` | 500 | 196,655 | 39.2% | 260,407 | All DDX servers (`xfree86`, `xwin`, `kdrive`, `xquartz`, `xnest`, `xsixel`, `vfb`) |
| `Xext/` | 311 | 133,081 | 26.5% | 134,375 | All X11 extensions (`glx`, `xkeyboard`, `xinput`, `randr`, `render`, `namespace`, etc.) |
| `dix/` | 80 | 48,883 | 9.7% | 50,218 | Device-independent core dispatch, window tree, resources, events |
| `include/` | 136 | 25,274 | 5.0% | 26,009 | Internal + exported SDK headers |
| `glamor/` | 49 | 21,356 | 4.3% | 21,428 | OpenGL/EGL 2D acceleration layer |
| `os/` | 61 | 18,991 | 3.8% | 19,101 | Sockets, polling, auth, XDMCP, logging |
| `mi/` | 35 | 17,893 | 3.6% | 17,929 | Machine-independent software drawing, cursors, event queue |
| `test/` | 40 | 11,588 | 2.3% | 24,659 | C unit tests + `pyxtest` Python integration suite |
| `miext/` | 42 | 10,691 | 2.1% | 11,088 | `rootless`, `shadow`, `damage`, `sync` |
| `exa/` | 12 | 8,442 | 1.7% | 8,462 | Legacy 2D acceleration framework |
| `fb/` | 31 | 6,715 | 1.3% | 6,763 | Software framebuffer rasterizer |
| `config/` | 11 | 2,222 | 0.4% | 2,385 | `udev` / `dbus` hotplug config |
| `msutil/` | 1 | 142 | <0.1% | 142 | Shared modesetting helper utilities |
| `doc/`, `.github/`, `abi/`, `man/` | 0 | 0 | 0.0% | 17,324 | Docs, 9 CI workflows, ABI tooling, manpages |

### Key `hw/` & `hw/xfree86/` Highlights
- `hw/xfree86/` alone is **111,611 C/H lines** (22.2% of repo C/H), of which **22,297 lines** are `x86emu` (a full real-mode x86 CPU emulator for legacy VBIOS `int10`).
- Non-Linux / legacy DDX servers (`hw/xwin` 31,305; `hw/kdrive` 24,080; `hw/xquartz` 20,700; `hw/xnest` 5,603; `hw/xsixel` 1,897) account for **83,585 C/H lines** (**130,768 total lines** including macOS bundle assets).
- `hw/xfree86/drivers/video/modesetting/` is clean relative to legacy modules: it uses `glamor`, `xf86ParseEDID()` (`hw/xfree86/ddc`), and `miext/shadow` (when `glamor` is disabled), and has **zero** references to `vgahw`, `fbdevhw`, `int10`, `x86emu`, `ramdac`, `i2c`, or `hw/xfree86/shadowfb`.

### Monolith Coupling & Portability Burden Metrics

| Metric | Occurrences | Files | Engineering Significance |
|---|---:|---:|---|
| `_X_EXPORT` | 1,418 | 149 | Massive legacy Xorg DDX SDK symbol surface freezing internal structs |
| `screenInfo` global | 312 | 58 | Process-global screen array blocking multi-instance / modular isolation |
| `ProcVector` / `SwappedProcVector` | 77 | 8 | Global mutable dispatch tables patched at runtime by extensions/drivers |
| `WIN32` / `MINGW32` / `CYGWIN` guards | 151 | 43 | Windows portability tax (actively complicating Linux FD-passing code) |
| `*BSD` / `CSRG_BASED` guards | 109 | 24 | Cross-BSD conditional paths |
| Solaris / `SVR4` guards | 25 | 15 | Legacy Sun/Solaris paths |
| `__APPLE__` / `__DARWIN__` guards | 16 | 9 | macOS / XQuartz conditional paths |
| `__GNU__` / Hurd guards | 4 | 2 | GNU/Hurd paths |
| `CONFIG_LEGACY_NVIDIA` / `legacy_nvidia` | 8 | 6 | Proprietary legacy NVIDIA struct padding / 340x shims |

---

## 3. Baseline Build & Test Verification (Linux / Nix)

Verified directly on the unmodified fork (`02176e3c`) using the `tulsipkgs` `xlibre-xserver` Nix build environment (`GCC 16.2.0`, `Meson 1.12.1`, `ld.bfd 2.46`, `libdrm`, `gbm 26.1.3`, `libsystemd 262`, `pixman 0.46.4`):

| Metric | Measured Baseline Value |
|---|---|
| Meson configure time | **56 s** |
| Full Ninja build (`687/687` targets) | **27 s** (0 errors) |
| `hw/xfree86/Xorg` binary (debugoptimized, unstripped) | **16 MiB** |
| `hw/xfree86/libxorgserver.so` | **16 MiB** |
| `hw/vfb/Xvfb` binary | **15 MiB** |
| `hw/xfree86/drivers/video/modesetting/modesetting_drv.so` | **821 KiB** |
| `meson test` (`16` suites) | **10 OK** (`abi-tools` 9/9 + `modesetting symbol test`), **2 SKIP** (`XTS`, `go-xts`), **1 FAIL** (`xserver:unit` — missing `-Dxkb_bin_dir`/`-Dxkb_dir` in Nix shell), **3 TIMEOUT** (`request-length`, `damage-primitives`, `sync` — WSLg mounts `/tmp/.X11-unix` read-only) |

Every future Phase 1 pruning wave will be benchmarked against these exact numbers (LoC, target count, compile time, binary size, and unit test pass rate).

---

## 4. What XLibre Has Achieved vs. Where `xstans` Diverges

### Worth Inheriting / Studying from XLibre (`25.1` -> `25.3.0`)
1. **Explicit Sync (`25.2.4`, PR `#4183`):** DRI3 1.4 syncobj import and `PresentPixmapSynced` in `present`, `glamor`, and `modesetting` — **already present in our `02176e3c` fork base**.
2. **Typed `rpcbuf` Wire Serialization (active in `master`):** Zero-initialized typed reply buffers eliminating whole classes of X11 buffer-overflow CVEs — **already started in our fork base; continue and expand**.
3. **Modesetting Hardening (`25.2` -> `25.3.0`):** `_VARIABLE_REFRESH` propagation without Xinerama (`b8f9ac63`), explicit DRM fd ownership (`7d63c300`), cursor plane off-CRTC optimization, non-blocking drained DRM fd handling, `seatd`/`libseat` support.
4. **CVE Backports:** Active fixes across `Xv`, `Xi`, `EDID`, `DRI2`, `xtrans` FD-queue fail-closed handling.

### Why XLibre's Trajectory Conflicts with `xstans`
1. **Deeper Monolith Instead of Modularity:** Open `PR #449` (+121,089 LoC) folds external drivers into the xserver tree, and stacked PRs `#4481`/`#4482`/`#4483` (`feat/exa-builtin`, `feat/int10-builtin`, `feat/glamoregl-builtin`, `feat/vgahw-builtin`, `feat/fbdevhw-builtin`) statically link legacy modules into the single `Xorg` binary rather than creating clean subsystem boundaries.
2. **Proprietary Legacy NVIDIA ABI Lock-in:** Open `PR #446` (`26.0.0` ABI changes) explicitly constrains ABI refactors to *"not break Nvidia proprietary drivers"*, while shipping `legacy_nvidia_padding` and `legacy_nvidia_340x` build options.
3. **Multi-OS Drag:** Active investment in GNU/Hurd QEMU CI, MinGW32 (`hw/xwin`), macOS (`hw/xquartz`), DragonFlyBSD, `Xfbdev`, and `Xsixel` forces POSIX/Windows workarounds directly into modern Linux code (e.g., `PR #4572` had to guard `iris_dup_cloexec()` around `XTRANS_SEND_FDS` to satisfy MinGW32 CI).
4. **No Fractional Scaling or First-Class Capability Broker:** Per-output fractional scaling remains unimplemented (as noted in TulsiOS `ADR 0009`), and client isolation relies on static startup `Xnamespace` config files over legacy `XACE` hooks rather than runtime opt-in capabilities.

---

## 5. Cherry-Pick Triage of Major Open XLibre PRs

We fetched `upstream-xlibre/feature/hdr-color-management` read-only (not merged into `main`) and audited XLibre's two largest architectural PRs:

| Upstream PR / Branch | Size | Verdict for `xstans` | Rationale |
|---|---:|---|---|
| **`PR #4572`** (`feature/hdr-color-management`, commit `acc0c383`: HDR + `Xext/iris/` frame pipeline) | +11,038 / -214 (51 files) | **Study & redesign cleanly in Phase 3 (do NOT merge wholesale)** | Good architectural concepts (compositor-facing frame generation registry, color-space metadata, `glamor_hdr.h`), but heavily entangled with `DRI2` (+192 lines), legacy `Composite`/`dix` hooks, and MinGW32 workarounds. Re-implement cleanly inside `xstans-render` + `xstans-kms` after Phase 2. |
| **`PR #4074`** (`Rework xnamespaces`) | +2,670 / -307 (32 files) | **Harvest design lessons & `pyxtest` test scenarios for Phase 4 (`xstans-cap`)** | Valuable real-world findings on reparenting-WM geometry/tree projection (`ProcQueryTree`, `ProcGetGeometry`), cgroup v2 client identification, and clipboard bridging — directly informs `xstans-cap` without carrying static `ns.conf` / `XACE` limitations. |
| **`PR #449`**, **`PR #4481`–`#4483`** (in-tree drivers & builtin legacy modules) | +121k LoC | **Reject** | Directly opposed to `xstans`'s modularization and legacy pruning goals. |
| **`PR #4521`**, **`PR #4490`** (`modesetting` pageflip retry & 32 bpp cursor) | Small | **Candidate cherry-picks during Phase 1/3** | Clean Linux DRM/KMS fixes worth tracking from `upstream-xlibre`. |
