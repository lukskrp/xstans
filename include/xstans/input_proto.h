/* SPDX-License-Identifier: MIT
 *
 * XSTANS-INPUT v1.0 wire protocol (Phase 8 Wave 8A).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Provides scoped gaming pointer lock, pointer confinement, and unaccelerated
 * raw relative motion deltas strictly bound to the focused owning window with
 * server-enforced automatic release on focus loss, unmap, disconnect, or
 * session lock.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define XSTANS_INPUT_EXT_NAME       "XSTANS-INPUT"
#define XSTANS_INPUT_MAJOR_VERSION  1u
#define XSTANS_INPUT_MINOR_VERSION  0u

/* Minor opcodes */
#define X_XstansInputQueryVersion       0u
#define X_XstansInputLockPointer        1u
#define X_XstansInputConfinePointer     2u
#define X_XstansInputUnlockPointer      3u
#define X_XstansInputQueryPointerLock   4u

/* Events */
#define XstansInputRelativeMotion       0u
#define XstansInputPointerLockChanged   1u
#define XSTANS_INPUT_NUM_EVENTS         2

/* Pointer lock modes */
#define XSTANS_POINTER_MODE_NONE        0u
#define XSTANS_POINTER_MODE_LOCKED      1u
#define XSTANS_POINTER_MODE_CONFINED    2u

/* Lock / confine request flags */
#define XSTANS_INPUT_FLAG_RELATIVE_EVENTS (1u << 0) /* deliver XstansInputRelativeMotion */
#define XSTANS_INPUT_FLAG_HIDE_CURSOR     (1u << 1) /* hint to hide cursor while locked */

/* PointerLockChanged reason codes */
#define XSTANS_INPUT_REASON_GRANTED             0u
#define XSTANS_INPUT_REASON_CLIENT_UNLOCK       1u
#define XSTANS_INPUT_REASON_FOCUS_LOST          2u
#define XSTANS_INPUT_REASON_WINDOW_UNMAPPED     3u
#define XSTANS_INPUT_REASON_CLIENT_DISCONNECTED 4u
#define XSTANS_INPUT_REASON_SESSION_LOCKED      5u

typedef struct {
    uint8_t  reqType;
    uint8_t  inputReqType;   /* X_XstansInputQueryVersion */
    uint16_t length;         /* 2 words = 8 bytes */
    uint16_t client_major;
    uint16_t client_minor;
} xXstansInputQueryVersionReq;
_Static_assert(sizeof(xXstansInputQueryVersionReq) == 8, "InputQueryVersionReq size");

typedef struct {
    uint8_t  type;           /* X_Reply (1) */
    uint8_t  pad0;
    uint16_t sequenceNumber;
    uint32_t length;         /* 0 */
    uint16_t major_version;
    uint16_t minor_version;
    uint32_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
    uint32_t pad5;
} xXstansInputQueryVersionReply;
_Static_assert(sizeof(xXstansInputQueryVersionReply) == 32, "InputQueryVersionReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  inputReqType;   /* X_XstansInputLockPointer */
    uint16_t length;         /* 3 words = 12 bytes */
    uint32_t window;
    uint32_t flags;          /* XSTANS_INPUT_FLAG_* */
} xXstansInputLockPointerReq;
_Static_assert(sizeof(xXstansInputLockPointerReq) == 12, "InputLockPointerReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  inputReqType;   /* X_XstansInputConfinePointer */
    uint16_t length;         /* 5 words = 20 bytes */
    uint32_t window;
    uint32_t flags;          /* XSTANS_INPUT_FLAG_* */
    int16_t  rect_x;         /* window-relative confine box; 0x0 = full window */
    int16_t  rect_y;
    uint16_t rect_width;
    uint16_t rect_height;
} xXstansInputConfinePointerReq;
_Static_assert(sizeof(xXstansInputConfinePointerReq) == 20, "InputConfinePointerReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  inputReqType;   /* X_XstansInputUnlockPointer */
    uint16_t length;         /* 2 words = 8 bytes */
    uint32_t window;         /* 0 or locked window ID */
} xXstansInputUnlockPointerReq;
_Static_assert(sizeof(xXstansInputUnlockPointerReq) == 8, "InputUnlockPointerReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  inputReqType;   /* X_XstansInputQueryPointerLock */
    uint16_t length;         /* 1 word = 4 bytes */
} xXstansInputQueryPointerLockReq;
_Static_assert(sizeof(xXstansInputQueryPointerLockReq) == 4, "InputQueryPointerLockReq size");

