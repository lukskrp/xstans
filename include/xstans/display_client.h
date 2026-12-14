/* SPDX-License-Identifier: MIT
 *
 * Lightweight zero-dependency client helpers for XSTANS-DISPLAY v1.0.
 * Designed for drop-in adoption by TulsiOS OTK/OSK (ADR 0009), WMs, and apps.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "xstans/proto.h"

static inline xXstansDisplayQueryVersionReq
xstans_display_req_query_version(uint8_t major_opcode)
{
    return (xXstansDisplayQueryVersionReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplayQueryVersion,
        .length = sizeof(xXstansDisplayQueryVersionReq) / 4u,
        .client_major = XSTANS_DISPLAY_MAJOR_VERSION,
        .client_minor = XSTANS_DISPLAY_MINOR_VERSION,
    };
}

static inline xXstansDisplayListOutputsReq
xstans_display_req_list_outputs(uint8_t major_opcode)
{
    return (xXstansDisplayListOutputsReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplayListOutputs,
        .length = sizeof(xXstansDisplayListOutputsReq) / 4u,
    };
}

static inline xXstansDisplaySetOutputScaleReq
xstans_display_req_set_output_scale(uint8_t major_opcode,
                                    uint32_t output_id,
                                    uint32_t scale_120)
{
    return (xXstansDisplaySetOutputScaleReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplaySetOutputScale,
        .length = sizeof(xXstansDisplaySetOutputScaleReq) / 4u,
        .output_id = output_id,
        .scale_120 = scale_120,
    };
}

static inline xXstansDisplaySetOutputColorModeReq
xstans_display_req_set_output_color_mode(uint8_t major_opcode,
                                         uint32_t output_id,
                                         uint8_t primaries,
                                         uint8_t transfer,
                                         uint8_t tonemap,
                                         bool hdr_enabled,
                                         uint32_t max_nits_x100,
                                         uint32_t min_nits_x10000)
{
    return (xXstansDisplaySetOutputColorModeReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplaySetOutputColorMode,
        .length = sizeof(xXstansDisplaySetOutputColorModeReq) / 4u,
        .output_id = output_id,
        .primaries = primaries,
        .transfer = transfer,
        .tonemap = tonemap,
        .hdr_enabled = hdr_enabled ? 1u : 0u,
        .max_luminance_nits_x100 = max_nits_x100,
        .min_luminance_nits_x10000 = min_nits_x10000,
    };
}

static inline xXstansDisplaySetSurfaceScaleReq
xstans_display_req_set_surface_scale(uint8_t major_opcode,
                                     uint32_t window,
                                     uint32_t scale_120)
{
    return (xXstansDisplaySetSurfaceScaleReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplaySetSurfaceScale,
        .length = sizeof(xXstansDisplaySetSurfaceScaleReq) / 4u,
        .window = window,
        .scale_120 = scale_120,
    };
}

static inline xXstansDisplaySetSurfaceColorStateReq
xstans_display_req_set_surface_color_state(uint8_t major_opcode,
                                           uint32_t window,
                                           uint8_t primaries,
                                           uint8_t transfer,
                                           uint8_t tonemap,
                                           bool hdr_enabled,
                                           uint32_t max_nits_x100,
                                           uint32_t min_nits_x10000)
{
    return (xXstansDisplaySetSurfaceColorStateReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplaySetSurfaceColorState,
        .length = sizeof(xXstansDisplaySetSurfaceColorStateReq) / 4u,
        .window = window,
        .primaries = primaries,
        .transfer = transfer,
        .tonemap = tonemap,
        .hdr_enabled = hdr_enabled ? 1u : 0u,
        .max_luminance_nits_x100 = max_nits_x100,
        .min_luminance_nits_x10000 = min_nits_x10000,
    };
}

static inline xXstansDisplaySelectInputReq
xstans_display_req_select_input(uint8_t major_opcode, bool enable)
{
    return (xXstansDisplaySelectInputReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansDisplaySelectInput,
        .length = sizeof(xXstansDisplaySelectInputReq) / 4u,
        .enable = enable ? 1u : 0u,
        .pad0 = 0,
        .pad1 = 0,
    };
}
