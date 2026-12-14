/* SPDX-License-Identifier: MIT
 *
 * xstans-ctl: zero-dependency C17 CLI utility for XSTANS-DISPLAY v1.0 &
 * XSTANS-CAP v1.0 (Phase 5, Wave 5A).
 *
 * Compiled strictly against public headers (include/xstans/). Supports
 * XAUTHORITY (MIT-MAGIC-COOKIE-1) when present so it works inside real
 * logind/greetd desktop sessions as well as headless tests.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "xstans/cap.h"
#include "xstans/cap_client.h"
#include "xstans/color.h"
#include "xstans/display_client.h"
#include "xstans/surface_proto.h"
#include "xstans/lock_proto.h"

static bool
write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0)
            return false;
        p += (size_t) n;
        len -= (size_t) n;
    }
    return true;
}

static bool
read_all(int fd, void *buf, size_t len)
{
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = read(fd, p, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0)
            return false;
        p += (size_t) n;
        len -= (size_t) n;
    }
    return true;
}

static bool
read_be16(FILE *fp, uint16_t *out)
{
    uint8_t b[2];
    if (fread(b, 1, 2, fp) != 2)
        return false;
    *out = (uint16_t) (((uint16_t) b[0] << 8) | b[1]);
    return true;
}

/* Minimal ~/.Xauthority / $XAUTHORITY MIT-MAGIC-COOKIE-1 reader */
static bool
load_xauth_cookie(const char *display_num,
                  char *proto_out, size_t proto_cap, uint16_t *proto_len,
                  uint8_t *data_out, size_t data_cap, uint16_t *data_len)
{
    *proto_len = 0;
    *data_len = 0;

    char path_buf[512];
    const char *auth_path = getenv("XAUTHORITY");
    if (!auth_path || auth_path[0] == '\0') {
        const char *home = getenv("HOME");
        if (!home)
            return false;
        snprintf(path_buf, sizeof(path_buf), "%s/.Xauthority", home);
        auth_path = path_buf;
    }

    FILE *fp = fopen(auth_path, "rb");
    if (!fp)
        return false;

    bool found = false;
    uint16_t family = 0;
    while (read_be16(fp, &family)) {
        uint16_t addr_len = 0, num_len = 0, name_len = 0, dlen = 0;
        char addr[256], num[64], name[128];
        uint8_t data[128];

        if (!read_be16(fp, &addr_len) || addr_len >= sizeof(addr) ||
            fread(addr, 1, addr_len, fp) != addr_len)
            break;
        addr[addr_len] = '\0';

        if (!read_be16(fp, &num_len) || num_len >= sizeof(num) ||
            fread(num, 1, num_len, fp) != num_len)
            break;
        num[num_len] = '\0';

        if (!read_be16(fp, &name_len) || name_len >= sizeof(name) ||
            fread(name, 1, name_len, fp) != name_len)
            break;
        name[name_len] = '\0';

        if (!read_be16(fp, &dlen) || dlen > sizeof(data) ||
            fread(data, 1, dlen, fp) != dlen)
            break;

        if ((num_len == 0 || strcmp(num, display_num) == 0) &&
            name_len < proto_cap && dlen <= data_cap) {
            memcpy(proto_out, name, name_len);
            proto_out[name_len] = '\0';
            *proto_len = name_len;
            memcpy(data_out, data, dlen);
            *data_len = dlen;
            found = true;
            break;
        }
    }

    fclose(fp);
    return found;
}

