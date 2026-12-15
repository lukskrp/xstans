/* SPDX-License-Identifier: MIT
 *
 * xstans physical DRM/KMS hardware topology objects (ADR-006, Phase 6 Wave 6B).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Explicitly separates GPU devices, DRM connectors, CRTCs, and hardware planes
 * so multi-monitor single-X-screen layouts, cloned connectors sharing one CRTC,
 * and DRM-device-level global atomic plane allocation operate on real hardware
 * objects rather than legacy ScreenRec wrappers.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xstans/edid.h"
#include "xstans/pageflip.h"

#define XSTANS_MAX_GPUS          8u
#define XSTANS_MAX_CRTCS         16u
#define XSTANS_MAX_CONNECTORS    32u
#define XSTANS_MAX_PLANES        64u
#define XSTANS_MAX_PLANE_FORMATS 256u
#define XSTANS_MAX_OUTPUTS       32u

/* Matches DRM_FORMAT_MOD_INVALID without pulling <drm_fourcc.h> into pure-C17 headers */
#define XSTANS_FORMAT_MOD_LINEAR             0ULL
#define XSTANS_FORMAT_MOD_INVALID            0x00ffffffffffffffULL
#define XSTANS_FORMAT_MOD_VENDOR_NVIDIA      0x03ULL
#define XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK 0x0300000000000010ULL

static inline bool
xstans_modifier_is_vendor_tiled(uint64_t modifier)
{
    return modifier != XSTANS_FORMAT_MOD_LINEAR &&
           modifier != XSTANS_FORMAT_MOD_INVALID &&
           (modifier >> 56) != 0ULL;
}

typedef enum {
    XSTANS_PLANE_PRIMARY = 0,
    XSTANS_PLANE_OVERLAY = 1,
    XSTANS_PLANE_CURSOR  = 2,
} xstans_plane_type_t;

typedef struct {
    uint32_t fourcc;
    uint64_t modifier;
} xstans_plane_format_t;

typedef struct xstans_plane {
    uint32_t              plane_id;
    xstans_plane_type_t   type;
    uint32_t              possible_crtcs;      /* bitmask of CRTC pipe indices */
    uint32_t              active_crtc_id;      /* 0 if currently unassigned */
    xstans_plane_format_t formats[XSTANS_MAX_PLANE_FORMATS];
    size_t                num_formats;
    bool                  can_scale;
    bool                  can_alpha;
    uint32_t              supported_rotations; /* DRM_MODE_ROTATE_* bitmask */
} xstans_plane_t;

typedef struct xstans_crtc {
    uint32_t               crtc_id;
    uint32_t               pipe_index;
    bool                   active;
    int32_t                x;
    int32_t                y;
    uint32_t               mode_width;
    uint32_t               mode_height;
    uint32_t               refresh_mhz;
    bool                   vrr_capable;
    bool                   vrr_enabled;
    bool                   has_gamma_lut;
    bool                   has_ctm;
    xstans_flip_slot_t     pageflip;
} xstans_crtc_t;

typedef struct xstans_connector {
    uint32_t           connector_id;
    char               name[64];
    bool               connected;
    uint32_t           bound_crtc_id;        /* 0 if unbound; multiple connectors may share one CRTC */
    uint32_t           possible_crtcs;       /* bitmask of CRTC pipe indices */
    uint32_t           physical_mm_width;
    uint32_t           physical_mm_height;
    bool               hdr_capable;
    bool               vrr_capable;
    bool               has_edid;
    xstans_display_info_t edid;
    uint32_t           hdr_metadata_prop_id;
    uint32_t           colorspace_prop_id;
    uint32_t           max_bpc_prop_id;
} xstans_connector_t;

typedef struct xstans_gpu {
    uint32_t           gpu_id;
    int                drm_fd;               /* -1 for headless/virtual GPU */
    char               name[64];
    bool               atomic_capable;
    bool               async_flip_capable;
    bool               addfb2_modifiers;
    bool               is_secondary_prime;
    bool               is_nvidia_drm;
    bool               syncobj_timeline_capable;
    xstans_crtc_t      crtcs[XSTANS_MAX_CRTCS];
    size_t             num_crtcs;
    xstans_connector_t connectors[XSTANS_MAX_CONNECTORS];
    size_t             num_connectors;
    xstans_plane_t     planes[XSTANS_MAX_PLANES];
    size_t             num_planes;
} xstans_gpu_t;

void                xstans_gpu_init(xstans_gpu_t *gpu, uint32_t gpu_id,
                                    const char *name, int drm_fd);
xstans_crtc_t      *xstans_gpu_add_crtc(xstans_gpu_t *gpu, uint32_t crtc_id,
                                        uint32_t pipe_index);
xstans_connector_t *xstans_gpu_add_connector(xstans_gpu_t *gpu, uint32_t connector_id,
                                             const char *name);
xstans_plane_t     *xstans_gpu_add_plane(xstans_gpu_t *gpu, uint32_t plane_id,
                                         xstans_plane_type_t type,
                                         uint32_t possible_crtcs);

bool                xstans_plane_add_format(xstans_plane_t *plane,
                                            uint32_t fourcc, uint64_t modifier);
bool                xstans_plane_supports_format(const xstans_plane_t *plane,
                                                 uint32_t fourcc, uint64_t modifier);

xstans_crtc_t      *xstans_gpu_find_crtc(xstans_gpu_t *gpu, uint32_t crtc_id);
xstans_connector_t *xstans_gpu_find_connector(xstans_gpu_t *gpu, uint32_t connector_id);
xstans_plane_t     *xstans_gpu_find_plane(xstans_gpu_t *gpu, uint32_t plane_id);
size_t              xstans_gpu_count_cloned_connectors(const xstans_gpu_t *gpu,
                                                       uint32_t crtc_id);
