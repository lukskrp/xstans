/* SPDX-License-Identifier: MIT
 *
 * xstans-screencast — Zero-Copy PipeWire & xdg-desktop-portal ScreenCast bridge
 * for the xstans display server (Phase 9 Wave 9D).
 *
 * Security invariants:
 *   1. Strictly gated by XSTANS-CAP (`display.capture`, supporting policy allow,
 *      per-window ShareObject, and Starah ASK delegation; fail-closed on deny).
 *   2. Observes XSTANS-LOCK (`QueryState` + `XstansLockStateChanged`): while
 *      LOCKED or DEAD_LOCKED, emits opaque black frames and refuses pixel reads.
 *   3. Zero-copy DMA-BUF path via CompositeNameWindowPixmap + DRI3
 *      BuffersFromPixmap (`SPA_DATA_DmaBuf`) with automatic `X_GetImage`
 *      (`SPA_DATA_MemPtr`) fallback on software fb / headless backends.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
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
#include "xstans/cap_proto.h"
#include "xstans/display_client.h"
#include "xstans/lock_proto.h"
#include "xstans/proto.h"

#if defined(HAVE_PIPEWIRE) && defined(HAVE_SD_BUS)
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <systemd/sd-bus.h>
#endif

#define X_COMPOSITE_QUERY_VERSION     0u
#define X_COMPOSITE_NAME_WINDOW_PIX   6u
#define X_DRI3_QUERY_VERSION          0u
#define X_DRI3_BUFFERS_FROM_PIXMAP    8u
#define MAX_SC_OUTPUTS                32u

typedef struct {
    int      fd;
    uint32_t root;
    uint32_t rid_base;
    uint32_t next_rid;
    uint16_t screen_w;
    uint16_t screen_h;
    uint8_t  cap_op;
    uint8_t  cap_ev;
    uint8_t  disp_op;
    uint8_t  disp_ev;
    uint8_t  lock_op;
    uint8_t  lock_ev;
    uint8_t  comp_op;
    uint8_t  dri3_op;
    bool     has_cap;
    bool     has_disp;
    bool     has_lock;
    bool     has_comp;
    bool     has_dri3;
    uint8_t  lock_state;
} xstans_sc_x11_t;

typedef struct {
    int      fd;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t offset;
    uint64_t modifier;
    uint8_t  depth;
    uint8_t  bpp;
} xstans_sc_dmabuf_t;

static volatile sig_atomic_t g_stop = 0;

static void
on_signal(int sig)
{
    (void) sig;
    g_stop = 1;
}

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
read_reply_or_error(xstans_sc_x11_t *x, uint8_t out_hdr[32], uint8_t *out_err_code)
{
    if (out_err_code)
        *out_err_code = 0;

    for (;;) {
        if (!read_all(x->fd, out_hdr, 32))
            return false;

        if (out_hdr[0] == 1)
            return true;

        if (out_hdr[0] == 0) {
            if (out_err_code)
                *out_err_code = out_hdr[1];
            return false;
        }

        uint8_t ev = out_hdr[0] & 0x7fu;
        if (x->has_lock && ev == (uint8_t) (x->lock_ev + XstansLockStateChanged)) {
            x->lock_state = out_hdr[1];
        } else if (ev == 35 /* GenericEvent */) {
            uint32_t extra_words = 0;
            memcpy(&extra_words, out_hdr + 4, 4);
            size_t skip = (size_t) extra_words * 4u;
            uint8_t scratch[256];
            while (skip > 0) {
                size_t chunk = skip > sizeof(scratch) ? sizeof(scratch) : skip;
                if (!read_all(x->fd, scratch, chunk))
                    return false;
                skip -= chunk;
            }
        }
    }
}

static bool
query_extension(xstans_sc_x11_t *x, const char *name,
                uint8_t *out_op, uint8_t *out_ev)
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
    if (!write_all(x->fd, req, (size_t) words * 4u))
        return false;

    uint8_t rep[32];
    if (!read_reply_or_error(x, rep, NULL))
        return false;
    if (!rep[8])
        return false;
    if (out_op)
        *out_op = rep[9];
    if (out_ev)
        *out_ev = rep[10];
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

/* Minimal $XAUTHORITY / ~/.Xauthority MIT-MAGIC-COOKIE-1 reader */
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

