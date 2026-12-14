/* SPDX-License-Identifier: MIT
 *
 * Wave 6B test suite (ADR-006):
 *   1. Pure-C17 GPU / CRTC / Connector / Plane topology, cloned-CRTC detection,
 *      plane format/modifier matching, and output driver commit callbacks.
 *   2. Live multi-monitor single-X-screen XSTANS-DISPLAY wire test against
 *      xstans-headless (-screen 0 3840x2160x24 -crtcs 2@1920x1080) verifying
 *      two independent outputs (VIRTUAL-0 & VIRTUAL-1) with distinct scale &
 *      HDR color states on one X11 screen.
 *
 * Compiled strictly against xstans_public_inc and linked only against xstans_core_ctx.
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
#include "xstans/display_client.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"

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
x11_handshake(int fd)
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
    free(body);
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

typedef struct {
    int  color_commits;
    bool last_hdr;
    int  vrr_commits;
    bool last_vrr;
} mock_driver_t;

static bool
mock_commit_color(xstans_output_t *out, const xstans_color_state_t *color, void *priv)
{
    mock_driver_t *drv = priv;
    (void) out;
    drv->color_commits++;
    drv->last_hdr = color->hdr_enabled;
    return true;
}

static bool
mock_commit_vrr(xstans_output_t *out, bool enabled, void *priv)
{
    mock_driver_t *drv = priv;
    (void) out;
    drv->vrr_commits++;
    drv->last_vrr = enabled;
    return true;
}

static void
test_pure_topology_and_callbacks(void)
{
    xstans_gpu_t gpu;
    xstans_gpu_init(&gpu, 0, "amdgpu-card0", -1);
    gpu.atomic_capable = true;
    gpu.async_flip_capable = true;
    gpu.addfb2_modifiers = true;

    xstans_crtc_t *c0 = xstans_gpu_add_crtc(&gpu, 41, 0);
    xstans_crtc_t *c1 = xstans_gpu_add_crtc(&gpu, 42, 1);
    assert(c0 != NULL && c1 != NULL && gpu.num_crtcs == 2);
    assert(xstans_gpu_find_crtc(&gpu, 41) == c0);
    assert(xstans_gpu_find_crtc(&gpu, 999) == NULL);

    /* Two connectors cloned onto CRTC 41, plus one independent connector on CRTC 42 */
    xstans_connector_t *dp1 = xstans_gpu_add_connector(&gpu, 71, "DP-1");
    xstans_connector_t *hdmi1 = xstans_gpu_add_connector(&gpu, 72, "HDMI-A-1");
    xstans_connector_t *edp1 = xstans_gpu_add_connector(&gpu, 73, "eDP-1");
    assert(dp1 && hdmi1 && edp1 && gpu.num_connectors == 3);
    dp1->connected = true;
    dp1->bound_crtc_id = 41;
    hdmi1->connected = true;
    hdmi1->bound_crtc_id = 41;
    edp1->connected = true;
    edp1->bound_crtc_id = 42;
    assert(xstans_gpu_count_cloned_connectors(&gpu, 41) == 2);
    assert(xstans_gpu_count_cloned_connectors(&gpu, 42) == 1);

    /* Primary, overlay (YUV NV12 + 10-bit), and cursor planes */
    xstans_plane_t *p0 = xstans_gpu_add_plane(&gpu, 51, XSTANS_PLANE_PRIMARY, 0x1);
    xstans_plane_t *ov = xstans_gpu_add_plane(&gpu, 52, XSTANS_PLANE_OVERLAY, 0x3);
    xstans_plane_t *cu = xstans_gpu_add_plane(&gpu, 53, XSTANS_PLANE_CURSOR, 0x1);
    assert(p0 && ov && cu && gpu.num_planes == 3);
    assert(xstans_plane_add_format(p0, 0x34325258u /* XR24 */, 0ULL));
    assert(xstans_plane_add_format(ov, 0x3231564eu /* NV12 */, 0ULL));
    assert(xstans_plane_add_format(ov, 0x30335258u /* XR30 */, 0ULL));
    assert(xstans_plane_supports_format(ov, 0x3231564eu, 0ULL));
    assert(!xstans_plane_supports_format(p0, 0x3231564eu, 0ULL));

    /* Output handle scale_120 + driver color/VRR commit callbacks */
    xstans_output_t out;
    xstans_output_init(&out, 0, "DP-1");
    xstans_output_set_geometry(&out, 0, 0, 3840, 2160, 3840, 2160);
    xstans_output_bind_hardware(&out, 0, 71, 41, 0x123);
    assert(out.connector_id == 71 && out.crtc_id == 41 && out.rr_output_id == 0x123);

    assert(xstans_output_set_scale_120(&out, 180));
    assert(out.logical_width == 2560 && out.logical_height == 1440);
    assert(!xstans_output_set_scale_120(&out, 0));

    mock_driver_t drv = { 0 };
    xstans_output_set_driver_callbacks(&out, mock_commit_color, mock_commit_vrr, &drv);

    xstans_color_state_t hdr = out.color;
    hdr.primaries = XSTANS_PRIMARIES_BT2020;
    hdr.transfer = XSTANS_TRANSFER_PQ;
    hdr.tonemap = XSTANS_TONEMAP_BT2390;
    hdr.hdr_enabled = true;
    hdr.max_luminance_nits = 1000.0f;
    assert(xstans_output_commit_color(&out, &hdr));
    assert(drv.color_commits == 1 && drv.last_hdr == true);
    assert((out.flags & XSTANS_OUTPUT_FLAG_HDR_ENABLED) != 0);

    /* VRR commit blocked when !vrr_capable, succeeds once vrr_capable=true */
    assert(!xstans_output_commit_vrr(&out, true));
    assert(drv.vrr_commits == 0);
    out.vrr_capable = true;
    assert(xstans_output_commit_vrr(&out, true));
    assert(drv.vrr_commits == 1 && drv.last_vrr == true);
    assert((out.flags & XSTANS_OUTPUT_FLAG_VRR_ENABLED) != 0);
}

