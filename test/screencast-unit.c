/* SPDX-License-Identifier: MIT
 *
 * Live integration test for xstans-screencast (Phase 9 Wave 9D).
 * Compiled strictly against xstans_public_inc (zero private Xorg headers).
 *
 * Usage:
 *   screencast-unit <path/to/xstans-screencast> [--expect-denied]
 *
 * Modes:
 *   - default (with screencast-allow-policy.conf):
 *       1. xstans-screencast --list-sources exits 0 (display.introspect).
 *       2. xstans-screencast --probe-cap exits 0 (display.capture WITHOUT
 *          window.manage).
 *       3. xstans-screencast --capture-once exits 0 on root and on a mapped
 *          foreign client window (--window <xid>).
 *       4. After screencast-unit acquires XSTANS-LOCK, both --probe-cap and
 *          --capture-once fail closed with exit code 3 (LOCKED).
 *       5. After screencast-unit unlocks XSTANS-LOCK, --capture-once succeeds
 *          (exit 0) again.
 *   - --expect-denied (under -cap-mode enforce with no grants):
 *       1. xstans-screencast --probe-cap fails closed with exit code 2 (DENIED).
 *       2. xstans-screencast --capture-once fails closed with exit code 2.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "xstans/lock_proto.h"

static void
write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        assert(n > 0);
        p += (size_t) n;
        len -= (size_t) n;
    }
}

static void
read_all(int fd, void *buf, size_t len)
{
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = read(fd, p, len);
        assert(n > 0);
        p += (size_t) n;
        len -= (size_t) n;
    }
}

static int
connect_display(void)
{
    const char *disp = getenv("DISPLAY");
    assert(disp != NULL && disp[0] == ':');
    int dnum = atoi(disp + 1);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/.X11-unix/X%d", dnum);
    assert(connect(fd, (struct sockaddr *) &addr, sizeof(addr)) == 0);
    return fd;
}

static void
x11_handshake(int fd, uint32_t *out_root, uint32_t *out_rid_base)
{
    uint16_t endian_test = 1;
    uint8_t byte_order = (*(uint8_t *) &endian_test) ? 'l' : 'B';
    struct {
        uint8_t  byteOrder;
        uint8_t  pad0;
        uint16_t majorVersion;
        uint16_t minorVersion;
        uint16_t nbytesAuthProto;
        uint16_t nbytesAuthString;
        uint16_t pad1;
    } prefix = { byte_order, 0, 11, 0, 0, 0, 0 };
    write_all(fd, &prefix, sizeof(prefix));

    uint8_t hdr[8];
    read_all(fd, hdr, sizeof(hdr));
    assert(hdr[0] == 1);
    uint16_t extra_words = 0;
    memcpy(&extra_words, hdr + 6, 2);

    size_t extra_bytes = (size_t) extra_words * 4u;
    uint8_t *body = malloc(extra_bytes);
    assert(body != NULL);
    read_all(fd, body, extra_bytes);

    uint32_t rid_base = 0;
    uint16_t vendor_len = 0;
    uint8_t num_formats = 0;
    memcpy(&rid_base, body + 4, 4);
    memcpy(&vendor_len, body + 16, 2);
    num_formats = body[21];

    size_t vendor_padded = ((size_t) vendor_len + 3u) & ~3u;
    size_t screen_off = 32u + vendor_padded + (size_t) num_formats * 8u;
    assert(screen_off + 4u <= extra_bytes);

    uint32_t root = 0;
    memcpy(&root, body + screen_off, 4);
    free(body);

    *out_root = root;
    *out_rid_base = rid_base;
}

static bool
query_extension(int fd, const char *name, uint8_t *out_opcode)
{
    uint16_t nlen = (uint16_t) strlen(name);
    uint16_t pad = (uint16_t) ((4u - (nlen % 4u)) % 4u);
    uint16_t words = (uint16_t) (2u + (nlen + pad) / 4u);

    uint8_t req[64];
    memset(req, 0, sizeof(req));
    req[0] = 98; /* X_QueryExtension */
    memcpy(req + 2, &words, 2);
    memcpy(req + 4, &nlen, 2);
    memcpy(req + 8, name, nlen);
    write_all(fd, req, (size_t) words * 4u);

    uint8_t rep[32];
    read_all(fd, rep, 32);
    assert(rep[0] == 1);
    if (!rep[8])
        return false;
    *out_opcode = rep[9];
    return true;
}

static void
create_and_map_window(int fd, uint32_t wid, uint32_t parent)
{
    struct {
        uint8_t  opcode;
        uint8_t  depth;
        uint16_t length;
        uint32_t wid;
        uint32_t parent;
        int16_t  x;
        int16_t  y;
        uint16_t width;
        uint16_t height;
        uint16_t border_width;
        uint16_t klass;
        uint32_t visual;
        uint32_t value_mask;
    } cw = {
        .opcode = 1, /* X_CreateWindow */
        .depth = 0,  /* CopyFromParent */
        .length = 8,
        .wid = wid,
        .parent = parent,
        .x = 0,
        .y = 0,
        .width = 128,
        .height = 128,
        .border_width = 0,
        .klass = 1,  /* InputOutput */
        .visual = 0, /* CopyFromParent */
        .value_mask = 0,
    };
    write_all(fd, &cw, sizeof(cw));

    struct {
        uint8_t  opcode;
        uint8_t  pad;
        uint16_t length;
        uint32_t wid;
    } mw = { 8, 0, 2, wid }; /* X_MapWindow */
    write_all(fd, &mw, sizeof(mw));
}

