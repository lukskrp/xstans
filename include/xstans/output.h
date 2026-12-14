/* SPDX-License-Identifier: MIT
 *
 * xstans explicit display output handle (geometry, fractional scale, HDR slot).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct xstans_color_state xstans_color_state_t;

typedef struct xstans_output {
    uint32_t              id;
    char                  name[64];
    int32_t               logical_x;
    int32_t               logical_y;
    uint32_t              logical_width;
    uint32_t              logical_height;
    uint32_t              physical_width;
    uint32_t              physical_height;
    uint32_t              physical_mm_width;
    uint32_t              physical_mm_height;
    uint32_t              refresh_mhz;
    double                scale;       /* fixed 1.0 until Phase 3 fractional scaling */
    bool                  connected;
    xstans_color_state_t *color_state; /* placeholder for Phase 3 HDR / color mgmt */
} xstans_output_t;

void   xstans_output_init(xstans_output_t *out, uint32_t id, const char *name);
void   xstans_output_set_geometry(xstans_output_t *out,
                                  int32_t logical_x, int32_t logical_y,
                                  uint32_t logical_w, uint32_t logical_h,
                                  uint32_t physical_w, uint32_t physical_h);
void   xstans_output_set_scale(xstans_output_t *out, double scale);
double xstans_output_scale(const xstans_output_t *out);
