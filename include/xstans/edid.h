/* SPDX-License-Identifier: MIT
 *
 * xstans modern display identification (EDID 1.4 / DisplayID 2.0 / CTA-861 HDR & VRR)
 * backed by libdisplay-info. Pure C17 public-internal interface.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct xstans_hdr_static_meta {
    bool  supported;          /* true when CTA-861 Type-1 + PQ or HLG is advertised */
    bool  eotf_sdr;
    bool  eotf_hdr;
    bool  eotf_pq;            /* SMPTE ST 2084 */
    bool  eotf_hlg;           /* ITU-R BT.2100 HLG */
    float max_luminance_nits; /* 0.0 if unspecified */
    float max_fall_nits;      /* 0.0 if unspecified */
    float min_luminance_nits; /* 0.0 if unspecified */
} xstans_hdr_static_meta_t;

typedef struct xstans_display_info {
    char                     manufacturer[4];
    char                     model[64];
    char                     serial[64];
    uint32_t                 physical_mm_width;
    uint32_t                 physical_mm_height;
    uint32_t                 preferred_width;
    uint32_t                 preferred_height;
    uint32_t                 preferred_refresh_mhz;
    uint32_t                 vrr_min_hz;   /* 0 if non-VRR / unset */
    uint32_t                 vrr_max_hz;
    bool                     supports_bt2020_rgb;
    bool                     supports_dci_p3;
    uint8_t                  bits_per_color;
    /* CIE 1931 2-degree chromaticity coordinates (0.0 if unspecified) */
    float                    red_x, red_y;
    float                    green_x, green_y;
    float                    blue_x, blue_y;
    float                    white_x, white_y;
    xstans_hdr_static_meta_t hdr;
} xstans_display_info_t;

bool   xstans_edid_parse(const uint8_t *edid_bytes, size_t len,
                         xstans_display_info_t *out_info);

size_t xstans_edid_format_summary(const xstans_display_info_t *info,
                                  char *buf, size_t buf_len);
