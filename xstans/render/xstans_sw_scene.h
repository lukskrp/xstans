/* SPDX-License-Identifier: MIT
 *
 * Pixman CPU Native Scene Compositor fallback for non-Glamor KMS drivers
 * (bochs-drm, simpledrm, efifb, vesa) — ADR-005 / Phase 9 Wave 9C.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "scrnintstr.h"
#include "xstans/compositor.h"

typedef struct xstans_sw_scene_ctx xstans_sw_scene_ctx_t;

xstans_sw_scene_ctx_t *xstans_sw_scene_create(ScreenPtr screen);
void                   xstans_sw_scene_destroy(xstans_sw_scene_ctx_t *ctx);

/* Composite all non-offloaded visible quads in `pass` onto the screen's
 * CPU-mapped framebuffer pixmap at `(crtc_x, crtc_y)` using Pixman, supporting
 * root wallpaper, ARGB32 alpha blending, XShape clipping, fractional bilinear
 * scaling, and fail-closed session-lock blanking. */
bool                   xstans_sw_scene_render_pass(xstans_sw_scene_ctx_t *ctx,
                                                   const xstans_compositor_pass_t *pass,
                                                   int32_t crtc_x,
                                                   int32_t crtc_y);