static bool
x11_connect(xstans_sc_x11_t *x)
{
    memset(x, 0, sizeof(*x));
    x->fd = -1;

    const char *disp = getenv("DISPLAY");
    if (!disp || disp[0] == '\0')
        return false;
    const char *colon = strrchr(disp, ':');
    if (!colon)
        return false;

    char dnum_str[32];
    size_t di = 0;
    for (const char *p = colon + 1; *p && *p != '.' && di + 1u < sizeof(dnum_str); p++)
        dnum_str[di++] = *p;
    dnum_str[di] = '\0';
    int dnum = atoi(dnum_str);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/.X11-unix/X%d", dnum);
    if (connect(fd, (struct sockaddr *) &addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    char auth_proto[128] = { 0 };
    uint8_t auth_data[128] = { 0 };
    uint16_t auth_proto_len = 0, auth_data_len = 0;
    (void) load_xauth_cookie(dnum_str,
                             auth_proto, sizeof(auth_proto), &auth_proto_len,
                             auth_data, sizeof(auth_data), &auth_data_len);

    uint16_t endian = 1;
    struct {
        uint8_t  byteOrder;
        uint8_t  pad0;
        uint16_t majorVersion;
        uint16_t minorVersion;
        uint16_t nbytesAuthProto;
        uint16_t nbytesAuthString;
        uint16_t pad1;
    } prefix = {
        (*(uint8_t *) &endian) ? 'l' : 'B',
        0, 11, 0,
        auth_proto_len, auth_data_len, 0
    };

    if (!write_all(fd, &prefix, sizeof(prefix))) {
        close(fd);
        return false;
    }
    static const uint8_t zeros[4] = { 0, 0, 0, 0 };
    if (auth_proto_len > 0) {
        size_t pad = (4u - (auth_proto_len & 3u)) & 3u;
        if (!write_all(fd, auth_proto, auth_proto_len) || (pad && !write_all(fd, zeros, pad))) {
            close(fd);
            return false;
        }
    }
    if (auth_data_len > 0) {
        size_t pad = (4u - (auth_data_len & 3u)) & 3u;
        if (!write_all(fd, auth_data, auth_data_len) || (pad && !write_all(fd, zeros, pad))) {
            close(fd);
            return false;
        }
    }

    uint8_t hdr[8];
    if (!read_all(fd, hdr, sizeof(hdr)) || hdr[0] != 1) {
        close(fd);
        return false;
    }

    uint16_t extra_words = 0;
    memcpy(&extra_words, hdr + 6, 2);
    size_t extra_bytes = (size_t) extra_words * 4u;
    uint8_t *body = malloc(extra_bytes);
    if (!body || !read_all(fd, body, extra_bytes)) {
        free(body);
        close(fd);
        return false;
    }

    uint16_t vendor_len = 0;
    uint8_t num_formats = body[21];
    memcpy(&x->rid_base, body + 4, 4);
    memcpy(&vendor_len, body + 16, 2);
    size_t vendor_padded = ((size_t) vendor_len + 3u) & ~3u;
    size_t screen_off = 32u + vendor_padded + (size_t) num_formats * 8u;
    if (screen_off + 24u > extra_bytes) {
        free(body);
        close(fd);
        return false;
    }

    memcpy(&x->root, body + screen_off, 4);
    memcpy(&x->screen_w, body + screen_off + 20u, 2);
    memcpy(&x->screen_h, body + screen_off + 22u, 2);
    free(body);

    x->fd = fd;
    x->next_rid = x->rid_base + 1u;

    x->has_cap = query_extension(x, XSTANS_CAP_EXT_NAME, &x->cap_op, &x->cap_ev);
    x->has_disp = query_extension(x, XSTANS_DISPLAY_NAME, &x->disp_op, &x->disp_ev);
    x->has_lock = query_extension(x, XSTANS_LOCK_EXT_NAME, &x->lock_op, &x->lock_ev);
    x->has_comp = query_extension(x, "Composite", &x->comp_op, NULL);
    x->has_dri3 = query_extension(x, "DRI3", &x->dri3_op, NULL);

    /* Negotiate Composite 0.2 and DRI3 1.2 if available */
    if (x->has_comp) {
        struct {
            uint8_t  op;
            uint8_t  minor;
            uint16_t len;
            uint32_t maj;
            uint32_t min;
        } req = { x->comp_op, X_COMPOSITE_QUERY_VERSION, 3, 0, 4 };
        uint8_t rep[32];
        if (!write_all(x->fd, &req, sizeof(req)) || !read_reply_or_error(x, rep, NULL))
            x->has_comp = false;
    }
    if (x->has_dri3) {
        struct {
            uint8_t  op;
            uint8_t  minor;
            uint16_t len;
            uint32_t maj;
            uint32_t min;
        } req = { x->dri3_op, X_DRI3_QUERY_VERSION, 3, 1, 2 };
        uint8_t rep[32];
        if (!write_all(x->fd, &req, sizeof(req)) || !read_reply_or_error(x, rep, NULL))
            x->has_dri3 = false;
    }
    return true;
}

static void
x11_disconnect(xstans_sc_x11_t *x)
{
    if (x->fd >= 0) {
        close(x->fd);
        x->fd = -1;
    }
}

static size_t
xstans_sc_list_outputs(xstans_sc_x11_t *x,
                       xXstansDisplayOutputWire *outs,
                       size_t max_outs)
{
    if (!x->has_disp || !outs || max_outs == 0)
        return 0;

    xXstansDisplayListOutputsReq req = xstans_display_req_list_outputs(x->disp_op);
    if (!write_all(x->fd, &req, sizeof(req)))
        return 0;

    uint8_t raw[32];
    if (!read_reply_or_error(x, raw, NULL))
        return 0;

    xXstansDisplayListOutputsReply rep;
    memcpy(&rep, raw, sizeof(rep));
    size_t total = rep.num_outputs;
    size_t kept = 0;
    for (size_t i = 0; i < total; i++) {
        xXstansDisplayOutputWire w;
        if (!read_all(x->fd, &w, sizeof(w)))
            break;
        if (kept < max_outs)
            outs[kept++] = w;
    }
    return kept;
}

static uint8_t
xstans_sc_query_lock(xstans_sc_x11_t *x, bool subscribe)
{
    if (!x->has_lock)
        return XSTANS_LOCK_STATE_UNLOCKED;

    if (subscribe) {
        xXstansLockSelectInputReq sub = xstans_lock_req_select_input(x->lock_op, true);
        (void) write_all(x->fd, &sub, sizeof(sub));
    }

    xXstansLockQueryStateReq req = xstans_lock_req_query_state(x->lock_op);
    if (!write_all(x->fd, &req, sizeof(req)))
        return XSTANS_LOCK_STATE_LOCKED; /* fail-closed */

    uint8_t raw[32];
    if (!read_reply_or_error(x, raw, NULL))
        return XSTANS_LOCK_STATE_LOCKED; /* fail-closed */

    xXstansLockQueryStateReply rep;
    memcpy(&rep, raw, sizeof(rep));
    x->lock_state = rep.lock_state;
    return rep.lock_state;
}

static void
xstans_sc_drain_events(xstans_sc_x11_t *x)
{
    struct pollfd pfd = { .fd = x->fd, .events = POLLIN };
    while (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
        uint8_t pkt[32];
        if (!read_all(x->fd, pkt, 32))
            break;
        uint8_t ev = pkt[0] & 0x7fu;
        if (x->has_lock && ev == (uint8_t) (x->lock_ev + XstansLockStateChanged))
            x->lock_state = pkt[1];
    }
}

static bool
xstans_sc_request_capture(xstans_sc_x11_t *x, uint64_t target_obj_id)
{
    if (!x->has_cap)
        return false; /* fail-closed if XSTANS-CAP is unavailable */

    const char *reason = "xstans-screencast";
    uint16_t rlen = (uint16_t) strlen(reason);
    size_t padded = xstans_cap_pad4(rlen);

    xXstansCapSelectInputReq sel = xstans_cap_req_select_input(x->cap_op, true);
    (void) write_all(x->fd, &sel, sizeof(sel));

    xXstansCapRequestReq req =
        xstans_cap_req_request(x->cap_op,
                               XSTANS_CAP_ID_DISPLAY_CAPTURE,
                               XSTANS_CAP_FLAG_SESSION,
                               target_obj_id,
                               rlen);

    uint8_t buf[sizeof(req) + 64];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, &req, sizeof(req));
    memcpy(buf + sizeof(req), reason, rlen);
    if (!write_all(x->fd, buf, sizeof(req) + padded))
        return false;

    uint8_t raw[32];
    if (!read_reply_or_error(x, raw, NULL))
        return false;

    xXstansCapRequestReply rep;
    memcpy(&rep, raw, sizeof(rep));
    if (rep.status == XSTANS_CAP_STATUS_GRANTED)
        return true;
    if (rep.status != XSTANS_CAP_STATUS_PENDING)
        return false;

    /* Wait up to 6 seconds for Starah ASK delegation outcome (fail-closed) */
    struct pollfd pfd = { .fd = x->fd, .events = POLLIN };
    int elapsed = 0;
    while (elapsed < 6000) {
        int rc = poll(&pfd, 1, 100);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (rc == 0) {
            elapsed += 100;
            continue;
        }
        uint8_t pkt[32];
        if (!read_all(x->fd, pkt, 32))
            return false;
        uint8_t ev = pkt[0] & 0x7fu;
        if (ev == (uint8_t) (x->cap_ev + XstansCapChanged)) {
            xXstansCapChangedEvent ce;
            memcpy(&ce, pkt, sizeof(ce));
            if (ce.request_id == rep.request_id || ce.cap_id == XSTANS_CAP_ID_DISPLAY_CAPTURE)
                return ce.status == XSTANS_CAP_STATUS_GRANTED;
        }
    }
    return false;
}

static bool
xstans_sc_capture_dmabuf(xstans_sc_x11_t *x,
                         uint32_t window_id,
                         xstans_sc_dmabuf_t *out)
{
    memset(out, 0, sizeof(*out));
    out->fd = -1;

    if (!x->has_comp || !x->has_dri3 || window_id == 0)
        return false;

    uint32_t pix = x->next_rid++;
    struct {
        uint8_t  op;
        uint8_t  minor;
        uint16_t len;
        uint32_t window;
        uint32_t pixmap;
    } nwp = { x->comp_op, X_COMPOSITE_NAME_WINDOW_PIX, 3, window_id, pix };

    struct {
        uint8_t  op;
        uint8_t  minor;
        uint16_t len;
        uint32_t pixmap;
    } bfp = { x->dri3_op, X_DRI3_BUFFERS_FROM_PIXMAP, 2, pix };

    if (!write_all(x->fd, &nwp, sizeof(nwp)) || !write_all(x->fd, &bfp, sizeof(bfp)))
        return false;

    /* Receive 32-byte reply header + optional SCM_RIGHTS DMA-BUF FDs */
    uint8_t rep[32];
    char cbuf[CMSG_SPACE(sizeof(int) * 4)];
    memset(cbuf, 0, sizeof(cbuf));
    struct iovec iov = { .iov_base = rep, .iov_len = sizeof(rep) };
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);

    ssize_t n = recvmsg(x->fd, &msg, MSG_WAITALL);
    int fds[4] = { -1, -1, -1, -1 };
    int nfds = 0;
    for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
            size_t count = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            const int *src = (const int *) CMSG_DATA(cmsg);
            for (size_t i = 0; i < count && nfds < 4; i++)
                fds[nfds++] = src[i];
        }
    }

    /* Free temporary named pixmap XID immediately */
    struct {
        uint8_t  op;
        uint8_t  pad;
        uint16_t len;
        uint32_t pixmap;
    } fp = { 54 /* FreePixmap */, 0, 2, pix };
    (void) write_all(x->fd, &fp, sizeof(fp));

    if (n != 32 || rep[0] != 1) {
        for (int i = 0; i < nfds; i++)
            close(fds[i]);
        return false;
    }

    uint8_t nbuf = rep[1];
    uint32_t extra_words = 0;
    uint16_t w = 0, h = 0;
    uint64_t mod = 0;
    memcpy(&extra_words, rep + 4, 4);
    memcpy(&w, rep + 8, 2);
    memcpy(&h, rep + 10, 2);
    memcpy(&mod, rep + 16, 8);
    out->depth = rep[24];
    out->bpp = rep[25];

    size_t extra_bytes = (size_t) extra_words * 4u;
    uint8_t *extra = extra_bytes ? malloc(extra_bytes) : NULL;
    if (extra_bytes > 0 && (!extra || !read_all(x->fd, extra, extra_bytes))) {
        free(extra);
        for (int i = 0; i < nfds; i++)
            close(fds[i]);
        return false;
    }

    bool ok = false;
    if (nbuf >= 1 && nfds >= 1 && extra_bytes >= (size_t) nbuf * 8u) {
        uint32_t stride0 = 0, offset0 = 0;
        memcpy(&stride0, extra, 4);
        memcpy(&offset0, extra + (size_t) nbuf * 4u, 4);
        out->fd = fds[0];
        out->width = w;
        out->height = h;
        out->stride = stride0;
        out->offset = offset0;
        out->modifier = mod;
        fds[0] = -1;
        ok = true;
    }

    free(extra);
    for (int i = 0; i < nfds; i++) {
        if (fds[i] >= 0)
            close(fds[i]);
    }
    return ok;
}

