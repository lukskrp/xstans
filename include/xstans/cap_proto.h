/* SPDX-License-Identifier: MIT
 *
 * XSTANS-CAP v1.0 X11 extension wire protocol (Phase 4, Wave 4C).
 * Pure C17 public header (zero Xlib/XCB/server private header dependencies).
 *
 * Native-endian wire encoding (xstans rejects cross-endian clients on connect).
 * All request/reply/event structs are explicitly padded to 4-byte multiples.
 */
#pragma once

#include <stdint.h>

#define XSTANS_CAP_EXT_NAME      "XSTANS-CAP"
#define XSTANS_CAP_MAJOR_VERSION 1u
#define XSTANS_CAP_MINOR_VERSION 0u

/* Minor request opcodes */
#define X_XstansCapQueryVersion  0u
#define X_XstansCapQuerySelf     1u
#define X_XstansCapRequest       2u
#define X_XstansCapRevokeSelf    3u
#define X_XstansCapShareObject   4u
#define X_XstansCapGrantPeer     5u
#define X_XstansCapSelectInput   6u

/* Events */
#define XstansCapChanged         0u
#define XSTANS_CAP_NUM_EVENTS    1

/* Capability request / notification status codes */
#define XSTANS_CAP_STATUS_DENIED   0u
#define XSTANS_CAP_STATUS_GRANTED  1u
#define XSTANS_CAP_STATUS_PENDING  2u
#define XSTANS_CAP_STATUS_REVOKED  3u
#define XSTANS_CAP_STATUS_EXPIRED  4u

/* RequestCapability flags */
#define XSTANS_CAP_FLAG_ONCE       (1u << 0)
#define XSTANS_CAP_FLAG_SESSION    (1u << 1)

/* Maximum UTF-8 reason length in RequestCapability */
#define XSTANS_CAP_MAX_REASON_LEN  256u

/* ---------- 0. QueryVersion ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType; /* X_XstansCapQueryVersion */
    uint16_t length;        /* 2 (8 bytes) */
    uint16_t client_major;
    uint16_t client_minor;
} xXstansCapQueryVersionReq;
_Static_assert(sizeof(xXstansCapQueryVersionReq) == 8, "CapQueryVersionReq size");

typedef struct {
    uint8_t  type;          /* X_Reply (1) */
    uint8_t  enforcement_mode; /* xstans_cap_mode_t */
    uint16_t sequenceNumber;
    uint32_t length;        /* 0 */
    uint16_t major_version;
    uint16_t minor_version;
    uint32_t abi_version;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
    uint32_t pad3;
} xXstansCapQueryVersionReply;
_Static_assert(sizeof(xXstansCapQueryVersionReply) == 32, "CapQueryVersionReply size");

/* ---------- 1. QuerySelf ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType; /* X_XstansCapQuerySelf */
    uint16_t length;        /* 1 (4 bytes) */
} xXstansCapQuerySelfReq;
_Static_assert(sizeof(xXstansCapQuerySelfReq) == 4, "CapQuerySelfReq size");

typedef struct {
    uint32_t cap_id;
    uint32_t pad0;
    uint64_t target_object_id;
    uint64_t expires_monotonic_ms;
} xXstansCapGrantWire;
_Static_assert(sizeof(xXstansCapGrantWire) == 24, "CapGrantWire size");

typedef struct {
    uint8_t  type;          /* X_Reply (1) */
    uint8_t  has_peercred;
    uint16_t sequenceNumber;
    uint32_t length;        /* num_grants * (sizeof(xXstansCapGrantWire) / 4) */
    uint32_t client_uid;
    uint32_t client_pid;
    uint32_t num_grants;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
} xXstansCapQuerySelfReply;
_Static_assert(sizeof(xXstansCapQuerySelfReply) == 32, "CapQuerySelfReply size");

