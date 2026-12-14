/* SPDX-License-Identifier: MIT
 *
 * xstans explicit surface handle (logical/buffer geometry, scale, HDR slot).
 */
#pragma once

#include <stdint.h>

typedef struct xstans_color_state xstans_color_state_t;

typedef struct xstans_surface {
    uint64_t              id;
    uint32_t              owner_client_id;
    int32_t               x;
    int32_t               y;
    uint32_t              logical_width;
    uint32_t              logical_height;
    uint32_t              buffer_width;
    uint32_t              buffer_height;
    double                scale;       /* fixed 1.0 until Phase 3 fractional scaling */
    xstans_color_state_t *color_state; /* placeholder for Phase 3 HDR / color mgmt */
} xstans_surface_t;

void   xstans_surface_init(xstans_surface_t *surf, uint64_t id, uint32_t owner_client_id);
void   xstans_surface_set_geometry(xstans_surface_t *surf,
                                   int32_t x, int32_t y,
                                   uint32_t logical_w, uint32_t logical_h,
                                   uint32_t buffer_w, uint32_t buffer_h);
void   xstans_surface_set_scale(xstans_surface_t *surf, double scale);
double xstans_surface_scale(const xstans_surface_t *surf);
