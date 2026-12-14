# `xstans v0.8.0` — Phase 8 Verification & Multi-Desktop Native Mode Report

> **Release:** `xstans 0.8.0` (Phase 8: Modern Input, Fail-Closed Session Lock & Multi-Desktop Native Policy Mode)
> **Platforms Verified:** x86_64 Linux (NixOS KVM guests + dual-backend Meson/Cargo CI gates)

---

## 1. Dual-Backend Core Build & Unit Test Gate

Every Phase 8 wave was verified against **both** capability broker backends (`-Dcap_rust=true` offline zero-dep Rust `staticlib` and `-Dcap_rust=false` pure-C17 fallback) with `-Dxorg_compat_symlink=false`:

| Check | `-Dcap_rust=true` | `-Dcap_rust=false` |
|---|---|---|
| Rust `xstans-cap` unit tests (`cargo test --offline`) | **4 / 4 PASS** | N/A |
| Meson `xstans:*` suite (`meson test --suite xstans`) | **25 / 25 PASS** (2 external XTS skips) | **25 / 25 PASS** (2 external XTS skips) |
| New compiler warnings | **0** | **0** |
| Dynamic `T` symbol exports (`nm -D hw/xfree86/xstans`) | **0** | **0** |
| Subsystem boundary audit (`xstans:subsystem-boundaries`) | **PASS** | **PASS** |

### New Phase 8 Protocol & Security Suites
- **`xstans:input-proto` (`test/input-proto-unit.c`):** Verifies `XSTANS-INPUT` v1.0 `QueryVersion`, focused-window `LockPointer` / `ConfinePointer` / `UnlockPointer`, cross-client `BadAccess` denial, and automatic lock release on focus transfer, window unmap/destroy, and client disconnect (`0.03s`).
- **`xstans:lock-proto` & `xstans:lock-proto-deny` (`test/lock-proto-unit.c`):** Verifies `XSTANS-LOCK` v1.0 `session.lock` (ABI v3 `cap_id=8`) authorization, fail-closed `LOCKED` → `DEAD_LOCKED` transition when the lock-owner crashes, unconditional `X_GetImage` denial while locked/dead-locked, recovery by an authorized replacement locker, and `xstans-ctl lock-status` (`0.03s`).

---

## 2. Multi-Desktop Native Mode Matrix (`-compositor native -cap-mode enforce`)

All three TulsiOS desktop environments run natively on `bin/xstans -compositor native -cap-mode enforce` with **zero external compositors**, **zero `_NET_WM_CM_S0` contention**, **zero split-brain `CompositeRedirectSubwindows(Manual)` calls**, and **zero `xstans` build/runtime dependencies** in the WM packages:

| Desktop Environment | Window Manager / Shell | Policy-Mode Integration | `xstans` Store Refs in WM | KVM Test | Boot-to-Ready | Result |
|---|---|---|---|---|---|---|
| **dwm** | `dwm` + `slstatus` + `dunst` | Native (non-compositing WM, zero `picom`) | `0` | `xstans-dwm-native` | ~30s | **PASS** |
| **SonicDE** | `sonic-win 6.8.2` + `sonicshell` + `kglobalacceld` | Zero-dep `XSTANS-SURFACE` XCB probe (`kwin-xstans-policy-mode.patch`) | `0` | `xstans-sonic-native` | 43.4s (`0` coredumps) | **PASS** |
| **Ocimum Desktop** | `muffin 6.8.1` + `cinnamon` + `nemo-desktop` + `GTK3-O` | Zero-dep `XSTANS-SURFACE` XCB probe + XShape-clipped shell stage (`xstans-policy-mode.patch`) | `0` | `xstans-ocimum-native` | 36.2s | **PASS** |

### Real-World Interoperability Fixes Validated in Phase 8
1. **Qt 6.12 Root Property & `_ICC_PROFILE` Delegation (`Xext/xstans_cap/xstans_cap_enforce.c`):** Delegating read-only root `X_GetProperty` to `XACE_PROPERTY_ACCESS` (`is_safe_root_read_property()`) and whitelisting `_ICC_PROFILE` / `_ICC_PROFILE_*` + public EWMH metadata eliminated `QXcbScreen::updateColorSpaceAndEdid()` null-reply crashes across unprivileged Qt6 daemons (`powerdevil`, `kscreen`, `xdg-desktop-portal-kde`, `konsole`), dropping SonicDE session coredumps to **0**.
2. **XShape `glScissor` Clipping & `InputOnly` Guard (`glamor/glamor_xstans_scene.c`):** Added per-box `pWin->optional->boundingShape` scissor rendering, `InputOnly` texture exclusion (preventing `muffin guard window` from painting opaque black), `_XROOTPMAP_ID` wallpaper lookup, and depth-32 alpha-blend gating.
3. **Server-Owned `_NET_WM_CM_S<n>` Advertisement (`hw/xfree86/drivers/video/modesetting/xstans_kms_present.c`):** In `-compositor native` mode, `xstans` claims `_NET_WM_CM_S<n>` on the server root window so GTK3, Qt6, and Electron toolkits automatically enable ARGB32 alpha transparency.

---

## 3. Upstream Collaboration Artifacts
- [`docs/UPSTREAM_SONIC_WIN_POLICY_MODE.md`](UPSTREAM_SONIC_WIN_POLICY_MODE.md) — Self-contained `git apply`-ready patch and verification checklist for `Sonic-DE/sonic-win` (`6.8.2+`).