static int
connect_x11(void)
{
    const char *disp = getenv("DISPLAY");
    if (!disp || disp[0] == '\0') {
        fprintf(stderr, "xstans-ctl: DISPLAY is not set\n");
        return -1;
    }
    const char *colon = strrchr(disp, ':');
    if (!colon) {
        fprintf(stderr, "xstans-ctl: invalid DISPLAY '%s'\n", disp);
        return -1;
    }
    char dnum_str[32];
    size_t i = 0;
    for (const char *p = colon + 1; *p && *p != '.' && i + 1u < sizeof(dnum_str); p++)
        dnum_str[i++] = *p;
    dnum_str[i] = '\0';
    int dnum = atoi(dnum_str);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("xstans-ctl: socket");
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/.X11-unix/X%d", dnum);
    if (connect(fd, (struct sockaddr *) &addr, sizeof(addr)) != 0) {
        fprintf(stderr, "xstans-ctl: failed to connect to %s: %s\n",
                addr.sun_path, strerror(errno));
        close(fd);
        return -1;
    }

    char auth_proto[128] = { 0 };
    uint8_t auth_data[128] = { 0 };
    uint16_t auth_proto_len = 0, auth_data_len = 0;
    (void) load_xauth_cookie(dnum_str, auth_proto, sizeof(auth_proto), &auth_proto_len,
                             auth_data, sizeof(auth_data), &auth_data_len);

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
    } prefix = { byte_order, 0, 11, 0, auth_proto_len, auth_data_len, 0 };

    if (!write_all(fd, &prefix, sizeof(prefix))) {
        close(fd);
        return -1;
    }
    static const uint8_t zeros[4] = { 0, 0, 0, 0 };
    if (auth_proto_len > 0) {
        size_t pad = (4u - (auth_proto_len & 3u)) & 3u;
        if (!write_all(fd, auth_proto, auth_proto_len) || (pad && !write_all(fd, zeros, pad))) {
            close(fd);
            return -1;
        }
    }
    if (auth_data_len > 0) {
        size_t pad = (4u - (auth_data_len & 3u)) & 3u;
        if (!write_all(fd, auth_data, auth_data_len) || (pad && !write_all(fd, zeros, pad))) {
            close(fd);
            return -1;
        }
    }

    uint8_t hdr[8];
    if (!read_all(fd, hdr, sizeof(hdr))) {
        fprintf(stderr, "xstans-ctl: handshake read failed\n");
        close(fd);
        return -1;
    }
    uint16_t extra_words = 0;
    memcpy(&extra_words, hdr + 6, 2);
    size_t extra_bytes = (size_t) extra_words * 4u;
    uint8_t *body = extra_bytes ? malloc(extra_bytes) : NULL;
    if (extra_bytes && (!body || !read_all(fd, body, extra_bytes))) {
        free(body);
        close(fd);
        return -1;
    }
    if (hdr[0] != 1) {
        fprintf(stderr, "xstans-ctl: X11 connection rejected (status=%u)\n", hdr[0]);
        free(body);
        close(fd);
        return -1;
    }
    free(body);
    return fd;
}

static bool
query_extension(int fd, const char *name, uint8_t *opcode, uint8_t *first_event)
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
    if (!write_all(fd, req, 8u + padded))
        return false;

    uint8_t rep[32];
    if (!read_all(fd, rep, sizeof(rep)) || rep[0] != 1 || rep[8] != 1)
        return false;
    *opcode = rep[9];
    *first_event = rep[10];
    return true;
}

static bool
sync_or_check_error(int fd, uint8_t *out_error_code)
{
    uint8_t req[4] = { 43, 0, 1, 0 }; /* X_GetInputFocus */
    if (!write_all(fd, req, sizeof(req)))
        return false;
    for (;;) {
        uint8_t pkt[32];
        if (!read_all(fd, pkt, sizeof(pkt)))
            return false;
        if (pkt[0] == 0) {
            if (out_error_code)
                *out_error_code = pkt[1];
            /* Drain the GetInputFocus reply still queued */
            uint8_t rep[32];
            (void) read_all(fd, rep, sizeof(rep));
            return false;
        }
        if (pkt[0] == 1)
            return true;
    }
}

static const char *
mode_name(uint8_t mode)
{
    switch (mode) {
    case XSTANS_CAP_MODE_DISABLED:   return "disabled";
    case XSTANS_CAP_MODE_PERMISSIVE: return "permissive";
    case XSTANS_CAP_MODE_ENFORCE:    return "enforce";
    default:                         return "unknown";
    }
}

