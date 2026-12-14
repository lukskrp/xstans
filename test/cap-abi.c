/* SPDX-License-Identifier: MIT
 *
 * C17 <-> Rust staticlib C-ABI v3 verification test for xstans-cap (Waves 4A & 6A).
 * Exercises the exact same test suite against both -Dcap_rust=true (Rust)
 * and -Dcap_rust=false (C17 stub fallback).
 */
#define _GNU_SOURCE

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "xstans/cap.h"
#include "xstans/client.h"

static void
test_abi_and_null_safety(void)
{
    assert(xstans_cap_abi_version() == XSTANS_CAP_ABI_VERSION);
    assert(XSTANS_CAP_ABI_VERSION == 3u);
    assert(XSTANS_CAP_ID_MAX == 8u);

    for (uint32_t id = 1u; id <= XSTANS_CAP_ID_MAX; id++) {
        const char *name = xstans_cap_id_name(id);
        assert(name != NULL);
        assert(xstans_cap_name_to_id(name) == id);
    }
    assert(xstans_cap_id_name(0) == NULL);
    assert(xstans_cap_id_name(99) == NULL);
    assert(xstans_cap_name_to_id(NULL) == 0);
    assert(xstans_cap_name_to_id("bogus.cap") == 0);

    /* Null broker & null request always fail closed to DENY */
    assert(xstans_cap_check(NULL, NULL) == XSTANS_CAP_DENY);
    assert(xstans_cap_grant_client(NULL, 100, "display.capture", 0) == false);
    assert(xstans_cap_revoke_grant(NULL, 100, "display.capture", 0) == false);
    xstans_cap_revoke_client(NULL, 100);
    xstans_cap_revoke_object(NULL, 0x42);
    xstans_cap_broker_free(NULL);

    xstans_cap_broker_t *broker = xstans_cap_broker_new(NULL);
    assert(broker != NULL);
    assert(xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_ENFORCE);
    assert(xstans_cap_broker_focused_selection(broker) == true);
    assert(xstans_cap_broker_ask_timeout_ms(broker) == 5000u);
    assert(xstans_cap_check(broker, NULL) == XSTANS_CAP_DENY);

    xstans_cap_request_t bad_req = {
        .client_uid = 1000,
        .client_pid = 100,
        .cgroup_path = NULL,
        .exe_path = NULL,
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

    /* Mode override */
    xstans_cap_broker_set_mode(broker, XSTANS_CAP_MODE_PERMISSIVE);
    assert(xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_PERMISSIVE);
    xstans_cap_broker_set_mode(broker, XSTANS_CAP_MODE_DISABLED);
    assert(xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_DISABLED);

    xstans_cap_broker_free(broker);
}

static void
test_default_deny_grant_scope_ttl_and_revoke(void)
{
    static const char *const canonical_caps[] = {
        "window.manage",
        "display.introspect",
        "display.capture",
        "input.hotkey",
        "input.inject",
        "selection.bridge",
        "display.configure",
        "session.lock",
    };

    xstans_cap_broker_t *broker = xstans_cap_broker_new("/nonexistent/xstans-policy.conf");
    assert(broker != NULL);
    assert(xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_ENFORCE);

    for (size_t i = 0; i < sizeof(canonical_caps) / sizeof(canonical_caps[0]); i++) {
        xstans_cap_request_t req = {
            .client_uid = 1000,
            .client_pid = 4242,
            .cgroup_path = "/user.slice/user-1000.slice/session-1.scope",
            .exe_path = "/usr/bin/app",
            .capability = canonical_caps[i],
            .target_object_id = 0x100,
        };
        assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);
    }

    /* Scoped grant (target_object_id == 0x42) allows only matching target & PID */
    assert(xstans_cap_grant_client(broker, 4242, "display.capture", 0x42) == true);
    assert(xstans_cap_grant_client(broker, 5555, "display.capture", 0x42) == true);

    xstans_cap_request_t req = {
        .client_uid = 1000,
        .client_pid = 4242,
        .cgroup_path = "/user.slice/user-1000.slice/app.scope",
        .exe_path = "/usr/bin/app",
        .capability = "display.capture",
        .target_object_id = 0x42,
    };
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    req.target_object_id = 0x99;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    /* Object revocation removes 0x42 across ALL PIDs */
    assert(xstans_cap_grant_client(broker, 5555, "input.hotkey", 0) == true);
    xstans_cap_revoke_object(broker, 0x42);

    req.client_pid = 4242;
    req.target_object_id = 0x42;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);
    req.client_pid = 5555;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    /* Global grant on PID 5555 survived object revocation */
    req.capability = "input.hotkey";
    req.target_object_id = 0x777;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    /* List grants + fine-grained revoke_grant */
    xstans_cap_grant_info_t list[4];
    assert(xstans_cap_list_grants(broker, 5555, list, 4) == 1);
    assert(list[0].cap_id == XSTANS_CAP_ID_INPUT_HOTKEY);
    assert(list[0].target_object_id == 0);
    assert(list[0].expires_monotonic_ms == 0);

    assert(xstans_cap_revoke_grant(broker, 5555, "input.hotkey", 0) == true);
    assert(xstans_cap_revoke_grant(broker, 5555, "input.hotkey", 0) == false);
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    /* Short TTL grant expires cleanly */
    assert(xstans_cap_grant_client_ttl(broker, 4242, "display.introspect", 0, 30) == true);
    req.client_pid = 4242;
    req.capability = "display.introspect";
    req.target_object_id = 0x10;
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);
    usleep(60000); /* 60 ms > 30 ms TTL */
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    /* Audit ring captured decisions */
    xstans_cap_audit_entry_t audit[32];
    size_t n_audit = xstans_cap_audit_read(broker, audit, 32);
    assert(n_audit >= 10);
    assert(audit[n_audit - 1].cap_id == XSTANS_CAP_ID_DISPLAY_INTROSPECT);
    assert(audit[n_audit - 1].verdict == XSTANS_CAP_DENY);

    xstans_cap_broker_free(broker);
}

