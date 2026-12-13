# xstans

**xstans** *(from Latin `exstans` — "to stand out")* is a modular, Linux-first display server hard-forked from [X11Libre/xserver](https://github.com/X11Libre/xserver) (commit `02176e3c`, tagged `fork-point/xlibre-2026-12`).

> **Status: Experimental (`Phase 1` complete — `v0.1.0-dev`, −33.6% C/H LoC pruned; entering `Phase 2` modular decomposition).**  
> `xstans` is being developed as a clean-break, modular successor display server in parallel with [TulsiOS](https://github.com/lukskrp/TulsiOS), which continues shipping production `xlibre-xserver` until `xstans` reaches desktop readiness.

---

## Why `xstans` Exists

Modern Linux graphics is caught between two structural extremes:

1. **The Xorg / XLibre Monolith:** A single-threaded, global-state C99 codebase carrying decades of multi-OS shims (Windows, macOS, GNU/Hurd, Solaris, BSD), legacy hardware emulators (`x86emu`, `int10`, `vgahw`, `fbdevhw`, `ramdac`, `exa`), and legacy proprietary DDX driver ABI locks. Even as XLibre delivers valuable security patches and features, its commitment to drop-in backwards compatibility and in-tree legacy drivers deepens rather than breaks the monolith.
2. **Wayland's Compositor Fragmentation:** Wayland solves real display problems (atomic KMS, explicit sync, HDR, VRR, fractional scaling, client isolation), but forces every desktop environment to build and maintain its own compositor and pushes cross-application display workflows (window management, screen capture, global hotkeys, accessibility, automation, selection bridging) behind inconsistent per-compositor portals.

**`xstans` takes a third path:** keep the **shared display server** model (so window managers, bars, launchers, and opted-in developer tools work uniformly across desktop environments without reinventing compositors), while breaking the server itself into **clean, strictly bounded Linux-only subsystems** and replacing ambient X11 authority with a **default-isolated, opt-in capability broker (`xstans-cap`)**.

---

## Architectural Pillars

1. **Full Git History, Clean ABI Break:** Preserves upstream XLibre/X.Org git history and MIT/X11 provenance (`fork-point/xlibre-2026-12`) for `git blame` and selective CVE cherry-picking, while explicitly breaking legacy Xorg DDX/SDK ABIs.
2. **Linux-Only Hardware Stack:** Standardizes exclusively on **Linux DRM/KMS + GBM/EGL**, `libinput`, `xkbcommon`, `libseat` / `systemd-logind`, `dma-buf` + explicit sync (`DRI3 1.4` / syncobj), `SO_PEERCRED`, `SCM_RIGHTS`, and `cgroup v2`.
3. **Modular Decomposition (C17 + Optional Rust C-ABI Seam):** Refactors core/KMS/render into opaque-handle C17 libraries (`xstans-core`, `xstans-kms`, `xstans-render`, `xstans-input`, `xstans-compat-x11`) with a clean `extern "C"` Rust staticlib boundary reserved for security-critical new subsystems (`xstans-cap` and new wire parsers).
4. **Opt-In Inter-App Display Communication:** Clients are isolated by default, but applications and tools can request explicit, typed capabilities (`display.introspect`, `display.capture`, `input.hotkey`, `input.inject`, `selection.bridge`, `window.manage`) mediated once at the display server (or delegated to a host policy broker such as TulsiOS's [Starah](https://github.com/lukskrp/starah)).

---

## Documentation

- [`docs/XLIBRE_ANALYSIS.md`](docs/XLIBRE_ANALYSIS.md) — Empirical audit of `X11Libre/xserver` at the fork point, recent upstream work, divergence analysis, and cherry-pick triage.
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — Target 6-subsystem modular architecture, global-state elimination, C17/Rust C-ABI seam, and `xstans-cap` capability model.
- [`docs/PRUNING_AUDIT.md`](docs/PRUNING_AUDIT.md) — Measured Phase 1 removal manifest (Waves 1A–1C: ~31.2% C/H LoC, ~34.2% total repo lines) with per-wave verification gates.
- [`docs/ROADMAP.md`](docs/ROADMAP.md) — Phased execution roadmap (Phase 0 through Phase 5 TulsiOS side-by-side evaluation).

---

## Building the Current Baseline (Linux / Meson)

During Phase 0, the tree builds with standard Meson + Ninja on Linux:

```bash
meson setup build   -Dxorg=true   -Dxvfb=true   -Dxwin=false   -Dxquartz=false   -Dxnest=false   -Dxephyr=false   -Dxfbdev=false   -Dxsixel=false   -Dglamor=true   -Dgbm=true   -Ddrm=true   -Ddri3=true   -Dnamespace=true   -Dtests=true   -Ddocs=false

ninja -C build
meson test -C build
```

> **Nix / NixOS note:** Pass `-Dxkb_bin_dir="$(dirname "$(which xkbcomp)")"` and `-Dxkb_dir="<xkeyboard-config>/share/X11/xkb"` so `xserver:unit` can compile test keymaps inside a `nix-shell`.

---

## License & Provenance

`xstans` inherits the MIT/X11 license of XLibre and the X.Org Server (see [`COPYING`](COPYING)). All upstream commit history prior to `fork-point/xlibre-2026-12` is preserved intact.
