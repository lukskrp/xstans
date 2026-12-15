/* SPDX-License-Identifier: MIT
 *
 * Multi-process adversarial & fail-closed test for XSTANS-LOCK v1.0
 * (Phase 8 Wave 8B). Compiled strictly against xstans_public_inc.
 *
 * Modes:
 *   - default (with lock-proto-policy.conf):
 *       1. QueryVersion == 1.0, initial QueryState == UNLOCKED, GetImage(root) OK.
 *       2. Child 1 acquires lock -> monitor receives LOCKED(ACQUIRED, child1_pid).
 *       3. Monitor's GetImage(root) is HARD-DENIED (BadAccess = 10) despite policy!
 *       4. Monitor cannot hijack LockAcquire or call LockUnlock (BadAccess = 10).
 *       5. SIGKILL Child 1 (locker crash!) -> server enters DEAD_LOCKED(LOCKER_CRASHED)
 *          with owner_pid == 0 and STILL hard-denies GetImage(root) & Unlock!
 *       6. Child 2 recovers from DEAD_LOCKED -> LOCKED(RECOVERED, child2_pid) ->
 *          calls Unlock -> UNLOCKED, and GetImage(root) succeeds again.
 *   - --expect-denied (default-deny enforce mode, no session.lock grant):
 *       Unprivileged LockAcquire is strictly rejected with BadAccess (10).
 */
#include <assert.h>
#include <poll.h>
#include <signal.h>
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
query_extension(int fd, const char *name, uint8_t *out_opcode, uint8_t *out_ev_base)
{
    uint16_t nlen = (uint16_t) strlen(name);
    uint16_t pad = (uint16_t) ((4u - (nlen % 4u)) % 4u);
    uint16_t words = (uint16_t) (2u + (nlen + pad) / 4u);

    uint8_t req[64];
    memset(req, 0, sizeof(req));
    req[0] = 98;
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
    *out_ev_base = rep[10];
    return true;
}

static void
create_window(int fd, uint32_t wid, uint32_t parent)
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
        uint16_t wclass;
        uint32_t visual;
        uint32_t value_mask;
    } cw = { 1, 0, 8, wid, parent, 0, 0, 100, 100, 0, 1, 0, 0 };
    write_all(fd, &cw, sizeof(cw));
}

static uint8_t
sync_and_get_error(int fd)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad;
        uint16_t length;
    } gf = { 43 /* GetInputFocus */, 0, 1 };
    write_all(fd, &gf, sizeof(gf));

    uint8_t err_code = 0;
    for (;;) {
        uint8_t pkt[32];
        read_all(fd, pkt, 32);
        if (pkt[0] == 0) {
            err_code = pkt[1];
            continue;
        }
        if (pkt[0] == 1)
            return err_code;
    }
}

/* Returns 0 on success, or X11 error code (e.g. 10 = BadAccess) on denial */
static uint8_t
try_get_image_root(int fd, uint32_t root)
{
    struct {
        uint8_t  opcode;
        uint8_t  format;
        uint16_t length;
        uint32_t drawable;
        int16_t  x;
        int16_t  y;
        uint16_t width;
        uint16_t height;
        uint32_t plane_mask;
    } gi = { 73 /* GetImage */, 2 /* ZPixmap */, 5, root, 0, 0, 1, 1, 0xffffffffu };
    write_all(fd, &gi, sizeof(gi));

    uint8_t pkt[32];
    read_all(fd, pkt, 32);
    if (pkt[0] == 0)
        return pkt[1];
    assert(pkt[0] == 1);
    uint32_t extra_words = 0;
    memcpy(&extra_words, pkt + 4, 4);
    if (extra_words > 0) {
        uint8_t *discard = malloc((size_t) extra_words * 4u);
        assert(discard != NULL);
        read_all(fd, discard, (size_t) extra_words * 4u);
        free(discard);
    }
    return 0;
}

static bool
wait_for_lock_event(int fd, uint8_t expected_type, xXstansLockStateChangedEvent *out_ev)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    for (int i = 0; i < 30; i++) {
        int rc = poll(&pfd, 1, 100);
        assert(rc >= 0);
        if (rc == 0)
            continue;
        uint8_t pkt[32];
        read_all(fd, pkt, 32);
        if ((pkt[0] & 0x7fu) == expected_type) {
            memcpy(out_ev, pkt, 32);
            return true;
        }
        assert(pkt[0] != 0);
    }
    return false;
}