static void
test_live_multi_output_display(void)
{
    int fd = connect_display();
    x11_handshake(fd);

    uint8_t present = 0, op = 0, ev_base = 0;
    x11_query_extension(fd, XSTANS_DISPLAY_NAME, &present, &op, &ev_base);
    assert(present == 1 && op >= 128);

    /* Query initial ListOutputs -> must report 2 distinct outputs on 1 X11 screen */
    xXstansDisplayListOutputsReq lo = xstans_display_req_list_outputs(op);
    write_all(fd, &lo, sizeof(lo));
    xXstansDisplayListOutputsReply lor;
    read_all(fd, &lor, sizeof(lor));
    assert(lor.type == 1 && lor.num_outputs == 2);

    xXstansDisplayOutputWire outs[2];
    read_all(fd, outs, sizeof(outs));
    assert(outs[0].output_id == 0 && strcmp(outs[0].connector_name, "VIRTUAL-0") == 0);
    assert(outs[1].output_id == 1 && strcmp(outs[1].connector_name, "VIRTUAL-1") == 0);
    assert(outs[0].physical_width == 1920 && outs[0].physical_height == 1080);
    assert(outs[1].physical_width == 1920 && outs[1].physical_height == 1080);

    /* Subscribe to OutputChangedNotify and configure output 0 (1.50x + HDR) ONLY */
    xXstansDisplaySelectInputReq sel = xstans_display_req_select_input(op, true);
    write_all(fd, &sel, sizeof(sel));

    xXstansDisplaySetOutputScaleReq ss = xstans_display_req_set_output_scale(op, 0, 180);
    write_all(fd, &ss, sizeof(ss));
    xXstansDisplayOutputChangedEvent ev;
    read_all(fd, &ev, sizeof(ev));
    assert(ev.type == ev_base + XstansDisplayOutputChanged);
    assert(ev.output_id == 0 && ev.scale_120 == 180 && ev.logical_width == 1280);

    xXstansDisplaySetOutputColorModeReq cm = xstans_display_req_set_output_color_mode(
        op, 0,
        XSTANS_PRIMARIES_BT2020, XSTANS_TRANSFER_PQ, XSTANS_TONEMAP_BT2390,
        true, 100000u, 50u);
    write_all(fd, &cm, sizeof(cm));
    read_all(fd, &ev, sizeof(ev));
    assert(ev.output_id == 0 && (ev.flags & XSTANS_OUTPUT_FLAG_HDR_ENABLED) != 0);

    /* Re-query ListOutputs: output 0 is 1.50x HDR while output 1 stays 1.00x SDR */
    write_all(fd, &lo, sizeof(lo));
    read_all(fd, &lor, sizeof(lor));
    assert(lor.num_outputs == 2);
    read_all(fd, outs, sizeof(outs));
    assert(outs[0].scale_120 == 180 && outs[0].logical_width == 1280);
    assert((outs[0].flags & XSTANS_OUTPUT_FLAG_HDR_ENABLED) != 0);
    assert(outs[0].primaries == XSTANS_PRIMARIES_BT2020);
    assert(outs[1].scale_120 == 120 && outs[1].logical_width == 1920);
    assert((outs[1].flags & XSTANS_OUTPUT_FLAG_HDR_ENABLED) == 0);
    assert(outs[1].primaries == XSTANS_PRIMARIES_SRGB);

    close(fd);
}

int
main(void)
{
    test_pure_topology_and_callbacks();
    test_live_multi_output_display();
    printf("xstans:output-topology-unit: GPU/CRTC/plane/clone & 2-output live XSTANS-DISPLAY passed\n");
    return 0;
}
