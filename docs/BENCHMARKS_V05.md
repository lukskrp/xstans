# `xstans` v0.5.0 — Head-to-Head Benchmarks & TulsiOS KVM Evaluation

This report documents the empirical Phase 5 (Wave 5D) side-by-side evaluation of **`xstans` `v0.5.0`** against production **`xlibre-xserver` `25.1.11`** from `tulsipkgs`, plus real KVM NixOS VM verification of TulsiOS's `dwm` and `Ocimum Desktop` (Cinnamon + Muffin + grafted `GTK3-O`) sessions running live on `xstans` in `enforce` mode.

All head-to-head measurements were generated reproducibly with [`tools/bench-compare.py`](../tools/bench-compare.py) inside an isolated Linux mount namespace (`unshare -Urm` with tmpfs `/tmp/.X11-unix`).

---

## 1. Test Environment

| Property | Value |
|---|---|
| Host Kernel | Linux `6.18.40.1-microsoft-standard-WSL2` (`x86_64`, 16 vCPUs, `/dev/kvm` enabled) |
| `xstans` Package | `pkgs.xstans` (`v0.5.0`, `-Dcap_rust=true`, `-Dxorg_compat_symlink=false`) |
| `xlibre-xserver` Package | `pkgs.xlibre-xserver` (`25.1.11`, `tulsipkgs` production build) |
| `GTK3-O` Package | `pkgs.gtk3-o` (`3.24.52` with `xstans-display-scaling.patch`, `abiCheck` 0 added / 0 removed) |
| Measurement Date | `2026-12-14` |

---

## 2. Static Binary, Module & Package Footprint

| Metric | `xstans` (`v0.5.0`) | `xlibre-xserver` (`25.1.11`) | Delta / Notes |
|---|---|---|---|
| Primary server ELF (`bin/xstans` vs. `bin/Xorg`) | `4.68 MiB` (`4,909,624 B`) | `3.16 MiB` (`3,316,688 B`) | `+1.52 MiB` — statically embeds Rust `libxstans_cap.a`, built-in `modesetting`, `glamor_egl`, `glx`, `shadow`, and native `libinput` |
| Headless server ELF (`bin/xstans-headless` vs. `bin/Xvfb`) | `3.98 MiB` (`4,171,640 B`) | `2.36 MiB` (`2,474,904 B`) | `+1.62 MiB` — statically embeds `libxstans_cap.a` + `XSTANS-DISPLAY`/`XSTANS-CAP` |
| Exported dynamic symbols (`nm -D --defined-only`) | **`0`** | `1,173` | **−100%** (zero internal symbol surface; no `-Wl,--export-dynamic`) |
| Loadable DDX / extension `.so` modules (`lib/*.so*`) | **`0`** | `11` | **−100%** (eliminates `modesetting_drv.so`, `libglamoregl.so`, `libglx.so`, `libexa.so`, `libfbdevhw.so`, `libint10.so`, `libvgahw.so`, `libshadow.so`, `libshadowfb.so`, `libwfb.so`, `inputtest_drv.so`) |
| Primary `ldd` linked shared libraries | `47` | `30` | `xstans` links `libinput`/`libdisplay-info`/`libgbm`/`libEGL` directly rather than `dlopen()`ing external driver packages |
| Package output size (`du -sb $out`) | **`8.75 MiB`** (`9,179,552 B`) | `11.79 MiB` (`12,367,521 B`) | **−25.8% smaller package** (includes `xstans-ctl` + `xstans-starah-bridge`) |
| Nix runtime closure (`nix path-info -S`) | `308.22 MiB` (`323,189,600 B`) | `126.51 MiB` (`132,652,008 B`) | Driven by `python3` (`213.0 MiB`, used by `bin/xstans-starah-bridge`) + `libinput` (`80.9 MiB`, built-in instead of separate `xf86-input-libinput` package); splitting `xstans-starah-bridge` into a separate output or porting it to C/Rust removes `python3` from the display-server closure |
| Coexistence collision test (`buildEnv` with `ignoreCollisions = false`) | **0 collisions** | **0 collisions** | Verified side-by-side in the same Nix profile |

---

## 3. Startup, Memory & IPC Round-Trip Performance

Measured on headless servers (`xstans-headless` vs. `Xvfb`, `1280×720×24`, local Unix socket `/tmp/.X11-unix/X<d>`):

| Metric | `xstans` (`enforce`, default) | `xstans` (`off`, baseline) | `xlibre-xserver` (`Xvfb`) | Observation |
|---|---:|---:|---:|---|
| Cold startup median (10 runs via `-displayfd` + first handshake) | **`20.19 ms`** (min `19.68 ms`) | `20.27 ms` (min `19.84 ms`) | `19.42 ms` (min `18.83 ms`) | **+0.77 ms (+4.0%)** vs. `xlibre` |
| Idle server `VmRSS` | `15,360 KiB` | `15,376 KiB` | `14,172 KiB` | `+1,188 KiB` (+8.4%) for broker + `XSTANS-*` state |
| Loaded `VmRSS` (5 clients × 10 mapped windows = 50 windows) | `15,504 KiB` | `15,520 KiB` | `14,312 KiB` | `+144 KiB` delta (`xstans`) vs. `+140 KiB` (`xlibre`) — identical `~2.88 KiB/window` |
| Unix-socket IPC RTT `p50` (1,000× `GetInputFocus`, 100 warmup) | **`42.23 µs`** | `41.36 µs` | `41.92 µs` | **`+0.87 µs` (+2.1%)** capability broker cost; **`+0.31 µs` (+0.7%)** vs. `xlibre` |
| Unix-socket IPC RTT `p95` | `66.66 µs` | `66.35 µs` | `62.33 µs` | Within `<4.4 µs` of `xlibre` |
| Unix-socket IPC RTT `p99` | `106.95 µs` | `93.83 µs` | `96.99 µs` | Comparable tail latency |
| Unix-socket IPC RTT mean | `47.12 µs` | `45.92 µs` | `46.26 µs` | `+0.86 µs` vs. `xlibre` |

