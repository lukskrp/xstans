# `xstans` Engineering Roadmap

`xstans` is developed iteratively alongside TulsiOS. TulsiOS remains on production `xlibre-xserver` (`tulsipkgs`) throughout Phases 0–4 so desktop stability is never compromised while `xstans` breaks legacy ABIs and rebuilds its internals.

---

## Phase 0 — Hard-Fork Bootstrap & Empirical Baseline *(Complete)*
- [x] Hard-fork `X11Libre/xserver` (`02176e3c`) with full git history onto `main` (`fork-point/xlibre-2026-12`).
- [x] Configure `upstream-xlibre` (fetch-only, push disabled) and `origin` (`https://github.com/lukskrp/xstans.git`).
- [x] Measure exact subsystem LoC, monolith coupling metrics (`_X_EXPORT`, `screenInfo`, `ProcVector`, non-Linux guards), and `modesetting` dependencies.
- [x] Verify green baseline Linux Meson build (`687/687` targets in `27 s` on GCC 16.2 / Meson 1.12.1).
- [x] Establish architectural charter (`docs/XLIBRE_ANALYSIS.md`, `docs/ARCHITECTURE.md`, `docs/PRUNING_AUDIT.md`, `docs/ROADMAP.md`).

---

## Phase 1 — Surgical Linux-Only Pruning (`v0.1.0-dev`) *(Complete)*
*Goal: Cut ~31.2% C/H LoC (~34.2% total repo lines) before refactoring so every subsequent structural change operates on a lean Linux-only codebase.*
- [x] **Wave 1A:** Removed `hw/xwin`, `hw/xquartz`, `hw/kdrive`, `hw/xnest`, `hw/xsixel`, `miext/rootless`, `Xext/pseudoramiX`, `config/wscons*`, non-Linux `os-support/{bsd,hurd,solaris,stub}`, Xephyr/Xsixel/OSX test scripts, and upstream multi-OS CI workflows (`-93,661` C/H lines / `-18.7%`, `-144,187` total lines / `-23.8%`; `c_std=gnu17` green, `14/14` tests PASS).
- [x] **Wave 1B:** Removed `x86emu`, `int10`, `exa`, `vgahw`, `fbdevhw`, `i2c`, `ddc.c`, `utils`, `compat`, `shadowfb`, `xorg-wrapper.c`, `sdksyms.sh`, `abi/`, `hal`, `agp`, `legacy_nvidia_*`, `linux_apm`, `xf86-proc-vector-debug`, and `xorg-sdk` (keeping `hw/xfree86/ramdac/` hardware-cursor helpers for `modesetting` until Phase 2/3 `xstans-kms`) (`-43,730` C/H lines, `-46,346` total lines; cumulative `-137,391` C/H / `-27.4%`, `-190,533` total / `-31.5%`; `632/632` targets in `24 s`, `5/5` tests PASS).
- [x] **Wave 1C:** Removed `DRI1`, `DRI2`, `glxdri2`, `PanoramiX`/`Xinerama` (+ `rrxinerama.c`), `Xv`/`XvMC` (+ `glamor_xv`/`glamor_xf86_xv`), `XSELinux`, `XC-SECURITY`, `DGA` (+ `xf86DiDGA.c`), `VidMode`, `XDMCP`/`xdmauth`, `dtrace`, and `listen_tcp` (`-31,215` C/H lines, `-32,287` total lines; Phase 1 cumulative: `-168,606` C/H / `-33.6%`, `-222,820` total / `-36.8%`; `605/605` targets in `22 s`, `5/5` `xstans:*` tests PASS). *(Cross-endian byte-swap dispatch table cleanup deferred cleanly to Phase 2 `xstans-compat-x11`.)*
- [x] Rebranded `meson.build` to `project('xstans', 'c', version: '0.1.0-dev', default_options: ['c_std=gnu17', ...])` and added reproducible `flake.nix` devShell (`XSTANS_XKB_BIN`/`XSTANS_XKB_DIR` wired for green `meson test`).

---