static ssize_t
xstans_sc_capture_getimage(xstans_sc_x11_t *x,
                           uint32_t drawable,
                           int16_t gx, int16_t gy,
                           uint16_t gw, uint16_t gh,
                           uint8_t *dst_buf,
                           size_t dst_cap)
{
    struct {
        uint8_t  op;
        uint8_t  format;
        uint16_t len;
        uint32_t drawable;
        int16_t  x;
        int16_t  y;
        uint16_t width;
        uint16_t height;
        uint32_t plane_mask;
    } req = { 73 /* GetImage */, 2 /* ZPixmap */, 5, drawable, gx, gy, gw, gh, 0xFFFFFFFFu };

    if (!write_all(x->fd, &req, sizeof(req)))
        return -EIO;

    uint8_t rep[32];
    uint8_t err = 0;
    if (!read_reply_or_error(x, rep, &err))
        return (err == 10 /* BadAccess */) ? -EACCES : -EIO;

    uint32_t words = 0;
    memcpy(&words, rep + 4, 4);
    size_t nbytes = (size_t) words * 4u;

    size_t to_copy = nbytes < dst_cap ? nbytes : dst_cap;
    if (to_copy > 0 && !read_all(x->fd, dst_buf, to_copy))
        return -EIO;

    size_t remain = nbytes - to_copy;
    uint8_t drain[1024];
    while (remain > 0) {
        size_t chunk = remain > sizeof(drain) ? sizeof(drain) : remain;
        if (!read_all(x->fd, drain, chunk))
            return -EIO;
        remain -= chunk;
    }
    return (ssize_t) to_copy;
}