static const char *
cap_id_str(uint32_t id)
{
    switch (id) {
    case XSTANS_CAP_ID_WINDOW_MANAGE:      return "window.manage";
    case XSTANS_CAP_ID_DISPLAY_INTROSPECT: return "display.introspect";
    case XSTANS_CAP_ID_DISPLAY_CAPTURE:    return "display.capture";
    case XSTANS_CAP_ID_INPUT_HOTKEY:       return "input.hotkey";
    case XSTANS_CAP_ID_INPUT_INJECT:       return "input.inject";
    case XSTANS_CAP_ID_SELECTION_BRIDGE:   return "selection.bridge";
    case XSTANS_CAP_ID_DISPLAY_CONFIGURE:  return "display.configure";
    case XSTANS_CAP_ID_SESSION_LOCK:       return "session.lock";
    default:                               return "unknown";
    }
}

static uint32_t
parse_cap_id(const char *name)
{
    for (uint32_t id = 1u; id <= XSTANS_CAP_ID_MAX; id++) {
        if (strcmp(name, cap_id_str(id)) == 0)
            return id;
    }
    return 0;
}

static const char *
primaries_str(uint8_t p)
{
    switch (p) {
    case XSTANS_PRIMARIES_SRGB:   return "sRGB";
    case XSTANS_PRIMARIES_P3_D65: return "DCI-P3";
    case XSTANS_PRIMARIES_BT2020: return "BT.2020";
    default:                      return "unknown";
    }
}

static const char *
transfer_str(uint8_t t)
{
    switch (t) {
    case XSTANS_TRANSFER_SRGB:   return "sRGB";
    case XSTANS_TRANSFER_LINEAR: return "Linear";
    case XSTANS_TRANSFER_PQ:     return "PQ";
    case XSTANS_TRANSFER_HLG:    return "HLG";
    default:                     return "unknown";
    }
}

static int
cmd_outputs(int fd)
{
    uint8_t op = 0, ev = 0;
    if (!query_extension(fd, XSTANS_DISPLAY_NAME, &op, &ev)) {
        fprintf(stderr, "xstans-ctl: XSTANS-DISPLAY extension not available\n");
        return 1;
    }

    xXstansDisplayListOutputsReq req = xstans_display_req_list_outputs(op);
    if (!write_all(fd, &req, sizeof(req)))
        return 1;

    xXstansDisplayListOutputsReply rep;
    if (!read_all(fd, &rep, sizeof(rep)) || rep.type != 1)
        return 1;

    printf("outputs=%u\n", rep.num_outputs);
    for (uint32_t i = 0; i < rep.num_outputs; i++) {
        xXstansDisplayOutputWire o;
        if (!read_all(fd, &o, sizeof(o)))
            return 1;
        printf("output[%u] name=%s phys=%ux%u logical=%ux%u pos=%d,%d scale=%u/120(%.2fx) "
               "color=%s/%s hdr=%s max_nits=%.1f\n",
               o.output_id, o.connector_name,
               o.physical_width, o.physical_height,
               o.logical_width, o.logical_height,
               o.logical_x, o.logical_y,
               o.scale_120, (double) o.scale_120 / (double) XSTANS_SCALE_DENOM,
               primaries_str(o.primaries), transfer_str(o.transfer),
               (o.flags & XSTANS_OUTPUT_FLAG_HDR_ENABLED) ? "on" : "off",
               (double) o.max_luminance_nits_x100 / 100.0);
    }
    return 0;
}

static int
cmd_set_scale(int fd, uint32_t out_id, uint32_t scale_120)
{
    uint8_t op = 0, ev = 0;
    if (!query_extension(fd, XSTANS_DISPLAY_NAME, &op, &ev)) {
        fprintf(stderr, "xstans-ctl: XSTANS-DISPLAY extension not available\n");
        return 1;
    }

    xXstansDisplaySetOutputScaleReq req =
        xstans_display_req_set_output_scale(op, out_id, scale_120);
    if (!write_all(fd, &req, sizeof(req)))
        return 1;

    uint8_t err = 0;
    if (!sync_or_check_error(fd, &err)) {
        fprintf(stderr, "xstans-ctl: SetOutputScale failed (X11 error=%u)\n", err);
        return 1;
    }
    printf("output[%u] scale=%u/120 (%.2fx)\n",
           out_id, scale_120, (double) scale_120 / (double) XSTANS_SCALE_DENOM);
    return 0;
}

