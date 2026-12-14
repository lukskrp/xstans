/* SPDX-License-Identifier: MIT
 *
 * XSTANS-SURFACE v2.0 narrow wire protocol specification (ADR-005 / ADR-006,
 * Phase 6 Wave 6D). Pure C17 public header (zero server/Xlib/XCB dependencies).
 *
 * Intentionally narrow: does NOT duplicate DRI3 (DMA-BUF/syncobj), Present,
 * Composite, or Damage. Expresses only:
 *   - Compositor ownership mode negotiation (external vs. native)
 *   - Logical-vs-physical viewport crop, 1/120 buffer scale, and transform
 *   - Per-surface HDR/WCG color metadata
 *   - Explicit presentation preferences (tearing, VRR, idle-inhibit) & feedback
 *   - Atomic double-buffered surface commit with optional resize-sync serial
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "xstans/color.h"
#include "xstans/proto.h"

#define XSTANS_SURFACE_EXT_NAME      "XSTANS-SURFACE"
#define XSTANS_SURFACE_MAJOR_VERSION 2u
#define XSTANS_SURFACE_MINOR_VERSION 0u

/* Minor request opcodes */
#define X_XstansSurfaceQueryVersion          0u
#define X_XstansSurfaceQueryCompositorMode   1u
#define X_XstansSurfaceSetViewport           2u
#define X_XstansSurfaceSetPresentation       3u
#define X_XstansSurfaceSetColorState         4u
#define X_XstansSurfaceCommit                5u

/* Extension events */
#define XstansSurfacePresentationFeedback    0u
#define XSTANS_SURFACE_NUM_EVENTS            1u

/* Compositor ownership modes (ADR-005: strictly mutually exclusive) */
#define XSTANS_COMPOSITOR_MODE_EXTERNAL      0u
#define XSTANS_COMPOSITOR_MODE_NATIVE        1u

/* Server compositor capability flags returned by QueryCompositorMode */
#define XSTANS_CM_CAP_PER_CRTC_REFRESH       (1u << 0)
#define XSTANS_CM_CAP_OVERLAY_PLANES         (1u << 1)
#define XSTANS_CM_CAP_HDR_SCANOUT            (1u << 2)
#define XSTANS_CM_CAP_FRACTIONAL_VIEWPORT    (1u << 3)
#define XSTANS_CM_CAP_ATOMIC_RESIZE          (1u << 4)

/* CommitSurface flags */
#define XSTANS_COMMIT_FLAG_RESIZE_ACK        (1u << 0)
#define XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK  (1u << 1)

/* PresentationFeedbackEvent flags */
#define XSTANS_PRESENT_FLAG_DIRECT_SCANOUT   (1u << 0)
#define XSTANS_PRESENT_FLAG_OVERLAY          (1u << 1)
#define XSTANS_PRESENT_FLAG_VRR              (1u << 2)
#define XSTANS_PRESENT_FLAG_TEARING          (1u << 3)
#define XSTANS_PRESENT_FLAG_GPU_COMPOSED     (1u << 4)

/* --- Wire Requests & Replies (strict 4-byte X11 framing, zero hidden padding) --- */

typedef struct {
    uint8_t  reqType;
    uint8_t  surfaceReqType; /* X_XstansSurfaceQueryVersion */
    uint16_t length;         /* 2 words = 8 bytes */
    uint16_t client_major;
    uint16_t client_minor;
} xXstansSurfaceQueryVersionReq;
_Static_assert(sizeof(xXstansSurfaceQueryVersionReq) == 8, "QueryVersionReq size");

typedef struct {
    uint8_t  type;           /* X_Reply (1) */
    uint8_t  pad0;
    uint16_t sequenceNumber;
    uint32_t length;         /* 0 */
    uint16_t major_version;
    uint16_t minor_version;
    uint32_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
    uint32_t pad5;
} xXstansSurfaceQueryVersionReply;
_Static_assert(sizeof(xXstansSurfaceQueryVersionReply) == 32, "QueryVersionReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  surfaceReqType; /* X_XstansSurfaceQueryCompositorMode */
    uint16_t length;         /* 1 word = 4 bytes */
} xXstansSurfaceQueryCompositorModeReq;
_Static_assert(sizeof(xXstansSurfaceQueryCompositorModeReq) == 4, "QueryCompositorModeReq size");

