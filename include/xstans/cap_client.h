/* SPDX-License-Identifier: MIT
 *
 * Zero-dependency client request builders for XSTANS-CAP v1.0.
 * Pure C17 public header (no Xlib/XCB/server private headers required).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xstans/cap.h"
#include "xstans/cap_proto.h"

static inline size_t
xstans_cap_pad4(size_t n)
{
    return (n + 3u) & ~(size_t) 3u;
}

static inline xXstansCapQueryVersionReq
xstans_cap_req_query_version(uint8_t major_opcode)
{
    return (xXstansCapQueryVersionReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapQueryVersion,
        .length = sizeof(xXstansCapQueryVersionReq) / 4u,
        .client_major = XSTANS_CAP_MAJOR_VERSION,
        .client_minor = XSTANS_CAP_MINOR_VERSION,
    };
}

static inline xXstansCapQuerySelfReq
xstans_cap_req_query_self(uint8_t major_opcode)
{
    return (xXstansCapQuerySelfReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapQuerySelf,
        .length = sizeof(xXstansCapQuerySelfReq) / 4u,
    };
}

static inline xXstansCapRequestReq
xstans_cap_req_request(uint8_t major_opcode,
                       uint32_t cap_id,
                       uint32_t flags,
                       uint64_t target_object_id,
                       uint16_t reason_len)
{
    size_t padded = xstans_cap_pad4((size_t) reason_len);
    return (xXstansCapRequestReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapRequest,
        .length = (uint16_t) ((sizeof(xXstansCapRequestReq) + padded) / 4u),
        .cap_id = cap_id,
        .flags = flags,
        .target_object_id = target_object_id,
        .reason_len = reason_len,
        .pad0 = 0,
    };
}

static inline xXstansCapRevokeSelfReq
xstans_cap_req_revoke_self(uint8_t major_opcode,
                           uint32_t cap_id,
                           uint64_t target_object_id)
{
    return (xXstansCapRevokeSelfReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapRevokeSelf,
        .length = sizeof(xXstansCapRevokeSelfReq) / 4u,
        .cap_id = cap_id,
        .target_object_id = target_object_id,
    };
}

static inline xXstansCapShareObjectReq
xstans_cap_req_share_object(uint8_t major_opcode,
                            uint32_t cap_id,
                            uint32_t peer_pid,
                            uint32_t object_id,
                            uint64_t ttl_ms)
{
    return (xXstansCapShareObjectReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapShareObject,
        .length = sizeof(xXstansCapShareObjectReq) / 4u,
        .cap_id = cap_id,
        .peer_pid = peer_pid,
        .object_id = object_id,
        .ttl_ms = ttl_ms,
    };
}

static inline xXstansCapGrantPeerReq
xstans_cap_req_grant_peer(uint8_t major_opcode,
                          uint32_t cap_id,
                          uint32_t peer_pid,
                          bool grant,
                          uint64_t target_object_id,
                          uint64_t ttl_ms)
{
    return (xXstansCapGrantPeerReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapGrantPeer,
        .length = sizeof(xXstansCapGrantPeerReq) / 4u,
        .cap_id = cap_id,
        .peer_pid = peer_pid,
        .grant = grant ? 1u : 0u,
        .pad0 = 0,
        .pad1 = 0,
        .target_object_id = target_object_id,
        .ttl_ms = ttl_ms,
    };
}

static inline xXstansCapSelectInputReq
xstans_cap_req_select_input(uint8_t major_opcode, bool enable)
{
    return (xXstansCapSelectInputReq) {
        .reqType = major_opcode,
        .xstansReqType = X_XstansCapSelectInput,
        .length = sizeof(xXstansCapSelectInputReq) / 4u,
        .enable = enable ? 1u : 0u,
        .pad0 = 0,
        .pad1 = 0,
    };
}