## Phase 2 — Breaking the Monolith in C17 (`v0.2.0-dev`) *(Complete)*
*Goal: Turn the pruned server into strictly bounded internal libraries with zero runtime `ProcVector` patching or global `screenInfo` coupling.*
- [x] **Wave 2A:** Statically linked `modesetting`, `glamor_egl`, `glx`, `shadow`, `inputtest`, and `null` directly into the `xstans` binary (`v0.2.0-dev`, `-Dxorg_compat_symlink=false` for side-by-side coexistence with XLibre), eliminated all 24 `LoaderSymbol`/`xf86LoadSubModule` indirections across `modesetting`/`glamor_egl`/`dixmods`, dropped `libxserver_wfb` & `libxorgserver.so`, and simplified `xf86AutoConfig.c` to DRM/KMS `modesetting` (`566/566` targets in `21 s`, 0 `.so` modules, `4/4` `xstans:*` tests PASS).
- [x] **Wave 2B:** Implemented built-in native Linux `libinput` backend (`xstans/input/xstans_libinput.c`, `libxstans_input`, supporting keyboard/pointer/touch/scroll + `systemd-logind`/`libseat` server FDs + `xstans:input-unit`), deleted `hw/xfree86/loader/` completely, dropped `-Wl,--export-dynamic`, and stripped `1,200` `_X_EXPORT` annotations across `117` files (`nm -D` verified `0` exported internal symbols; `5/5` `xstans:*` tests PASS).
- [x] **Wave 2C:** Replaced mutable `ProcVector`/`SwappedProcVector`/`ReplySwapVector` with immutable `.data.rel.ro` `CoreProcVector[128]` + `InitialVector[3]` and file-local `ExtensionProcVector[128]` in `dix/extension.c` (`dixGetRequestProc`/`dixCopyRequestVector`/`dixDispatchRequest`); unconditionally reject cross-endian clients on handshake (`ProcEstablishConnection`); deleted all 15 dedicated `*swap*.c` files (`dix/swapreq.c`, `dix/swaprep.c`, 6 `Xext/glx/*swap.c`, 7 `Xext/*/byteswap.c`) + collapsed GLX dispatch tables to 1D; stripped all remaining `PanoramiX`/`XINERAMA` dead code and deleted `Xext/panoramiX/` (`-13,855` net lines; `316,444` C/H lines / `-36.9%` vs. fork point; `5/5` `xstans:*` tests + live cross-endian rejection smoke test PASS).
- [x] **Wave 2D:** Added pure-C17 public-internal context headers (`include/xstans/{server,client,output,surface}.h`) and `xstans/core/` (`xstans_public_inc`-isolated), wired Linux `SO_PEERCRED` + `/proc/<pid>/cgroup` v2 client identity into `AllocNewConnection()`/`ClientRec`, migrated `dix/` + `hw/xfree86/common/` `screenInfo` lifecycle & desktop geometry behind `xstans_server_t` (`312 → 99` C/H sites, `−68.3%`), grouped Meson into the 6 architectural subsystem archives (`libxstans_{core,compat_x11,render,kms,input,headless}.a`), and added `xstans:context-unit` + `xstans:subsystem-boundaries` (`7/7` `xstans:*` tests PASS).
- [x] **Wave 2E:** Established the C17 ↔ Rust `staticlib` C-ABI seam (`include/xstans/cap.h`, `std`-only offline-buildable `crates/xstans-cap` with `#![deny(unsafe_op_in_unsafe_fn)]` + `catch_unwind` fail-closed FFI, `-Dcap_rust=auto|true|false` + pure-C17 `xstans/cap/cap_stub.c` fallback), wired broker init into `dix/main.c` (`xstans_server_t`) and immediate PID revocation into `dix/dispatch.c` (`CloseDownClient`), added `test/cap-abi.c` (`xstans:cap-abi`), and verified `cargo test --offline` (`3/3`) + `8/8` `xstans:*` tests under BOTH `-Dcap_rust=true` and `-Dcap_rust=false` (with `nm -D` = `0` exported internal symbols and `7/7` subsystem archives verified).

---

