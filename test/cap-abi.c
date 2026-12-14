/* SPDX-License-Identifier: MIT
 *
 * C17 <-> Rust staticlib C-ABI verification test for xstans-cap (Wave 2E).
 * Exercises the exact same test suite against both -Dcap_rust=true (Rust)
 * and -Dcap_rust=false (C17 stub fallback).
 */
#define _GNU_SOURCE

#include <assert.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#include "xstans/cap.h"
#include "xstans/client.h"

static void
test_abi_and_null_safety(void)
{
    assert(xstans_cap_abi_version() == XSTANS_CAP_ABI_VERSION);

    /* Null broker & null request always fail closed to DENY */
    assert(xstans_cap_check(NULL, NULL) == XSTANS_CAP_DENY);
    assert(xstans_cap_grant_client(NULL, 100, "display.capture", 0) == false);
    xstans_cap_revoke_client(NULL, 100);
    xstans_cap_broker_free(NULL);

    xstans_cap_broker_t *broker = xstans_cap_broker_new(NULL);
    assert(broker != NULL);
    assert(xstans_cap_check(broker, NULL) == XSTANS_CAP_DENY);

    xstans_cap_request_t bad_req = {
        .client_uid = 1000,
        .client_pid = 100,
        .cgroup_path = NULL,
        .capability = NULL,
        .target_object_id = 0,
    };
    assert(xstans_cap_check(broker, &bad_req) == XSTANS_CAP_DENY);

    /* Unknown capability is rejected on both grant and check */
    assert(xstans_cap_grant_client(broker, 100, "bogus.cap", 0) == false);
    bad_req.capability = "bogus.cap";
    assert(xstans_cap_check(broker, &bad_req) == XSTANS_CAP_DENY);

    /* Zero PID is rejected */
    assert(xstans_cap_grant_client(broker, 0, "display.capture", 0) == false);

    xstans_cap_broker_free(broker);
}

static void
test_default_deny_grant_scope_and_revoke(void)
{
    static const char *const canonical_caps[] = {
        "window.manage",
        "display.introspect",
        "display.capture",
        "input.hotkey",
        "input.inject",
        "selection.bridge",
    };

    xstans_cap_broker_t *broker = xstans_cap_broker_new("/etc/xstans/policy.conf");
    assert(broker != NULL);

    /* All canonical capabilities default-deny before any explicit grant */
    for (size_t i = 0; i < sizeof(canonical_caps) / sizeof(canonical_caps[0]); i++) {
        xstans_cap_request_t req = {
            .client_uid = 1000,
            .client_pid = 4242,
            .cgroup_path = "/user.slice/user-1000.slice/session-1.scope",
            .capability = canonical_caps[i],
            .target_object_id = 0x100,
        };
        assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);
    }

    /* Scoped grant (target_object_id == 0x42) allows only matching target & PID */
    assert(xstans_cap_grant_client(broker, 4242, "display.capture", 0x42) == true);

    xstans_cap_request_t req = {
        .client_uid = 1000,
        .client_pid = 4242,
        .cgroup_path = "/user.slice/user-1000.slice/app.scope",
        .capability = "display.capture",
        .target_object_id = 0x42,
    };
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    req.target_object_id = 0x99;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    req.target_object_id = 0;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    req.target_object_id = 0x42;
    req.client_pid = 9999;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    /* Global grant (target_object_id == 0) allows any target for that capability */
    assert(xstans_cap_grant_client(broker, 9999, "input.hotkey", 0) == true);
    req.client_pid = 9999;
    req.capability = "input.hotkey";
    req.target_object_id = 0x777;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    /* Other capabilities for PID 9999 remain denied */
    req.capability = "input.inject";
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    /* Revoke PID 4242 immediately; PID 9999 remains unaffected */
    xstans_cap_revoke_client(broker, 4242);
    req.client_pid = 4242;
    req.capability = "display.capture";
    req.target_object_id = 0x42;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    req.client_pid = 9999;
    req.capability = "input.hotkey";
    req.target_object_id = 0x777;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    xstans_cap_broker_free(broker);
}

static void
test_peercred_client_integration(void)
{
    int sv[2] = { -1, -1 };
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    xstans_client_t *client = xstans_client_new(7);
    assert(client != NULL);
    assert(xstans_client_populate_peercred(client, sv[0]) == true);

    xstans_cap_broker_t *broker = xstans_cap_broker_new(NULL);
    assert(broker != NULL);

    xstans_cap_request_t req = {
        .client_uid = (uint32_t) xstans_client_uid(client),
        .client_pid = (uint32_t) xstans_client_pid(client),
        .cgroup_path = xstans_client_cgroup_path(client),
        .capability = "selection.bridge",
        .target_object_id = 12,
    };

    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);
    assert(xstans_cap_grant_client(broker, req.client_pid, "selection.bridge", 12) == true);
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    /* Simulate disconnect revocation */
    xstans_cap_revoke_client(broker, (uint32_t) xstans_client_pid(client));
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    xstans_cap_broker_free(broker);
    xstans_client_free(client);
    close(sv[0]);
    close(sv[1]);
}

int
main(void)
{
    test_abi_and_null_safety();
    test_default_deny_grant_scope_and_revoke();
    test_peercred_client_integration();
    printf("xstans:cap-abi: all assertions passed (ABI v%u)\n", xstans_cap_abi_version());
    return 0;
}