static int
cmd_set_hdr(int fd, uint32_t out_id, bool enable, double max_nits)
{
    uint8_t op = 0, ev = 0;
    if (!query_extension(fd, XSTANS_DISPLAY_NAME, &op, &ev)) {
        fprintf(stderr, "xstans-ctl: XSTANS-DISPLAY extension not available\n");
        return 1;
    }

    xXstansDisplaySetOutputColorModeReq req = xstans_display_req_set_output_color_mode(
        op, out_id,
        enable ? XSTANS_PRIMARIES_BT2020 : XSTANS_PRIMARIES_SRGB,
        enable ? XSTANS_TRANSFER_PQ : XSTANS_TRANSFER_SRGB,
        enable ? XSTANS_TONEMAP_BT2390 : XSTANS_TONEMAP_CLIP,
        enable,
        (uint32_t) (max_nits * 100.0),
        enable ? 50u : 2000u);
    if (!write_all(fd, &req, sizeof(req)))
        return 1;

    uint8_t err = 0;
    if (!sync_or_check_error(fd, &err)) {
        fprintf(stderr, "xstans-ctl: SetOutputColorMode failed (X11 error=%u)\n", err);
        return 1;
    }
    printf("output[%u] hdr=%s max_nits=%.1f\n", out_id, enable ? "on" : "off", max_nits);
    return 0;
}

static int
cmd_cap_status(int fd)
{
    uint8_t op = 0, ev = 0;
    if (!query_extension(fd, XSTANS_CAP_EXT_NAME, &op, &ev)) {
        fprintf(stderr, "xstans-ctl: XSTANS-CAP extension not available\n");
        return 1;
    }

    xXstansCapQueryVersionReq qv = xstans_cap_req_query_version(op);
    if (!write_all(fd, &qv, sizeof(qv)))
        return 1;
    xXstansCapQueryVersionReply qvr;
    if (!read_all(fd, &qvr, sizeof(qvr)) || qvr.type != 1)
        return 1;

    xXstansCapQuerySelfReq qs = xstans_cap_req_query_self(op);
    if (!write_all(fd, &qs, sizeof(qs)))
        return 1;
    xXstansCapQuerySelfReply qsr;
    if (!read_all(fd, &qsr, sizeof(qsr)) || qsr.type != 1)
        return 1;

    printf("xstans-cap version=%u.%u abi=%u mode=%s uid=%u pid=%u peercred=%u grants=%u\n",
           qvr.major_version, qvr.minor_version, qvr.abi_version,
           mode_name(qvr.enforcement_mode),
           qsr.client_uid, qsr.client_pid, qsr.has_peercred, qsr.num_grants);
    for (uint32_t i = 0; i < qsr.num_grants; i++) {
        xXstansCapGrantWire g;
        if (!read_all(fd, &g, sizeof(g)))
            return 1;
        printf("  grant cap=%s target=0x%llx expires_ms=%llu\n",
               cap_id_str(g.cap_id),
               (unsigned long long) g.target_object_id,
               (unsigned long long) g.expires_monotonic_ms);
    }
    return 0;
}