## Phase 3 — Modern Linux Display Pipeline (`v0.3.0-dev`) *(Complete)*
*Goal: Close every modern graphics gap relative to Wayland without sacrificing shared-server compositing.*
- [x] **Wave 3A — EDID / DisplayID Modernization (`v0.3.0-dev`):** Added pure-C17 `include/xstans/edid.h` + `xstans/kms/xstans_edid.c` backed by `libdisplay-info` (`>= 0.2.0`, `0.4.0` in `tulsipkgs`) extracting EDID 1.4, DisplayID, CTA-861 HDR Static Metadata (`PQ`/`HLG`/luminance), BT.2020/DCI-P3 colorimetry, and VRR range limits; wired into `modesetting` (`drmmode_output_get_modes()`); deleted legacy `hw/xfree86/ddc/print_edid.c` (`−591` LoC); added `test/edid-unit.c` (`9/9` `xstans:*` tests PASS).
- [x] **Wave 3B — Atomic DRM/KMS + VRR Auto + Explicit Sync & GPU Reset Recovery:** Promoted Atomic KMS (`DRM_CLIENT_CAP_ATOMIC`) to default ON when kernel-capable and VRR (`VariableRefresh`) to default `auto` gated on `vrr_capable`/EDID VRR range; added atomic DRM `vrr_capable`, `HDR_OUTPUT_METADATA`, `Colorspace`, `max bpc`, and `VRR_ENABLED` connector/CRTC properties + commit helpers; implemented pure-C17 deterministic pageflip & explicit-sync retirement/quarantine state machine (`include/xstans/pageflip.h`, `xstans/kms/xstans_pageflip.c`); added `glGetGraphicsResetStatus()` / `EGL_CONTEXT_LOST` handling in `glamor_egl.c`; added `test/kms-state-unit.c` (`10/10` `xstans:*` tests PASS).
- [x] **Wave 3C — HDR & Color Management Pipeline:** Added pure-C17 `include/xstans/color.h` + `xstans/render/xstans_color.c` (CIE-1931 3×3 gamut matrices for sRGB/P3-D65/BT.2020, sRGB/Linear/ST.2084 PQ/BT.2100 HLG EOTF & OETF, BT.2390 EETF & Reinhard tone-mapping, CTA-861-G Type-1 HDR InfoFrame packer, and GLSL 330 core / 300 es shader builder), wired `glamor/glamor_color.{h,c}` RGBA16F linear FBO & shader helpers into `libxstans_render.a`, and added `test/color-unit.c` (`11/11` `xstans:*` tests PASS).
- [x] **Wave 3D — Native Per-Output Fractional Scaling & Display Control (`XSTANS-DISPLAY` v1.0):** Added pure-C17 wire protocol `include/xstans/proto.h` (`1/120` fixed-point scale units `60..480`), zero-dependency client helper header `include/xstans/display_client.h` (ready for TulsiOS `OTK`/`OSK` in Phase 5), server extension `Xext/xstans_display/xstans_display.c` (`QueryVersion`, `ListOutputs`, `SetOutputScale`, `SetOutputColorMode`, `SetSurfaceScale`, `SetSurfaceColorState`, `SelectInput` + `OutputChangedNotify`), and live `Xvfb` wire round-trip test `test/display-proto-unit.c` (`12/12` `xstans:*` tests PASS under both `-Dcap_rust=true` and `-Dcap_rust=false`).

---

## Phase 4 — Opt-In Inter-App Capability Bus (`v0.4.0-dev`)
*Goal: Deliver default-isolated security AND effortless opt-in inter-app display communication across all desktop environments.*
- [ ] Implement `xstans-cap` (Rust `staticlib` behind `include/xstans/cap.h`) using Linux `SO_PEERCRED` + `cgroup v2` client identity.
- [ ] Enforce default isolation across window trees, input grabs, raw keyboard events (`XI2`/`Record`/`XTest`), screen capture, and selections (incorporating the reparenting-WM geometry/tree projection lessons from XLibre `PR #4074`).
- [ ] Expose clean opt-in developer APIs for `window.manage`, `display.introspect`, `display.capture`, `input.hotkey`, `input.inject`, and `selection.bridge`.
- [ ] Add a clean policy delegation hook (`XSTANS_CAP_ASK`) supporting both standalone desktop prompts and optional TulsiOS `Starah` (`starahd`) mediation.
- [ ] Build an adversarial containment + inter-app test suite (verifying blocked keylogging/snooping by default and clean single-step opt-in workflows).

---

## Phase 5 — TulsiOS Side-by-Side Evaluation (`v0.5.0`)
*Goal: Prove real-world desktop readiness without disrupting TulsiOS users.*
- [ ] Add an opt-in `xstans` package in `tulsipkgs` and an experimental session toggle in `TulsiOS` VM tests alongside production `xlibre-xserver`.
- [ ] Run end-to-end desktop tests with `ocimum-desktop` / `OTK` / `OSK`, `Firefox`/`Chromium`, `Vulkan`/`OpenGL` apps, mixed-DPI fractional scaling, HDR output, and `Starah` capability delegation.
- [ ] Benchmark input-to-photon latency, frame pacing, memory footprint, and adversarial isolation against `xlibre-xserver`.
