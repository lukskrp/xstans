/* SPDX-License-Identifier: MIT
 *
 * Live end-to-end native compositor wire test (Phase 7 Wave 7C).
 * Compiled strictly against xstans_public_inc and executed against live
 * `xstans-headless -compositor native` via simple-xinit.
 *
 * Verifies:
 *   1. XSTANS-SURFACE v2.0 QueryVersion == 2.0 & QueryCompositorMode == NATIVE.
 *   2. Window creation + MapWindow + SetViewport(1.50x) + SetPresentation +
 *      SetColorState(BT.2020 PQ) + Commit(REQUEST_FEEDBACK).
 *   3. Live delivery of XstansSurfacePresentationFeedbackEvent from the native
 *      compositor tick with valid window, output_id, presented_ns > 0,
 *      refresh_ns == 16666666 (60 Hz), and XSTANS_PRESENT_FLAG_GPU_COMPOSED.
 *   4. Second Commit(REQUEST_FEEDBACK) produces a second feedback event with
 *      strictly advancing presented_ns and seq_lo.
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

#include "xstans/color.h"
#include "xstans/surface.h"
#include "xstans/surface_proto.h"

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

static bool
wait_for_feedback_event(int fd,
                        uint8_t expected_type,
                        int timeout_ms,
                        xXstansSurfacePresentationFeedbackEvent *out_ev)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int elapsed = 0;

    while (elapsed < timeout_ms) {
        int rc = poll(&pfd, 1, 100);
        if (rc < 0)
            return false;
        if (rc == 0) {
            elapsed += 100;
            continue;
        }
        uint8_t pkt[32];
        read_all(fd, pkt, 32);
        uint8_t ev_type = pkt[0] & 0x7fu;
        if (ev_type == expected_type) {
            memcpy(out_ev, pkt, 32);
            return true;
        }
        /* Ignore unrelated events; assert no X11 error packet (0) */
        assert(pkt[0] != 0);
    }
    return false;
}

int
main(void)
{
    int fd = connect_display();
    uint32_t root = 0, rid_base = 0;
    x11_handshake(fd, &root, &rid_base);

    uint8_t surf_op = 0, surf_ev_base = 0;
    assert(query_extension(fd, XSTANS_SURFACE_EXT_NAME, &surf_op, &surf_ev_base));

    /* 1. Verify QueryVersion == 2.0 */
    xXstansSurfaceQueryVersionReq qv = xstans_surface_req_query_version(surf_op);
    write_all(fd, &qv, sizeof(qv));
    xXstansSurfaceQueryVersionReply qvr;
    read_all(fd, &qvr, sizeof(qvr));
    assert(qvr.type == 1);
    assert(qvr.major_version == 2 && qvr.minor_version == 0);

    /* 2. Verify native compositor mode active */
    xXstansSurfaceQueryCompositorModeReq qm = xstans_surface_req_query_compositor_mode(surf_op);
    write_all(fd, &qm, sizeof(qm));
    xXstansSurfaceQueryCompositorModeReply qmr;
    read_all(fd, &qmr, sizeof(qmr));
    assert(qmr.type == 1);
    assert(qmr.compositor_mode == XSTANS_COMPOSITOR_MODE_NATIVE);
    assert(qmr.active_cm_pid == 0);

    /* 3. Create & map window */
    uint32_t win = rid_base + 1u;
    create_and_map_window(fd, win, root, 40, 60, 400, 300);

    /* 4. Configure fractional viewport (1.50x), presentation, HDR color state & Commit */
    xXstansSurfaceSetViewportReq sv = xstans_surface_req_set_viewport(
        surf_op, win, false, 0, 0, 0, 0, 400, 300, 180 /* 1.50x */, XSTANS_TRANSFORM_NORMAL);
    write_all(fd, &sv, sizeof(sv));

    xXstansSurfaceSetPresentationReq sp = xstans_surface_req_set_presentation(
        surf_op, win, XSTANS_TEARING_AUTO, false, false, true);
    write_all(fd, &sp, sizeof(sp));

    xXstansSurfaceSetColorStateReq sc = {
        .reqType = surf_op,
        .surfaceReqType = X_XstansSurfaceSetColorState,
        .length = (uint16_t) (sizeof(xXstansSurfaceSetColorStateReq) / 4u),
        .window = win,
        .primaries = XSTANS_PRIMARIES_BT2020,
        .transfer = XSTANS_TRANSFER_PQ,
        .tonemap = XSTANS_TONEMAP_BT2390,
        .hdr_enabled = 1u,
        .max_luminance_nits_x100 = 100000u,
        .min_luminance_nits_x10000 = 50u,
    };
    write_all(fd, &sc, sizeof(sc));

    xXstansSurfaceCommitReq cm1 = xstans_surface_req_commit(
        surf_op, win,
        XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK | XSTANS_COMMIT_FLAG_RESIZE_ACK,
        42ull);
    write_all(fd, &cm1, sizeof(cm1));

    /* 5. Receive live PresentationFeedbackEvent for frame 1 */
    uint8_t fb_ev_type = (uint8_t) (surf_ev_base + XstansSurfacePresentationFeedback);
    xXstansSurfacePresentationFeedbackEvent ev1;
    memset(&ev1, 0, sizeof(ev1));
    assert(wait_for_feedback_event(fd, fb_ev_type, 2000, &ev1));
    assert(ev1.window == win);
    assert(ev1.output_id == 0u);
    assert(ev1.presented_ns > 0);
    assert(ev1.refresh_ns == 16666666u);
    assert((ev1.flags & XSTANS_PRESENT_FLAG_GPU_COMPOSED) != 0);

    /* 6. Commit frame 2 and verify monotonically advancing timestamp & seq */
    xXstansSurfaceCommitReq cm2 = xstans_surface_req_commit(
        surf_op, win,
        XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK | XSTANS_COMMIT_FLAG_RESIZE_ACK,
        43ull);
    write_all(fd, &cm2, sizeof(cm2));

    xXstansSurfacePresentationFeedbackEvent ev2;
    memset(&ev2, 0, sizeof(ev2));
    assert(wait_for_feedback_event(fd, fb_ev_type, 2000, &ev2));
    assert(ev2.window == win);
    assert(ev2.output_id == ev1.output_id);
    assert(ev2.presented_ns > ev1.presented_ns);
    assert(ev2.seq_lo > ev1.seq_lo);
    assert(ev2.refresh_ns == 16666666u);
    assert((ev2.flags & XSTANS_PRESENT_FLAG_GPU_COMPOSED) != 0);

    close(fd);
    printf("compositor-live-unit: PASS (output=%u, seq=%u->%u, dt_ns=%llu, refresh_ns=%u)\n",
           ev1.output_id, ev1.seq_lo, ev2.seq_lo,
           (unsigned long long) (ev2.presented_ns - ev1.presented_ns),
           ev2.refresh_ns);
    return 0;
}
