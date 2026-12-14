# Upstream Integration Guide: `sonic-win` Policy-Only Mode for Server-Owned Native Compositors (`XSTANS-SURFACE`)

> **Target repository:** [`Sonic-DE/sonic-win`](https://github.com/Sonic-DE/sonic-win) (`6.8.2`+)
> **Build dependencies added:** **None** (uses only standard `<xcb/xcb.h>`, `<xcb/xcbext.h>`, and `<sys/uio.h>` already linked by `sonic-win`)
> **Impact on Xorg / XLibre / `xstans -compositor external`:** **Zero** (single `QueryExtension` no-op; identical OpenGL compositing path)

---

## 1. Architectural Motivation (ADR-005)

`xstans` separates **scene composition & atomic KMS presentation** (owned by the display server in `-compositor native` mode) from **desktop & window-management policy** (owned by external window managers such as `sonic-win`, `dwm`, and `muffin`):

- Under `xstans -compositor native`, the display server itself redirects top-level windows into its internal scene graph, composites them with Glamor (`RGBA16F` / 10-bit / HDR / per-output fractional scaling), and presents via a global DRM atomic plane allocator.
- To prevent split-brain compositing, `xstans -compositor native` rejects external clients calling `CompositeRedirectSubwindows(..., XCB_COMPOSITE_REDIRECT_MANUAL)` with `BadAccess`.
- Without native-mode detection, `sonic-win`'s `X11Compositor::start()` claims `_NET_WM_CM_S0`, receives `BadAccess` on `CompositeRedirectSubwindows`, and retries **120 times over 30 seconds** (`MaxRedirectRetries = 120`, `250 ms` interval) while logging repeated warnings.

With the ~85-line patch below, `sonic-win` automatically detects `XSTANS-SURFACE` native mode at startup and cleanly enters **WM policy-only mode**:
- `sonic-win` keeps **100% of its X11 window manager functionality**: server-side Breeze/Silver decorations, placement/tiling, focus policy, virtual desktops, Alt+Tab, `KGlobalAccel` shortcuts, and full EWMH/ICCCM compliance.
- `X11Compositor` stays inactive without claiming `_NET_WM_CM_S0`, calling `CompositeRedirectSubwindows`, or starting retry timers.
- D-Bus (`org.kde.KWin /Compositor`) reports `active = false`, `compositingPossible = false`, and an informative `compositingNotPossibleReason` string for System Settings / KCM.

---

## 2. Wire Protocol Probe (Zero External Headers)

`X11Compositor::detectServerOwnedNativeCompositor()` performs a read-only runtime probe over `kwinApp()->x11Connection()`:

1. **Developer override (`KWIN_XSTANS_POLICY_ONLY`):**
   - `KWIN_XSTANS_POLICY_ONLY=1` forces policy-only mode without probing.
   - `KWIN_XSTANS_POLICY_ONLY=0` disables probing (forces standard external compositor behavior).
2. **`QueryExtension("XSTANS-SURFACE")`:**
   - On Xorg, XLibre, or Xwayland, `reply->present == 0`; the probe immediately returns `false` with zero further wire traffic.
3. **`X_XstansSurfaceQueryCompositorMode` (minor opcode `1`):**
   - 4-byte X11 request sent via `xcb_send_request(..., XCB_REQUEST_CHECKED | XCB_REQUEST_RAW, ...)`:
     - Byte `0`: `major_opcode` (from `QueryExtension`)
     - Byte `1`: `1` (`X_XstansSurfaceQueryCompositorMode`)
     - Bytes `2..3`: `1` (request length in 32-bit words = 4 bytes)
   - 32-byte X11 reply read via `xcb_wait_for_reply()`:
     - Byte `0`: `1` (`X_Reply`)
     - Byte `1`: `compositor_mode` (`0` = `EXTERNAL`, `1` = `NATIVE`)
     - Bytes `8..11`: `capabilities` bitmask (`XSTANS_CM_CAP_*`)
     - Bytes `12..15`: `active_cm_pid` (`0` in native mode)
   - Returns `true` iff `reply[0] == 1 && reply[1] == 1`.

### Behavior Matrix

| Display Server / Mode | `XSTANS-SURFACE` | `compositor_mode` | `sonic-win` Behavior |
|---|---|---|---|
| XLibre / Xorg | Not present | — | Standard `X11Compositor` OpenGL compositing (unchanged) |
| `xstans -compositor external` | Present | `0` (`EXTERNAL`) | Standard `X11Compositor` OpenGL compositing (unchanged) |
| `xstans -compositor native` | Present | `1` (`NATIVE`) | WM policy-only mode (`X11Compositor` inactive, zero retries) |

---

## 3. Standalone Patch (`git apply` / `git am` Ready)

Apply directly against `Sonic-DE/sonic-win` (`6.8.2`+):

```diff
From: TulsiOS / xstans <dev@tulsios.org>
Subject: [PATCH] X11Compositor: detect server-owned native compositor (XSTANS-SURFACE) and run in WM policy-only mode

When running on a display server that owns scene composition natively
(advertised via XSTANS-SURFACE QueryCompositorMode == NATIVE), sonic-win
should keep full window-management policy (decorations, tiling, focus,
virtual desktops, KGlobalAccel) while cleanly skipping _NET_WM_CM_S0
ownership and CompositeRedirectSubwindows(Manual) redirection.

The probe uses only standard libxcb (<xcb/xcbext.h>) with zero build-time
dependency on xstans headers, is a single QueryExtension no-op on
XLibre/Xorg, and can be overridden via KWIN_XSTANS_POLICY_ONLY=0|1.
---
diff --git a/src/compositor_x11.h b/src/compositor_x11.h
--- a/src/compositor_x11.h
+++ b/src/compositor_x11.h
@@ -113,6 +113,7 @@
 private:
     explicit X11Compositor(QObject *parent);
 
+    static bool detectServerOwnedNativeCompositor();
     bool attemptOpenGLCompositing();
 
     void releaseCompositorSelection();
@@ -130,6 +131,7 @@
     QSet<Window *> m_inhibitors;
     int m_framesToTestForSafety = 3;
     int m_redirectRetries = 0;
+    const bool m_serverOwnedCompositor;
 };
 
 } // namespace KWin
diff --git a/src/compositor_x11.cpp b/src/compositor_x11.cpp
--- a/src/compositor_x11.cpp
+++ b/src/compositor_x11.cpp
@@ -38,6 +38,9 @@
 #include <QQuickWindow>
 #include <QThread>
 
+#include <sys/uio.h>
+#include <xcb/xcbext.h>
+
 Q_DECLARE_METATYPE(KWin::X11Compositor::SuspendReason)
 
 namespace KWin
@@ -80,15 +83,84 @@
     return compositor;
 }
 
+
+bool X11Compositor::detectServerOwnedNativeCompositor()
+{
+    const QByteArray overrideEnv = qgetenv("KWIN_XSTANS_POLICY_ONLY");
+    if (overrideEnv == "1") {
+        return true;
+    }
+    if (overrideEnv == "0") {
+        return false;
+    }
+
+    xcb_connection_t *conn = kwinApp()->x11Connection();
+    if (!conn) {
+        return false;
+    }
+
+    static constexpr const char extName[] = "XSTANS-SURFACE";
+    UniqueCPtr<xcb_query_extension_reply_t> extReply(
+        xcb_query_extension_reply(conn,
+                                  xcb_query_extension(conn, sizeof(extName) - 1, extName),
+                                  nullptr));
+    if (!extReply || !extReply->present) {
+        return false;
+    }
+
+    // XSTANS-SURFACE v2.0 QueryCompositorMode (minor opcode 1, length 1 word = 4 bytes).
+    // Standard wire framing with zero build-time dependency on xstans headers.
+    struct XstansSurfaceQueryCompositorModeReq {
+        uint8_t reqType;
+        uint8_t surfaceReqType;
+        uint16_t length;
+    };
+    static_assert(sizeof(XstansSurfaceQueryCompositorModeReq) == 4);
+
+    XstansSurfaceQueryCompositorModeReq wireReq{extReply->major_opcode, 1, 1};
+    struct iovec parts[3];
+    parts[0] = {nullptr, 0};
+    parts[1] = {nullptr, 0};
+    parts[2] = {&wireReq, sizeof(wireReq)};
+
+    xcb_protocol_request_t xcbReq{};
+    xcbReq.count = 1;
+    xcbReq.ext = nullptr;
+    xcbReq.opcode = extReply->major_opcode;
+    xcbReq.isvoid = 0;
+
+    const unsigned int seq = xcb_send_request(conn,
+                                              XCB_REQUEST_CHECKED | XCB_REQUEST_RAW,
+                                              &parts[2],
+                                              &xcbReq);
+    if (seq == 0) {
+        return false;
+    }
+
+    xcb_generic_error_t *rawErr = nullptr;
+    UniqueCPtr<uint8_t> reply(static_cast<uint8_t *>(xcb_wait_for_reply(conn, seq, &rawErr)));
+    UniqueCPtr<xcb_generic_error_t> err(rawErr);
+    if (err || !reply) {
+        return false;
+    }
+
+    // Byte 0 == X_Reply (1), Byte 1 == compositor_mode (1 == XSTANS_COMPOSITOR_MODE_NATIVE).
+    return reply.get()[0] == 1 && reply.get()[1] == 1;
+}
+
 X11Compositor::X11Compositor(QObject *parent)
     : Compositor(parent)
     , m_suspended(options->isUseCompositing() ? NoReasonSuspend : UserSuspend)
+    , m_serverOwnedCompositor(detectServerOwnedNativeCompositor())
 {
     if (qEnvironmentVariableIsSet("KWIN_MAX_FRAMES_TESTED")) {
         m_framesToTestForSafety = qEnvironmentVariableIntValue("KWIN_MAX_FRAMES_TESTED");
     }
 
     connect(options, &Options::configChanged, this, [this]() {
+        if (m_serverOwnedCompositor) {
+            return;
+        }
         if (m_suspended) {
             stop();
         } else {
@@ -112,6 +184,11 @@
     // The ctor of this class is invoked from the Workspace ctor, that means before
     // Workspace is completely constructed, so calling Workspace::self() would result
     // in undefined behavior. This is fixed by using a delayed invocation.
+    if (m_serverOwnedCompositor) {
+        qCInfo(KWIN_CORE) << "Detected server-owned native compositor (XSTANS-SURFACE native mode); "
+                             "running sonic-win in WM policy-only mode.";
+        return;
+    }
     QTimer::singleShot(0, this, &Compositor::start);
 }
 
@@ -133,6 +210,9 @@
 
 void X11Compositor::toggle()
 {
+    if (m_serverOwnedCompositor) {
+        return;
+    }
     if (m_suspended) {
         // Direct user call; clear all bits.
         resume(AllReasonSuspend);
@@ -144,6 +224,9 @@
 
 void X11Compositor::reinitialize()
 {
+    if (m_serverOwnedCompositor) {
+        return;
+    }
     // Resume compositing if suspended.
     m_suspended = NoReasonSuspend;
     m_inhibitors.clear();
@@ -159,6 +242,9 @@
 
 void X11Compositor::resume(X11Compositor::SuspendReason reason)
 {
+    if (m_serverOwnedCompositor) {
+        return;
+    }
     Q_ASSERT(reason != NoReasonSuspend);
     m_suspended &= ~reason;
     if (reason & BlockRuleSuspend) {
@@ -253,6 +339,9 @@
 
 void X11Compositor::start()
 {
+    if (m_serverOwnedCompositor) {
+        return;
+    }
     if (m_suspended) {
         QStringList reasons;
         if (m_suspended & UserSuspend) {
@@ -583,6 +672,10 @@
 
 QString X11Compositor::compositingNotPossibleReason() const
 {
+    if (m_serverOwnedCompositor) {
+        return i18n("Compositing is managed natively by the display server (XSTANS-SURFACE native mode); "
+                    "sonic-win is running in window-management policy-only mode.");
+    }
     // first off, check whether we figured that we'll crash on detection because of a buggy driver
     KConfigGroup gl_workaround_group(kwinApp()->config(), QStringLiteral("Compositing"));
     if (gl_workaround_group.readEntry("Backend", "OpenGL") == QLatin1String("OpenGL") && openGLCompositingIsBroken()) {
@@ -603,6 +696,9 @@
 
 bool X11Compositor::compositingPossible() const
 {
+    if (m_serverOwnedCompositor) {
+        return false;
+    }
     // first off, check whether we figured that we'll crash on detection because of a buggy driver
     KConfigGroup gl_workaround_group(kwinApp()->config(), QStringLiteral("Compositing"));
     if (gl_workaround_group.readEntry("Backend", "OpenGL") == QLatin1String("OpenGL") && openGLCompositingIsBroken()) {
```

---

## 4. Verification Checklist

1. **Build check (no `xstans` installed):**
   - Confirm `sonic-win` builds cleanly with zero `xstans` headers or pkg-config files in the environment.
2. **XLibre / Xorg regression:**
   - Start `sonic-win` on XLibre/Xorg and confirm `qdbus org.kde.KWin /Compositor active` returns `true`.
3. **`xstans -compositor native` verification:**
   - Start SonicDE under `xstans -compositor native`.
   - Confirm `xstans-ctl compositor-mode` prints `mode=native active_cm_pid=0`.
   - Confirm `qdbus org.kde.KWin /Compositor active` returns `false` and `compositingPossible` returns `false`.
   - Confirm `journalctl` / `.xsession-errors` logs `"running sonic-win in WM policy-only mode"` and contains **zero** `"Another client is redirecting the windows"` warnings.
   - Confirm window decorations, focus, `KGlobalAccel` shortcuts, and `Shift+Alt+F12` (`toggle()`) leave compositing cleanly delegated to `xstans`.