static void
test_policy_file_and_hot_reload(void)
{
    char tmpl[] = "/tmp/xstans-cap-policy-XXXXXX";
    int fd = mkstemp(tmpl);
    assert(fd >= 0);

    const char *policy_v1 =
        "# xstans-cap test policy\n"
        "[defaults]\n"
        "mode = enforce\n"
        "focused_selection = false\n"
        "ask_timeout_ms = 2200\n"
        "allow_share_object = true\n"
        "\n"
        "[[rule]]\n"
        "exe_basename = ocimum-wm\n"
        "capability = window.manage\n"
        "verdict = allow\n"
        "\n"
        "[[rule]]\n"
        "cgroup_prefix = /system.slice/starah-\n"
        "capability = *\n"
        "verdict = ask\n"
        "allow_share_object = false\n"
        "\n"
        "[[rule]]\n"
        "uid = 1000\n"
        "capability = display.capture\n"
        "verdict = ask\n";

    ssize_t w = write(fd, policy_v1, strlen(policy_v1));
    assert(w == (ssize_t) strlen(policy_v1));
    close(fd);

    xstans_cap_broker_t *broker = xstans_cap_broker_new(tmpl);
    assert(broker != NULL);
    assert(xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_ENFORCE);
    assert(xstans_cap_broker_focused_selection(broker) == false);
    assert(xstans_cap_broker_ask_timeout_ms(broker) == 2200u);

    /* WM binary matches exe_basename rule */
    xstans_cap_request_t wm_req = {
        .client_uid = 1000,
        .client_pid = 1111,
        .cgroup_path = "/user.slice/user-1000.slice/session.scope",
        .exe_path = "/nix/store/12345-ocimum/bin/ocimum-wm",
        .capability = "window.manage",
        .target_object_id = 0,
    };
    assert(xstans_cap_check(broker, &wm_req) == XSTANS_CAP_ALLOW);

    /* Starah sandbox matches cgroup_prefix -> ASK, and cannot ShareObject */
    xstans_cap_request_t starah_req = {
        .client_uid = 1000,
        .client_pid = 2222,
        .cgroup_path = "/system.slice/starah-assistant.service",
        .exe_path = "/usr/bin/python3",
        .capability = "input.inject",
        .target_object_id = 0,
    };
    assert(xstans_cap_check(broker, &starah_req) == XSTANS_CAP_ASK);
    assert(xstans_cap_broker_can_share_object(broker, 1000,
                                              starah_req.cgroup_path,
                                              starah_req.exe_path) == false);
    assert(xstans_cap_broker_can_share_object(broker, 1000,
                                              wm_req.cgroup_path,
                                              wm_req.exe_path) == true);

    /* UID 1000 display.capture -> ASK; UID 2000 -> DENY */
    xstans_cap_request_t cap_req = {
        .client_uid = 1000,
        .client_pid = 3333,
        .cgroup_path = "/user.slice/app.scope",
        .exe_path = "/usr/bin/screenshot",
        .capability = "display.capture",
        .target_object_id = 0,
    };
    assert(xstans_cap_check(broker, &cap_req) == XSTANS_CAP_ASK);
    cap_req.client_uid = 2000;
    assert(xstans_cap_check(broker, &cap_req) == XSTANS_CAP_DENY);

    /* Hot reload policy changing UID 2000 display.capture to allow */
    FILE *fp = fopen(tmpl, "w");
    assert(fp != NULL);
    fputs("[defaults]\nmode = permissive\n[[rule]]\nuid = 2000\ncapability = display.capture\nverdict = allow\n", fp);
    fclose(fp);

    assert(xstans_cap_broker_reload(broker) == true);
    assert(xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_PERMISSIVE);
    assert(xstans_cap_check(broker, &cap_req) == XSTANS_CAP_ALLOW);

    xstans_cap_broker_free(broker);
    unlink(tmpl);
}

static void
test_peercred_identity_integration(void)
{
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    xstans_client_t *client = xstans_client_new(1);
    assert(client != NULL);
    assert(xstans_client_populate_peercred(client, sv[0]) == true);
    assert(xstans_client_exe_path(client) != NULL);

    xstans_cap_broker_t *broker = xstans_cap_broker_new(NULL);
    assert(broker != NULL);

    xstans_cap_request_t req = {
        .client_uid = (uint32_t) xstans_client_uid(client),
        .client_pid = (uint32_t) xstans_client_pid(client),
        .cgroup_path = xstans_client_cgroup_path(client),
        .exe_path = xstans_client_exe_path(client),
        .capability = "window.manage",
        .target_object_id = 0,
    };
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_DENY);

    assert(xstans_cap_grant_client(broker, req.client_pid, "window.manage", 0) == true);
    assert(xstans_cap_check(broker, &req) == XSTANS_CAP_ALLOW);

    xstans_cap_revoke_client(broker, req.client_pid);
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
    test_default_deny_grant_scope_ttl_and_revoke();
    test_policy_file_and_hot_reload();
    test_peercred_identity_integration();
    printf("xstans:cap-abi: all ABI v2 assertions passed\n");
    return 0;
}
