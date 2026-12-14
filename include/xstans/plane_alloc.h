/* SPDX-License-Identifier: MIT
 *
 * DRM-device-level Global Atomic Plane Allocator (ADR-005 / ADR-006, Phase 6 Wave 6D).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Coordinates primary, overlay, and cursor DRM hardware planes across ALL active
 * CRTCs on a single xstans_gpu_t, evaluates format/modifier/scaling/alpha/color
 * compatibility, validates combined multi-CRTC assignments via a pluggable
 * DRM_MODE_ATOMIC_TEST_ONLY callback, deterministically demotes contending
 * overlays to GPU composition on hardware-limit rejection, and binds scanout
 * buffer lifetimes to xstans_flip_slot_t.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xstans/buffer.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/pageflip.h"
#include "xstans/scene.h"
#include "xstans/surface.h"

/* Canonical DRM FourCC helpers (avoids pulling <drm_fourcc.h> into public headers) */
#define XSTANS_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define XSTANS_FORMAT_XRGB8888      XSTANS_FOURCC('X', 'R', '2', '4')
#define XSTANS_FORMAT_ARGB8888      XSTANS_FOURCC('A', 'R', '2', '4')
#define XSTANS_FORMAT_XRGB2101010   XSTANS_FOURCC('X', 'R', '3', '0')
#define XSTANS_FORMAT_ABGR16161616F XSTANS_FOURCC('A', 'B', '4', 'H')
#define XSTANS_FORMAT_NV12          XSTANS_FOURCC('N', 'V', '1', '2')
#define XSTANS_FORMAT_P010          XSTANS_FOURCC('P', '0', '1', '0')

typedef struct {
    uint32_t              crtc_id;
    uint32_t              pipe_index;
    const xstans_output_t *output;
    xstans_scene_node_t  *const *visible_nodes;
    size_t                num_visible_nodes;
    xstans_scene_node_t  *direct_scanout_node;
    xstans_buffer_t      *gpu_composite_buffer; /* fallback framebuffer for this CRTC */
} xstans_crtc_scene_input_t;

typedef struct {
    uint32_t            plane_id;
    xstans_plane_type_t plane_type;
    uint32_t            crtc_id;
    uint32_t            pipe_index;
    xstans_scene_node_t *node;                 /* NULL if gpu_composite_buffer fallback */
    xstans_buffer_t    *buffer;                /* non-owning during planning */
    xstans_rect_fp16_t  src_rect;
    xstans_rect_t       dst_rect;
    uint16_t            alpha_u16;
    xstans_transform_t  transform;
    uint32_t            priority;              /* higher = kept longer during demotion */
    bool                is_direct_scanout;
    bool                is_overlay;
    bool                is_cursor;
    bool                is_gpu_fallback;
    bool                active;
} xstans_plane_assignment_t;

typedef struct {
    uint32_t crtc_id;
    uint32_t pipe_index;
    bool     needs_gpu_composite;
    bool     direct_scanout_active;
    bool     vrr_requested;
    bool     async_flip_requested;
    size_t   num_assigned_planes;
} xstans_crtc_plan_t;

typedef struct xstans_gpu_plan {
    uint32_t                  gpu_id;
    xstans_crtc_plan_t        crtcs[XSTANS_MAX_CRTCS];
    size_t                    num_crtcs;
    xstans_plane_assignment_t assignments[XSTANS_MAX_PLANES];
    size_t                    num_assignments;
    uint32_t                  atomic_test_calls;
    uint32_t                  demoted_overlays;
    uint32_t                  demoted_direct_scanouts;
    uint32_t                  demoted_cursors;
    bool                      valid;
} xstans_gpu_plan_t;

typedef bool (*xstans_atomic_test_fn)(const xstans_gpu_t *gpu,
                                      const xstans_gpu_plan_t *plan,
                                      void *user_data);

/* Retirement bundle tying all buffers in a committed xstans_gpu_plan_t to an
 * xstans_flip_slot_t so every buffer stays referenced until KMS completes or
 * quarantines the flip. */
typedef struct xstans_plan_flip_bundle {
    xstans_buffer_t       *buffers[XSTANS_MAX_PLANES];
    size_t                 num_buffers;
    xstans_flip_release_fn inner_release;
    void                  *inner_user_data;
} xstans_plan_flip_bundle_t;

/* Solve global plane assignments across all active CRTCs on a single DRM GPU.
 * If atomic_test_fn is NULL, all capability-checked assignments are accepted. */
bool xstans_plane_alloc_solve(const xstans_gpu_t *gpu,
                              const xstans_crtc_scene_input_t *inputs,
                              size_t num_inputs,
                              xstans_atomic_test_fn atomic_test_fn,
                              void *test_user_data,
                              xstans_gpu_plan_t *out_plan);

/* Queue a solved plan on an xstans_flip_slot_t, acquiring xstans_buffer_ref()
 * on every active assigned buffer and releasing them automatically when the
 * flip retires (complete or quarantine). */
bool xstans_plane_alloc_bind_flip(xstans_flip_slot_t *slot,
                                  xstans_plan_flip_bundle_t *bundle,
                                  const xstans_gpu_plan_t *plan,
                                  uint64_t seq,
                                  uint32_t fb_id,
                                  uint32_t crtc_mask,
                                  uint64_t release_syncobj_point,
                                  xstans_flip_release_fn on_release,
                                  void *user_data);

/* Capture xstans_buffer_ref() for every active assignment on `crtc_id` so the
 * buffers stay alive while scanned out on screen (Phase 9 Wave 9B). */
void xstans_plan_flip_bundle_capture_crtc(xstans_plan_flip_bundle_t *bundle,
                                          const xstans_gpu_plan_t *plan,
                                          uint32_t crtc_id);

/* Attach dup(out_fence_fd) (when >= 0) and invoke xstans_buffer_signal_release()
 * on every buffer in `bundle` (e.g. previous-frame scanout buffers once frame
 * N+1's atomic commit returns OUT_FENCE_PTR). Caller retains ownership of out_fence_fd. */
void xstans_plan_flip_bundle_signal_release(xstans_plan_flip_bundle_t *bundle,
                                            int out_fence_fd);

/* Drop all xstans_buffer_ref() references held by `bundle`. */
void xstans_plan_flip_bundle_release_all(xstans_plan_flip_bundle_t *bundle);