typedef struct {
    uint8_t  type;           /* X_Reply (1) */
    uint8_t  lock_mode;      /* XSTANS_POINTER_MODE_* */
    uint16_t sequenceNumber;
    uint32_t length;         /* 0 */
    uint32_t window;
    uint32_t flags;
    int16_t  rect_x;
    int16_t  rect_y;
    uint16_t rect_width;
    uint16_t rect_height;
    uint32_t pad0;
    uint32_t pad1;
} xXstansInputQueryPointerLockReply;
_Static_assert(sizeof(xXstansInputQueryPointerLockReply) == 32, "InputQueryPointerLockReply size");

/* 32-byte wire event delivering 16.16 fixed-point accelerated + unaccelerated
 * raw relative pointer deltas directly from libinput. */
typedef struct {
    uint8_t  type;           /* eventBase + XstansInputRelativeMotion */
    uint8_t  flags;
    uint16_t sequenceNumber;
    uint32_t window;
    uint64_t time_us;        /* CLOCK_MONOTONIC microseconds */
    int32_t  dx_fp16;        /* accelerated dx * 65536 */
    int32_t  dy_fp16;        /* accelerated dy * 65536 */
    int32_t  dx_unaccel_fp16;/* unaccelerated raw dx * 65536 */
    int32_t  dy_unaccel_fp16;/* unaccelerated raw dy * 65536 */
} xXstansInputRelativeMotionEvent;
_Static_assert(sizeof(xXstansInputRelativeMotionEvent) == 32, "InputRelativeMotionEvent size");

typedef struct {
    uint8_t  type;           /* eventBase + XstansInputPointerLockChanged */
    uint8_t  lock_mode;      /* XSTANS_POINTER_MODE_* */
    uint16_t sequenceNumber;
    uint32_t window;
    uint8_t  reason;         /* XSTANS_INPUT_REASON_* */
    uint8_t  pad0;
    uint16_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
    uint32_t pad5;
    uint32_t pad6;
} xXstansInputPointerLockChangedEvent;
_Static_assert(sizeof(xXstansInputPointerLockChangedEvent) == 32, "InputPointerLockChangedEvent size");

/* --- Zero-dependency inline request constructors --- */

static inline xXstansInputQueryVersionReq
xstans_input_req_query_version(uint8_t major_opcode)
{
    xXstansInputQueryVersionReq r = {
        .reqType = major_opcode,
        .inputReqType = X_XstansInputQueryVersion,
        .length = (uint16_t) (sizeof(xXstansInputQueryVersionReq) / 4u),
        .client_major = XSTANS_INPUT_MAJOR_VERSION,
        .client_minor = XSTANS_INPUT_MINOR_VERSION,
    };
    return r;
}

static inline xXstansInputLockPointerReq
xstans_input_req_lock_pointer(uint8_t major_opcode, uint32_t window, uint32_t flags)
{
    xXstansInputLockPointerReq r = {
        .reqType = major_opcode,
        .inputReqType = X_XstansInputLockPointer,
        .length = (uint16_t) (sizeof(xXstansInputLockPointerReq) / 4u),
        .window = window,
        .flags = flags,
    };
    return r;
}

static inline xXstansInputConfinePointerReq
xstans_input_req_confine_pointer(uint8_t major_opcode, uint32_t window, uint32_t flags,
                                 int16_t x, int16_t y, uint16_t w, uint16_t h)
{
    xXstansInputConfinePointerReq r = {
        .reqType = major_opcode,
        .inputReqType = X_XstansInputConfinePointer,
        .length = (uint16_t) (sizeof(xXstansInputConfinePointerReq) / 4u),
        .window = window,
        .flags = flags,
        .rect_x = x,
        .rect_y = y,
        .rect_width = w,
        .rect_height = h,
    };
    return r;
}

static inline xXstansInputUnlockPointerReq
xstans_input_req_unlock_pointer(uint8_t major_opcode, uint32_t window)
{
    xXstansInputUnlockPointerReq r = {
        .reqType = major_opcode,
        .inputReqType = X_XstansInputUnlockPointer,
        .length = (uint16_t) (sizeof(xXstansInputUnlockPointerReq) / 4u),
        .window = window,
    };
    return r;
}

static inline xXstansInputQueryPointerLockReq
xstans_input_req_query_pointer_lock(uint8_t major_opcode)
{
    xXstansInputQueryPointerLockReq r = {
        .reqType = major_opcode,
        .inputReqType = X_XstansInputQueryPointerLock,
        .length = (uint16_t) (sizeof(xXstansInputQueryPointerLockReq) / 4u),
    };
    return r;
}
