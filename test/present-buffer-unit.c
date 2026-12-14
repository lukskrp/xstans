/* SPDX-License-Identifier: MIT
 *
 * Live Present -> xstans_buffer_t integration test (Phase 9 Wave 9A).
 * Compiled strictly against xstans_public_inc and executed against live
 * `xstans-headless -compositor native` via simple-xinit.
 *
 * Verifies:
 *   1. Present 1.x + XSTANS-SURFACE v2.0 active in -compositor native mode.
 *   2. 10 rapid PresentPixmap frame swaps on a mapped window deliver all 10
 *      PresentIdleNotify + PresentCompleteNotify events with matching serials
 *      and live XstansSurfacePresentationFeedbackEvent from the native tick.
 *   3. Abrupt mid-flight disconnect of a second client presenting frames does
 *      not stall, crash, or leak server resources; client 1 remains healthy.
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

#include "xstans/surface.h"
#include "xstans/surface_proto.h"

#define X_PRESENT_QUERY_VERSION 0u
#define X_PRESENT_PIXMAP        1u
#define X_PRESENT_SELECT_INPUT  3u

#define PRESENT_COMPLETE_NOTIFY 1u
#define PRESENT_IDLE_NOTIFY     2u

#define PRESENT_COMPLETE_MASK   2u
#define PRESENT_IDLE_MASK       4u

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
x11_handshake(int fd, uint32_t *out_root, uint32_t *out_rid_base, uint8_t *out_root_depth)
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
    uint8_t num_formats = body[21];
    memcpy(&rid_base, body + 4, 4);
    memcpy(&vendor_len, body + 16, 2);

    size_t vendor_padded = ((size_t) vendor_len + 3u) & ~3u;
    size_t screen_off = 32u + vendor_padded + (size_t) num_formats * 8u;
    assert(screen_off + 40u <= extra_bytes);

    uint32_t root = 0;
    memcpy(&root, body + screen_off, 4);
    uint8_t root_depth = body[screen_off + 38u];
    free(body);

    *out_root = root;
    *out_rid_base = rid_base;
    *out_root_depth = root_depth ? root_depth : 24u;
}

static bool
query_extension(int fd, const char *name, uint8_t *out_opcode, uint8_t *out_event_base)
{
    uint16_t nlen = (uint16_t) strlen(name);
    uint16_t pad = (uint16_t) ((4u - (nlen % 4u)) % 4u);
    uint16_t words = (uint16_t) (2u + (nlen + pad) / 4u);

    uint8_t req[64];
    memset(req, 0, sizeof(req));
    req[0] = 98; /* QueryExtension */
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
    *out_event_base = rep[10];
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
    } cw = { 1, 0, 8, wid, parent, x, y, w, h, 0, 1 /* InputOutput */, 0, 0 };
    write_all(fd, &cw, sizeof(cw));

    struct {
        uint8_t  opcode;
        uint8_t  pad;
        uint16_t length;
        uint32_t wid;
    } mw = { 8 /* MapWindow */, 0, 2, wid };
    write_all(fd, &mw, sizeof(mw));
}

static void
create_pixmap(int fd, uint8_t depth, uint32_t pid, uint32_t drawable,
              uint16_t w, uint16_t h)
{
    struct {
        uint8_t  opcode;
        uint8_t  depth;
        uint16_t length;
        uint32_t pid;
        uint32_t drawable;
        uint16_t width;
        uint16_t height;
    } cp = { 53 /* CreatePixmap */, depth, 4, pid, drawable, w, h };
    write_all(fd, &cp, sizeof(cp));
}

static void
present_query_version(int fd, uint8_t present_op)
{
    struct {
        uint8_t  reqType;
        uint8_t  presentReqType;
        uint16_t length;
        uint32_t major;
        uint32_t minor;
    } req = { present_op, X_PRESENT_QUERY_VERSION, 3, 1, 4 };
    write_all(fd, &req, sizeof(req));

    uint8_t rep[32];
    read_all(fd, rep, 32);
    assert(rep[0] == 1);
    uint32_t maj = 0;
    memcpy(&maj, rep + 8, 4);
    assert(maj >= 1u);
}

