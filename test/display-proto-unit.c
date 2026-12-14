/* SPDX-License-Identifier: MIT
 *
 * Live X11 wire protocol round-trip test for XSTANS-DISPLAY v1.0 (Wave 3D / 4B).
 * Compiled strictly against xstans_public_inc (zero Xlib/XCB/server headers).
 * Runs under simple-xinit against live Xvfb in two modes:
 *   - default (with test/display-proto-policy.conf granting window.manage):
 *     verifies output scale/color mutations + live OutputChangedNotify events.
 *   - --expect-output-denied (bare Xvfb default enforce mode, zero policy):
 *     verifies SetOutputScale & SetOutputColorMode fail closed with BadAccess (10)
 *     while ListOutputs & own-window SetSurfaceScale/SetSurfaceColorState succeed.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "xstans/color.h"
#include "xstans/display_client.h"

static void
write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        assert(n > 0);
        p += n;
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
        p += n;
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
    assert(hdr[0] == 1); /* Success */
    uint16_t extra_words = 0;
    memcpy(&extra_words, hdr + 6, 2);

    size_t extra_bytes = (size_t) extra_words * 4u;
    uint8_t *body = malloc(extra_bytes);
    assert(body != NULL);
    read_all(fd, body, extra_bytes);

    uint32_t rid_base = 0;
    memcpy(&rid_base, body + 4, 4);

    uint16_t vendor_len = 0;
    memcpy(&vendor_len, body + 16, 2);
    uint8_t num_formats = body[21];
    size_t pad_vendor = (vendor_len + 3u) & ~3u;
    size_t root_off = 32u + pad_vendor + (size_t) num_formats * 8u;
    assert(root_off + 4u <= extra_bytes);

    uint32_t root_win = 0;
    memcpy(&root_win, body + root_off, 4);
    free(body);
    assert(root_win != 0 && rid_base != 0);
    *out_root = root_win;
    *out_rid_base = rid_base;
}

static void
x11_create_window(int fd, uint32_t wid, uint32_t parent)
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
        uint16_t win_class;
        uint32_t visual;
        uint32_t value_mask;
    } req = {
        .opcode = 1, /* X_CreateWindow */
        .depth = 0,
        .length = 8,
        .wid = wid,
        .parent = parent,
        .x = 10,
        .y = 10,
        .width = 64,
        .height = 64,
        .border_width = 0,
        .win_class = 1, /* InputOutput */
        .visual = 0,    /* CopyFromParent */
        .value_mask = 0,
    };
    write_all(fd, &req, sizeof(req));
}

static void
x11_query_extension(int fd, const char *name,
                    uint8_t *out_present, uint8_t *out_opcode, uint8_t *out_first_event)
{
    uint16_t nlen = (uint16_t) strlen(name);
    size_t padded = (nlen + 3u) & ~3u;
    uint8_t req[64];
    memset(req, 0, sizeof(req));
    req[0] = 98; /* X_QueryExtension */
    uint16_t words = (uint16_t) ((8u + padded) / 4u);
    memcpy(req + 2, &words, 2);
    memcpy(req + 4, &nlen, 2);
    memcpy(req + 8, name, nlen);
    write_all(fd, req, 8u + padded);

    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    assert(rep[0] == 1);
    *out_present = rep[8];
    *out_opcode = rep[9];
    *out_first_event = rep[10];
}

static void
x11_sync(int fd)
{
    /* X_GetInputFocus (opcode 43, length 1 word) acts as a clean round-trip fence */
    uint8_t req[4] = { 43, 0, 1, 0 };
    write_all(fd, req, sizeof(req));
    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    assert(rep[0] == 1);
}