/* ---------- 2. RequestCapability ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType;    /* X_XstansCapRequest */
    uint16_t length;           /* (24 + pad4(reason_len)) / 4 */
    uint32_t cap_id;           /* xstans_cap_id_t (1..6) */
    uint32_t flags;            /* XSTANS_CAP_FLAG_* */
    uint16_t reason_len;       /* bytes of UTF-8 reason immediately following header */
    uint16_t pad0;
    uint64_t target_object_id; /* window/output ID, 0 for global */
} xXstansCapRequestReq;
_Static_assert(sizeof(xXstansCapRequestReq) == 24, "CapRequestReq size");

typedef struct {
    uint8_t  type;          /* X_Reply (1) */
    uint8_t  status;        /* XSTANS_CAP_STATUS_{DENIED,GRANTED,PENDING} */
    uint16_t sequenceNumber;
    uint32_t length;        /* 0 */
    uint32_t request_id;    /* non-zero when status == PENDING */
    uint32_t cap_id;
    uint64_t target_object_id;
    uint32_t pad0;
    uint32_t pad1;
} xXstansCapRequestReply;
_Static_assert(sizeof(xXstansCapRequestReply) == 32, "CapRequestReply size");

/* ---------- 3. RevokeSelf ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType; /* X_XstansCapRevokeSelf */
    uint16_t length;        /* 4 (16 bytes) */
    uint32_t cap_id;
    uint64_t target_object_id;
} xXstansCapRevokeSelfReq;
_Static_assert(sizeof(xXstansCapRevokeSelfReq) == 16, "CapRevokeSelfReq size");

/* ---------- 4. ShareObject (Single-Step Owner Opt-In) ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType; /* X_XstansCapShareObject */
    uint16_t length;        /* 6 (24 bytes) */
    uint32_t cap_id;        /* display.introspect | display.capture | selection.bridge */
    uint32_t peer_pid;      /* recipient OS PID */
    uint32_t object_id;     /* window/resource XID owned by caller */
    uint64_t ttl_ms;        /* 0 = until window destroy or peer disconnect */
} xXstansCapShareObjectReq;
_Static_assert(sizeof(xXstansCapShareObjectReq) == 24, "CapShareObjectReq size");

/* ---------- 5. GrantPeer (Privileged Supervisor / WM) ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType; /* X_XstansCapGrantPeer */
    uint16_t length;        /* 8 (32 bytes) */
    uint32_t cap_id;
    uint32_t peer_pid;
    uint8_t  grant;         /* 1 = grant, 0 = revoke */
    uint8_t  pad0;
    uint16_t pad1;
    uint64_t target_object_id;
    uint64_t ttl_ms;        /* 0 = session lifetime */
} xXstansCapGrantPeerReq;
_Static_assert(sizeof(xXstansCapGrantPeerReq) == 32, "CapGrantPeerReq size");

/* ---------- 6. SelectInput ---------- */

typedef struct {
    uint8_t  reqType;
    uint8_t  xstansReqType; /* X_XstansCapSelectInput */
    uint16_t length;        /* 2 (8 bytes) */
    uint8_t  enable;        /* 1 = subscribe, 0 = unsubscribe */
    uint8_t  pad0;
    uint16_t pad1;
} xXstansCapSelectInputReq;
_Static_assert(sizeof(xXstansCapSelectInputReq) == 8, "CapSelectInputReq size");

/* ---------- Event: XstansCapChangedNotify ---------- */

typedef struct {
    uint8_t  type;          /* eventBase + XstansCapChanged */
    uint8_t  status;        /* XSTANS_CAP_STATUS_* */
    uint16_t sequenceNumber;
    uint32_t request_id;
    uint32_t cap_id;
    uint32_t pad0;
    uint64_t target_object_id;
    uint32_t pad1;
    uint32_t pad2;
} xXstansCapChangedEvent;
_Static_assert(sizeof(xXstansCapChangedEvent) == 32, "CapChangedEvent size");
