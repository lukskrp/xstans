# Upstream Integration Guide: `sonic-screenlocker` Fail-Closed Session Locking (`XSTANS-LOCK` v1.0)

> **Target repository:** [`Sonic-DE/sonic-screenlocker`](https://github.com/Sonic-DE/sonic-screenlocker) (`6.8.2`+)
> **Build dependencies added:** **None** (uses only standard `<xcb/xcb.h>`, `<xcb/xcbext.h>`, and `<sys/uio.h>` already linked by `kscreenlocker_greet`)
> **Impact on Xorg / XLibre / Wayland:** **Zero** (single `QueryExtension("XSTANS-LOCK")` no-op on non-`xstans` X11 servers; untouched Wayland path)

---

## 1. Security Motivation

On legacy X11 servers (Xorg / XLibre), screen lockers rely on `XGrabKeyboard` / `XGrabPointer` and override-redirect windows. If the locker crashes or is killed (`SIGKILL`), the grab drops immediately and **reveals the unlocked desktop**. Furthermore, unprivileged clients can still capture the root window or grab global input while locked.

`xstans` provides **`XSTANS-LOCK` v1.0**, a server-enforced, fail-closed session locking protocol gated on the `session.lock` capability (`xstans-cap` ABI v3):

- **Authoritative lock layer:** While `LOCKED`, `xstans` suppresses rendering of all non-locker surfaces (and root wallpaper) across **all** outputs, while allowing all multi-monitor views owned by the lock owner's X11 connection (`lock_owner_client_id`).
- **Hard capture & input isolation:** Even clients authorized with `display.capture` or `input.global` receive `BadAccess` / dropped input while the session is locked; active pointer locks (`XSTANS-INPUT`) are immediately revoked.
- **Fail-closed crash recovery (`DEAD_LOCKED`):** If `kscreenlocker_greet` crashes or exits **without** calling `X_XstansLockUnlock`, `xstans` transitions into `XSTANS_LOCK_STATE_DEAD_LOCKED` (solid black across all outputs, zero input/capture allowed) until `ksmserver` respawns a new `kscreenlocker_greet` that calls `X_XstansLockAcquire` to recover.

---

## 2. Wire Protocol (Zero External Headers)

`greeter/greeterapp.cpp` embeds the compact fixed-size `XSTANS-LOCK` v1.0 wire structs directly (no `xstans` build-time headers required):

1. **`QueryExtension("XSTANS-LOCK")`:**
   - Checked once per process via `xcb_query_extension_unchecked()`.
   - On Xorg / XLibre / Xwayland, `reply->present == 0`; all calls become zero-overhead no-ops.
2. **`X_XstansLockAcquire` (minor opcode `2`, 12 bytes):**
   - `uint8_t major_opcode`, `uint8_t minor_opcode = 2`, `uint16_t length = 3` (in 32-bit words)
   - `uint32_t window` (`static_cast<uint32_t>(view->winId())`, must be owned by the same XCB connection)
   - `uint32_t flags = 0`
   - Sent once in `UnlockApp::createViewForScreen()` immediately after `view->show(); view->raise();` (with an idempotent fallback in `registerViewWithKsld()`), using `xcb_send_request(..., XCB_REQUEST_CHECKED | XCB_REQUEST_RAW, ...)` with `xcb_protocol_request_t::ext = nullptr` and `opcode = major_opcode`.
   - On multi-monitor setups, `xstans` authorizes every surface owned by `kscreenlocker_greet`'s `ClientPtr`, so subsequent per-monitor views render seamlessly without additional protocol chatter.
3. **`X_XstansLockUnlock` (minor opcode `3`, 8 bytes):**
   - `uint8_t major_opcode`, `uint8_t minor_opcode = 3`, `uint16_t length = 2`
   - `uint32_t flags = 0`
   - Sent **strictly** inside the authenticated unlock path (`QQmlEngine::quit` when `m_authenticators->isUnlocked()` is `true`), immediately before `notifyAuthenticationSuccess()` / `qApp->quit()`.
   - **Never** called in destructors or crash/signal handlers, guaranteeing fail-closed `DEAD_LOCKED` semantics on abnormal exit.

### Behavior Matrix

| Display Server | `QueryExtension("XSTANS-LOCK")` | Normal Unlock | Greeter Crash (`SIGKILL`) |
|---|---|---|---|
| **Xorg / XLibre** | `present = 0` (no-op) | Legacy X11 grab teardown | Legacy X11 behavior (unchanged) |
| **`xstans` (authorized `session.lock`)** | `present = 1` | `LOCKED` -> `UNLOCKED` | `LOCKED` -> **`DEAD_LOCKED`** (fail-closed black until respawned greeter re-acquires) |
| **`xstans` (unauthorized client)** | `present = 1` | `BadAccess` (logged, non-fatal fallback) | N/A |
| **Wayland** | Skipped (`!isPlatformX11()`) | `ext-session-lock-v1` (unchanged) | `ext-session-lock-v1` (unchanged) |

---

## 3. Server Capability Policy

On `xstans`, `kscreenlocker_greet` is granted least-privilege `session.lock` via `/etc/xstans/policy.conf` (matching the executable basename via kernel `SO_PEERCRED` + `/proc/<pid>/exe`):

```ini
[process kscreenlocker_greet]
allow = session.lock, window.manage, input.global
```

---

## 4. Reference Patch & Verification

The production patch carried by TulsiOS (`tulsipkgs/pkgs/sonic/kscreenlocker-xstans-lock.patch`) is ~100 lines inside `greeter/greeterapp.cpp` with zero `CMakeLists.txt` or dependency changes.

To verify on a live `xstans` session:
1. Lock the session (`qdbus org.freedesktop.ScreenSaver /ScreenSaver Lock`).
2. Confirm `xstans-ctl lock-status` reports `state=locked` with `owner_pid=<kscreenlocker_greet pid>`.
3. Confirm unprivileged `xstans-ctl capture` / `GetImage` fails with `BadAccess`.
4. Send `kill -9 <kscreenlocker_greet pid>` and confirm `xstans-ctl lock-status` transitions to `dead-locked` (outputs blanked solid black) until `ksmserver` respawns `kscreenlocker_greet` and re-acquires `locked`.
5. Authenticate in the greeter and confirm `xstans-ctl lock-status` returns to `unlocked`.
