/* SPDX-License-Identifier: MIT
 *
 * xstans EDID 1.4 / DisplayID 2.0 / CTA-861 HDR & VRR parser via libdisplay-info.
 * Compiled strictly against xstans_public_inc (include/ only).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libdisplay-info/displayid.h>
#include <libdisplay-info/displayid2.h>
#include <libdisplay-info/edid.h>
#include <libdisplay-info/info.h>

#include "xstans/edid.h"

static bool
edid_blocks_checksum_valid(const uint8_t *data, size_t len)
{
    if (!data || len < 128 || (len % 128) != 0)
        return false;

    /* Standard EDID 1.x header magic */
    static const uint8_t k_header[8] = {
        0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00
    };
    if (memcmp(data, k_header, sizeof(k_header)) != 0)
        return false;

    for (size_t off = 0; off < len; off += 128) {
        uint8_t sum = 0;
        for (size_t i = 0; i < 128; i++)
            sum = (uint8_t) (sum + data[off + i]);
        if (sum != 0)
            return false;
    }
    return true;
}

static uint32_t
compute_refresh_mhz(int64_t pixel_clock_hz,
                    int32_t h_active, int32_t h_blank,
                    int32_t v_active, int32_t v_blank,
                    bool interlaced)
{
    int64_t h_total = (int64_t) h_active + (int64_t) h_blank;
    int64_t v_total = (int64_t) v_active + (int64_t) v_blank;
    if (pixel_clock_hz <= 0 || h_total <= 0 || v_total <= 0)
        return 0;

    double hz = (double) pixel_clock_hz / ((double) h_total * (double) v_total);
    if (interlaced)
        hz *= 2.0;
    if (hz <= 0.0 || hz > 2000.0)
        return 0;
    return (uint32_t) llround(hz * 1000.0);
}