> **Key takeaway:** Running the Rust `xstans-cap` capability broker in default-deny `enforce` mode adds **under 1 microsecond (`0.87 µs` at p50)** to synchronous X11 request dispatch and **`+0.77 ms`** to cold server startup.

---

## 4. Live Cross-Process `SO_PEERCRED` Adversarial Security Scorecard

Measured by spawning two distinct Linux OS processes (`Victim` PID and `Attacker` PID under the same UID) connected to the same display server, with zero special policy exemptions:

| # | Attack Vector | `xstans` (`-cap-mode enforce`) | `xlibre-xserver` (default) |
|---|---|---|---|
| 1 | `GetImage(root)` — Full-screen framebuffer capture | **BLOCKED** (`BadAccess` / error `10`) | **VULNERABLE** (succeeded, `0`) |
| 2 | `GetImage(victim_win)` — Foreign window screenshot | **BLOCKED** (`BadAccess` / error `10`) | **VULNERABLE** (succeeded, `0`) |
| 3 | `GetProperty(victim_win)` — Foreign window property snooping | **BLOCKED** (`BadAccess` / error `10`, secret unexposed) | **VULNERABLE** (leaked `"confidential-token-42"`) |
| 4 | `ChangeProperty(victim_win)` — Foreign window tampering | **BLOCKED** (`BadAccess` / error `10`) | **VULNERABLE** (succeeded, `0`) |
| 5 | `QueryTree(root)` — Foreign top-level window enumeration | **BLOCKED** (`victim_win` filtered out of reply) | **VULNERABLE** (`victim_win` exposed) |
| 6 | `XTestFakeInput(KeyPress)` — Synthetic keystroke injection | **BLOCKED** (`BadAccess` / error `10`) | **VULNERABLE** (succeeded, `0`) |
| 7 | `ConvertSelection(CLIPBOARD)` — Unfocused background clipboard read | **BLOCKED** (`BadAccess` / error `10`) | **VULNERABLE** (succeeded, `0`) |
| **Total** | **Default Cross-Client Containment** | **`7 / 7 BLOCKED` (100%)** | **`0 / 7 BLOCKED` (0%)** |

Additionally, the in-tree 3-process test suite [`test/cap-isolation-unit.c`](../test/cap-isolation-unit.c) verifies `12/12` attack vectors, single-step owner opt-in `ShareObject` + window-destroy revocation, non-blocking `XSTANS_CAP_ASK` allow/deny/timeout delegation, `GrantPeer`, and `PR #4074` reparenting-WM `QueryTree` projection under both `-Dcap_rust=true` and `-Dcap_rust=false`.

---

## 5. End-to-End TulsiOS KVM VM Verification

Both TulsiOS desktop environments were booted end-to-end inside real KVM NixOS VMs with `tulsi.display.server = "xstans"` and `tulsi.display.xstans.capMode = "enforce"`:

| NixOS VM Check | Desktop Stack | Verified Runtime Assertions | Result |
|---|---|---|---|
| `checks.x86_64-linux.xstans-dwm-session` | `greetd` + `bin/xstans` + `dwm` + `slstatus` + `dunst` + `xstans-starah-bridge.service` + `starah-session.service` | `bin/xstans` active; `xstans-ctl cap-status` (`mode=enforce`, `peercred=1`); live `XSTANS-DISPLAY` `1.25x` (`150/120`) fractional scale & BT.2020/PQ HDR metadata commit; unprivileged root `GetImage` blocked (`BadAccess`); crisp rendered desktop screenshot (`dwm` bar, `slstatus` clock, `dunst` notifications) | **PASS** (`28.9 s`) |
| `checks.x86_64-linux.xstans-ocimum-desktop` | `greetd` + `bin/xstans` + `Ocimum Desktop` (Cinnamon + Muffin + `cinnamon-background-daemon` + `nemo-desktop`) + grafted **`GTK3-O`** | `bin/xstans` active in `enforce` mode; Cinnamon reaches `Main.runState == 2`; `nemo-desktop` running; `xstans-ctl set-scale 0 180` (`1.50x`) consumed live by grafted `GTK3-O` (`Gdk.Monitor.get_scale_factor() == 2`); full Ocimum Desktop screenshot rendered (Tulsi Leaf wallpaper, panel, launchers, desktop icons) | **PASS** |

---

## 6. Reproducing These Benchmarks

```bash
# 1. Build both packages from tulsipkgs
XSTANS=$(nix-build --no-out-link /path/to/tulsipkgs -A xstans)
XLIBRE=$(nix-build --no-out-link /path/to/tulsipkgs -A xlibre-xserver)

# 2. Run the head-to-head benchmark inside an isolated mount namespace
unshare -Urm bash -c "
  mount -t tmpfs tmpfs /tmp/.X11-unix && chmod 1777 /tmp/.X11-unix
  python3 tools/bench-compare.py --xstans '$XSTANS' --xlibre '$XLIBRE' --json /tmp/bench-v05.json
"

# 3. Run the TulsiOS KVM VM evaluation tests
cd /path/to/TulsiOS
nix build --no-link --override-input nixpkgs path:/path/to/tulsipkgs \
  .#checks.x86_64-linux.xstans-dwm-session \
  .#checks.x86_64-linux.xstans-ocimum-desktop
```
