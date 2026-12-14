/* SPDX-License-Identifier: MIT
 *
 * xstans explicit display output handle (ADR-006, Phase 6 Wave 6B).
 *
 * Represents a real logical display output bound to a GPU connector/CRTC and
 * optional RandR output ID, with native 1/120 fractional scaling, embedded HDR
 * color state, cloned-CRTC grouping, and driver commit callbacks.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "xstans/color.h"
#include "xstans/proto.h"

typedef struct xstans_output xstans_output_t;

typedef bool (*xstans_output_commit_color_fn)(xstans_output_t *out,
                                              const xstans_color_state_t *color,
                                              void *driver_priv);
typedef bool (*xstans_output_commit_vrr_fn)(xstans_output_t *out,
                                            bool enabled,
                                            void *driver_priv);

struct xstans_output {
    uint32_t                      id;
    char                          name[64];
    int32_t                       logical_x;
    int32_t                       logical_y;
    uint32_t                      logical_width;
    uint32_t                      logical_height;
    uint32_t                      physical_width;
    uint32_t                      physical_height;
    uint32_t                      physical_mm_width;
    uint32_t                      physical_mm_height;
    uint32_t                      refresh_mhz;
    double                        scale;
    uint32_t                      scale_120;
    uint32_t                      flags;
    bool                          connected;

    /* Hardware & RandR correlation (ADR-006) */
    uint32_t                      gpu_id;
    uint32_t                      connector_id;
    uint32_t                      crtc_id;
    uint32_t                      rr_output_id;
    uint32_t                      cloned_group_id; /* shared crtc_id if cloned, else 0 */
    bool                          hdr_capable;
    bool                          vrr_capable;
    bool                          vrr_enabled;

    /* Embedded color state (color_state points to &color for ABI continuity) */
    xstans_color_state_t          color;
    xstans_color_state_t         *color_state;

    /* Optional KMS/backend commit hooks (zero upward dependency into xstans-kms) */
    xstans_output_commit_color_fn commit_color_fn;
    xstans_output_commit_vrr_fn   commit_vrr_fn;
    void                         *driver_priv;
};

void   xstans_output_init(xstans_output_t *out, uint32_t id, const char *name);
void   xstans_output_set_geometry(xstans_output_t *out,
                                  int32_t logical_x, int32_t logical_y,
                                  uint32_t logical_w, uint32_t logical_h,
                                  uint32_t physical_w, uint32_t physical_h);
void   xstans_output_set_scale(xstans_output_t *out, double scale);
bool   xstans_output_set_scale_120(xstans_output_t *out, uint32_t scale_120);
double xstans_output_scale(const xstans_output_t *out);
void   xstans_output_set_color(xstans_output_t *out, const xstans_color_state_t *color);
void   xstans_output_bind_hardware(xstans_output_t *out,
                                   uint32_t gpu_id,
                                   uint32_t connector_id,
                                   uint32_t crtc_id,
                                   uint32_t rr_output_id);
void   xstans_output_set_driver_callbacks(xstans_output_t *out,
                                          xstans_output_commit_color_fn commit_color_fn,
                                          xstans_output_commit_vrr_fn commit_vrr_fn,
                                          void *driver_priv);
bool   xstans_output_commit_color(xstans_output_t *out,
                                  const xstans_color_state_t *color);
bool   xstans_output_commit_vrr(xstans_output_t *out, bool enabled);