static int
cmd_cap_request(int fd, const char *cap_name, const char *reason)
{
    uint32_t cap_id = parse_cap_id(cap_name);
    if (cap_id == 0) {
        fprintf(stderr, "xstans-ctl: unknown capability '%s'\n", cap_name);
        return 1;
    }

    uint8_t op = 0, ev_base = 0;
    if (!query_extension(fd, XSTANS_CAP_EXT_NAME, &op, &ev_base)) {
        fprintf(stderr, "xstans-ctl: XSTANS-CAP extension not available\n");
        return 1;
    }

    xXstansCapSelectInputReq si = xstans_cap_req_select_input(op, true);
    if (!write_all(fd, &si, sizeof(si)))
        return 1;

    uint16_t rlen = reason ? (uint16_t) strlen(reason) : 0;
    if (rlen > XSTANS_CAP_MAX_REASON_LEN)
        rlen = XSTANS_CAP_MAX_REASON_LEN;
    size_t padded = xstans_cap_pad4(rlen);
    xXstansCapRequestReq req = xstans_cap_req_request(op, cap_id, XSTANS_CAP_FLAG_SESSION, 0, rlen);
    if (!write_all(fd, &req, sizeof(req)))
        return 1;
    if (padded > 0) {
        uint8_t padbuf[XSTANS_CAP_MAX_REASON_LEN + 4];
        memset(padbuf, 0, padded);
        memcpy(padbuf, reason, rlen);
        if (!write_all(fd, padbuf, padded))
            return 1;
    }

    xXstansCapRequestReply rep;
    if (!read_all(fd, &rep, sizeof(rep)) || rep.type != 1)
        return 1;

    if (rep.status == XSTANS_CAP_STATUS_GRANTED) {
        printf("cap=%s status=granted\n", cap_name);
        return 0;
    }
    if (rep.status == XSTANS_CAP_STATUS_DENIED) {
        printf("cap=%s status=denied\n", cap_name);
        return 2;
    }

    /* PENDING: wait for asynchronous XstansCapChangedNotify from delegate */
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    while (poll(&pfd, 1, 15000) > 0) {
        xXstansCapChangedEvent ev;
        if (!read_all(fd, &ev, sizeof(ev)))
            break;
        if (ev.type == ev_base + XstansCapChanged && ev.request_id == rep.request_id) {
            bool ok = (ev.status == XSTANS_CAP_STATUS_GRANTED);
            printf("cap=%s status=%s\n", cap_name, ok ? "granted" : "denied");
            return ok ? 0 : 2;
        }
    }
    fprintf(stderr, "xstans-ctl: timed out waiting for capability verdict\n");
    return 2;
}

static int
cmd_cap_share(int fd, const char *cap_name, uint32_t peer_pid, uint32_t win_id, uint64_t ttl_ms)
{
    uint32_t cap_id = parse_cap_id(cap_name);
    if (cap_id == 0) {
        fprintf(stderr, "xstans-ctl: unknown capability '%s'\n", cap_name);
        return 1;
    }

    uint8_t op = 0, ev_base = 0;
    if (!query_extension(fd, XSTANS_CAP_EXT_NAME, &op, &ev_base)) {
        fprintf(stderr, "xstans-ctl: XSTANS-CAP extension not available\n");
        return 1;
    }

    xXstansCapShareObjectReq req =
        xstans_cap_req_share_object(op, cap_id, peer_pid, win_id, ttl_ms);
    if (!write_all(fd, &req, sizeof(req)))
        return 1;

    uint8_t err = 0;
    if (!sync_or_check_error(fd, &err)) {
        fprintf(stderr, "xstans-ctl: ShareObject failed (X11 error=%u)\n", err);
        return 1;
    }
    printf("shared cap=%s window=0x%x peer_pid=%u ttl_ms=%llu\n",
           cap_name, win_id, peer_pid, (unsigned long long) ttl_ms);
    return 0;
}

static int
cmd_compositor_mode(int fd)
{
    uint8_t op = 0, ev = 0;
    if (!query_extension(fd, XSTANS_SURFACE_EXT_NAME, &op, &ev)) {
        fprintf(stderr, "xstans-ctl: XSTANS-SURFACE extension not available\n");
        return 1;
    }

    xXstansSurfaceQueryVersionReq qv = xstans_surface_req_query_version(op);
    if (!write_all(fd, &qv, sizeof(qv)))
        return 1;
    xXstansSurfaceQueryVersionReply qvr;
    if (!read_all(fd, &qvr, sizeof(qvr)) || qvr.type != 1)
        return 1;

    xXstansSurfaceQueryCompositorModeReq qm = xstans_surface_req_query_compositor_mode(op);
    if (!write_all(fd, &qm, sizeof(qm)))
        return 1;
    xXstansSurfaceQueryCompositorModeReply qmr;
    if (!read_all(fd, &qmr, sizeof(qmr)) || qmr.type != 1)
        return 1;

    printf("xstans-surface version=%u.%u mode=%s active_cm_pid=%u caps=0x%x\n",
           qvr.major_version, qvr.minor_version,
           qmr.compositor_mode == XSTANS_COMPOSITOR_MODE_NATIVE ? "native" : "external",
           qmr.active_cm_pid, qmr.capabilities);
    return 0;
}


