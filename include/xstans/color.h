/* SPDX-License-Identifier: MIT
 *
 * xstans HDR & color management primitives (pure C17 public-internal interface).
 * Covers CIE-1931 gamut matrices, sRGB / Linear / PQ ST.2084 / HLG transfer
 * functions, BT.2390 / Reinhard tone-mapping, CTA-861-G HDR InfoFrame packing,
 * and GLSL fragment shader generation for xstans-render (glamor).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    XSTANS_PRIMARIES_SRGB    = 0, /* ITU-R BT.709 / sRGB (D65) */
    XSTANS_PRIMARIES_P3_D65  = 1, /* Display-P3 (D65) */
    XSTANS_PRIMARIES_BT2020  = 2, /* ITU-R BT.2020 (D65) */
} xstans_primaries_t;

typedef enum {
    XSTANS_TRANSFER_SRGB     = 0, /* IEC 61966-2-1 piecewise sRGB */
    XSTANS_TRANSFER_LINEAR   = 1, /* Scene/display linear (scRGB) */
    XSTANS_TRANSFER_PQ       = 2, /* SMPTE ST 2084 (HDR10) */
    XSTANS_TRANSFER_HLG      = 3, /* ITU-R BT.2100 HLG */
} xstans_transfer_t;

typedef enum {
    XSTANS_TONEMAP_CLIP      = 0,
    XSTANS_TONEMAP_REINHARD  = 1,
    XSTANS_TONEMAP_BT2390    = 2, /* ITU-R BT.2390 EETF Hermite spline */
} xstans_tonemap_t;

typedef struct xstans_color_state {
    xstans_primaries_t primaries;
    xstans_transfer_t  transfer;
    xstans_tonemap_t   tonemap;
    float              min_luminance_nits;   /* e.g. 0.005 OLED, 0.2 SDR */
    float              max_luminance_nits;   /* e.g. 80.0 SDR, 1000.0 HDR10 */
    float              reference_white_nits; /* e.g. 80.0 SDR, 203.0 BT.2408 */
    bool               hdr_enabled;
} xstans_color_state_t;

/* CTA-861-G Static Metadata Type-1 payload (compatible with DRM HDR_OUTPUT_METADATA). */
typedef struct xstans_cta_hdr_infoframe {
    uint8_t  eotf;          /* 0=SDR, 1=HDR gamma, 2=ST.2084 PQ, 3=HLG */
    uint8_t  metadata_type; /* 0 = Static Metadata Type 1 */
    uint16_t display_primaries_x[3]; /* R, G, B in 0.00002 units */
    uint16_t display_primaries_y[3];
    uint16_t white_point_x;
    uint16_t white_point_y;
    uint16_t max_display_mastering_luminance; /* cd/m^2 */
    uint16_t min_display_mastering_luminance; /* 0.0001 cd/m^2 */
    uint16_t max_cll;                         /* cd/m^2 */
    uint16_t max_fall;                        /* cd/m^2 */
} xstans_cta_hdr_infoframe_t;

/* Canonical color state presets */
xstans_color_state_t xstans_color_state_srgb(void);
xstans_color_state_t xstans_color_state_p3_d65(void);
xstans_color_state_t xstans_color_state_hdr10(float max_nits, float min_nits);

/* Exact comparison for caching connector HDR_OUTPUT_METADATA/Colorspace commits */
bool                 xstans_color_state_equal(const xstans_color_state_t *a,
                                              const xstans_color_state_t *b);

/* Row-major 3x3 linear RGB gamut conversion matrix (D65) */
void  xstans_color_gamut_matrix(xstans_primaries_t src,
                                xstans_primaries_t dst,
                                float out_mat3[9]);

/* Transfer functions */
float xstans_eotf_srgb(float v);
float xstans_oetf_srgb(float v);
float xstans_eotf_pq(float v);      /* normalized [0,1] -> nits [0,10000] */
float xstans_oetf_pq(float nits);   /* nits [0,10000] -> normalized [0,1] */
float xstans_eotf_hlg(float v);     /* normalized [0,1] -> linear [0,1] */
float xstans_oetf_hlg(float v);     /* linear [0,1] -> normalized [0,1] */

/* Tone-mapping curves (luminance in nits) */
float xstans_tonemap_reinhard(float nits, float dst_max_nits);
float xstans_tonemap_bt2390(float nits, float src_max_nits, float dst_max_nits);

/* Pack CTA-861-G Type-1 HDR InfoFrame from color state */
void  xstans_color_build_hdr_infoframe(const xstans_color_state_t *state,
                                       xstans_cta_hdr_infoframe_t *out_frame);

/* Generate GLSL fragment shader (330 core or 300 es) for src -> dst transform */
size_t xstans_color_build_glsl_fragment(const xstans_color_state_t *src,
                                        const xstans_color_state_t *dst,
                                        bool is_gles,
                                        char *buf,
                                        size_t buf_len);