typedef struct {
    uint8_t  type;            /* X_Reply (1) */
    uint8_t  compositor_mode; /* XSTANS_COMPOSITOR_MODE_* */
    uint16_t sequenceNumber;
    uint32_t length;          /* 0 */
    uint32_t capabilities;    /* XSTANS_CM_CAP_* bitmask */
    uint32_t active_cm_pid;   /* 0 in native mode (server-owned), else external CM PID */
    uint32_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
} xXstansSurfaceQueryCompositorModeReply;
_Static_assert(sizeof(xXstansSurfaceQueryCompositorModeReply) == 32, "QueryCompositorModeReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  surfaceReqType; /* X_XstansSurfaceSetViewport */
    uint16_t length;         /* 10 words = 40 bytes */
    uint32_t window;
    uint32_t src_x_fp16;     /* 16.16 fixed-point buffer crop */
    uint32_t src_y_fp16;
    uint32_t src_w_fp16;
    uint32_t src_h_fp16;
    uint32_t dst_width;      /* logical destination width */
    uint32_t dst_height;     /* logical destination height */
    uint32_t scale_120;      /* 60..480 (1/120 units) */
    uint8_t  transform;      /* xstans_transform_t */
    uint8_t  has_src_rect;
    uint16_t pad0;
} xXstansSurfaceSetViewportReq;
_Static_assert(sizeof(xXstansSurfaceSetViewportReq) == 40, "SetViewportReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  surfaceReqType; /* X_XstansSurfaceSetPresentation */
    uint16_t length;         /* 3 words = 12 bytes */
    uint32_t window;
    uint8_t  tearing_pref;   /* xstans_tearing_pref_t */
    uint8_t  vrr_hint;
    uint8_t  idle_inhibit;
    uint8_t  feedback_enable;
} xXstansSurfaceSetPresentationReq;
_Static_assert(sizeof(xXstansSurfaceSetPresentationReq) == 12, "SetPresentationReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  surfaceReqType; /* X_XstansSurfaceSetColorState */
    uint16_t length;         /* 5 words = 20 bytes */
    uint32_t window;
    uint8_t  primaries;      /* xstans_primaries_t */
    uint8_t  transfer;       /* xstans_transfer_t */
    uint8_t  tonemap;        /* xstans_tonemap_t */
    uint8_t  hdr_enabled;
    uint32_t max_luminance_nits_x100;
    uint32_t min_luminance_nits_x10000;
} xXstansSurfaceSetColorStateReq;
_Static_assert(sizeof(xXstansSurfaceSetColorStateReq) == 20, "SetColorStateReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  surfaceReqType; /* X_XstansSurfaceCommit */
    uint16_t length;         /* 6 words = 24 bytes */
    uint32_t window;
    uint32_t commit_flags;   /* XSTANS_COMMIT_FLAG_* */
    uint32_t pad0;           /* 8-byte alignment for resize_serial */
    uint64_t resize_serial;
} xXstansSurfaceCommitReq;
_Static_assert(sizeof(xXstansSurfaceCommitReq) == 24, "CommitReq size");

/* 32-byte X11 event delivered when a committed surface frame hits scanout */
typedef struct {
    uint8_t  type;           /* eventBase + XstansSurfacePresentationFeedback */
    uint8_t  pad0;
    uint16_t sequenceNumber;
    uint32_t window;
    uint64_t presented_ns;   /* CLOCK_MONOTONIC scanout timestamp */
    uint32_t refresh_ns;     /* CRTC refresh interval in nanoseconds */
    uint32_t seq_lo;         /* presentation sequence low 32 bits */
    uint32_t flags;          /* XSTANS_PRESENT_FLAG_* */
    uint32_t output_id;      /* xstans_output_t.id that presented this frame */
} xXstansSurfacePresentationFeedbackEvent;
_Static_assert(sizeof(xXstansSurfacePresentationFeedbackEvent) == 32, "FeedbackEvent size");