int
main(int argc, char **argv)
{
    bool expect_output_denied = (argc > 1 && strcmp(argv[1], "--expect-output-denied") == 0);

    /* 1. Pure math check for 1/120 fixed-point fractional scaling */
    assert(xstans_scale_120_valid(120) && xstans_scale_120_valid(150) && xstans_scale_120_valid(240));
    assert(!xstans_scale_120_valid(0) && !xstans_scale_120_valid(59) && !xstans_scale_120_valid(481));
    assert(xstans_scale_physical_to_logical(3840, 180) == 2560); /* 3840 / 1.5 */
    assert(xstans_scale_physical_to_logical(1920, 150) == 1536); /* 1920 / 1.25 */
    assert(xstans_scale_logical_to_physical(1536, 150) == 1920);

    /* 2. Connect to live Xvfb and discover XSTANS-DISPLAY */
    int fd = connect_display();
    uint32_t root_win = 0, rid_base = 0;
    x11_handshake(fd, &root_win, &rid_base);

    uint32_t own_win = rid_base + 1u;
    x11_create_window(fd, own_win, root_win);
    x11_sync(fd);

    uint8_t present = 0, opcode = 0, first_event = 0;
    x11_query_extension(fd, XSTANS_DISPLAY_NAME, &present, &opcode, &first_event);
    assert(present == 1);
    assert(opcode >= 128);

    /* 3. QueryVersion -> 1.0 */
    xXstansDisplayQueryVersionReq qv = xstans_display_req_query_version(opcode);
    write_all(fd, &qv, sizeof(qv));
    xXstansDisplayQueryVersionReply qvr;
    read_all(fd, &qvr, sizeof(qvr));
    assert(qvr.type == 1);
    assert(qvr.major_version == 1 && qvr.minor_version == 0);

    /* 4. ListOutputs -> default scale 120 (1.0x) */
    xXstansDisplayListOutputsReq lo = xstans_display_req_list_outputs(opcode);
    write_all(fd, &lo, sizeof(lo));
    xXstansDisplayListOutputsReply lor;
    read_all(fd, &lor, sizeof(lor));
    assert(lor.type == 1 && lor.num_outputs >= 1);
    xXstansDisplayOutputWire *outs = calloc(lor.num_outputs, sizeof(*outs));
    assert(outs != NULL);
    read_all(fd, outs, lor.num_outputs * sizeof(*outs));
    assert(outs[0].scale_120 == 120);
    assert(outs[0].physical_width > 0 && outs[0].logical_width == outs[0].physical_width);
    uint32_t phys_w = outs[0].physical_width;
    free(outs);

    /* 5. Own-window per-surface scale + color state works even without window.manage */
    xXstansDisplaySetSurfaceScaleReq surf_s = xstans_display_req_set_surface_scale(opcode, own_win, 180);
    write_all(fd, &surf_s, sizeof(surf_s));
    xXstansDisplaySetSurfaceColorStateReq surf_c = xstans_display_req_set_surface_color_state(
        opcode, own_win,
        XSTANS_PRIMARIES_P3_D65, XSTANS_TRANSFER_SRGB, XSTANS_TONEMAP_CLIP,
        false, 8000u, 2000u);
    write_all(fd, &surf_c, sizeof(surf_c));
    x11_sync(fd);

    if (expect_output_denied) {
        /* 6a. Unprivileged output mutations must fail closed with BadAccess (10) */
        xXstansDisplaySetOutputScaleReq ss = xstans_display_req_set_output_scale(opcode, 0, 150);
        write_all(fd, &ss, sizeof(ss));
        uint8_t err_pkt[32];
        read_all(fd, err_pkt, sizeof(err_pkt));
        assert(err_pkt[0] == 0);  /* X_Error */
        assert(err_pkt[1] == 10); /* BadAccess */

        xXstansDisplaySetOutputColorModeReq cm = xstans_display_req_set_output_color_mode(
            opcode, 0,
            XSTANS_PRIMARIES_BT2020, XSTANS_TRANSFER_PQ, XSTANS_TONEMAP_BT2390,
            true, 100000u, 50u);
        write_all(fd, &cm, sizeof(cm));
        read_all(fd, err_pkt, sizeof(err_pkt));
        assert(err_pkt[0] == 0);  /* X_Error */
        assert(err_pkt[1] == 10); /* BadAccess */

        close(fd);
        printf("xstans:display-proto-enforce-deny: unprivileged output mutations blocked (BadAccess)\n");
        return 0;
    }

    /* 6b. Privileged (window.manage) SelectInput + SetOutputScale -> live OutputChangedNotify */
    xXstansDisplaySelectInputReq sel = xstans_display_req_select_input(opcode, true);
    write_all(fd, &sel, sizeof(sel));

    xXstansDisplaySetOutputScaleReq ss = xstans_display_req_set_output_scale(opcode, 0, 150);
    write_all(fd, &ss, sizeof(ss));

    xXstansDisplayOutputChangedEvent ev;
    read_all(fd, &ev, sizeof(ev));
    assert(ev.type == first_event + XstansDisplayOutputChanged);
    assert(ev.output_id == 0);
    assert(ev.scale_120 == 150);
    assert(ev.logical_width == xstans_scale_physical_to_logical(phys_w, 150));

    /* 7. SetOutputColorMode(0, BT2020, PQ, BT2390, HDR=true, 1000 nits) -> live event */
    xXstansDisplaySetOutputColorModeReq cm = xstans_display_req_set_output_color_mode(
        opcode, 0,
        XSTANS_PRIMARIES_BT2020, XSTANS_TRANSFER_PQ, XSTANS_TONEMAP_BT2390,
        true, 100000u, 50u);
    write_all(fd, &cm, sizeof(cm));
    read_all(fd, &ev, sizeof(ev));
    assert(ev.type == first_event + XstansDisplayOutputChanged);
    assert((ev.flags & XSTANS_OUTPUT_FLAG_HDR_ENABLED) != 0);
    assert(ev.primaries == XSTANS_PRIMARIES_BT2020);
    assert(ev.transfer == XSTANS_TRANSFER_PQ);
    assert(ev.max_luminance_nits_x100 == 100000u);

    /* Unsubscribe before error check */
    sel = xstans_display_req_select_input(opcode, false);
    write_all(fd, &sel, sizeof(sel));

    /* 8. Invalid scale (0) must return X11 BadValue error (code 2) */
    xXstansDisplaySetOutputScaleReq bad_ss = xstans_display_req_set_output_scale(opcode, 0, 0);
    write_all(fd, &bad_ss, sizeof(bad_ss));
    uint8_t err_pkt[32];
    read_all(fd, err_pkt, sizeof(err_pkt));
    assert(err_pkt[0] == 0); /* X_Error */
    assert(err_pkt[1] == 2); /* BadValue */

    close(fd);
    printf("xstans:display-proto-unit: all live XSTANS-DISPLAY v1.0 assertions passed\n");
    return 0;
}
