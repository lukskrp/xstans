# Qt 6 `XSTANS-DISPLAY` Per-Monitor Fractional Scaling Integration

## Overview

`xstans` exposes per-monitor `1/120` fixed-point fractional scaling and live hotplug/scale-change notifications over the `XSTANS-DISPLAY` v1.0 X11 extension (`ListOutputs`, `SelectInput`, `XstansDisplayOutputChanged`).

This document describes two complementary, **zero-`xstans`-build-dependency** ways to integrate Qt 6 applications with `XSTANS-DISPLAY` (preserving 100% transparent fallback on XLibre / Xorg):

1. **Zero-Rebuild Qt 6 `QGenericPlugin` (`xstans-qt6-scale`, shipped in `tulsipkgs`):**
   - Installed as `$out/lib/qt-6/plugins/generic/libxstansscale.so` and loaded via `QT_QPA_GENERIC_PLUGINS=xstansscale` (without altering `QT_QPA_PLATFORMTHEME`).
   - Uses `QNativeInterface::QX11Application::connection()` + raw `<xcb/xcbext.h>` to query `XSTANS-DISPLAY` `ListOutputs` and subscribe to `XstansDisplayOutputChanged` via a `QAbstractNativeEventFilter`.
   - Matches each `QScreen::name()` against `xstans` output names and applies exact fractional scaling via `QHighDpiScaling::setScreenFactor(screen, scale_120 / 120.0)` + `QHighDpiScaling::updateHighDpiScaling()`.
   - Requires **zero rebuild** of `qtbase` or downstream KDE/SonicDE libraries.

2. **Direct Upstream `qtbase` `QXcbScreen` Patch Pattern:**
   - Inside `src/plugins/platforms/xcb/qxcbscreen.cpp`:
     1. In `QXcbConnection::initializeAllAtoms()` / `QXcbScreen::updateGeometry()`, probe `xcb_query_extension(conn, 14, "XSTANS-DISPLAY")`.
     2. Issue `X_XstansDisplayListOutputs` (minor opcode `1`, 4-byte request) over `xcb_send_request` / `xcb_wait_for_reply`.
     3. Match the `xXstansDisplayOutputWire::connector_name` (20-byte NUL-terminated string, offset 44) against `QXcbScreen::name()` and read `scale_120` (uint32 at offset 28).
     4. Return `QDpi(96.0 * (scale_120 / 120.0), 96.0 * (scale_120 / 120.0))` from `QXcbScreen::logicalDpi()` (or apply `QHighDpiScaling::setScreenFactor` when `XstansDisplayOutputChanged` fires).

## Wire Constants (`XSTANS-DISPLAY` v1.0, Frozen)

| Item | Value |
|---|---|
| Extension Name | `"XSTANS-DISPLAY"` |
| `X_XstansDisplayListOutputs` | minor opcode `1` (4-byte request) |
| `X_XstansDisplaySelectInput` | minor opcode `6` (8-byte request, `enable = 1`) |
| `XstansDisplayOutputChanged` event | `event_base + 0` (32-byte event) |
| `xXstansDisplayOutputWire` size | `64` bytes per output (`scale_120` at byte offset `28`, `connector_name[20]` at byte offset `44`) |
| Fractional formula | `scale = (double) scale_120 / 120.0` (`120` = 1.00x, `150` = 1.25x, `180` = 1.50x, `240` = 2.00x) |
