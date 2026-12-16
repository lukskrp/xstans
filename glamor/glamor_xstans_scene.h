/* SPDX-License-Identifier: MIT
 *
 * Glamor RGBA16F Linear HDR/SDR Scene Renderer for xstans native compositor
 * (ADR-005 / ADR-006, Phase 7 Wave 7C).
 */
#ifndef GLAMOR_XSTANS_SCENE_H
#define GLAMOR_XSTANS_SCENE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <gbm.h>

#include "scrnintstr.h"
#include "xstans/compositor.h"

typedef struct glamor_xstans_scene_ctx glamor_xstans_scene_ctx_t;

glamor_xstans_scene_ctx_t *glamor_xstans_scene_create(ScreenPtr screen,
                                                      struct gbm_device *gbm,
                                                      int drm_fd);
void glamor_xstans_scene_destroy(glamor_xstans_scene_ctx_t *ctx);

/* Render an xstans_compositor_pass_t for crtc_idx into a per-CRTC GBM scanout
 * BO matching pass->scanout_fourcc (XRGB8888, XRGB2101010, or ABGR16161616F),
 * automatically using an RGBA16F linear working FBO when mixed SDR+HDR or WCG
 * transforms are active. Returns false on GPU reset or FBO failure so KMS can
 * quarantine cleanly. */
bool glamor_xstans_scene_render_pass(glamor_xstans_scene_ctx_t *ctx,
                                     size_t crtc_idx,
                                     const xstans_compositor_pass_t *pass,
                                     uint32_t *out_fb_id,
                                     struct gbm_bo **out_bo);

/* Track scanout BO ownership across async KMS pageflips so the renderer never
 * draws into a GBM scanout buffer currently being scanned out or queued. */
void glamor_xstans_scene_note_flip_submitted(glamor_xstans_scene_ctx_t *ctx,
                                             size_t crtc_idx,
                                             uint32_t fb_id);
void glamor_xstans_scene_note_flip_completed(glamor_xstans_scene_ctx_t *ctx,
                                             size_t crtc_idx,
                                             uint32_t fb_id);
void glamor_xstans_scene_note_flip_aborted(glamor_xstans_scene_ctx_t *ctx,
                                           size_t crtc_idx,
                                           uint32_t fb_id);

#endif /* GLAMOR_XSTANS_SCENE_H */