#if defined(HAVE_PIPEWIRE) && defined(HAVE_SD_BUS)

typedef struct {
    struct pw_main_loop *loop;
    struct pw_stream    *stream;
    struct spa_source   *bus_source;
    struct spa_source   *timer_source;
    sd_bus              *bus;
    xstans_sc_x11_t      x11;
    uint32_t             target_win;
    uint32_t             width;
    uint32_t             height;
    uint32_t             pw_node_id;
    bool                 streaming;
} xstans_portal_ctx_t;

static void
on_stream_state_changed(void *data,
                        enum pw_stream_state old,
                        enum pw_stream_state state,
                        const char *error)
{
    (void) old;
    (void) error;
    xstans_portal_ctx_t *ctx = data;
    if (!ctx)
        return;
    ctx->streaming = (state == PW_STREAM_STATE_STREAMING);
    if (state == PW_STREAM_STATE_PAUSED || state == PW_STREAM_STATE_STREAMING) {
        ctx->pw_node_id = pw_stream_get_node_id(ctx->stream);
    }
}

static void
on_stream_process(void *data)
{
    xstans_portal_ctx_t *ctx = data;
    if (!ctx || !ctx->stream || !ctx->streaming)
        return;

    struct pw_buffer *pwbuf = pw_stream_dequeue_buffer(ctx->stream);
    if (!pwbuf)
        return;

    struct spa_buffer *sbuf = pwbuf->buffer;
    if (!sbuf || sbuf->n_datas < 1) {
        pw_stream_queue_buffer(ctx->stream, pwbuf);
        return;
    }

    xstans_sc_drain_events(&ctx->x11);

    struct spa_data *d = &sbuf->datas[0];
    uint32_t stride = ctx->width * 4u;
    uint32_t frame_bytes = stride * ctx->height;

    if (ctx->x11.lock_state != XSTANS_LOCK_STATE_UNLOCKED) {
        /* Fail-closed session lock: emit opaque black frame */
        if (d->type == SPA_DATA_MemPtr && d->data && d->maxsize >= frame_bytes) {
            memset(d->data, 0, frame_bytes);
            d->chunk->offset = 0;
            d->chunk->stride = (int32_t) stride;
            d->chunk->size = frame_bytes;
        }
        pw_stream_queue_buffer(ctx->stream, pwbuf);
        return;
    }

    if (d->type == SPA_DATA_DmaBuf) {
        xstans_sc_dmabuf_t dmabuf;
        if (xstans_sc_capture_dmabuf(&ctx->x11, ctx->target_win, &dmabuf) && dmabuf.fd >= 0) {
            if (d->fd >= 0)
                close((int) d->fd);
            d->fd = dmabuf.fd;
            d->chunk->offset = dmabuf.offset;
            d->chunk->stride = (int32_t) dmabuf.stride;
            d->chunk->size = dmabuf.stride * dmabuf.height;
        }
    } else if (d->type == SPA_DATA_MemPtr && d->data && d->maxsize >= frame_bytes) {
        ssize_t got = xstans_sc_capture_getimage(&ctx->x11,
                                                 ctx->target_win,
                                                 0, 0,
                                                 (uint16_t) ctx->width,
                                                 (uint16_t) ctx->height,
                                                 (uint8_t *) d->data,
                                                 d->maxsize);
        if (got < 0)
            memset(d->data, 0, frame_bytes);
        d->chunk->offset = 0;
        d->chunk->stride = (int32_t) stride;
        d->chunk->size = frame_bytes;
    }

    pw_stream_queue_buffer(ctx->stream, pwbuf);
}