bool
xstans_edid_parse(const uint8_t *edid_bytes, size_t len,
                  xstans_display_info_t *out_info)
{
    if (!edid_bytes || !out_info || len < 128)
        return false;

    memset(out_info, 0, sizeof(*out_info));

    if (!edid_blocks_checksum_valid(edid_bytes, len))
        return false;

    struct di_info *info = di_info_parse_edid(edid_bytes, len);
    if (!info)
        return false;

    const struct di_edid *edid = di_info_get_edid(info);
    if (!edid) {
        di_info_destroy(info);
        return false;
    }

    const struct di_edid_vendor_product *vp = di_edid_get_vendor_product(edid);
    if (vp) {
        out_info->manufacturer[0] = vp->manufacturer[0];
        out_info->manufacturer[1] = vp->manufacturer[1];
        out_info->manufacturer[2] = vp->manufacturer[2];
        out_info->manufacturer[3] = '\0';
    }

    char *model = di_info_get_model(info);
    if (model) {
        snprintf(out_info->model, sizeof(out_info->model), "%s", model);
        free(model);
    }

    char *serial = di_info_get_serial(info);
    if (serial) {
        snprintf(out_info->serial, sizeof(out_info->serial), "%s", serial);
        free(serial);
    }

    const struct di_edid_screen_size *sz = di_edid_get_screen_size(edid);
    if (sz && sz->width_cm > 0 && sz->height_cm > 0) {
        out_info->physical_mm_width = (uint32_t) sz->width_cm * 10u;
        out_info->physical_mm_height = (uint32_t) sz->height_cm * 10u;
    }

    const struct di_edid_video_input_digital *dig = di_edid_get_video_input_digital(edid);
    if (dig && dig->color_bit_depth > 0) {
        out_info->bits_per_color = (uint8_t) dig->color_bit_depth;
    }

    /* Preferred mode & precise mm size from first detailed timing */
    const struct di_edid_detailed_timing_def *const *dtds =
        di_edid_get_detailed_timing_defs(edid);
    if (dtds && dtds[0]) {
        const struct di_edid_detailed_timing_def *t = dtds[0];
        if (t->horiz_video > 0 && t->vert_video > 0) {
            out_info->preferred_width = (uint32_t) t->horiz_video;
            out_info->preferred_height = (uint32_t) t->vert_video;
            out_info->preferred_refresh_mhz = compute_refresh_mhz(
                t->pixel_clock_hz,
                t->horiz_video, t->horiz_blank,
                t->vert_video, t->vert_blank,
                t->interlaced);
        }
        if (t->horiz_image_mm > 0 && t->vert_image_mm > 0) {
            out_info->physical_mm_width = (uint32_t) t->horiz_image_mm;
            out_info->physical_mm_height = (uint32_t) t->vert_image_mm;
        }
    }

    /* Vertical refresh / VRR range limits from EDID range descriptor */
    const struct di_edid_display_descriptor *const *descs =
        di_edid_get_display_descriptors(edid);
    if (descs) {
        for (size_t i = 0; descs[i] != NULL; i++) {
            if (di_edid_display_descriptor_get_tag(descs[i]) ==
                DI_EDID_DISPLAY_DESCRIPTOR_RANGE_LIMITS) {
                const struct di_edid_display_range_limits *rl =
                    di_edid_display_descriptor_get_range_limits(descs[i]);
                if (rl && rl->min_vert_rate_hz > 0 &&
                    rl->max_vert_rate_hz > rl->min_vert_rate_hz) {
                    out_info->vrr_min_hz = (uint32_t) rl->min_vert_rate_hz;
                    out_info->vrr_max_hz = (uint32_t) rl->max_vert_rate_hz;
                }
            }
        }
    }

    /* Also inspect DisplayID 1.x / 2.0 extension blocks for high-res preferred timings */
    const struct di_edid_ext *const *exts = di_edid_get_extensions(edid);
    if (exts) {
        for (size_t i = 0; exts[i] != NULL; i++) {
            if (di_edid_ext_get_tag(exts[i]) != DI_EDID_EXT_DISPLAYID)
                continue;
            const struct di_displayid *did = di_edid_ext_get_displayid(exts[i]);
            if (did) {
                const struct di_displayid_data_block *const *blocks =
                    di_displayid_get_data_blocks(did);
                for (size_t b = 0; blocks && blocks[b] != NULL; b++) {
                    const struct di_displayid_type_i_ii_vii_timing *const *t1 =
                        di_displayid_data_block_get_type_i_timings(blocks[b]);
                    for (size_t j = 0; t1 && t1[j] != NULL; j++) {
                        if (t1[j]->preferred && t1[j]->horiz_active > 0 && t1[j]->vert_active > 0) {
                            out_info->preferred_width = (uint32_t) t1[j]->horiz_active;
                            out_info->preferred_height = (uint32_t) t1[j]->vert_active;
                            out_info->preferred_refresh_mhz = compute_refresh_mhz(
                                (int64_t) llround(t1[j]->pixel_clock_mhz * 1000000.0),
                                t1[j]->horiz_active, t1[j]->horiz_blank,
                                t1[j]->vert_active, t1[j]->vert_blank,
                                t1[j]->interlaced);
                        }
                    }
                }
            }
        }
    }

    /* High-level CTA-861 HDR Static Metadata */
    const struct di_hdr_static_metadata *hdr = di_info_get_hdr_static_metadata(info);
    if (hdr) {
        out_info->hdr.eotf_sdr = hdr->traditional_sdr;
        out_info->hdr.eotf_hdr = hdr->traditional_hdr;
        out_info->hdr.eotf_pq = hdr->pq;
        out_info->hdr.eotf_hlg = hdr->hlg;
        out_info->hdr.max_luminance_nits = hdr->desired_content_max_luminance;
        out_info->hdr.max_fall_nits = hdr->desired_content_max_frame_avg_luminance;
        out_info->hdr.min_luminance_nits = hdr->desired_content_min_luminance;
        out_info->hdr.supported = hdr->type1 && (hdr->pq || hdr->hlg);
    }

    /* Default chromaticity primaries & white point */
    const struct di_color_primaries *prim = di_info_get_default_color_primaries(info);
    if (prim) {
        if (prim->has_primaries) {
            out_info->red_x = prim->primary[0].x;
            out_info->red_y = prim->primary[0].y;
            out_info->green_x = prim->primary[1].x;
            out_info->green_y = prim->primary[1].y;
            out_info->blue_x = prim->primary[2].x;
            out_info->blue_y = prim->primary[2].y;
        }
        if (prim->has_default_white_point) {
            out_info->white_x = prim->default_white.x;
            out_info->white_y = prim->default_white.y;
        }
    }

    /* Wide-gamut signal colorimetry (BT.2020 / DCI-P3) */
    const struct di_supported_signal_colorimetry *col =
        di_info_get_supported_signal_colorimetry(info);
    if (col) {
        out_info->supports_bt2020_rgb = col->bt2020_rgb;
        out_info->supports_dci_p3 = col->st2113_rgb;
    }

    di_info_destroy(info);
    return true;
}

size_t
xstans_edid_format_summary(const xstans_display_info_t *info,
                           char *buf, size_t buf_len)
{
    if (!info || !buf || buf_len == 0)
        return 0;

    int n = snprintf(
        buf, buf_len,
        "%s %s (%ux%u@%.2fHz, %ux%umm, %ubpc, HDR:%s%s%s max=%.0fnits, BT2020:%s, VRR:%u-%uHz)",
        info->manufacturer[0] ? info->manufacturer : "UNK",
        info->model[0] ? info->model : "Unknown",
        info->preferred_width,
        info->preferred_height,
        (double) info->preferred_refresh_mhz / 1000.0,
        info->physical_mm_width,
        info->physical_mm_height,
        info->bits_per_color ? info->bits_per_color : 8u,
        info->hdr.supported ? "yes" : "no",
        info->hdr.eotf_pq ? "/PQ" : "",
        info->hdr.eotf_hlg ? "/HLG" : "",
        (double) info->hdr.max_luminance_nits,
        info->supports_bt2020_rgb ? "yes" : "no",
        info->vrr_min_hz,
        info->vrr_max_hz);
    return (n > 0) ? (size_t) n : 0;
}
