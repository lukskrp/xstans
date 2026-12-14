/* SPDX-License-Identifier: MIT
 *
 * Internal server interface for the XSTANS-SURFACE v2.0 extension
 * (Phase 7 Wave 7A / Phase 9 Wave 9A).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct _Client;
struct _Pixmap;
struct _Window;
struct dri3_syncobj;
struct present_fence;
struct xstans_buffer;
struct xstans_surface;

/* Deliver a 32-byte XstansSurfacePresentationFeedbackEvent to any subscribed
 * client that committed window `win_id` with feedback requested. */
void xstans_surface_emit_feedback(uint32_t win_id,
                                  uint32_t output_id,
                                  uint64_t presented_ns,
                                  uint32_t refresh_ns,
                                  uint32_t seq_lo,
                                  uint32_t flags);

/* Returns true if a client has committed `win_id` requesting presentation feedback. */
bool xstans_surface_has_pending_feedback(uint32_t win_id);

/* Ensure an authoritative xstans_surface_t is bound to `pWin` (reusing any
 * existing scene-node surface) and return it. */
struct xstans_surface *xstans_surface_ensure_for_window(struct _Window *pWin,
                                                        struct _Client *client);

/* Release any xstans_surface_t / committed buffers owned by `pWin` on destroy. */
void xstans_surface_on_window_destroy(struct _Window *pWin);

/* Returns true when `pWin`/`pixmap` can be zero-copy sampled by the native
 * Glamor compositor (full-window DRI3/Glamor present). */
bool xstans_surface_can_zero_copy_present(struct _Window *pWin,
                                          struct _Pixmap *pixmap,
                                          bool is_full_update,
                                          int16_t x_off,
                                          int16_t y_off);

/* Bridge a PresentPixmap frame into a refcounted xstans_buffer_t (with DMA-BUF
 * metadata, KMS FB import when GBM is active, and explicit syncobj fencing),
 * attach & commit it to `pWin`'s xstans_surface_t, and mark scene damage.
 * On success, returns true and sets `*out_zero_copy` and `*out_buf` (caller
 * owns one ref to `*out_buf` and must call xstans_buffer_unref()). */
bool xstans_surface_attach_present_pixmap(struct _Window *pWin,
                                          struct _Pixmap *pixmap,
                                          bool is_full_update,
                                          int16_t x_off,
                                          int16_t y_off,
                                          uint32_t serial,
                                          struct present_fence **idle_fence_inout,
                                          struct dri3_syncobj *acquire_syncobj,
                                          uint64_t acquire_point,
                                          struct dri3_syncobj *release_syncobj,
                                          uint64_t release_point,
                                          bool *out_zero_copy,
                                          struct xstans_buffer **out_buf);
