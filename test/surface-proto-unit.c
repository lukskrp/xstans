/* SPDX-License-Identifier: MIT
 *
 * Live X11 wire protocol & ADR-005 mutual-exclusion test for XSTANS-SURFACE v2.0
 * (Phase 7 Wave 7A). Compiled strictly against xstans_public_inc.
 *
 * Runs against live xstans-headless in two modes:
 *   - default (-compositor external):
 *       QueryVersion == 2.0, QueryCompositorMode == EXTERNAL,
 *       SetViewport / SetPresentation / SetColorState / Commit succeed,
 *       CompositeRedirectSubwindows(root, Manual) succeeds and reports caller PID
 *       as active_cm_pid, then clears on UnredirectSubwindows.
 *   - --expect-native (-compositor native):
 *       QueryCompositorMode == NATIVE, active_cm_pid == 0, all 5 CM_CAP bits set,
 *       CompositeRedirectSubwindows(root, Manual) is REJECTED with BadAccess (10)
 *       even when the caller holds window.manage (zero split-brain invariant!).
 */
#include <assert.h>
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
    *out_root = root_win;
    *out_rid_base = rid_base;
}

static void
x11_create_window(int fd, uint32_t wid, uint32_t parent)
{
    struct {
        uint8_t  opcode, depth;
        uint16_t length;
        uint32_t wid, parent;
        int16_t  x, y;
        uint16_t w, h, bw, cls;
        uint32_t visual, mask;
    } req = { 1, 0, 8, wid, parent, 0, 0, 128, 128, 0, 1, 0, 0 };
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

static uint8_t
x11_sync_or_error(int fd)
{
    uint8_t req[4] = { 43, 0, 1, 0 }; /* X_GetInputFocus */
    write_all(fd, req, sizeof(req));
    uint8_t err_code = 0;
    for (;;) {
        uint8_t pkt[32];
        read_all(fd, pkt, sizeof(pkt));
        if (pkt[0] == 0) {
            err_code = pkt[1];
        } else if (pkt[0] == 1) {
            return err_code;
        }
    }
}

static void
query_compositor_mode(int fd, uint8_t surf_op, xXstansSurfaceQueryCompositorModeReply *out)
{
    xXstansSurfaceQueryCompositorModeReq qm = xstans_surface_req_query_compositor_mode(surf_op);
    write_all(fd, &qm, sizeof(qm));
    read_all(fd, out, sizeof(*out));
    assert(out->type == 1);
}

int
main(int argc, char **argv)
{
    bool expect_native = (argc > 1 && strcmp(argv[1], "--expect-native") == 0);

    int fd = connect_display();
    uint32_t root_win = 0, rid_base = 0;
    x11_handshake(fd, &root_win, &rid_base);

    uint32_t win = rid_base + 1u;
    x11_create_window(fd, win, root_win);
    assert(x11_sync_or_error(fd) == 0);

    uint8_t surf_p = 0, surf_op = 0, surf_ev = 0;
    x11_query_extension(fd, XSTANS_SURFACE_EXT_NAME, &surf_p, &surf_op, &surf_ev);
    assert(surf_p == 1 && surf_op >= 128);

    uint8_t comp_p = 0, comp_op = 0, comp_ev = 0;
    x11_query_extension(fd, "Composite", &comp_p, &comp_op, &comp_ev);
    assert(comp_p == 1 && comp_op >= 128);

    /* 1. XSTANS-SURFACE QueryVersion -> 2.0 */
    xXstansSurfaceQueryVersionReq qv = xstans_surface_req_query_version(surf_op);
    write_all(fd, &qv, sizeof(qv));
    xXstansSurfaceQueryVersionReply qvr;
    read_all(fd, &qvr, sizeof(qvr));
    assert(qvr.type == 1 && qvr.major_version == 2 && qvr.minor_version == 0);

    /* 2. QueryCompositorMode */
    xXstansSurfaceQueryCompositorModeReply qmr;
    query_compositor_mode(fd, surf_op, &qmr);

    /* 3. SetViewport + SetPresentation + SetColorState + Commit round-trip */
    xXstansSurfaceSetViewportReq vp = xstans_surface_req_set_viewport(
        surf_op, win, true, 0, 0, 192u << 16, 192u << 16, 128, 128, 180, XSTANS_TRANSFORM_NORMAL);
    write_all(fd, &vp, sizeof(vp));

    xXstansSurfaceSetPresentationReq pr = xstans_surface_req_set_presentation(
        surf_op, win, XSTANS_TEARING_PREFER_ASYNC, true, true, true);
    write_all(fd, &pr, sizeof(pr));

    xXstansSurfaceSetColorStateReq cs = {
        .reqType = surf_op,
        .surfaceReqType = X_XstansSurfaceSetColorState,
        .length = (uint16_t) (sizeof(xXstansSurfaceSetColorStateReq) / 4u),
        .window = win,
        .primaries = XSTANS_PRIMARIES_BT2020,
        .transfer = XSTANS_TRANSFER_PQ,
        .tonemap = XSTANS_TONEMAP_BT2390,
        .hdr_enabled = 1,
        .max_luminance_nits_x100 = 100000u,
        .min_luminance_nits_x10000 = 50u,
    };
    write_all(fd, &cs, sizeof(cs));

    xXstansSurfaceCommitReq cm = xstans_surface_req_commit(
        surf_op, win, XSTANS_COMMIT_FLAG_RESIZE_ACK | XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK, 42u);
    write_all(fd, &cm, sizeof(cm));
    assert(x11_sync_or_error(fd) == 0);

    /* Invalid scale (0) returns BadValue (2) */
    xXstansSurfaceSetViewportReq bad_vp = xstans_surface_req_set_viewport(
        surf_op, win, false, 0, 0, 0, 0, 128, 128, 0, XSTANS_TRANSFORM_NORMAL);
    write_all(fd, &bad_vp, sizeof(bad_vp));
    assert(x11_sync_or_error(fd) == 2);

    /* 4. ADR-005 Mutual Exclusion test via CompositeRedirectSubwindows(root, Manual) */
    struct {
        uint8_t  reqType, compReqType;
        uint16_t length;
        uint32_t window;
        uint8_t  update;
        uint8_t  pad0, pad1, pad2;
    } redir = { comp_op, 2 /* X_CompositeRedirectSubwindows */, 3, root_win, 1 /* Manual */, 0, 0, 0 };

    if (expect_native) {
        assert(qmr.compositor_mode == XSTANS_COMPOSITOR_MODE_NATIVE);
        assert(qmr.active_cm_pid == 0u);
        uint32_t want_caps = XSTANS_CM_CAP_PER_CRTC_REFRESH |
                             XSTANS_CM_CAP_OVERLAY_PLANES |
                             XSTANS_CM_CAP_HDR_SCANOUT |
                             XSTANS_CM_CAP_FRACTIONAL_VIEWPORT |
                             XSTANS_CM_CAP_ATOMIC_RESIZE;
        assert((qmr.capabilities & want_caps) == want_caps);

        /* External manual root redirection MUST fail closed with BadAccess (10) */
        write_all(fd, &redir, sizeof(redir));
        assert(x11_sync_or_error(fd) == 10);

        close(fd);
        printf("xstans:surface-proto-native: NATIVE mode + ADR-005 mutual exclusion passed\n");
        return 0;
    }

    assert(qmr.compositor_mode == XSTANS_COMPOSITOR_MODE_EXTERNAL);
    assert(qmr.active_cm_pid == 0u);

    /* In EXTERNAL mode, privileged client can claim manual redirection -> active_cm_pid == getpid() */
    write_all(fd, &redir, sizeof(redir));
    assert(x11_sync_or_error(fd) == 0);

    query_compositor_mode(fd, surf_op, &qmr);
    assert(qmr.compositor_mode == XSTANS_COMPOSITOR_MODE_EXTERNAL);
    assert(qmr.active_cm_pid == (uint32_t) getpid());

    /* UnredirectSubwindows clears active_cm_pid back to 0 */
    redir.compReqType = 4; /* X_CompositeUnredirectSubwindows */
    write_all(fd, &redir, sizeof(redir));
    assert(x11_sync_or_error(fd) == 0);

    query_compositor_mode(fd, surf_op, &qmr);
    assert(qmr.active_cm_pid == 0u);

    close(fd);
    printf("xstans:surface-proto-external: EXTERNAL mode + XSTANS-SURFACE v2.0 round-trip passed\n");
    return 0;
}
