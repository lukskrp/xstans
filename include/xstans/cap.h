/* SPDX-License-Identifier: MIT
 *
 * xstans-cap C17 <-> Rust staticlib C-ABI seam (ADR-003).
 *
 * Default-isolated capability broker: every client starts with zero
 * cross-client display authority; privileged operations require an explicit
 * capability grant scoped by kernel-verified PID and optional object ID.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define XSTANS_CAP_ABI_VERSION 1u

typedef struct xstans_cap_broker xstans_cap_broker_t;

typedef struct {
    uint32_t    client_uid;
    uint32_t    client_pid;
    const char *cgroup_path;      /* Linux cgroup v2 path, nullable */
    const char *capability;       /* e.g. "display.capture", "input.hotkey" */
    uint64_t    target_object_id; /* window/output handle, 0 if global */
} xstans_cap_request_t;

typedef enum {
    XSTANS_CAP_DENY  = 0,
    XSTANS_CAP_ALLOW = 1,
    XSTANS_CAP_ASK   = 2,
} xstans_cap_verdict_t;

uint32_t             xstans_cap_abi_version(void);
xstans_cap_broker_t *xstans_cap_broker_new(const char *policy_path);
void                 xstans_cap_broker_free(xstans_cap_broker_t *broker);
xstans_cap_verdict_t xstans_cap_check(xstans_cap_broker_t *broker,
                                      const xstans_cap_request_t *req);
bool                 xstans_cap_grant_client(xstans_cap_broker_t *broker,
                                             uint32_t client_pid,
                                             const char *capability,
                                             uint64_t target_object_id);
void                 xstans_cap_revoke_client(xstans_cap_broker_t *broker,
                                              uint32_t client_pid);
