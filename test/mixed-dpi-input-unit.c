/* SPDX-License-Identifier: MIT
 *
 * Live Mixed-DPI Input Coordinate Scaling integration test (Phase 9 Wave 9C).
 * Compiled strictly against xstans_public_inc and executed against live
 * `xstans-headless -compositor native` via simple-xinit.
 *
 * Verifies:
 *   1. Output 0 scale set to 1.50x (scale_120 = 180) via XSTANS-DISPLAY.
 *   2. Mapped 400x300 legacy window at (0, 0) visually occupies 600x450.
 *   3. XTEST MotionNotify + ButtonPress injected at screen (450, 300) —
 *      outside the unscaled 400px X11 width — hits the window via scaled
 *      XYToWindow and delivers event coordinates (300, 200) (450/1.5, 300/1.5).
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

#include "xstans/display_client.h"
#include "xstans/proto.h"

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
    uint8_t num_formats = body[21];
    memcpy(&rid_base, body + 4, 4);
    memcpy(&vendor_len, body + 16, 2);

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
xtest_fake_input(int fd, uint8_t xtest_op, uint8_t ev_type, uint8_t detail,
                 uint32_t root, int16_t root_x, int16_t root_y)
{
    uint8_t req[36];
    memset(req, 0, sizeof(req));
    req[0] = xtest_op;
    req[1] = 2; /* X_XTestFakeInput */
    uint16_t words = 9;
    memcpy(req + 2, &words, 2);
    /* Embedded 32-byte xEvent starting at offset 4 */
    req[4] = ev_type;
    req[5] = detail;
    memcpy(req + 4 + 8, &root, 4);
    memcpy(req + 4 + 20, &root_x, 2);
    memcpy(req + 4 + 22, &root_y, 2);
    write_all(fd, req, sizeof(req));
}

static void
sync_server(int fd)
{
    uint8_t req[4] = { 43 /* GetInputFocus */, 0, 1, 0 };
    write_all(fd, req, sizeof(req));
    for (;;) {
        uint8_t pkt[32];
        read_all(fd, pkt, 32);
        if (pkt[0] == 0) {
            uint16_t seq = 0, minor = 0;
            uint32_t bad = 0;
            memcpy(&seq, pkt + 2, 2);
            memcpy(&bad, pkt + 4, 4);
            memcpy(&minor, pkt + 8, 2);
            fprintf(stderr, "X11 ERROR: code=%u major=%u minor=%u seq=%u bad=0x%x\n",
                    pkt[1], pkt[10], minor, seq, bad);
            assert(pkt[0] != 0);
        }
        if (pkt[0] == 1)
            return;
    }
}

