/* SPDX-License-Identifier: MIT
 *
 * XSTANS-LOCK v1.0 wire protocol (Phase 8 Wave 8B).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Server-enforced fail-closed session locking gated on `session.lock`
 * (cap_id = 8 in xstans-cap ABI v3):
 *   - UNLOCKED (0)    : normal desktop operation
 *   - LOCKED (1)      : only the lock owner's surface renders & receives input;
 *                       all background display capture is hard-denied
 *   - DEAD_LOCKED (2) : fail-closed state entered if the locker crashes or
 *                       disconnects without unlocking; blanks all outputs to
 *                       solid black and keeps capture/input blocked until a
 *                       recovery client with `session.lock` re-acquires & unlocks
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define XSTANS_LOCK_EXT_NAME        "XSTANS-LOCK"
#define XSTANS_LOCK_MAJOR_VERSION   1u
#define XSTANS_LOCK_MINOR_VERSION   0u

/* Minor opcodes */
#define X_XstansLockQueryVersion    0u
#define X_XstansLockQueryState      1u
#define X_XstansLockAcquire         2u
#define X_XstansLockUnlock          3u
#define X_XstansLockSelectInput     4u

/* Events */
#define XstansLockStateChanged      0u
#define XSTANS_LOCK_NUM_EVENTS      1

/* Session lock states */
#define XSTANS_LOCK_STATE_UNLOCKED    0u
#define XSTANS_LOCK_STATE_LOCKED      1u
#define XSTANS_LOCK_STATE_DEAD_LOCKED 2u

/* State change reasons */
#define XSTANS_LOCK_REASON_ACQUIRED       0u
#define XSTANS_LOCK_REASON_UNLOCKED       1u
#define XSTANS_LOCK_REASON_LOCKER_CRASHED 2u
#define XSTANS_LOCK_REASON_RECOVERED      3u

typedef struct {
    uint8_t  reqType;
    uint8_t  lockReqType;    /* X_XstansLockQueryVersion */
    uint16_t length;         /* 2 words = 8 bytes */
    uint16_t client_major;
    uint16_t client_minor;
} xXstansLockQueryVersionReq;
_Static_assert(sizeof(xXstansLockQueryVersionReq) == 8, "LockQueryVersionReq size");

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
} xXstansLockQueryVersionReply;
_Static_assert(sizeof(xXstansLockQueryVersionReply) == 32, "LockQueryVersionReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  lockReqType;    /* X_XstansLockQueryState */
    uint16_t length;         /* 1 word = 4 bytes */
} xXstansLockQueryStateReq;
_Static_assert(sizeof(xXstansLockQueryStateReq) == 4, "LockQueryStateReq size");

typedef struct {
    uint8_t  type;           /* X_Reply (1) */
    uint8_t  lock_state;     /* XSTANS_LOCK_STATE_* */
    uint16_t sequenceNumber;
    uint32_t length;         /* 0 */
    uint32_t lock_window;
    uint32_t owner_pid;
    uint32_t flags;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
} xXstansLockQueryStateReply;
_Static_assert(sizeof(xXstansLockQueryStateReply) == 32, "LockQueryStateReply size");

typedef struct {
    uint8_t  reqType;
    uint8_t  lockReqType;    /* X_XstansLockAcquire */
    uint16_t length;         /* 3 words = 12 bytes */
    uint32_t window;         /* lock surface window owned by caller */
    uint32_t flags;
} xXstansLockAcquireReq;
_Static_assert(sizeof(xXstansLockAcquireReq) == 12, "LockAcquireReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  lockReqType;    /* X_XstansLockUnlock */
    uint16_t length;         /* 2 words = 8 bytes */
    uint32_t flags;
} xXstansLockUnlockReq;
_Static_assert(sizeof(xXstansLockUnlockReq) == 8, "LockUnlockReq size");

typedef struct {
    uint8_t  reqType;
    uint8_t  lockReqType;    /* X_XstansLockSelectInput */
    uint16_t length;         /* 2 words = 8 bytes */
    uint8_t  enable;
    uint8_t  pad0;
    uint16_t pad1;
} xXstansLockSelectInputReq;
_Static_assert(sizeof(xXstansLockSelectInputReq) == 8, "LockSelectInputReq size");

typedef struct {
    uint8_t  type;           /* eventBase + XstansLockStateChanged */
    uint8_t  lock_state;     /* XSTANS_LOCK_STATE_* */
    uint16_t sequenceNumber;
    uint32_t lock_window;
    uint32_t owner_pid;
    uint8_t  reason;         /* XSTANS_LOCK_REASON_* */
    uint8_t  pad0;
    uint16_t pad1;
    uint32_t pad2;
    uint32_t pad3;
    uint32_t pad4;
    uint32_t pad5;
} xXstansLockStateChangedEvent;
_Static_assert(sizeof(xXstansLockStateChangedEvent) == 32, "LockStateChangedEvent size");

/* --- Zero-dependency inline request constructors --- */

static inline xXstansLockQueryVersionReq
xstans_lock_req_query_version(uint8_t major_opcode)
{
    xXstansLockQueryVersionReq r = {
        .reqType = major_opcode,
        .lockReqType = X_XstansLockQueryVersion,
        .length = (uint16_t) (sizeof(xXstansLockQueryVersionReq) / 4u),
        .client_major = XSTANS_LOCK_MAJOR_VERSION,
        .client_minor = XSTANS_LOCK_MINOR_VERSION,
    };
    return r;
}

static inline xXstansLockQueryStateReq
xstans_lock_req_query_state(uint8_t major_opcode)
{
    xXstansLockQueryStateReq r = {
        .reqType = major_opcode,
        .lockReqType = X_XstansLockQueryState,
        .length = (uint16_t) (sizeof(xXstansLockQueryStateReq) / 4u),
    };
    return r;
}

static inline xXstansLockAcquireReq
xstans_lock_req_acquire(uint8_t major_opcode, uint32_t window, uint32_t flags)
{
    xXstansLockAcquireReq r = {
        .reqType = major_opcode,
        .lockReqType = X_XstansLockAcquire,
        .length = (uint16_t) (sizeof(xXstansLockAcquireReq) / 4u),
        .window = window,
        .flags = flags,
    };
    return r;
}

static inline xXstansLockUnlockReq
xstans_lock_req_unlock(uint8_t major_opcode, uint32_t flags)
{
    xXstansLockUnlockReq r = {
        .reqType = major_opcode,
        .lockReqType = X_XstansLockUnlock,
        .length = (uint16_t) (sizeof(xXstansLockUnlockReq) / 4u),
        .flags = flags,
    };
    return r;
}

static inline xXstansLockSelectInputReq
xstans_lock_req_select_input(uint8_t major_opcode, bool enable)
{
    xXstansLockSelectInputReq r = {
        .reqType = major_opcode,
        .lockReqType = X_XstansLockSelectInput,
        .length = (uint16_t) (sizeof(xXstansLockSelectInputReq) / 4u),
        .enable = enable ? 1u : 0u,
    };
    return r;
}