static const struct pw_stream_events kStreamEvents = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_stream_state_changed,
    .process = on_stream_process,
};

static bool
portal_start_pw_stream(xstans_portal_ctx_t *ctx)
{
    if (ctx->stream)
        return true;

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Screen",
        NULL);
    ctx->stream = pw_stream_new_simple(pw_main_loop_get_loop(ctx->loop),
                                       "xstans-screencast",
                                       props,
                                       &kStreamEvents,
                                       ctx);
    if (!ctx->stream)
        return false;

    uint8_t pod_buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    const struct spa_pod *params[1];
    struct spa_rectangle def_size = SPA_RECTANGLE(ctx->width, ctx->height);
    struct spa_fraction def_fps = SPA_FRACTION(60, 1);
    params[0] = spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_Id(SPA_VIDEO_FORMAT_BGRx),
        SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&def_size),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&def_fps));

    int rc = pw_stream_connect(ctx->stream,
                               PW_DIRECTION_OUTPUT,
                               PW_ID_ANY,
                               PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_ALLOC_BUFFERS,
                               params, 1);
    if (rc < 0)
        return false;

    for (int i = 0; i < 50 && ctx->pw_node_id == 0; i++)
        pw_loop_iterate(pw_main_loop_get_loop(ctx->loop), 20);
    return ctx->pw_node_id != 0;
}