int
main(void)
{
    int fd = connect_display();
    uint32_t root = 0, rid_base = 0;
    x11_handshake(fd, &root, &rid_base);

    uint8_t disp_op = 0, disp_ev = 0;
    assert(query_extension(fd, XSTANS_DISPLAY_NAME, &disp_op, &disp_ev));

    uint8_t xtest_op = 0, xtest_ev = 0;
    assert(query_extension(fd, "XTEST", &xtest_op, &xtest_ev));

    /* 1. Query output 0 ID via XSTANS-DISPLAY ListOutputs */
    xXstansDisplayListOutputsReq lo = xstans_display_req_list_outputs(disp_op);
    write_all(fd, &lo, sizeof(lo));
    xXstansDisplayListOutputsReply lor;
    read_all(fd, &lor, sizeof(lor));
    assert(lor.type == 1 && lor.num_outputs >= 1u);
    xXstansDisplayOutputWire out0;
    read_all(fd, &out0, sizeof(out0));
    for (uint32_t i = 1; i < lor.num_outputs; i++) {
        xXstansDisplayOutputWire skip;
        read_all(fd, &skip, sizeof(skip));
    }

    /* 2. Set output 0 scale to 1.50x (scale_120 = 180) */
    xXstansDisplaySetOutputScaleReq ss =
        xstans_display_req_set_output_scale(disp_op, out0.output_id, 180u);
    write_all(fd, &ss, sizeof(ss));

    /* 3. Create & map a 400x300 window at (0, 0) selecting ButtonPress + PointerMotion */
    uint32_t win = rid_base + 1u;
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
        uint32_t event_mask;
    } cw = {
        1, 0, 9, win, root, 0, 0, 400, 300, 0, 1 /* InputOutput */, 0,
        (1u << 11) /* CWEventMask */,
        (1u << 2) /* ButtonPressMask */ | (1u << 6) /* PointerMotionMask */
    };
    write_all(fd, &cw, sizeof(cw));

    struct {
        uint8_t  opcode;
        uint8_t  pad;
        uint16_t length;
        uint32_t wid;
    } mw = { 8 /* MapWindow */, 0, 2, win };
    write_all(fd, &mw, sizeof(mw));
    sync_server(fd);

    /* 4. Inject pointer motion + ButtonPress at visual (450, 300).
     *    Because 450 > 400, unscaled X11 would miss the 400x300 window completely.
     *    Under 1.50x mixed-DPI scaling, visual rect is 600x450 and (450, 300)
     *    must hit `win` and deliver eventX == 300, eventY == 200! */
    xtest_fake_input(fd, xtest_op, 6 /* MotionNotify */, 0 /* absolute */, 0 /* default root */, 450, 300);
    xtest_fake_input(fd, xtest_op, 4 /* ButtonPress */, 1 /* button 1 */, 0, 0, 0);
    xtest_fake_input(fd, xtest_op, 5 /* ButtonRelease */, 1 /* button 1 */, 0, 0, 0);

    bool got_motion = false;
    bool got_press = false;
    int16_t press_ex = -1, press_ey = -1;
    int16_t press_rx = -1, press_ry = -1;

    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int elapsed = 0;
    while (elapsed < 2000 && (!got_motion || !got_press)) {
        int rc = poll(&pfd, 1, 50);
        assert(rc >= 0);
        if (rc == 0) {
            elapsed += 50;
            continue;
        }
        uint8_t pkt[32];
        read_all(fd, pkt, 32);
        if (pkt[0] == 0) {
            uint16_t seq = 0, minor = 0;
            uint32_t bad = 0;
            memcpy(&seq, pkt + 2, 2);
            memcpy(&bad, pkt + 4, 4);
            memcpy(&minor, pkt + 8, 2);
            fprintf(stderr, "X11 ERROR: code=%u major=%u minor=%u seq=%u bad=0x%x\n",
                    pkt[1], pkt[10], minor, seq, bad);
            assert(pkt[0] != 0);
        }
        uint8_t ev = pkt[0] & 0x7fu;
        if (ev == 6 /* MotionNotify */ || ev == 4 /* ButtonPress */) {
            uint32_t ev_win = 0;
            int16_t rx = 0, ry = 0, ex = 0, ey = 0;
            memcpy(&ev_win, pkt + 12, 4);
            memcpy(&rx, pkt + 20, 2);
            memcpy(&ry, pkt + 22, 2);
            memcpy(&ex, pkt + 24, 2);
            memcpy(&ey, pkt + 26, 2);
            if (ev_win == win) {
                if (ev == 6) {
                    assert(rx == 450 && ry == 300);
                    assert(ex == 300 && ey == 200);
                    got_motion = true;
                } else if (ev == 4) {
                    press_rx = rx;
                    press_ry = ry;
                    press_ex = ex;
                    press_ey = ey;
                    got_press = true;
                }
            }
        }
    }

    assert(got_motion);
    assert(got_press);
    assert(press_rx == 450 && press_ry == 300);
    assert(press_ex == 300 && press_ey == 200);

    close(fd);
    printf("mixed-dpi-input-unit: PASS (1.50x output: root=(%d,%d) -> event=(%d,%d))\n",
           press_rx, press_ry, press_ex, press_ey);
    return 0;
}