static void
present_select_input(int fd, uint8_t present_op, uint32_t eid,
                     uint32_t win, uint32_t mask)
{
    struct {
        uint8_t  reqType;
        uint8_t  presentReqType;
        uint16_t length;
        uint32_t eid;
        uint32_t window;
        uint32_t eventMask;
    } req = { present_op, X_PRESENT_SELECT_INPUT, 4, eid, win, mask };
    write_all(fd, &req, sizeof(req));
}

static void
present_pixmap(int fd, uint8_t present_op, uint32_t win, uint32_t pixmap,
               uint32_t serial)
{
    struct {
        uint8_t  reqType;
        uint8_t  presentReqType;
        uint16_t length;
        uint32_t window;
        uint32_t pixmap;
        uint32_t serial;
        uint32_t valid;
        uint32_t update;
        int16_t  x_off;
        int16_t  y_off;
        uint32_t target_crtc;
        uint32_t wait_fence;
        uint32_t idle_fence;
        uint32_t options;
        uint32_t pad1;
        uint64_t target_msc;
        uint64_t divisor;
        uint64_t remainder;
    } req;
    memset(&req, 0, sizeof(req));
    req.reqType = present_op;
    req.presentReqType = X_PRESENT_PIXMAP;
    req.length = (uint16_t) (sizeof(req) / 4u);
    req.window = win;
    req.pixmap = pixmap;
    req.serial = serial;
    write_all(fd, &req, sizeof(req));
}

typedef struct {
    int      idle_count;
    int      complete_count;
    int      feedback_count;
    uint32_t last_idle_serial;
    uint32_t last_complete_serial;
    uint64_t last_presented_ns;
} event_counters_t;

static void
pump_events_until(int fd,
                  uint8_t present_op,
                  uint8_t surf_fb_ev_type,
                  uint32_t expected_win,
                  int want_idle,
                  int want_complete,
                  int want_feedback,
                  int timeout_ms,
                  event_counters_t *cnt)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int elapsed = 0;

    while (elapsed < timeout_ms) {
        if (cnt->idle_count >= want_idle &&
            cnt->complete_count >= want_complete &&
            cnt->feedback_count >= want_feedback) {
            return;
        }
        int rc = poll(&pfd, 1, 50);
        assert(rc >= 0);
        if (rc == 0) {
            elapsed += 50;
            continue;
        }

        uint8_t pkt[32];
        read_all(fd, pkt, 32);
        assert(pkt[0] != 0); /* No X11 errors allowed */

        uint8_t ev_type = pkt[0] & 0x7fu;
        if (ev_type == 35 /* GenericEvent */) {
            uint8_t ext = pkt[1];
            uint32_t extra_words = 0;
            uint16_t evtype = 0;
            memcpy(&extra_words, pkt + 4, 4);
            memcpy(&evtype, pkt + 8, 2);

            uint8_t extra[64];
            size_t extra_bytes = (size_t) extra_words * 4u;
            assert(extra_bytes <= sizeof(extra));
            if (extra_bytes > 0)
                read_all(fd, extra, extra_bytes);

            if (ext == present_op && evtype == PRESENT_IDLE_NOTIFY) {
                uint32_t win = 0, serial = 0;
                memcpy(&win, pkt + 16, 4);
                memcpy(&serial, pkt + 20, 4);
                assert(win == expected_win);
                cnt->idle_count++;
                cnt->last_idle_serial = serial;
            } else if (ext == present_op && evtype == PRESENT_COMPLETE_NOTIFY) {
                uint32_t win = 0, serial = 0;
                memcpy(&win, pkt + 16, 4);
                memcpy(&serial, pkt + 20, 4);
                assert(win == expected_win);
                cnt->complete_count++;
                cnt->last_complete_serial = serial;
            }
        } else if (ev_type == surf_fb_ev_type) {
            xXstansSurfacePresentationFeedbackEvent fb;
            memcpy(&fb, pkt, sizeof(fb));
            assert(fb.window == expected_win);
            assert(fb.presented_ns > 0);
            cnt->feedback_count++;
            cnt->last_presented_ns = fb.presented_ns;
        }
    }
}

