/* SPDX-License-Identifier: MIT
 *
 * xstans Native Scene Compositor core (ADR-005 / ADR-006, Phase 7 Wave 7B).
 *
 * Distinct internal boundary inside xstans-render (pure C17, zero Xorg/DIX
 * private includes). Provides:
 *   - Independent per-CRTC frame scheduling & VRR pacing (e.g. 165 Hz + 60 Hz)
 *   - Logical-to-physical fractional viewport quad computation (1/120 units)
 *   - Overlay/cursor-excluded GPU render pass construction & HDR scanout FourCC
 *     selection (XRGB8888 vs. XRGB2101010 / ABGR16161616F)
 *   - Presentation feedback flag synthesis & dispatch on CRTC flip completion
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xstans/color.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/plane_alloc.h"
#include "xstans/scene.h"
#include "xstans/surface.h"
#include "xstans/surface_proto.h"

#define XSTANS_COMPOSITOR_MAX_QUADS 128u

typedef struct {
    uint32_t crtc_id;
    uint32_t output_id;
    uint32_t refresh_mhz;
    uint64_t refresh_ns;
    uint64_t last_present_ns;
    uint64_t next_deadline_ns;
    uint64_t frame_seq;
    bool     configured;
    bool     vrr_active;
    bool     flip_in_flight;
    bool     damage_dirty;
} xstans_crtc_clock_t;

typedef struct {
    xstans_scene_node_t  *node;
    xstans_surface_t     *surface;
    xstans_buffer_t      *buffer;
    int32_t               dst_x;          /* physical pixels relative to CRTC origin */
    int32_t               dst_y;
    uint32_t              dst_width;
    uint32_t              dst_height;
    float                 u0;             /* normalized texture coordinates [0,1] */
    float                 v0;
    float                 u1;
    float                 v1;
    xstans_transform_t    transform;
    uint16_t              alpha_u16;
    xstans_color_state_t  src_color;
    xstans_color_state_t  dst_color;
    bool                  needs_linear_filter;
    bool                  needs_color_transform;
    bool                  has_alpha_blend;
} xstans_compositor_quad_t;

typedef struct {
    uint32_t                 crtc_id;
    uint32_t                 output_id;
    uint32_t                 physical_width;
    uint32_t                 physical_height;
    uint32_t                 scanout_fourcc;         /* XRGB8888, XRGB2101010, or ABGR16161616F */
    bool                     skip_gpu_composite;     /* true when pure direct scanout */
    bool                     output_hdr;
    bool                     needs_linear_working_fbo;
    xstans_color_state_t     output_color;
    xstans_compositor_quad_t quads[XSTANS_COMPOSITOR_MAX_QUADS];
    size_t                   num_quads;
} xstans_compositor_pass_t;

typedef void (*xstans_compositor_feedback_fn)(uint32_t win_id,
                                              uint32_t output_id,
                                              uint64_t presented_ns,
                                              uint32_t refresh_ns,
                                              uint32_t seq_lo,
                                              uint32_t present_flags,
                                              void *user_data);

typedef struct xstans_compositor {
    xstans_crtc_clock_t           clocks[XSTANS_MAX_CRTCS];
    size_t                        num_clocks;
    xstans_compositor_feedback_fn on_feedback;
    void                         *feedback_user_data;
} xstans_compositor_t;

void     xstans_compositor_init(xstans_compositor_t *comp);
void     xstans_compositor_set_feedback_cb(xstans_compositor_t *comp,
                                           xstans_compositor_feedback_fn fn,
                                           void *user_data);

/* Independent per-CRTC refresh clock & VRR scheduling */
bool     xstans_compositor_configure_crtc(xstans_compositor_t *comp,
                                          size_t crtc_idx,
                                          uint32_t crtc_id,
                                          uint32_t output_id,
                                          uint32_t refresh_mhz,
                                          bool vrr_active);
void     xstans_compositor_mark_crtc_dirty(xstans_compositor_t *comp, size_t crtc_idx);
bool     xstans_compositor_crtc_due(const xstans_compositor_t *comp,
                                    size_t crtc_idx,
                                    uint64_t now_ns);
void     xstans_compositor_mark_flip_submitted(xstans_compositor_t *comp, size_t crtc_idx);
void     xstans_compositor_abort_flip(xstans_compositor_t *comp, size_t crtc_idx);

/* Compute physical destination rect, texture UVs, filter mode & color tag */
bool     xstans_compositor_compute_quad(const xstans_scene_node_t *node,
                                        const xstans_output_t *output,
                                        xstans_compositor_quad_t *out_quad);

/* Compute the screen-space visual rectangle of `node` after applying its
 * containing output's 1/120 scale factor (Phase 9 Wave 9C). */
bool     xstans_compositor_node_visual_rect(const xstans_scene_node_t *node,
                                            const xstans_output_t *outputs,
                                            size_t num_outputs,
                                            int32_t *out_vis_x,
                                            int32_t *out_vis_y,
                                            uint32_t *out_vis_w,
                                            uint32_t *out_vis_h);

/* Map screen-space pointer/touch coordinates (root_x, root_y) into client
 * window coordinates (out_event_x, out_event_y) when `node`'s visual rect
 * differs from its X11 drawable size (mixed-DPI / fractional viewport scaling).
 * Returns false on 1:1 identity mapping so callers can take the fast path. */
bool     xstans_compositor_map_input_to_window(const xstans_scene_node_t *node,
                                               const xstans_output_t *outputs,
                                               size_t num_outputs,
                                               uint32_t client_w,
                                               uint32_t client_h,
                                               double root_x,
                                               double root_y,
                                               double *out_event_x,
                                               double *out_event_y);

/* Select optimal scanout DRM FourCC for a CRTC's primary plane (keeping X11
 * root visuals at depth 24 while using 10-bit/FP16 scanout BOs for HDR). */
uint32_t xstans_compositor_select_scanout_fourcc(const xstans_gpu_t *gpu,
                                                 uint32_t pipe_index,
                                                 const xstans_output_t *output);

/* Build ordered bottom-to-top GPU pass for one CRTC, excluding nodes already
 * offloaded to active hardware OVERLAY or CURSOR planes in `plan`. */
bool     xstans_compositor_build_gpu_pass(const xstans_gpu_t *gpu,
                                          const xstans_gpu_plan_t *plan,
                                          const xstans_scene_t *scene,
                                          const xstans_output_t *output,
                                          size_t output_idx,
                                          size_t crtc_plan_idx,
                                          xstans_compositor_pass_t *out_pass);

/* Advance CRTC clock and emit PresentationFeedback for every presented node */
void     xstans_compositor_on_crtc_presented(xstans_compositor_t *comp,
                                             size_t crtc_idx,
                                             uint64_t presented_ns,
                                             const xstans_gpu_plan_t *plan,
                                             const xstans_compositor_pass_t *pass);
