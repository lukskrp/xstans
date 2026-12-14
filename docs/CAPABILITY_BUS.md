# `xstans` Opt-In Capability Bus (`XSTANS-CAP` v1.0)

`xstans` replaces legacy X11's ambient trust model with **default-isolated, opt-in inter-app display communication** backed by Linux kernel-verified client identity (`SO_PEERCRED` `uid`/`gid`/`pid`, `/proc/<pid>/cgroup` v2, and `/proc/<pid>/exe`).

## Capabilities

| Name | ID | Scope | Unlocks |
|---|---:|---|---|
| `window.manage` | `1` | Global (`0`) or window ID | WM redirection (`SubstructureRedirect`, `CompositeRedirectSubwindows`), foreign window config/focus/reparenting/kill, `XSTANS-CAP` `GrantPeer` |
| `display.introspect` | `2` | Global (`0`) or window ID | Unfiltered `QueryTree(root)`, foreign read-only `GetProperty`/`GetWindowAttributes`/`XRes`, root `QueryPointer` |
| `display.capture` | `3` | Global (`0`) or window ID | `GetImage`, `ShmGetImage`, `CompositeNameWindowPixmap` on root or foreign windows |
| `input.hotkey` | `4` | Global (`0`) | `QueryKeymap`, global `GrabKey`/`GrabKeyboard`/`XIPassiveGrabDevice`/`XIGrabDevice`, root `XI_Raw*` events, `RECORD` |
| `input.inject` | `5` | Global (`0`) or window ID | `XTestFakeInput`, `XTestGrabControl`, cross-client `SendEvent` (ICCCM/EWMH root `ClientMessage` works without this), global `WarpPointer` |
| `selection.bridge` | `6` | Global (`0`) or owner window ID | Background clipboard / selection bridging (`CLIPBOARD`, `PRIMARY`, `XdndSelection`). Focused windows may paste interactively when `focused_selection = true`. |
| `display.configure` | `7` | Global (`0`) or output ID | Physical display configuration: `XSTANS-DISPLAY` `SetOutputScale` & `SetOutputColorMode`, output HDR/color/VRR mode mutations |
| `session.lock` | `8` | Global (`0`) | Server-enforced session locking (`XSTANS-LOCK`, Phase 8) |

## Runtime Flags

- `-cap-policy <file>` — Load policy file (default `/etc/xstans/cap-policy.conf`; missing file uses secure defaults).
- `-cap-mode <enforce|permissive|disabled>` — Override policy `[defaults] mode`.
- `-cap-delegate <unix-socket>` — Non-blocking `AF_UNIX` socket path for async `XSTANS_CAP_ASK` prompts.

## `XSTANS-CAP` v1.0 Wire Requests (`include/xstans/cap_proto.h`, `include/xstans/cap_client.h`)

0. **`QueryVersion`** — Returns protocol version (`1.0`), `xstans-cap` ABI version (`3`), and active enforcement mode.
1. **`QuerySelf`** — Returns caller's kernel-verified `uid`, `pid`, and currently active grants.
2. **`RequestCapability(cap_id, flags, target_object_id, reason)`** — Evaluates policy: returns `GRANTED`, `DENIED`, or `PENDING` (`request_id`) when delegated asynchronously.
3. **`RevokeSelf(cap_id, target_object_id)`** — Voluntarily drops a held capability (least privilege).
4. **`ShareObject(cap_id, peer_pid, object_id, ttl_ms)`** — **Single-step owner opt-in**: the owner of window `object_id` directly grants `peer_pid` scoped access (`display.introspect`, `display.capture`, or `selection.bridge`) strictly to `object_id`. Automatically revoked on window destruction or peer disconnect.
5. **`GrantPeer(cap_id, peer_pid, grant, target_object_id, ttl_ms)`** — Supervisor/WM (`window.manage`) runtime grant or revocation.
6. **`SelectInput(enable)`** — Subscribes to `XstansCapChangedNotify` events (`GRANTED`, `DENIED`, `REVOKED`, `EXPIRED`).

## Non-Blocking `XSTANS_CAP_ASK` Delegate Wire Protocol (`AF_UNIX` JSON-lines)

When a `RequestCapability` evaluates to `ASK`, `xstans` opens a non-blocking `AF_UNIX` `SOCK_STREAM` connection to `-cap-delegate`, registers it with `SetNotifyFd()`, arms a fail-closed timeout (`ask_timeout_ms`), and writes one JSON line:

```json
{"version":1,"request_id":7,"uid":1000,"pid":4242,"target":0,"flags":2,"capability":"display.capture","cgroup":"/user.slice/app.scope","exe":"/usr/bin/screenshot","reason":"Take screenshot"}
```

The external delegate (either a standalone desktop prompt UI or TulsiOS `starahd` / `starah-session`) replies with one JSON line:

```json
{"request_id":7,"verdict":"allow","scope":"session","ttl_ms":0}
```

or:

```json
{"request_id":7,"verdict":"deny"}
```

On reply (or timeout/disconnect, which fails closed to `DENIED`), `xstans` records an audit entry and pushes an `XstansCapChangedNotify` event to the requesting client without ever stalling the display server main loop.