/* --- Zero-dependency inline request constructors --- */

static inline xXstansSurfaceQueryVersionReq
xstans_surface_req_query_version(uint8_t major_opcode)
{
    xXstansSurfaceQueryVersionReq r = {
        .reqType = major_opcode,
        .surfaceReqType = X_XstansSurfaceQueryVersion,
        .length = (uint16_t) (sizeof(xXstansSurfaceQueryVersionReq) / 4u),
        .client_major = XSTANS_SURFACE_MAJOR_VERSION,
        .client_minor = XSTANS_SURFACE_MINOR_VERSION,
    };
    return r;
}

static inline xXstansSurfaceQueryCompositorModeReq
xstans_surface_req_query_compositor_mode(uint8_t major_opcode)
{
    xXstansSurfaceQueryCompositorModeReq r = {
        .reqType = major_opcode,
        .surfaceReqType = X_XstansSurfaceQueryCompositorMode,
        .length = (uint16_t) (sizeof(xXstansSurfaceQueryCompositorModeReq) / 4u),
    };
    return r;
}

static inline xXstansSurfaceSetViewportReq
xstans_surface_req_set_viewport(uint8_t major_opcode,
                                uint32_t window,
                                bool has_src_rect,
                                uint32_t src_x_fp16,
                                uint32_t src_y_fp16,
                                uint32_t src_w_fp16,
                                uint32_t src_h_fp16,
                                uint32_t dst_width,
                                uint32_t dst_height,
                                uint32_t scale_120,
                                uint8_t transform)
{
    xXstansSurfaceSetViewportReq r = {
        .reqType = major_opcode,
        .surfaceReqType = X_XstansSurfaceSetViewport,
        .length = (uint16_t) (sizeof(xXstansSurfaceSetViewportReq) / 4u),
        .window = window,
        .src_x_fp16 = src_x_fp16,
        .src_y_fp16 = src_y_fp16,
        .src_w_fp16 = src_w_fp16,
        .src_h_fp16 = src_h_fp16,
        .dst_width = dst_width,
        .dst_height = dst_height,
        .scale_120 = scale_120,
        .transform = transform,
        .has_src_rect = has_src_rect ? 1u : 0u,
        .pad0 = 0u,
    };
    return r;
}

static inline xXstansSurfaceSetPresentationReq
xstans_surface_req_set_presentation(uint8_t major_opcode,
                                    uint32_t window,
                                    uint8_t tearing_pref,
                                    bool vrr_hint,
                                    bool idle_inhibit,
                                    bool feedback_enable)
{
    xXstansSurfaceSetPresentationReq r = {
        .reqType = major_opcode,
        .surfaceReqType = X_XstansSurfaceSetPresentation,
        .length = (uint16_t) (sizeof(xXstansSurfaceSetPresentationReq) / 4u),
        .window = window,
        .tearing_pref = tearing_pref,
        .vrr_hint = vrr_hint ? 1u : 0u,
        .idle_inhibit = idle_inhibit ? 1u : 0u,
        .feedback_enable = feedback_enable ? 1u : 0u,
    };
    return r;
}

static inline xXstansSurfaceCommitReq
xstans_surface_req_commit(uint8_t major_opcode,
                          uint32_t window,
                          uint32_t commit_flags,
                          uint64_t resize_serial)
{
    xXstansSurfaceCommitReq r = {
        .reqType = major_opcode,
        .surfaceReqType = X_XstansSurfaceCommit,
        .length = (uint16_t) (sizeof(xXstansSurfaceCommitReq) / 4u),
        .window = window,
        .commit_flags = commit_flags,
        .pad0 = 0u,
        .resize_serial = resize_serial,
    };
    return r;
}