static int
portal_create_session(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    (void) userdata;
    (void) ret_error;
    const char *req_handle = NULL, *sess_handle = NULL, *app_id = NULL;
    int r = sd_bus_message_read(m, "oos", &req_handle, &sess_handle, &app_id);
    if (r < 0)
        return r;
    (void) sd_bus_message_skip(m, "a{sv}");
    return sd_bus_reply_method_return(m, "ua{sv}", 0u, 0);
}

static int
portal_select_sources(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    (void) userdata;
    (void) ret_error;
    const char *req_handle = NULL, *sess_handle = NULL, *app_id = NULL;
    int r = sd_bus_message_read(m, "oos", &req_handle, &sess_handle, &app_id);
    if (r < 0)
        return r;
    (void) sd_bus_message_skip(m, "a{sv}");
    return sd_bus_reply_method_return(m, "ua{sv}", 0u, 0);
}

static int
portal_start(sd_bus_message *m, void *userdata, sd_bus_error *ret_error)
{
    (void) ret_error;
    xstans_portal_ctx_t *ctx = userdata;
    const char *req_handle = NULL, *sess_handle = NULL, *app_id = NULL, *parent_win = NULL;
    int r = sd_bus_message_read(m, "ooss", &req_handle, &sess_handle, &app_id, &parent_win);
    if (r < 0)
        return r;
    (void) sd_bus_message_skip(m, "a{sv}");

    /* Gate strictly via XSTANS-CAP (display.capture) + XSTANS-LOCK */
    if (!xstans_sc_request_capture(&ctx->x11, 0) ||
        xstans_sc_query_lock(&ctx->x11, true) != XSTANS_LOCK_STATE_UNLOCKED) {
        return sd_bus_reply_method_return(m, "ua{sv}", 2u /* Cancelled/Denied */, 0);
    }

    ctx->target_win = ctx->x11.root;
    ctx->width = ctx->x11.screen_w ? ctx->x11.screen_w : 1280u;
    ctx->height = ctx->x11.screen_h ? ctx->x11.screen_h : 720u;

    if (!portal_start_pw_stream(ctx))
        return sd_bus_reply_method_return(m, "ua{sv}", 2u, 0);

    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r < 0)
        return r;

    r = sd_bus_message_append(reply, "u", 0u);
    if (r >= 0)
        r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r >= 0)
        r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r >= 0)
        r = sd_bus_message_append(reply, "s", "streams");
    if (r >= 0)
        r = sd_bus_message_open_container(reply, 'v', "a(ua{sv})");
    if (r >= 0)
        r = sd_bus_message_open_container(reply, 'a', "(ua{sv})");
    if (r >= 0)
        r = sd_bus_message_open_container(reply, 'r', "ua{sv}");
    if (r >= 0)
        r = sd_bus_message_append(reply, "u", ctx->pw_node_id);
    if (r >= 0)
        r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r >= 0)
        r = sd_bus_message_append(reply, "{sv}", "size", "(ii)",
                                  (int32_t) ctx->width, (int32_t) ctx->height);
    if (r >= 0)
        r = sd_bus_message_append(reply, "{sv}", "source_type", "u", 1u /* Monitor */);
    if (r >= 0)
        r = sd_bus_message_close_container(reply); /* a{sv} */
    if (r >= 0)
        r = sd_bus_message_close_container(reply); /* r */
    if (r >= 0)
        r = sd_bus_message_close_container(reply); /* a */
    if (r >= 0)
        r = sd_bus_message_close_container(reply); /* v */
    if (r >= 0)
        r = sd_bus_message_close_container(reply); /* e */
    if (r >= 0)
        r = sd_bus_message_close_container(reply); /* a{sv} */

    if (r >= 0)
        r = sd_bus_send(ctx->bus, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

static int
portal_prop_u32(sd_bus *bus, const char *path, const char *iface,
                const char *prop, sd_bus_message *reply, void *userdata,
                sd_bus_error *ret_error)
{
    (void) bus; (void) path; (void) iface; (void) userdata; (void) ret_error;
    uint32_t val = 0;
    if (strcmp(prop, "AvailableSourceTypes") == 0)
        val = 3u; /* Monitor | Window */
    else if (strcmp(prop, "AvailableCursorModes") == 0)
        val = 3u; /* Hidden | Embedded */
    else if (strcmp(prop, "version") == 0)
        val = 4u;
    return sd_bus_message_append(reply, "u", val);
}

static const sd_bus_vtable kPortalVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("CreateSession", "oosa{sv}", "ua{sv}", portal_create_session, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SelectSources", "oosa{sv}", "ua{sv}", portal_select_sources, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Start", "oossa{sv}", "ua{sv}", portal_start, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("AvailableSourceTypes", "u", portal_prop_u32, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AvailableCursorModes", "u", portal_prop_u32, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("version", "u", portal_prop_u32, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END
};

static void
on_bus_io(void *userdata, int fd, uint32_t mask)
{
    (void) fd;
    (void) mask;
    xstans_portal_ctx_t *ctx = userdata;
    while (sd_bus_process(ctx->bus, NULL) > 0)
        ;
    if (g_stop)
        pw_main_loop_quit(ctx->loop);
}

static int
run_portal_daemon(int argc, char **argv)
{
    xstans_portal_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.x11.fd = -1;

    if (!x11_connect(&ctx.x11)) {
        fprintf(stderr, "xstans-screencast: failed to connect to DISPLAY\n");
        return 1;
    }

    pw_init(&argc, &argv);
    ctx.loop = pw_main_loop_new(NULL);
    if (!ctx.loop) {
        x11_disconnect(&ctx.x11);
        return 1;
    }

    int r = sd_bus_open_user(&ctx.bus);
    if (r < 0) {
        fprintf(stderr, "xstans-screencast: sd_bus_open_user failed: %s\n", strerror(-r));
        pw_main_loop_destroy(ctx.loop);
        x11_disconnect(&ctx.x11);
        return 1;
    }

    r = sd_bus_add_object_vtable(ctx.bus, NULL,
                                 "/org/freedesktop/portal/desktop",
                                 "org.freedesktop.impl.portal.ScreenCast",
                                 kPortalVtable, &ctx);
    if (r < 0 ||
        (r = sd_bus_request_name(ctx.bus, "org.freedesktop.impl.portal.desktop.xstans", 0)) < 0) {
        fprintf(stderr, "xstans-screencast: D-Bus portal registration failed: %s\n", strerror(-r));
        sd_bus_unref(ctx.bus);
        pw_main_loop_destroy(ctx.loop);
        x11_disconnect(&ctx.x11);
        return 1;
    }

    int bus_fd = sd_bus_get_fd(ctx.bus);
    ctx.bus_source = pw_loop_add_io(pw_main_loop_get_loop(ctx.loop),
                                    bus_fd, SPA_IO_IN, false, on_bus_io, &ctx);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    fprintf(stderr, "xstans-screencast: portal daemon listening on org.freedesktop.impl.portal.desktop.xstans\n");
    pw_main_loop_run(ctx.loop);

    if (ctx.bus_source)
        pw_loop_destroy_source(pw_main_loop_get_loop(ctx.loop), ctx.bus_source);
    if (ctx.stream)
        pw_stream_destroy(ctx.stream);
    sd_bus_unref(ctx.bus);
    pw_main_loop_destroy(ctx.loop);
    pw_deinit();
    x11_disconnect(&ctx.x11);
    return 0;
}
#endif /* HAVE_PIPEWIRE && HAVE_SD_BUS */

static void
usage(void)
{
    fprintf(stderr,
            "Usage: xstans-screencast <command>\n"
            "  --list-sources                  List capturable XSTANS-DISPLAY outputs\n"
            "  --probe-cap [--window <xid>]    Check XSTANS-CAP display.capture & XSTANS-LOCK\n"
            "  --capture-once [--window <xid>] Capture one frame (DMA-BUF zero-copy or GetImage)\n"
            "  --portal-daemon                 Run org.freedesktop.impl.portal.ScreenCast + PipeWire daemon\n");
}

int
main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }

    uint32_t target_win = 0;
    for (int i = 2; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--window") == 0)
            target_win = (uint32_t) strtoul(argv[i + 1], NULL, 0);
    }

    if (strcmp(argv[1], "--portal-daemon") == 0) {
#if defined(HAVE_PIPEWIRE) && defined(HAVE_SD_BUS)
        return run_portal_daemon(argc, argv);
#else
        fprintf(stderr, "xstans-screencast: built without libpipewire-0.3 / libsystemd\n");
        return 1;
#endif
    }

    xstans_sc_x11_t x;
    if (!x11_connect(&x)) {
        fprintf(stderr, "xstans-screencast: failed to connect to DISPLAY\n");
        return 1;
    }

    if (strcmp(argv[1], "--list-sources") == 0) {
        xXstansDisplayOutputWire outs[MAX_SC_OUTPUTS];
        size_t n = xstans_sc_list_outputs(&x, outs, MAX_SC_OUTPUTS);
        for (size_t i = 0; i < n; i++) {
            printf("output[%u] name=%.*s logical=%ux%u physical=%ux%u scale=%u/120\n",
                   outs[i].output_id,
                   (int) sizeof(outs[i].connector_name), outs[i].connector_name,
                   outs[i].logical_width, outs[i].logical_height,
                   outs[i].physical_width, outs[i].physical_height,
                   outs[i].scale_120);
        }
        x11_disconnect(&x);
        return n > 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "--probe-cap") == 0) {
        uint8_t lstate = xstans_sc_query_lock(&x, false);
        if (lstate != XSTANS_LOCK_STATE_UNLOCKED) {
            printf("screencast-probe: LOCKED (state=%u)\n", lstate);
            x11_disconnect(&x);
            return 3;
        }
        if (!xstans_sc_request_capture(&x, (uint64_t) target_win)) {
            printf("screencast-probe: DENIED\n");
            x11_disconnect(&x);
            return 2;
        }
        printf("screencast-probe: ALLOWED dri3=%s pipewire=%s\n",
               x.has_dri3 ? "yes" : "no",
#if defined(HAVE_PIPEWIRE) && defined(HAVE_SD_BUS)
               "yes"
#else
               "no"
#endif
        );
        x11_disconnect(&x);
        return 0;
    }

    if (strcmp(argv[1], "--capture-once") == 0) {
        uint8_t lstate = xstans_sc_query_lock(&x, false);
        if (lstate != XSTANS_LOCK_STATE_UNLOCKED) {
            fprintf(stderr, "xstans-screencast: blocked by XSTANS-LOCK (state=%u)\n", lstate);
            x11_disconnect(&x);
            return 3;
        }
        if (!xstans_sc_request_capture(&x, (uint64_t) target_win)) {
            fprintf(stderr, "xstans-screencast: display.capture denied by XSTANS-CAP\n");
            x11_disconnect(&x);
            return 2;
        }

        uint32_t win = target_win ? target_win : x.root;
        xstans_sc_dmabuf_t dmabuf;
        if (xstans_sc_capture_dmabuf(&x, win, &dmabuf) && dmabuf.fd >= 0) {
            printf("capture-once: mode=dmabuf width=%u height=%u stride=%u mod=0x%llx\n",
                   dmabuf.width, dmabuf.height, dmabuf.stride,
                   (unsigned long long) dmabuf.modifier);
            close(dmabuf.fd);
            x11_disconnect(&x);
            return 0;
        }

        uint16_t cw = 64, ch = 64;
        uint8_t pixels[64 * 64 * 4];
        ssize_t got = xstans_sc_capture_getimage(&x, win, 0, 0, cw, ch,
                                                 pixels, sizeof(pixels));
        x11_disconnect(&x);
        if (got < 0) {
            fprintf(stderr, "xstans-screencast: capture failed (%zd)\n", got);
            return (got == -EACCES) ? 2 : 1;
        }
        printf("capture-once: mode=getimage width=%u height=%u bytes=%zd\n", cw, ch, got);
        return 0;
    }

    usage();
    x11_disconnect(&x);
    return 1;
}