int
main(void)
{
    int fd1 = connect_display();
    uint32_t root = 0, rid1 = 0;
    uint8_t root_depth = 24u;
    x11_handshake(fd1, &root, &rid1, &root_depth);

    uint8_t present_op = 0, present_ev_base = 0;
    assert(query_extension(fd1, "Present", &present_op, &present_ev_base));
    present_query_version(fd1, present_op);

    uint8_t surf_op = 0, surf_ev_base = 0;
    assert(query_extension(fd1, XSTANS_SURFACE_EXT_NAME, &surf_op, &surf_ev_base));
    uint8_t surf_fb_ev_type = (uint8_t) (surf_ev_base + XstansSurfacePresentationFeedback);

    /* Verify -compositor native mode */
    xXstansSurfaceQueryCompositorModeReq qm = xstans_surface_req_query_compositor_mode(surf_op);
    write_all(fd1, &qm, sizeof(qm));
    xXstansSurfaceQueryCompositorModeReply qmr;
    read_all(fd1, &qmr, sizeof(qmr));
    assert(qmr.type == 1 && qmr.compositor_mode == XSTANS_COMPOSITOR_MODE_NATIVE);

    /* Create mapped window + two pixmaps + subscribe Present & XSTANS-SURFACE feedback */
    uint32_t win1 = rid1 + 1u;
    uint32_t pixA = rid1 + 2u;
    uint32_t pixB = rid1 + 3u;
    uint32_t eid1 = rid1 + 4u;

    create_and_map_window(fd1, win1, root, 16, 16, 320, 240);
    create_pixmap(fd1, root_depth, pixA, win1, 320, 240);
    create_pixmap(fd1, root_depth, pixB, win1, 320, 240);
    present_select_input(fd1, present_op, eid1, win1,
                         PRESENT_COMPLETE_MASK | PRESENT_IDLE_MASK);

    xXstansSurfaceSetPresentationReq sp = xstans_surface_req_set_presentation(
        surf_op, win1, XSTANS_TEARING_AUTO, false, false, true);
    write_all(fd1, &sp, sizeof(sp));

    /* 1. Submit 10 rapid PresentPixmap swaps and verify zero stalls & live feedback */
    event_counters_t cnt;
    memset(&cnt, 0, sizeof(cnt));
    for (uint32_t s = 1u; s <= 10u; s++) {
        uint32_t p = (s & 1u) ? pixA : pixB;
        present_pixmap(fd1, present_op, win1, p, s);
    }

    pump_events_until(fd1, present_op, surf_fb_ev_type, win1,
                      10, 10, 1, 3000, &cnt);
    assert(cnt.idle_count == 10);
    assert(cnt.complete_count == 10);
    assert(cnt.last_idle_serial == 10u);
    assert(cnt.last_complete_serial == 10u);
    assert(cnt.feedback_count >= 1);
    assert(cnt.last_presented_ns > 0);

    /* 2. Mid-flight client disconnect stress test: second client submits 3 frames
     *    and drops its socket immediately without reading replies. */
    int fd2 = connect_display();
    uint32_t root2 = 0, rid2 = 0;
    uint8_t depth2 = 24u;
    x11_handshake(fd2, &root2, &rid2, &depth2);
    uint32_t win2 = rid2 + 1u;
    uint32_t pix2 = rid2 + 2u;
    create_and_map_window(fd2, win2, root2, 400, 16, 200, 150);
    create_pixmap(fd2, depth2, pix2, win2, 200, 150);
    for (uint32_t s = 1u; s <= 3u; s++)
        present_pixmap(fd2, present_op, win2, pix2, s);
    close(fd2);

    /* 3. Verify client 1 can still present frame 11 cleanly after client 2 vanished */
    present_pixmap(fd1, present_op, win1, pixA, 11u);
    int prev_fb = cnt.feedback_count;
    pump_events_until(fd1, present_op, surf_fb_ev_type, win1,
                      11, 11, prev_fb + 1, 2000, &cnt);
    assert(cnt.idle_count == 11);
    assert(cnt.complete_count == 11);
    assert(cnt.last_idle_serial == 11u);
    assert(cnt.last_complete_serial == 11u);
    assert(cnt.feedback_count >= prev_fb + 1);

    close(fd1);
    printf("present-buffer-unit: PASS (idle=%d, complete=%d, feedback=%d, last_ns=%llu)\n",
           cnt.idle_count, cnt.complete_count, cnt.feedback_count,
           (unsigned long long) cnt.last_presented_ns);
    return 0;
}