static xXstansLockQueryStateReply
query_lock_state(int fd, uint8_t op)
{
    xXstansLockQueryStateReq qs = xstans_lock_req_query_state(op);
    write_all(fd, &qs, sizeof(qs));
    xXstansLockQueryStateReply rep;
    read_all(fd, &rep, sizeof(rep));
    assert(rep.type == 1);
    return rep;
}

int
main(int argc, char **argv)
{
    bool expect_denied = (argc > 1 && strcmp(argv[1], "--expect-denied") == 0);

    int fd = connect_display();
    uint32_t root = 0, rid = 0;
    x11_handshake(fd, &root, &rid);

    uint8_t op = 0, ev_base = 0;
    assert(query_extension(fd, XSTANS_LOCK_EXT_NAME, &op, &ev_base));

    /* 1. QueryVersion == 1.0 */
    xXstansLockQueryVersionReq qv = xstans_lock_req_query_version(op);
    write_all(fd, &qv, sizeof(qv));
    xXstansLockQueryVersionReply qvr;
    read_all(fd, &qvr, sizeof(qvr));
    assert(qvr.type == 1 && qvr.major_version == 1 && qvr.minor_version == 0);

    if (expect_denied) {
        uint32_t w = rid + 1u;
        create_window(fd, w, root);
        xXstansLockAcquireReq acq = xstans_lock_req_acquire(op, w, 0);
        write_all(fd, &acq, sizeof(acq));
        assert(sync_and_get_error(fd) == 10 /* BadAccess */);

        xXstansLockQueryStateReply st = query_lock_state(fd, op);
        assert(st.lock_state == XSTANS_LOCK_STATE_UNLOCKED);
        close(fd);
        printf("lock-proto-unit (--expect-denied): PASS (unprivileged LockAcquire -> BadAccess)\n");
        return 0;
    }

    /* Full fail-closed multi-process lifecycle */
    xXstansLockSelectInputReq si = xstans_lock_req_select_input(op, true);
    write_all(fd, &si, sizeof(si));
    assert(sync_and_get_error(fd) == 0);

    xXstansLockQueryStateReply st = query_lock_state(fd, op);
    assert(st.lock_state == XSTANS_LOCK_STATE_UNLOCKED && st.owner_pid == 0);
    /* Display capture succeeds while UNLOCKED */
    assert(try_get_image_root(fd, root) == 0);

    /* 2. Fork Child 1 (locker) -> acquires lock and sleeps until SIGKILL */
    pid_t child1 = fork();
    assert(child1 >= 0);
    if (child1 == 0) {
        close(fd);
        int cfd = connect_display();
        uint32_t croot = 0, crid = 0;
        x11_handshake(cfd, &croot, &crid);
        uint8_t cop = 0, cev = 0;
        assert(query_extension(cfd, XSTANS_LOCK_EXT_NAME, &cop, &cev));
        uint32_t lwin = crid + 1u;
        uint32_t lwin2 = crid + 2u;
        create_window(cfd, lwin, croot);
        create_window(cfd, lwin2, croot);
        xXstansLockAcquireReq acq = xstans_lock_req_acquire(cop, lwin, 0);
        write_all(cfd, &acq, sizeof(acq));
        assert(sync_and_get_error(cfd) == 0);
        /* Same-client multi-monitor re-acquire must succeed without losing lock */
        xXstansLockAcquireReq acq2 = xstans_lock_req_acquire(cop, lwin2, 0);
        write_all(cfd, &acq2, sizeof(acq2));
        assert(sync_and_get_error(cfd) == 0);
        for (;;)
            pause();
    }

    uint8_t ev_type = (uint8_t) (ev_base + XstansLockStateChanged);
    xXstansLockStateChangedEvent ev;
    assert(wait_for_lock_event(fd, ev_type, &ev));
    assert(ev.lock_state == XSTANS_LOCK_STATE_LOCKED);
    assert(ev.reason == XSTANS_LOCK_REASON_ACQUIRED);
    assert(ev.owner_pid == (uint32_t) child1);
    assert(ev.lock_window != 0u);
    /* Second multi-monitor acquire event from same lock owner */
    assert(wait_for_lock_event(fd, ev_type, &ev));
    assert(ev.lock_state == XSTANS_LOCK_STATE_LOCKED);
    assert(ev.reason == XSTANS_LOCK_REASON_ACQUIRED);
    assert(ev.owner_pid == (uint32_t) child1);
    assert(ev.lock_window != 0u);

    /* 3. While LOCKED, even display.capture-authorized monitor gets BadAccess on GetImage! */
    assert(try_get_image_root(fd, root) == 10 /* BadAccess */);

    /* 4. Monitor cannot hijack lock or unlock Child 1's lock */
    uint32_t hijack_win = rid + 1u;
    create_window(fd, hijack_win, root);
    xXstansLockAcquireReq hijack = xstans_lock_req_acquire(op, hijack_win, 0);
    write_all(fd, &hijack, sizeof(hijack));
    assert(sync_and_get_error(fd) == 10 /* BadAccess */);

    xXstansLockUnlockReq bad_ul = xstans_lock_req_unlock(op, 0);
    write_all(fd, &bad_ul, sizeof(bad_ul));
    assert(sync_and_get_error(fd) == 10 /* BadAccess */);

    /* 5. Crash Child 1 with SIGKILL -> server MUST fail-closed into DEAD_LOCKED! */
    assert(kill(child1, SIGKILL) == 0);
    int wstatus = 0;
    assert(waitpid(child1, &wstatus, 0) == child1);

    assert(wait_for_lock_event(fd, ev_type, &ev));
    assert(ev.lock_state == XSTANS_LOCK_STATE_DEAD_LOCKED);
    assert(ev.reason == XSTANS_LOCK_REASON_LOCKER_CRASHED);
    assert(ev.owner_pid == 0u && ev.lock_window == 0u);

    st = query_lock_state(fd, op);
    assert(st.lock_state == XSTANS_LOCK_STATE_DEAD_LOCKED);
    /* Still hard-denies capture AND direct unlock while DEAD_LOCKED! */
    assert(try_get_image_root(fd, root) == 10 /* BadAccess */);
    write_all(fd, &bad_ul, sizeof(bad_ul));
    assert(sync_and_get_error(fd) == 10 /* BadAccess */);

    /* 6. Fork Child 2 (recovery locker) -> takes over DEAD_LOCKED -> LOCKED -> UNLOCKED */
    pid_t child2 = fork();
    assert(child2 >= 0);
    if (child2 == 0) {
        close(fd);
        int cfd = connect_display();
        uint32_t croot = 0, crid = 0;
        x11_handshake(cfd, &croot, &crid);
        uint8_t cop = 0, cev = 0;
        assert(query_extension(cfd, XSTANS_LOCK_EXT_NAME, &cop, &cev));
        uint32_t rwin = crid + 1u;
        create_window(cfd, rwin, croot);
        xXstansLockAcquireReq acq = xstans_lock_req_acquire(cop, rwin, 0);
        write_all(cfd, &acq, sizeof(acq));
        assert(sync_and_get_error(cfd) == 0);

        xXstansLockUnlockReq ul = xstans_lock_req_unlock(cop, 0);
        write_all(cfd, &ul, sizeof(ul));
        assert(sync_and_get_error(cfd) == 0);
        close(cfd);
        _exit(0);
    }

    assert(wait_for_lock_event(fd, ev_type, &ev));
    assert(ev.lock_state == XSTANS_LOCK_STATE_LOCKED);
    assert(ev.reason == XSTANS_LOCK_REASON_RECOVERED);
    assert(ev.owner_pid == (uint32_t) child2);

    assert(wait_for_lock_event(fd, ev_type, &ev));
    assert(ev.lock_state == XSTANS_LOCK_STATE_UNLOCKED);
    assert(ev.reason == XSTANS_LOCK_REASON_UNLOCKED);

    assert(waitpid(child2, &wstatus, 0) == child2 && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0);

    st = query_lock_state(fd, op);
    assert(st.lock_state == XSTANS_LOCK_STATE_UNLOCKED);
    /* Display capture works again once unlocked */
    assert(try_get_image_root(fd, root) == 0);

    close(fd);
    printf("lock-proto-unit: PASS (lock, capture deny, SIGKILL->DEAD_LOCKED fail-closed, recovery & unlock)\n");
    return 0;
}