static uint8_t
lock_query_state(int fd, uint8_t lock_op)
{
    xXstansLockQueryStateReq req = xstans_lock_req_query_state(lock_op);
    write_all(fd, &req, sizeof(req));

    xXstansLockQueryStateReply rep;
    read_all(fd, &rep, sizeof(rep));
    assert(rep.type == 1);
    return rep.lock_state;
}

static int
run_screencast(const char *exe, const char *arg1, const char *arg2, const char *arg3)
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        if (arg2 && arg3)
            execl(exe, "xstans-screencast", arg1, arg2, arg3, (char *) NULL);
        else if (arg2)
            execl(exe, "xstans-screencast", arg1, arg2, (char *) NULL);
        else
            execl(exe, "xstans-screencast", arg1, (char *) NULL);
        _exit(127);
    }

    int status = 0;
    pid_t w = waitpid(pid, &status, 0);
    assert(w == pid);
    if (!WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

int
main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "Usage: screencast-unit <xstans-screencast> [--expect-denied]\n");
        return 1;
    }

    const char *sc_exe = argv[1];
    bool expect_denied = (argc >= 3 && strcmp(argv[2], "--expect-denied") == 0);

    if (expect_denied) {
        int rc_probe = run_screencast(sc_exe, "--probe-cap", NULL, NULL);
        fprintf(stderr, "screencast-unit (deny): --probe-cap rc=%d\n", rc_probe);
        assert(rc_probe == 2);

        int rc_cap = run_screencast(sc_exe, "--capture-once", NULL, NULL);
        fprintf(stderr, "screencast-unit (deny): --capture-once rc=%d\n", rc_cap);
        assert(rc_cap == 2);

        fprintf(stderr, "screencast-unit: default-deny isolation PASS\n");
        return 0;
    }

    int fd = connect_display();
    uint32_t root = 0, rid_base = 0;
    x11_handshake(fd, &root, &rid_base);

    uint8_t lock_op = 0;
    assert(query_extension(fd, XSTANS_LOCK_EXT_NAME, &lock_op));

    uint32_t win = rid_base + 1u;
    create_and_map_window(fd, win, root);
    /* Sync server processing of CreateWindow + MapWindow. */
    assert(lock_query_state(fd, lock_op) == XSTANS_LOCK_STATE_UNLOCKED);

    /* 1. Enumerate outputs via XSTANS-DISPLAY (display.introspect). */
    int rc_list = run_screencast(sc_exe, "--list-sources", NULL, NULL);
    fprintf(stderr, "screencast-unit: --list-sources rc=%d\n", rc_list);
    assert(rc_list == 0);

    /* 2. Verify display.capture authorization WITHOUT window.manage. */
    int rc_probe = run_screencast(sc_exe, "--probe-cap", NULL, NULL);
    fprintf(stderr, "screencast-unit: --probe-cap rc=%d\n", rc_probe);
    assert(rc_probe == 0);

    /* 3. Capture root and foreign mapped window cleanly while unlocked. */
    int rc_root = run_screencast(sc_exe, "--capture-once", NULL, NULL);
    fprintf(stderr, "screencast-unit: --capture-once (root) rc=%d\n", rc_root);
    assert(rc_root == 0);

    char win_buf[32];
    snprintf(win_buf, sizeof(win_buf), "0x%x", win);
    int rc_win = run_screencast(sc_exe, "--capture-once", "--window", win_buf);
    fprintf(stderr, "screencast-unit: --capture-once (--window %s) rc=%d\n",
            win_buf, rc_win);
    assert(rc_win == 0);

    /* 4. Acquire XSTANS-LOCK and prove fail-closed screencast blocking (rc=3). */
    xXstansLockAcquireReq acq = xstans_lock_req_acquire(lock_op, win, 0);
    write_all(fd, &acq, sizeof(acq));
    assert(lock_query_state(fd, lock_op) == XSTANS_LOCK_STATE_LOCKED);

    int rc_locked_probe = run_screencast(sc_exe, "--probe-cap", NULL, NULL);
    fprintf(stderr, "screencast-unit: --probe-cap while LOCKED rc=%d\n", rc_locked_probe);
    assert(rc_locked_probe == 3);

    int rc_locked_cap = run_screencast(sc_exe, "--capture-once", NULL, NULL);
    fprintf(stderr, "screencast-unit: --capture-once while LOCKED rc=%d\n", rc_locked_cap);
    assert(rc_locked_cap == 3);

    /* 5. Unlock XSTANS-LOCK and verify screencast recovers cleanly (rc=0). */
    xXstansLockUnlockReq unl = xstans_lock_req_unlock(lock_op, 0);
    write_all(fd, &unl, sizeof(unl));
    assert(lock_query_state(fd, lock_op) == XSTANS_LOCK_STATE_UNLOCKED);

    int rc_after = run_screencast(sc_exe, "--capture-once", NULL, NULL);
    fprintf(stderr, "screencast-unit: --capture-once after UNLOCK rc=%d\n", rc_after);
    assert(rc_after == 0);

    close(fd);
    fprintf(stderr, "screencast-unit: allow + least-privilege + XSTANS-LOCK fail-closed PASS\n");
    return 0;
}
