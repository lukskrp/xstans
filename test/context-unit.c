/* SPDX-License-Identifier: MIT
 *
 * Unit tests for xstans C17 context handles (include/xstans/{client,output,surface}.h).
 * Compiled strictly against xstans_public_inc and linked only against xstans_core_ctx.
 */
#define _GNU_SOURCE

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "xstans/client.h"
#include "xstans/output.h"
#include "xstans/surface.h"

static void
test_output_handle(void)
{
    xstans_output_t out;
    xstans_output_init(&out, 7, "DP-1");
    assert(out.id == 7);
    assert(strcmp(out.name, "DP-1") == 0);
    assert(xstans_output_scale(&out) == 1.0);
    assert(out.scale_120 == XSTANS_SCALE_DENOM);
    assert(out.color_state == &out.color);
    assert(out.color.primaries == XSTANS_PRIMARIES_SRGB);

    xstans_output_set_geometry(&out, 1920, 0, 2560, 1440, 3840, 2160);
    assert(out.logical_x == 1920);
    assert(out.logical_width == 2560);
    assert(out.physical_width == 3840);

    xstans_output_set_scale(&out, 1.5);
    assert(xstans_output_scale(&out) == 1.5);

    /* Non-positive scale clamps safely back to 1.0 */
    xstans_output_set_scale(&out, 0.0);
    assert(xstans_output_scale(&out) == 1.0);
    xstans_output_set_scale(&out, -2.0);
    assert(xstans_output_scale(&out) == 1.0);
}

static void
test_surface_handle(void)
{
    xstans_surface_t surf;
    xstans_surface_init(&surf, 0x10042ULL, 3);
    assert(surf.id == 0x10042ULL);
    assert(surf.owner_client_id == 3);
    assert(xstans_surface_scale(&surf) == 1.0);
    assert(surf.color_state == &surf.committed.color);
    assert(surf.committed.color.primaries == XSTANS_PRIMARIES_SRGB);

    xstans_surface_set_geometry(&surf, 100, 200, 800, 600, 1600, 1200);
    assert(surf.x == 100);
    assert(surf.y == 200);
    assert(surf.logical_width == 800);
    assert(surf.buffer_width == 1600);

    xstans_surface_set_scale(&surf, 2.0);
    assert(xstans_surface_scale(&surf) == 2.0);
}

static void
test_cgroup_v2_parser(void)
{
    char *p;

    /* Pure cgroup v2 unified hierarchy */
    p = xstans_parse_cgroup_v2("0::/user.slice/user-1000.slice/session-1.scope\n");
    assert(p != NULL);
    assert(strcmp(p, "/user.slice/user-1000.slice/session-1.scope") == 0);
    free(p);

    /* Hybrid v1 + v2 */
    p = xstans_parse_cgroup_v2(
        "12:pids:/user.slice\n"
        "5:memory:/user.slice\n"
        "0::/user.slice/app-firefox.scope\r\n"
    );
    assert(p != NULL);
    assert(strcmp(p, "/user.slice/app-firefox.scope") == 0);
    free(p);

    /* Root cgroup */
    p = xstans_parse_cgroup_v2("0::/");
    assert(p != NULL);
    assert(strcmp(p, "/") == 0);
    free(p);

    /* Legacy v1-only or malformed inputs return NULL */
    assert(xstans_parse_cgroup_v2("1:name=systemd:/foo\n") == NULL);
    assert(xstans_parse_cgroup_v2("0::\n") == NULL);
    assert(xstans_parse_cgroup_v2("") == NULL);
    assert(xstans_parse_cgroup_v2(NULL) == NULL);

    /* Live /proc/<self>/cgroup read */
    p = xstans_read_cgroup_v2_path(getpid());
    if (p != NULL) {
        assert(p[0] == '/');
        free(p);
    }
    assert(xstans_read_cgroup_v2_path(0) == NULL);
    assert(xstans_read_cgroup_v2_path(-1) == NULL);
}

static void
test_client_peercred(void)
{
    int sv[2] = { -1, -1 };
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    xstans_client_t *client = xstans_client_new(42);
    assert(client != NULL);
    assert(xstans_client_id(client) == 42);
    assert(!xstans_client_has_peercred(client));
    assert(xstans_client_pid(client) == -1);

    assert(xstans_client_populate_peercred(client, sv[0]) == true);
    assert(xstans_client_has_peercred(client) == true);
    assert(xstans_client_pid(client) == getpid());
    assert(xstans_client_uid(client) == getuid());
    assert(xstans_client_gid(client) == getgid());
    assert(xstans_client_exe_path(client) != NULL);
    assert(xstans_client_exe_path(client)[0] == '/');

    /* Invalid fd fails gracefully without clobbering existing credentials */
    assert(xstans_client_populate_peercred(client, -1) == false);
    assert(xstans_client_pid(client) == getpid());

    xstans_client_free(client);
    close(sv[0]);
    close(sv[1]);
}

int
main(void)
{
    test_output_handle();
    test_surface_handle();
    test_cgroup_v2_parser();
    test_client_peercred();
    printf("xstans:context-unit: all assertions passed\n");
    return 0;
}
