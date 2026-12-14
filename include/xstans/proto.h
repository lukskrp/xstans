/* SPDX-License-Identifier: MIT
 *
 * XSTANS-DISPLAY v1.0 wire protocol definitions (native per-output fractional
 * scaling in 1/120 increments + per-output/per-surface HDR & color state).
 * Pure C17 public header (shared between server and clients; zero server deps).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define XSTANS_DISPLAY_NAME          "XSTANS-DISPLAY"
#define XSTANS_DISPLAY_MAJOR_VERSION 1u
#define XSTANS_DISPLAY_MINOR_VERSION 0u

/* Exact integer fractional scale units (matches wp-fractional-scale-v1). */
#define XSTANS_SCALE_DENOM 120u
#define XSTANS_SCALE_MIN    60u /* 0.50x */
#define XSTANS_SCALE_MAX   480u /* 4.00x */

/* Minor request opcodes */
#define X_XstansDisplayQueryVersion        0u
#define X_XstansDisplayListOutputs         1u
#define X_XstansDisplaySetOutputScale      2u
#define X_XstansDisplaySetOutputColorMode  3u
#define X_XstansDisplaySetSurfaceScale     4u
#define X_XstansDisplaySetSurfaceColorState 5u
#define X_XstansDisplaySelectInput         6u

/* Extension events */
#define XstansDisplayOutputChanged 0u
#define XSTANS_DISPLAY_NUM_EVENTS  1u

/* Output capability/state flag bits */
#define XSTANS_OUTPUT_FLAG_VRR_CAPABLE (1u << 0)
#define XSTANS_OUTPUT_FLAG_VRR_ENABLED (1u << 1)
#define XSTANS_OUTPUT_FLAG_HDR_CAPABLE (1u << 2)
#define XSTANS_OUTPUT_FLAG_HDR_ENABLED (1u << 3)

static inline bool
xstans_scale_120_valid(uint32_t scale_120)
{
    return scale_120 >= XSTANS_SCALE_MIN && scale_120 <= XSTANS_SCALE_MAX;
}

static inline uint32_t
xstans_scale_physical_to_logical(uint32_t phys, uint32_t scale_120)
{
    if (!xstans_scale_120_valid(scale_120))
        return phys;
    uint64_t num = (uint64_t) phys * XSTANS_SCALE_DENOM + (scale_120 / 2u);
    uint32_t res = (uint32_t) (num / scale_120);
    return res > 0 ? res : 1u;
}

static inline uint32_t
xstans_scale_logical_to_physical(uint32_t logical, uint32_t scale_120)
{
    if (!xstans_scale_120_valid(scale_120))
        return logical;
    uint64_t num = (uint64_t) logical * scale_120 + (XSTANS_SCALE_DENOM - 1u);
    uint32_t res = (uint32_t) (num / XSTANS_SCALE_DENOM);
    return res > 0 ? res : 1u;
}

/* ---- Requests & Replies (native-endian, 4-byte aligned) ---- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
    uint16_t client_major;
    uint16_t client_minor;
} xXstansDisplayQueryVersionReq;
_Static_assert(sizeof(xXstansDisplayQueryVersionReq) == 8, "QueryVersionReq size");

typedef struct {
    uint8_t  type; /* 1 = X_Reply */
    uint8_t  pad0;
    uint16_t sequenceNumber;
    uint32_t length; /* 0 */
    uint16_t major_version;
    uint16_t minor_version;
    uint32_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
    uint32_t pad5;
} xXstansDisplayQueryVersionReply;
_Static_assert(sizeof(xXstansDisplayQueryVersionReply) == 32, "QueryVersionReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
} xXstansDisplayListOutputsReq;
_Static_assert(sizeof(xXstansDisplayListOutputsReq) == 4, "ListOutputsReq size");

typedef struct {
    uint32_t output_id;
    int32_t  logical_x;
    int32_t  logical_y;
    uint32_t logical_width;
    uint32_t logical_height;
    uint32_t physical_width;
    uint32_t physical_height;
    uint32_t scale_120;
    uint32_t flags;
    uint8_t  primaries;
    uint8_t  transfer;
    uint8_t  tonemap;
    uint8_t  pad0;
    uint32_t max_luminance_nits_x100;
    char     connector_name[20]; /* NUL-terminated ASCII connector name */
} xXstansDisplayOutputWire;
_Static_assert(sizeof(xXstansDisplayOutputWire) == 64, "OutputWire size");

typedef struct {
    uint8_t  type; /* 1 = X_Reply */
    uint8_t  pad0;
    uint16_t sequenceNumber;
    uint32_t length; /* num_outputs * (sizeof(OutputWire) / 4) */
    uint32_t num_outputs;
    uint32_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
    uint32_t pad5;
} xXstansDisplayListOutputsReply;
_Static_assert(sizeof(xXstansDisplayListOutputsReply) == 32, "ListOutputsReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
    uint32_t output_id;
    uint32_t scale_120;
} xXstansDisplaySetOutputScaleReq;
_Static_assert(sizeof(xXstansDisplaySetOutputScaleReq) == 12, "SetOutputScaleReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
    uint32_t output_id;
    uint8_t  primaries;
    uint8_t  transfer;
    uint8_t  tonemap;
    uint8_t  hdr_enabled;
    uint32_t max_luminance_nits_x100;
    uint32_t min_luminance_nits_x10000;
} xXstansDisplaySetOutputColorModeReq;
_Static_assert(sizeof(xXstansDisplaySetOutputColorModeReq) == 20, "SetOutputColorModeReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
    uint32_t window;
    uint32_t scale_120;
} xXstansDisplaySetSurfaceScaleReq;
_Static_assert(sizeof(xXstansDisplaySetSurfaceScaleReq) == 12, "SetSurfaceScaleReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
    uint32_t window;
    uint8_t  primaries;
    uint8_t  transfer;
    uint8_t  tonemap;
    uint8_t  hdr_enabled;
    uint32_t max_luminance_nits_x100;
    uint32_t min_luminance_nits_x10000;
} xXstansDisplaySetSurfaceColorStateReq;
_Static_assert(sizeof(xXstansDisplaySetSurfaceColorStateReq) == 20, "SetSurfaceColorStateReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;
    uint16_t length;
    uint8_t  enable;
    uint8_t  pad0;
    uint16_t pad1;
} xXstansDisplaySelectInputReq;
_Static_assert(sizeof(xXstansDisplaySelectInputReq) == 8, "SelectInputReq size");

typedef struct {
    uint8_t  type; /* eventBase + XstansDisplayOutputChanged */
    uint8_t  detail;
    uint16_t sequenceNumber;
    uint32_t output_id;
    uint32_t scale_120;
    uint32_t logical_width;
    uint32_t logical_height;
    uint32_t flags;
    uint8_t  primaries;
    uint8_t  transfer;
    uint8_t  tonemap;
    uint8_t  pad0;
    uint32_t max_luminance_nits_x100;
} xXstansDisplayOutputChangedEvent;
_Static_assert(sizeof(xXstansDisplayOutputChangedEvent) == 32, "OutputChangedEvent size");
