/* SPDX-License-Identifier: MIT
 *
 * Live X11 wire protocol test for XSTANS-INPUT v1.0 scoped gaming pointer lock
 * & confinement (Phase 8 Wave 8A). Compiled strictly against xstans_public_inc.
 */
#include <assert.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "xstans/input_proto.h"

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
create_and_map_window(int fd, uint32_t wid, uint32_t parent,
                      int16_t x, int16_t y, uint16_t w, uint16_t h)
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
    } cw = { 1, 0, 8, wid, parent, x, y, w, h, 0, 1, 0, 0 };
    write_all(fd, &cw, sizeof(cw));

    struct {
        uint8_t  opcode;
        uint8_t  pad;
        uint16_t length;
        uint32_t wid;
    } mw = { 8, 0, 2, wid };
    write_all(fd, &mw, sizeof(mw));
}

static void
unmap_window(int fd, uint32_t wid)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad;
        uint16_t length;
        uint32_t wid;
    } um = { 10 /* UnmapWindow */, 0, 2, wid };
    write_all(fd, &um, sizeof(um));
}

static void
set_input_focus(int fd, uint32_t wid)
{
    struct {
        uint8_t  opcode;
        uint8_t  revert_to;
        uint16_t length;
        uint32_t focus;
        uint32_t time;
    } sf = { 42 /* SetInputFocus */, 1 /* RevertToPointerRoot */, 3, wid, 0 /* CurrentTime */ };
    write_all(fd, &sf, sizeof(sf));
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

static bool
wait_for_lock_event(int fd, uint8_t expected_type,
                    xXstansInputPointerLockChangedEvent *out_ev)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    for (int i = 0; i < 20; i++) {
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

int
main(void)
{
    int fd1 = connect_display();
    uint32_t root = 0, rid1 = 0;
    x11_handshake(fd1, &root, &rid1);

    uint8_t op1 = 0, ev_base1 = 0;
    assert(query_extension(fd1, XSTANS_INPUT_EXT_NAME, &op1, &ev_base1));

    /* 1. QueryVersion == 1.0 */
    xXstansInputQueryVersionReq qv = xstans_input_req_query_version(op1);
    write_all(fd1, &qv, sizeof(qv));
    xXstansInputQueryVersionReply qvr;
    read_all(fd1, &qvr, sizeof(qvr));
    assert(qvr.type == 1 && qvr.major_version == 1 && qvr.minor_version == 0);

    /* 2. Unfocused window cannot lock pointer (BadAccess = 10) */
    uint32_t win1 = rid1 + 1u;
    uint32_t win2 = rid1 + 2u;
    create_and_map_window(fd1, win1, root, 10, 10, 400, 300);
    create_and_map_window(fd1, win2, root, 450, 10, 400, 300);
    set_input_focus(fd1, win2);

    xXstansInputLockPointerReq bad_lock = xstans_input_req_lock_pointer(
        op1, win1, XSTANS_INPUT_FLAG_RELATIVE_EVENTS);
    write_all(fd1, &bad_lock, sizeof(bad_lock));
    assert(sync_and_get_error(fd1) == 10 /* BadAccess */);

    /* 3. Focus win1 -> LockPointer succeeds & emits GRANTED event */
    set_input_focus(fd1, win1);
    xXstansInputLockPointerReq ok_lock = xstans_input_req_lock_pointer(
        op1, win1, XSTANS_INPUT_FLAG_RELATIVE_EVENTS | XSTANS_INPUT_FLAG_HIDE_CURSOR);
    write_all(fd1, &ok_lock, sizeof(ok_lock));

    uint8_t lock_ev_type = (uint8_t) (ev_base1 + XstansInputPointerLockChanged);
    xXstansInputPointerLockChangedEvent ev;
    assert(wait_for_lock_event(fd1, lock_ev_type, &ev));
    assert(ev.lock_mode == XSTANS_POINTER_MODE_LOCKED);
    assert(ev.window == win1);
    assert(ev.reason == XSTANS_INPUT_REASON_GRANTED);

    /* QueryPointerLock by owner returns LOCKED */
    xXstansInputQueryPointerLockReq ql = xstans_input_req_query_pointer_lock(op1);
    write_all(fd1, &ql, sizeof(ql));
    xXstansInputQueryPointerLockReply qlr;
    read_all(fd1, &qlr, sizeof(qlr));
    assert(qlr.type == 1);
    assert(qlr.lock_mode == XSTANS_POINTER_MODE_LOCKED);
    assert(qlr.window == win1);
    assert(qlr.flags == (XSTANS_INPUT_FLAG_RELATIVE_EVENTS | XSTANS_INPUT_FLAG_HIDE_CURSOR));

    /* 4. Second client cannot inspect, unlock, or lock win1 */
    int fd2 = connect_display();
    uint32_t root2 = 0, rid2 = 0;
    x11_handshake(fd2, &root2, &rid2);
    uint8_t op2 = 0, ev_base2 = 0;
    assert(query_extension(fd2, XSTANS_INPUT_EXT_NAME, &op2, &ev_base2));

    xXstansInputQueryPointerLockReq ql2 = xstans_input_req_query_pointer_lock(op2);
    write_all(fd2, &ql2, sizeof(ql2));
    xXstansInputQueryPointerLockReply qlr2;
    read_all(fd2, &qlr2, sizeof(qlr2));
    assert(qlr2.type == 1 && qlr2.lock_mode == XSTANS_POINTER_MODE_LOCKED && qlr2.window == win1);

    xXstansInputUnlockPointerReq steal_unlock = xstans_input_req_unlock_pointer(op2, win1);
    write_all(fd2, &steal_unlock, sizeof(steal_unlock));
    assert(sync_and_get_error(fd2) == 10 /* BadAccess */);

    xXstansInputLockPointerReq steal_lock = xstans_input_req_lock_pointer(op2, win1, 0);
    write_all(fd2, &steal_lock, sizeof(steal_lock));
    assert(sync_and_get_error(fd2) == 10 /* BadAccess */);
    close(fd2);

    /* 5. Owner UnlockPointer emits CLIENT_UNLOCK */
    xXstansInputUnlockPointerReq ul = xstans_input_req_unlock_pointer(op1, win1);
    write_all(fd1, &ul, sizeof(ul));
    assert(wait_for_lock_event(fd1, lock_ev_type, &ev));
    assert(ev.lock_mode == XSTANS_POINTER_MODE_NONE);
    assert(ev.reason == XSTANS_INPUT_REASON_CLIENT_UNLOCK);

    /* 6. ConfinePointer with explicit rect, then focus transfer -> auto-release FOCUS_LOST */
    xXstansInputConfinePointerReq cf = xstans_input_req_confine_pointer(
        op1, win1, XSTANS_INPUT_FLAG_RELATIVE_EVENTS, 10, 20, 200, 150);
    write_all(fd1, &cf, sizeof(cf));
    assert(wait_for_lock_event(fd1, lock_ev_type, &ev));
    assert(ev.lock_mode == XSTANS_POINTER_MODE_CONFINED);
    assert(ev.reason == XSTANS_INPUT_REASON_GRANTED);

    write_all(fd1, &ql, sizeof(ql));
    read_all(fd1, &qlr, sizeof(qlr));
    assert(qlr.lock_mode == XSTANS_POINTER_MODE_CONFINED);
    assert(qlr.rect_x == 10 && qlr.rect_y == 20 &&
           qlr.rect_width == 200 && qlr.rect_height == 150);

    set_input_focus(fd1, win2);
    assert(wait_for_lock_event(fd1, lock_ev_type, &ev));
    assert(ev.lock_mode == XSTANS_POINTER_MODE_NONE);
    assert(ev.reason == XSTANS_INPUT_REASON_FOCUS_LOST);

    /* 7. Re-lock win2, then UnmapWindow(win2) -> auto-release WINDOW_UNMAPPED */
    xXstansInputLockPointerReq lock2 = xstans_input_req_lock_pointer(op1, win2, 0);
    write_all(fd1, &lock2, sizeof(lock2));
    assert(wait_for_lock_event(fd1, lock_ev_type, &ev));
    assert(ev.lock_mode == XSTANS_POINTER_MODE_LOCKED && ev.window == win2);

    unmap_window(fd1, win2);
    assert(wait_for_lock_event(fd1, lock_ev_type, &ev));
    assert(ev.lock_mode == XSTANS_POINTER_MODE_NONE);
    assert(ev.reason == XSTANS_INPUT_REASON_WINDOW_UNMAPPED);

    close(fd1);
    printf("input-proto-unit: PASS (lock, confine, cross-client isolation, focus & unmap auto-release)\n");
    return 0;
}
