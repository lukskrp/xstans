/* SPDX-License-Identifier: MIT
 *
 * xstans compositable surface handle with double-buffered pending/committed
 * state (ADR-006, Phase 6 Wave 6C).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xstans/buffer.h"
#include "xstans/color.h"
#include "xstans/proto.h"

#define XSTANS_SURFACE_MAX_DAMAGE 16u

typedef struct {
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
} xstans_rect_t;

/* 16.16 unsigned fixed-point source crop rectangle in buffer coordinates */
typedef struct {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} xstans_rect_fp16_t;

typedef enum {
    XSTANS_TRANSFORM_NORMAL      = 0,
    XSTANS_TRANSFORM_ROT_90      = 1,
    XSTANS_TRANSFORM_ROT_180     = 2,
    XSTANS_TRANSFORM_ROT_270     = 3,
    XSTANS_TRANSFORM_FLIPPED     = 4,
    XSTANS_TRANSFORM_FLIPPED_90  = 5,
    XSTANS_TRANSFORM_FLIPPED_180 = 6,
    XSTANS_TRANSFORM_FLIPPED_270 = 7,
} xstans_transform_t;

typedef enum {
    XSTANS_TEARING_AUTO         = 0,
    XSTANS_TEARING_PREFER_ASYNC = 1,
    XSTANS_TEARING_NEVER        = 2,
} xstans_tearing_pref_t;

typedef struct xstans_surface_state {
    xstans_buffer_t      *buffer;
    bool                  has_src_rect;
    xstans_rect_fp16_t    src_rect;
    uint32_t              dst_width;
    uint32_t              dst_height;
    uint32_t              scale_120;
    xstans_transform_t    transform;
    xstans_rect_t         damage[XSTANS_SURFACE_MAX_DAMAGE];
    size_t                num_damage;
    bool                  has_opaque_rect;
    xstans_rect_t         opaque_rect;
    uint16_t              alpha_u16;
    xstans_color_state_t  color;
    xstans_tearing_pref_t tearing_pref;
    bool                  vrr_hint;
    bool                  idle_inhibit;
    uint64_t              serial;
} xstans_surface_state_t;

typedef struct xstans_surface {
    uint64_t               id;
    uint32_t               owner_client_id;
    uint32_t               x11_window_id;
    int32_t                x;
    int32_t                y;
    uint32_t               logical_width;
    uint32_t               logical_height;
    uint32_t               buffer_width;
    uint32_t               buffer_height;
    double                 scale;
    xstans_color_state_t  *color_state;

    /* Double-buffered visual state (ADR-006) */
    xstans_surface_state_t pending;
    xstans_surface_state_t committed;
    uint64_t               commit_count;
} xstans_surface_t;

void   xstans_surface_init(xstans_surface_t *surf, uint64_t id, uint32_t owner_client_id);
void   xstans_surface_fini(xstans_surface_t *surf);

/* Geometry & scale helpers (backwards compatible with Wave 2D/3D callers) */
void   xstans_surface_set_geometry(xstans_surface_t *surf,
                                   int32_t x, int32_t y,
                                   uint32_t logical_w, uint32_t logical_h,
                                   uint32_t buffer_w, uint32_t buffer_h);
void   xstans_surface_set_scale(xstans_surface_t *surf, double scale);
double xstans_surface_scale(const xstans_surface_t *surf);

/* Double-buffered pending state mutators + atomic commit */
void   xstans_surface_attach_buffer(xstans_surface_t *surf, xstans_buffer_t *buf);
bool   xstans_surface_set_viewport(xstans_surface_t *surf,
                                   const xstans_rect_fp16_t *src_rect,
                                   uint32_t dst_width,
                                   uint32_t dst_height,
                                   uint32_t scale_120,
                                   xstans_transform_t transform);
void   xstans_surface_add_damage(xstans_surface_t *surf, xstans_rect_t rect);
void   xstans_surface_set_opaque_rect(xstans_surface_t *surf,
                                      bool has_opaque,
                                      xstans_rect_t rect);
void   xstans_surface_set_alpha(xstans_surface_t *surf, uint16_t alpha_u16);
void   xstans_surface_set_color(xstans_surface_t *surf, const xstans_color_state_t *color);
void   xstans_surface_set_presentation(xstans_surface_t *surf,
                                       xstans_tearing_pref_t tearing_pref,
                                       bool vrr_hint,
                                       bool idle_inhibit);
uint64_t xstans_surface_commit(xstans_surface_t *surf);
bool     xstans_surface_is_opaque_full(const xstans_surface_t *surf,
                                       uint32_t width,
                                       uint32_t height);
