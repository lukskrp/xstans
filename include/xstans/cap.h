/* SPDX-License-Identifier: MIT
 *
 * xstans-cap C17 <-> Rust staticlib C-ABI seam (ADR-003, Phase 4 ABI v2).
 *
 * Default-isolated capability broker: every client starts with zero
 * cross-client display authority; privileged operations require an explicit
 * capability grant or matching policy rule scoped by kernel-verified PID,
 * Linux cgroup v2 path, executable path, and optional object ID.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XSTANS_CAP_ABI_VERSION 3u

typedef struct xstans_cap_broker xstans_cap_broker_t;

typedef enum {
    XSTANS_CAP_ID_NONE               = 0,
    XSTANS_CAP_ID_WINDOW_MANAGE      = 1,
    XSTANS_CAP_ID_DISPLAY_INTROSPECT = 2,
    XSTANS_CAP_ID_DISPLAY_CAPTURE    = 3,
    XSTANS_CAP_ID_INPUT_HOTKEY       = 4,
    XSTANS_CAP_ID_INPUT_INJECT       = 5,
    XSTANS_CAP_ID_SELECTION_BRIDGE   = 6,
    XSTANS_CAP_ID_DISPLAY_CONFIGURE  = 7,
    XSTANS_CAP_ID_SESSION_LOCK       = 8,
    XSTANS_CAP_ID_MAX                = 8,
} xstans_cap_id_t;

typedef enum {
    XSTANS_CAP_MODE_DISABLED   = 0,
    XSTANS_CAP_MODE_PERMISSIVE = 1,
    XSTANS_CAP_MODE_ENFORCE    = 2,
} xstans_cap_mode_t;

typedef enum {
    XSTANS_CAP_DENY  = 0,
    XSTANS_CAP_ALLOW = 1,
    XSTANS_CAP_ASK   = 2,
} xstans_cap_verdict_t;

typedef enum {
    XSTANS_CAP_REASON_DEFAULT_DENY = 0,
    XSTANS_CAP_REASON_ACTIVE_GRANT = 1,
    XSTANS_CAP_REASON_POLICY_RULE  = 2,
    XSTANS_CAP_REASON_PERMISSIVE   = 3,
    XSTANS_CAP_REASON_DELEGATE     = 4,
    XSTANS_CAP_REASON_INVALID_REQ  = 5,
} xstans_cap_reason_t;

typedef struct {
    uint32_t    client_uid;
    uint32_t    client_pid;
    const char *cgroup_path;      /* Linux cgroup v2 path, nullable */
    const char *exe_path;         /* Resolved /proc/<pid>/exe path, nullable */
    const char *capability;       /* e.g. "display.capture", "input.hotkey" */
    uint64_t    target_object_id; /* window/output handle, 0 if global */
} xstans_cap_request_t;

typedef struct {
    uint32_t client_pid;
    uint32_t cap_id;
    uint64_t target_object_id;
    uint64_t expires_monotonic_ms; /* 0 = session lifetime */
} xstans_cap_grant_info_t;

typedef struct {
    uint64_t timestamp_ms;
    uint32_t client_uid;
    uint32_t client_pid;
    uint32_t cap_id;
    uint64_t target_object_id;
    uint8_t  verdict;             /* xstans_cap_verdict_t */
    uint8_t  reason;              /* xstans_cap_reason_t */
    uint16_t pad0;
} xstans_cap_audit_entry_t;

uint32_t             xstans_cap_abi_version(void);
const char          *xstans_cap_id_name(uint32_t cap_id);
uint32_t             xstans_cap_name_to_id(const char *name);

xstans_cap_broker_t *xstans_cap_broker_new(const char *policy_path);
void                 xstans_cap_broker_free(xstans_cap_broker_t *broker);
bool                 xstans_cap_broker_reload(xstans_cap_broker_t *broker);

xstans_cap_mode_t    xstans_cap_broker_mode(xstans_cap_broker_t *broker);
void                 xstans_cap_broker_set_mode(xstans_cap_broker_t *broker,
                                                xstans_cap_mode_t mode);
bool                 xstans_cap_broker_focused_selection(xstans_cap_broker_t *broker);
uint32_t             xstans_cap_broker_ask_timeout_ms(xstans_cap_broker_t *broker);
bool                 xstans_cap_broker_can_share_object(xstans_cap_broker_t *broker,
                                                        uint32_t client_uid,
                                                        const char *cgroup_path,
                                                        const char *exe_path);

xstans_cap_verdict_t xstans_cap_check(xstans_cap_broker_t *broker,
                                      const xstans_cap_request_t *req);

bool                 xstans_cap_grant_client(xstans_cap_broker_t *broker,
                                             uint32_t client_pid,
                                             const char *capability,
                                             uint64_t target_object_id);
bool                 xstans_cap_grant_client_ttl(xstans_cap_broker_t *broker,
                                                 uint32_t client_pid,
                                                 const char *capability,
                                                 uint64_t target_object_id,
                                                 uint64_t ttl_ms);
bool                 xstans_cap_revoke_grant(xstans_cap_broker_t *broker,
                                             uint32_t client_pid,
                                             const char *capability,
                                             uint64_t target_object_id);
void                 xstans_cap_revoke_client(xstans_cap_broker_t *broker,
                                              uint32_t client_pid);
void                 xstans_cap_revoke_object(xstans_cap_broker_t *broker,
                                              uint64_t target_object_id);
size_t               xstans_cap_list_grants(xstans_cap_broker_t *broker,
                                            uint32_t client_pid,
                                            xstans_cap_grant_info_t *out,
                                            size_t max_entries);

void                 xstans_cap_audit_record(xstans_cap_broker_t *broker,
                                             uint32_t client_uid,
                                             uint32_t client_pid,
                                             uint32_t cap_id,
                                             uint64_t target_object_id,
                                             xstans_cap_verdict_t verdict,
                                             xstans_cap_reason_t reason);
size_t               xstans_cap_audit_read(xstans_cap_broker_t *broker,
                                           xstans_cap_audit_entry_t *out,
                                           size_t max_entries);