static int
cmd_lock_status(int fd)
{
    uint8_t op = 0, ev = 0;
    if (!query_extension(fd, XSTANS_LOCK_EXT_NAME, &op, &ev)) {
        fprintf(stderr, "xstans-ctl: XSTANS-LOCK extension not available\n");
        return 1;
    }

    xXstansLockQueryVersionReq qv = xstans_lock_req_query_version(op);
    if (!write_all(fd, &qv, sizeof(qv)))
        return 1;
    xXstansLockQueryVersionReply qvr;
    if (!read_all(fd, &qvr, sizeof(qvr)) || qvr.type != 1)
        return 1;

    xXstansLockQueryStateReq qs = xstans_lock_req_query_state(op);
    if (!write_all(fd, &qs, sizeof(qs)))
        return 1;
    xXstansLockQueryStateReply qsr;
    if (!read_all(fd, &qsr, sizeof(qsr)) || qsr.type != 1)
        return 1;

    const char *sname = "unlocked";
    if (qsr.lock_state == XSTANS_LOCK_STATE_LOCKED)
        sname = "locked";
    else if (qsr.lock_state == XSTANS_LOCK_STATE_DEAD_LOCKED)
        sname = "dead-locked";

    printf("xstans-lock version=%u.%u state=%s owner_pid=%u window=0x%x\n",
           qvr.major_version, qvr.minor_version,
           sname, qsr.owner_pid, qsr.lock_window);
    return 0;
}

static void
usage(void)
{
    fprintf(stderr,
            "Usage: xstans-ctl <command> [args]\n"
            "  outputs                                    List XSTANS-DISPLAY outputs\n"
            "  set-scale <output_id> <scale_120>          Set output scale (60..480, 120=1.0x)\n"
            "  set-hdr <output_id> <on|off> [max_nits]    Toggle BT.2020/PQ HDR color mode\n"
            "  compositor-mode                            Show XSTANS-SURFACE v2 compositor mode\n"
            "  lock-status                                Show XSTANS-LOCK fail-closed lock state\n"
            "  cap-status                                 Show XSTANS-CAP mode, identity & grants\n"
            "  cap-request <cap> [reason]                 Request capability via XSTANS-CAP\n"
            "  cap-share <cap> <peer_pid> <xid> [ttl_ms]  Share own window with peer PID\n");
}

int
main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage();
        return argc < 2 ? 1 : 0;
    }

    int fd = connect_x11();
    if (fd < 0)
        return 1;

    int rc = 1;
    if (strcmp(argv[1], "outputs") == 0) {
        rc = cmd_outputs(fd);
    } else if (strcmp(argv[1], "set-scale") == 0 && argc >= 4) {
        rc = cmd_set_scale(fd, (uint32_t) strtoul(argv[2], NULL, 0),
                           (uint32_t) strtoul(argv[3], NULL, 0));
    } else if (strcmp(argv[1], "set-hdr") == 0 && argc >= 4) {
        bool on = (strcmp(argv[3], "on") == 0 || strcmp(argv[3], "1") == 0);
        double nits = argc >= 5 ? atof(argv[4]) : (on ? 1000.0 : 80.0);
        rc = cmd_set_hdr(fd, (uint32_t) strtoul(argv[2], NULL, 0), on, nits);
    } else if (strcmp(argv[1], "compositor-mode") == 0) {
        rc = cmd_compositor_mode(fd);
    } else if (strcmp(argv[1], "lock-status") == 0) {
        rc = cmd_lock_status(fd);
    } else if (strcmp(argv[1], "cap-status") == 0) {
        rc = cmd_cap_status(fd);
    } else if (strcmp(argv[1], "cap-request") == 0 && argc >= 3) {
        rc = cmd_cap_request(fd, argv[2], argc >= 4 ? argv[3] : "xstans-ctl");
    } else if (strcmp(argv[1], "cap-share") == 0 && argc >= 5) {
        uint64_t ttl = argc >= 6 ? strtoull(argv[5], NULL, 0) : 0;
        rc = cmd_cap_share(fd, argv[2],
                           (uint32_t) strtoul(argv[3], NULL, 0),
                           (uint32_t) strtoul(argv[4], NULL, 0), ttl);
    } else {
        usage();
        rc = 1;
    }

    close(fd);
    return rc;
}
