/* SPDX-License-Identifier: MIT
 *
 * Live multi-process SO_PEERCRED adversarial containment & opt-in inter-app
 * workflow test suite for xstans-cap / XSTANS-CAP v1.0 (Phase 4, Wave 4D).
 *
 * Compiled strictly against xstans_public_inc (zero Xlib/XCB/server headers).
 * Uses real fork()ed Linux OS processes (distinct kernel-verified PIDs under
 * the same UID) against live Xvfb with -cap-policy and -cap-delegate:
 *   1. Adversarial default-deny containment (12 attack vectors blocked).
 *   2. Single-step owner opt-in ShareObject + strict object scoping + destroy purge.
 *   3. Non-blocking XSTANS_CAP_ASK delegation (allow, RevokeSelf, deny, timeout).
 *   4. PR #4074 reparenting-WM QueryTree projection + GrantPeer + disconnect revoke.
 */
#define _GNU_SOURCE

#include <assert.h>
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
#include <sys/wait.h>
#include <unistd.h>

#include "xstans/cap.h"
#include "xstans/cap_client.h"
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

static bool
wait_readable(int fd, int timeout_ms)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int rc = poll(&pfd, 1, timeout_ms);
    return rc > 0 && (pfd.revents & POLLIN);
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
    assert(root_win != 0 && rid_base != 0);
    *out_root = root_win;
    *out_rid_base = rid_base;
}

static void
x11_sync(int fd)
{
    uint8_t req[4] = { 43, 0, 1, 0 }; /* X_GetInputFocus */
    write_all(fd, req, sizeof(req));
    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    assert(rep[0] == 1);
}

static uint32_t
x11_intern_atom(int fd, const char *name)
{
    uint16_t nlen = (uint16_t) strlen(name);
    size_t padded = (nlen + 3u) & ~3u;
    uint8_t req[128];
    memset(req, 0, sizeof(req));
    req[0] = 16; /* X_InternAtom */
    req[1] = 0;  /* onlyIfExists = False */
    uint16_t words = (uint16_t) ((8u + padded) / 4u);
    memcpy(req + 2, &words, 2);
    memcpy(req + 4, &nlen, 2);
    memcpy(req + 8, name, nlen);
    write_all(fd, req, 8u + padded);

    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    assert(rep[0] == 1);
    uint32_t atom = 0;
    memcpy(&atom, rep + 8, 4);
    assert(atom != 0);
    return atom;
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
x11_create_window(int fd, uint32_t wid, uint32_t parent, int16_t x, int16_t y, uint16_t w, uint16_t h)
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
        uint32_t event_mask;
    } req = {
        .opcode = 1, /* X_CreateWindow */
        .depth = 0,
        .length = 9,
        .wid = wid,
        .parent = parent,
        .x = x,
        .y = y,
        .width = w,
        .height = h,
        .border_width = 0,
        .win_class = 1,        /* InputOutput */
        .visual = 0,           /* CopyFromParent */
        .value_mask = 0x0800u, /* CWEventMask */
        .event_mask = 0x0001u, /* KeyPressMask */
    };
    write_all(fd, &req, sizeof(req));
}

static void
x11_map_window(int fd, uint32_t wid)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad0;
        uint16_t length;
        uint32_t wid;
    } req = { 8, 0, 2, wid }; /* X_MapWindow */
    write_all(fd, &req, sizeof(req));
}

static void
x11_destroy_window(int fd, uint32_t wid)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad0;
        uint16_t length;
        uint32_t wid;
    } req = { 4, 0, 2, wid }; /* X_DestroyWindow */
    write_all(fd, &req, sizeof(req));
}

static void
x11_reparent_window(int fd, uint32_t wid, uint32_t parent, int16_t x, int16_t y)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad0;
        uint16_t length;
        uint32_t wid;
        uint32_t parent;
        int16_t  x;
        int16_t  y;
    } req = { 7, 0, 4, wid, parent, x, y }; /* X_ReparentWindow */
    write_all(fd, &req, sizeof(req));
}

static void
x11_change_property_string(int fd, uint32_t wid, uint32_t prop_atom, const char *val)
{
    uint32_t n = (uint32_t) strlen(val);
    size_t padded = (n + 3u) & ~3u;
    uint8_t buf[128];
    memset(buf, 0, sizeof(buf));
    buf[0] = 18; /* X_ChangeProperty */
    buf[1] = 0;  /* PropModeReplace */
    uint16_t words = (uint16_t) ((24u + padded) / 4u);
    memcpy(buf + 2, &words, 2);
    memcpy(buf + 4, &wid, 4);
    memcpy(buf + 8, &prop_atom, 4);
    uint32_t xa_string = 31u;
    memcpy(buf + 12, &xa_string, 4);
    buf[16] = 8; /* format = 8 */
    memcpy(buf + 20, &n, 4);
    memcpy(buf + 24, val, n);
    write_all(fd, buf, 24u + padded);
}

static void
x11_set_selection_owner(int fd, uint32_t owner_win, uint32_t sel_atom)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad0;
        uint16_t length;
        uint32_t owner;
        uint32_t selection;
        uint32_t time;
    } req = { 22, 0, 4, owner_win, sel_atom, 0 }; /* X_SetSelectionOwner */
    write_all(fd, &req, sizeof(req));
}

static uint8_t
x11_try_get_image(int fd, uint32_t drawable)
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
    } req = { 73, 2, 5, drawable, 0, 0, 8, 8, 0xffffffffu }; /* X_GetImage ZPixmap */
    write_all(fd, &req, sizeof(req));

    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    if (rep[0] == 0)
        return rep[1]; /* X_Error code */
    assert(rep[0] == 1);
    uint32_t extra_words = 0;
    memcpy(&extra_words, rep + 4, 4);
    if (extra_words > 0) {
        size_t bytes = (size_t) extra_words * 4u;
        uint8_t *tmp = malloc(bytes);
        assert(tmp != NULL);
        read_all(fd, tmp, bytes);
        free(tmp);
    }
    return 0; /* Success */
}

static uint8_t
x11_try_get_property(int fd, uint32_t wid, uint32_t prop_atom)
{
    struct {
        uint8_t  opcode;
        uint8_t  del;
        uint16_t length;
        uint32_t wid;
        uint32_t property;
        uint32_t type;
        uint32_t long_offset;
        uint32_t long_length;
    } req = { 20, 0, 6, wid, prop_atom, 0, 0, 64 }; /* X_GetProperty */
    write_all(fd, &req, sizeof(req));

    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    if (rep[0] == 0)
        return rep[1];
    assert(rep[0] == 1);
    uint32_t extra_words = 0;
    memcpy(&extra_words, rep + 4, 4);
    if (extra_words > 0) {
        size_t bytes = (size_t) extra_words * 4u;
        uint8_t *tmp = malloc(bytes);
        assert(tmp != NULL);
        read_all(fd, tmp, bytes);
        free(tmp);
    }
    return 0;
}

static bool
x11_query_tree(int fd, uint32_t wid, uint32_t *out_parent,
               uint32_t *children_buf, size_t max_children, size_t *out_count)
{
    struct {
        uint8_t  opcode;
        uint8_t  pad0;
        uint16_t length;
        uint32_t wid;
    } req = { 15, 0, 2, wid }; /* X_QueryTree */
    write_all(fd, &req, sizeof(req));

    uint8_t rep[32];
    read_all(fd, rep, sizeof(rep));
    if (rep[0] != 1)
        return false;

    uint32_t parent = 0;
    uint16_t nchildren = 0;
    memcpy(&parent, rep + 12, 4);
    memcpy(&nchildren, rep + 16, 2);
    if (out_parent)
        *out_parent = parent;

    size_t count = nchildren;
    if (count > 0) {
        uint32_t *all = malloc(count * sizeof(uint32_t));
        assert(all != NULL);
        read_all(fd, all, count * sizeof(uint32_t));
        size_t copy_n = count < max_children ? count : max_children;
        if (children_buf && copy_n > 0)
            memcpy(children_buf, all, copy_n * sizeof(uint32_t));
        free(all);
    }
    if (out_count)
        *out_count = count;
    return true;
}

static bool
list_contains(const uint32_t *arr, size_t n, uint32_t val)
{
    for (size_t i = 0; i < n; i++) {
        if (arr[i] == val)
            return true;
    }
    return false;
}

static void
cap_send_request(int fd, uint8_t cap_op, uint32_t cap_id, uint32_t flags,
                 uint64_t target, const char *reason, xXstansCapRequestReply *out_rep)
{
    uint16_t rlen = reason ? (uint16_t) strlen(reason) : 0;
    size_t padded = xstans_cap_pad4(rlen);
    xXstansCapRequestReq req = xstans_cap_req_request(cap_op, cap_id, flags, target, rlen);
    write_all(fd, &req, sizeof(req));
    if (padded > 0) {
        uint8_t padbuf[260];
        memset(padbuf, 0, padded);
        memcpy(padbuf, reason, rlen);
        write_all(fd, padbuf, padded);
    }
    read_all(fd, out_rep, sizeof(*out_rep));
    assert(out_rep->type == 1);
}

static uint32_t
cap_query_self_count(int fd, uint8_t cap_op, xXstansCapGrantWire *out, size_t max_out)
{
    xXstansCapQuerySelfReq qs = xstans_cap_req_query_self(cap_op);
    write_all(fd, &qs, sizeof(qs));
    xXstansCapQuerySelfReply qsr;
    read_all(fd, &qsr, sizeof(qsr));
    assert(qsr.type == 1 && qsr.has_peercred == 1);
    assert(qsr.client_pid == (uint32_t) getpid());
    assert(qsr.client_uid == (uint32_t) getuid());

    if (qsr.num_grants > 0) {
        xXstansCapGrantWire *tmp = calloc(qsr.num_grants, sizeof(*tmp));
        assert(tmp != NULL);
        read_all(fd, tmp, qsr.num_grants * sizeof(*tmp));
        if (out && max_out > 0) {
            size_t n = qsr.num_grants < max_out ? qsr.num_grants : max_out;
            memcpy(out, tmp, n * sizeof(*tmp));
        }
        free(tmp);
    }
    return qsr.num_grants;
}

static uint64_t
extract_json_u64(const char *json, const char *key)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char *p = strstr(json, needle);
    assert(p != NULL);
    return strtoull(p + strlen(needle), NULL, 10);
}

/* Mock AF_UNIX delegate daemon: scripts exact Allow / Deny / Timeout / WM-Allow responses */
static pid_t
spawn_mock_delegate(const char *sock_path)
{
    unlink(sock_path);
    int srv = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(srv >= 0);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    assert(bind(srv, (struct sockaddr *) &addr, sizeof(addr)) == 0);
    assert(listen(srv, 16) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid > 0) {
        close(srv);
        return pid;
    }

    /* Child mock delegate: handle requests based on "reason" field */
    for (;;) {
        int cfd = accept(srv, NULL, NULL);
        if (cfd < 0)
            break;

        char buf[1536];
        size_t got = 0;
        while (got + 1u < sizeof(buf)) {
            ssize_t n = read(cfd, buf + got, sizeof(buf) - 1u - got);
            if (n <= 0)
                break;
            got += (size_t) n;
            buf[got] = '\0';
            if (strchr(buf, '\n'))
                break;
        }
        if (got == 0) {
            close(cfd);
            continue;
        }

        uint64_t req_id = extract_json_u64(buf, "request_id");

        if (strstr(buf, "\"reason\":\"TEST_SILENT_TIMEOUT\"")) {
            /* Intentionally sleep past ask_timeout_ms (350 ms) to test fail-closed timer */
            usleep(600000);
            close(cfd);
            continue;
        }

        char reply[256];
        if (strstr(buf, "\"reason\":\"TEST_DENY\"")) {
            snprintf(reply, sizeof(reply),
                     "{\"request_id\":%llu,\"verdict\":\"deny\"}\n",
                     (unsigned long long) req_id);
        } else {
            /* Give the requester a short window to verify non-blocking ping before reply */
            usleep(30000);
            snprintf(reply, sizeof(reply),
                     "{\"request_id\":%llu,\"verdict\":\"allow\",\"scope\":\"session\",\"ttl_ms\":0}\n",
                     (unsigned long long) req_id);
        }
        write_all(cfd, reply, strlen(reply));
        close(cfd);
    }
    close(srv);
    _exit(0);
}

static void
sync_barrier_send(int fd, uint32_t val)
{
    write_all(fd, &val, sizeof(val));
}

static uint32_t
sync_barrier_recv(int fd)
{
    uint32_t val = 0;
    read_all(fd, &val, sizeof(val));
    return val;
}

int
main(int argc, char **argv)
{
    assert(argc >= 2);
    const char *delegate_sock = argv[1];

    /* Start mock AF_UNIX delegate daemon */
    pid_t delegate_pid = spawn_mock_delegate(delegate_sock);

    /* ==================== VICTIM (parent process) ==================== */
    int vfd = connect_display();
    uint32_t root_win = 0, v_rid = 0;
    x11_handshake(vfd, &root_win, &v_rid);

    uint8_t cap_present = 0, cap_op = 0, cap_ev = 0;
    x11_query_extension(vfd, XSTANS_CAP_EXT_NAME, &cap_present, &cap_op, &cap_ev);
    assert(cap_present == 1 && cap_op >= 128);

    uint8_t disp_present = 0, disp_op = 0, disp_ev = 0;
    x11_query_extension(vfd, XSTANS_DISPLAY_NAME, &disp_present, &disp_op, &disp_ev);
    assert(disp_present == 1);

    /* Verify XSTANS-CAP QueryVersion -> 1.0, ABI v2, ENFORCE */
    xXstansCapQueryVersionReq qv = xstans_cap_req_query_version(cap_op);
    write_all(vfd, &qv, sizeof(qv));
    xXstansCapQueryVersionReply qvr;
    read_all(vfd, &qvr, sizeof(qvr));
    assert(qvr.type == 1);
    assert(qvr.major_version == 1 && qvr.minor_version == 0);
    assert(qvr.abi_version == XSTANS_CAP_ABI_VERSION);
    assert(qvr.enforcement_mode == XSTANS_CAP_MODE_ENFORCE);

    uint32_t secret_atom = x11_intern_atom(vfd, "XSTANS_TEST_SECRET");
    uint32_t clipboard_atom = x11_intern_atom(vfd, "CLIPBOARD");

    /* Victim creates & maps W1 (private) and W2 (will be shared via ShareObject) */
    uint32_t win_v1 = v_rid + 1u;
    uint32_t win_v2 = v_rid + 2u;
    x11_create_window(vfd, win_v1, root_win, 10, 10, 64, 64);
    x11_map_window(vfd, win_v1);
    x11_change_property_string(vfd, win_v1, secret_atom, "top-secret-victim-data");
    x11_set_selection_owner(vfd, win_v1, clipboard_atom);

    x11_create_window(vfd, win_v2, root_win, 90, 10, 64, 64);
    x11_map_window(vfd, win_v2);
    x11_sync(vfd);

    /* Pipes for deterministic step coordination between Victim and Attacker */
    int p_v2a[2], p_a2v[2];
    assert(pipe(p_v2a) == 0 && pipe(p_a2v) == 0);

    /* ==================== ATTACKER (forked distinct OS PID) ==================== */
    pid_t attacker_pid = fork();
    assert(attacker_pid >= 0);

    if (attacker_pid == 0) {
        close(vfd);
        close(p_v2a[1]);
        close(p_a2v[0]);

        int afd = connect_display();
        uint32_t a_root = 0, a_rid = 0;
        x11_handshake(afd, &a_root, &a_rid);
        assert(a_root == root_win);

        uint32_t win_att = a_rid + 1u;
        x11_create_window(afd, win_att, a_root, 200, 10, 48, 48);
        x11_map_window(afd, win_att);
        x11_sync(afd);

        uint8_t a_cap_p = 0, a_cap_op = 0, a_cap_ev = 0;
        x11_query_extension(afd, XSTANS_CAP_EXT_NAME, &a_cap_p, &a_cap_op, &a_cap_ev);
        assert(a_cap_p == 1);
        assert(cap_query_self_count(afd, a_cap_op, NULL, 0) == 0);

        uint8_t a_disp_p = 0, a_disp_op = 0, a_disp_ev = 0;
        x11_query_extension(afd, XSTANS_DISPLAY_NAME, &a_disp_p, &a_disp_op, &a_disp_ev);
        assert(a_disp_p == 1);

        uint8_t xtest_p = 0, xtest_op = 0, xtest_ev = 0;
        x11_query_extension(afd, "XTEST", &xtest_p, &xtest_op, &xtest_ev);

        uint8_t rec_p = 0, rec_op = 0, rec_ev = 0;
        x11_query_extension(afd, "RECORD", &rec_p, &rec_op, &rec_ev);

        /* --- 1. Adversarial Default-Deny Containment (12 vectors) --- */

        /* 1a. QueryKeymap must return all-zero sanitized keymap (never leak keys) */
        {
            uint8_t req[4] = { 44, 0, 1, 0 }; /* X_QueryKeymap */
            write_all(afd, req, sizeof(req));
            uint8_t rep[40];
            read_all(afd, rep, sizeof(rep));
            assert(rep[0] == 1);
            for (int i = 8; i < 40; i++)
                assert(rep[i] == 0);
        }

        /* 1b. GrabKey on root -> BadAccess (10) */
        {
            struct {
                uint8_t  opcode, owner_events;
                uint16_t length;
                uint32_t grab_window;
                uint16_t modifiers;
                uint8_t  key, ptr_mode, kbd_mode, pad0, pad1, pad2;
            } req = { 33, 0, 4, a_root, 0, 0, 1, 1, 0, 0, 0 };
            write_all(afd, &req, sizeof(req));
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1c. GrabKeyboard on root & unfocused own-window GrabKeyboard/GrabPointer -> BadAccess (10) */
        {
            struct {
                uint8_t  opcode, owner_events;
                uint16_t length;
                uint32_t grab_window, time;
                uint8_t  ptr_mode, kbd_mode;
                uint16_t pad0;
            } req = { 31, 0, 4, a_root, 0, 1, 1, 0 };
            write_all(afd, &req, sizeof(req));
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);

            /* Unfocused own-window GrabKeyboard must remain denied */
            req.grab_window = win_att;
            write_all(afd, &req, sizeof(req));
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);

            /* Unfocused own-window GrabPointer must remain denied */
            struct {
                uint8_t  opcode, owner_events;
                uint16_t length;
                uint32_t grab_window;
                uint16_t event_mask;
                uint8_t  ptr_mode, kbd_mode;
                uint32_t confine_to, cursor, time;
            } preq = { 26, 0, 6, win_att, 0, 1, 1, 0, 0, 0 };
            write_all(afd, &preq, sizeof(preq));
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1d. RECORD CreateContext -> BadAccess (10) */
        if (rec_p) {
            struct {
                uint8_t  reqType, minor;
                uint16_t length;
                uint32_t context;
                uint8_t  elementHeader, pad0, pad1, pad2;
                uint32_t nClients, nRanges;
            } req = { rec_op, 1, 5, a_rid + 50u, 0, 0, 0, 0, 0, 0 };
            write_all(afd, &req, sizeof(req));
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1e. GetImage on Victim's W1 & root -> BadAccess (10) */
        assert(x11_try_get_image(afd, win_v1) == 10);
        assert(x11_try_get_image(afd, a_root) == 10);

        /* 1f. QueryTree(root) must hide Victim's W1 & W2 while showing Attacker's own win_att */
        {
            uint32_t kids[32];
            size_t nkids = 0;
            assert(x11_query_tree(afd, a_root, NULL, kids, 32, &nkids));
            assert(list_contains(kids, nkids, win_att));
            assert(!list_contains(kids, nkids, win_v1));
            assert(!list_contains(kids, nkids, win_v2));
        }

        /* 1g. GetProperty & ChangeProperty on Victim's W1 -> BadAccess (10) */
        assert(x11_try_get_property(afd, win_v1, secret_atom) == 10);
        x11_change_property_string(afd, win_v1, secret_atom, "pwned");
        {
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1h. XTEST XTestFakeInput -> BadAccess (10) */
        if (xtest_p) {
            uint8_t req[36];
            memset(req, 0, sizeof(req));
            req[0] = xtest_op;
            req[1] = 2; /* X_XTestFakeInput */
            uint16_t words = 9;
            memcpy(req + 2, &words, 2);
            req[4] = 2; /* KeyPress */
            req[5] = 38;
            write_all(afd, req, sizeof(req));
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1i. Unfocused ConvertSelection(CLIPBOARD) -> BadAccess (10) */
        {
            struct {
                uint8_t  opcode, pad0;
                uint16_t length;
                uint32_t requestor, selection, target, property, time;
            } req = { 24, 0, 6, win_att, clipboard_atom, 31u, secret_atom, 0 };
            write_all(afd, &req, sizeof(req));
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1j. XSTANS-DISPLAY SetOutputScale -> BadAccess (10) */
        {
            xXstansDisplaySetOutputScaleReq ss =
                xstans_display_req_set_output_scale(a_disp_op, 0, 180);
            write_all(afd, &ss, sizeof(ss));
            uint8_t err[32];
            read_all(afd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10);
        }

        /* 1k. Cross-client SendEvent(KeyPress -> win_v1) is blocked by XACE_SEND_ACCESS
         *     (Victim verifies below that zero synthetic KeyPress arrived). */
        {
            uint8_t req[44];
            memset(req, 0, sizeof(req));
            req[0] = 25; /* X_SendEvent */
            req[1] = 0;  /* propagate = False */
            uint16_t words = 11;
            memcpy(req + 2, &words, 2);
            memcpy(req + 4, &win_v1, 4);
            uint32_t mask = 1u; /* KeyPressMask */
            memcpy(req + 8, &mask, 4);
            req[12] = 2; /* KeyPress */
            req[13] = 38;
            write_all(afd, req, sizeof(req));
            x11_sync(afd);
        }

        /* Subscribe to XstansCapChangedNotify before ShareObject & ASK tests */
        {
            xXstansCapSelectInputReq si = xstans_cap_req_select_input(a_cap_op, true);
            write_all(afd, &si, sizeof(si));
            x11_sync(afd);
        }

        /* Signal Victim: Phase 1 attacks done; please ShareObject(W2) */
        sync_barrier_send(p_a2v[1], 1);
        assert(sync_barrier_recv(p_v2a[0]) == 1);

        /* --- 2. Single-Step Owner ShareObject Verification --- */
        {
            xXstansCapChangedEvent ev;
            assert(wait_readable(afd, 2000));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.type == a_cap_ev + XstansCapChanged);
            assert(ev.status == XSTANS_CAP_STATUS_GRANTED);
            assert(ev.cap_id == XSTANS_CAP_ID_DISPLAY_CAPTURE);
            assert(ev.target_object_id == win_v2);

            /* Scoped GetImage(W2) SUCCEEDS; W1 and root STILL denied! */
            assert(x11_try_get_image(afd, win_v2) == 0);
            assert(x11_try_get_image(afd, win_v1) == 10);
            assert(x11_try_get_image(afd, a_root) == 10);

            xXstansCapGrantWire g[4];
            assert(cap_query_self_count(afd, a_cap_op, g, 4) == 1);
            assert(g[0].cap_id == XSTANS_CAP_ID_DISPLAY_CAPTURE);
            assert(g[0].target_object_id == win_v2);
        }

        /* Ask Victim to destroy W2 and verify atomic object grant purge */
        sync_barrier_send(p_a2v[1], 2);
        assert(sync_barrier_recv(p_v2a[0]) == 2);
        assert(cap_query_self_count(afd, a_cap_op, NULL, 0) == 0);

        /* --- 3. Non-Blocking XSTANS_CAP_ASK Delegation (Allow / RevokeSelf / Deny / Timeout) --- */

        /* 3a. ASK -> PENDING -> non-blocking ping -> GRANTED -> GetImage(root) succeeds */
        {
            xXstansCapRequestReply rep;
            cap_send_request(afd, a_cap_op, XSTANS_CAP_ID_DISPLAY_CAPTURE,
                             XSTANS_CAP_FLAG_SESSION, 0, "TEST_ALLOW", &rep);
            assert(rep.status == XSTANS_CAP_STATUS_PENDING);
            assert(rep.request_id > 0);

            /* Server must stay responsive while ASK is pending */
            x11_sync(afd);

            xXstansCapChangedEvent ev;
            assert(wait_readable(afd, 2000));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.type == a_cap_ev + XstansCapChanged);
            assert(ev.request_id == rep.request_id);
            assert(ev.status == XSTANS_CAP_STATUS_GRANTED);
            assert(ev.cap_id == XSTANS_CAP_ID_DISPLAY_CAPTURE);

            assert(x11_try_get_image(afd, a_root) == 0);

            /* Voluntary RevokeSelf drops privilege immediately */
            xXstansCapRevokeSelfReq rv =
                xstans_cap_req_revoke_self(a_cap_op, XSTANS_CAP_ID_DISPLAY_CAPTURE, 0);
            write_all(afd, &rv, sizeof(rv));
            assert(wait_readable(afd, 2000));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.type == a_cap_ev + XstansCapChanged);
            assert(ev.status == XSTANS_CAP_STATUS_REVOKED);
            assert(x11_try_get_image(afd, a_root) == 10);
        }

        /* 3b. ASK -> PENDING -> DENIED by delegate */
        {
            xXstansCapRequestReply rep;
            cap_send_request(afd, a_cap_op, XSTANS_CAP_ID_DISPLAY_CAPTURE,
                             XSTANS_CAP_FLAG_ONCE, 0, "TEST_DENY", &rep);
            assert(rep.status == XSTANS_CAP_STATUS_PENDING);

            xXstansCapChangedEvent ev;
            assert(wait_readable(afd, 2000));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.type == a_cap_ev + XstansCapChanged);
            assert(ev.request_id == rep.request_id);
            assert(ev.status == XSTANS_CAP_STATUS_DENIED);
            assert(x11_try_get_image(afd, a_root) == 10);
        }

        /* 3c. ASK -> PENDING -> silent delegate -> timeout fail-closed DENIED */
        {
            xXstansCapRequestReply rep;
            cap_send_request(afd, a_cap_op, XSTANS_CAP_ID_DISPLAY_CAPTURE,
                             XSTANS_CAP_FLAG_ONCE, 0, "TEST_SILENT_TIMEOUT", &rep);
            assert(rep.status == XSTANS_CAP_STATUS_PENDING);

            xXstansCapChangedEvent ev;
            assert(wait_readable(afd, 2500));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.type == a_cap_ev + XstansCapChanged);
            assert(ev.request_id == rep.request_id);
            assert(ev.status == XSTANS_CAP_STATUS_DENIED);
            assert(x11_try_get_image(afd, a_root) == 10);
        }

        /* Wait for WM GrantPeer test */
        sync_barrier_send(p_a2v[1], 3);
        assert(sync_barrier_recv(p_v2a[0]) == 3);

        /* WM granted display.introspect via GrantPeer -> QueryTree & GetProperty succeed */
        {
            xXstansCapChangedEvent ev;
            assert(wait_readable(afd, 2000));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.status == XSTANS_CAP_STATUS_GRANTED);
            assert(ev.cap_id == XSTANS_CAP_ID_DISPLAY_INTROSPECT);

            assert(x11_try_get_property(afd, win_v1, secret_atom) == 0);
        }

        sync_barrier_send(p_a2v[1], 4);
        assert(sync_barrier_recv(p_v2a[0]) == 4);

        /* WM revoked display.introspect via GrantPeer -> blocked again */
        {
            xXstansCapChangedEvent ev;
            assert(wait_readable(afd, 2000));
            read_all(afd, &ev, sizeof(ev));
            assert(ev.status == XSTANS_CAP_STATUS_REVOKED);
            assert(x11_try_get_property(afd, win_v1, secret_atom) == 10);
        }

        close(afd);
        close(p_v2a[0]);
        close(p_a2v[1]);
        _exit(0);
    }

    /* Victim side coordination */
    close(p_v2a[0]);
    close(p_a2v[1]);

    assert(sync_barrier_recv(p_a2v[0]) == 1);

    /* Confirm Victim received ZERO spoofed KeyPress events from Attacker's SendEvent */
    assert(!wait_readable(vfd, 50));

    /* Victim shares W2 with Attacker for display.capture in a single step */
    {
        xXstansCapShareObjectReq sh = xstans_cap_req_share_object(
            cap_op, XSTANS_CAP_ID_DISPLAY_CAPTURE, (uint32_t) attacker_pid, win_v2, 0);
        write_all(vfd, &sh, sizeof(sh));
        x11_sync(vfd);
    }
    sync_barrier_send(p_v2a[1], 1);

    /* Destroy W2 to verify atomic object revocation */
    assert(sync_barrier_recv(p_a2v[0]) == 2);
    x11_destroy_window(vfd, win_v2);
    x11_sync(vfd);
    sync_barrier_send(p_v2a[1], 2);

    /* Wait for Attacker's ASK tests to finish before WM reparenting & GrantPeer phase */
    assert(sync_barrier_recv(p_a2v[0]) == 3);

    /* ==================== WM CHILD (third distinct OS PID) ==================== */
    int p_v2w[2], p_w2v[2];
    assert(pipe(p_v2w) == 0 && pipe(p_w2v) == 0);

    pid_t wm_pid = fork();
    assert(wm_pid >= 0);
    if (wm_pid == 0) {
        close(vfd);
        close(p_v2a[1]);
        close(p_a2v[0]);
        close(p_v2w[1]);
        close(p_w2v[0]);

        int wfd = connect_display();
        uint32_t w_root = 0, w_rid = 0;
        x11_handshake(wfd, &w_root, &w_rid);

        uint8_t w_cap_p = 0, w_cap_op = 0, w_cap_ev = 0;
        x11_query_extension(wfd, XSTANS_CAP_EXT_NAME, &w_cap_p, &w_cap_op, &w_cap_ev);
        assert(w_cap_p == 1);

        xXstansCapSelectInputReq si = xstans_cap_req_select_input(w_cap_op, true);
        write_all(wfd, &si, sizeof(si));
        x11_sync(wfd);

        /* Acquire window.manage via ASK delegate */
        xXstansCapRequestReply rep;
        cap_send_request(wfd, w_cap_op, XSTANS_CAP_ID_WINDOW_MANAGE,
                         XSTANS_CAP_FLAG_SESSION, 0, "WM_ALLOW", &rep);
        assert(rep.status == XSTANS_CAP_STATUS_PENDING);

        xXstansCapChangedEvent ev;
        assert(wait_readable(wfd, 2000));
        read_all(wfd, &ev, sizeof(ev));
        assert(ev.status == XSTANS_CAP_STATUS_GRANTED);
        assert(ev.cap_id == XSTANS_CAP_ID_WINDOW_MANAGE);

        /* Create WM frame F, reparent Victim's win_v1 into F (PR #4074), and
         * focus win_v1 so Victim can verify active own-window grabs + frame queries. */
        uint32_t wm_frame = w_rid + 1u;
        x11_create_window(wfd, wm_frame, w_root, 0, 0, 100, 100);
        x11_map_window(wfd, wm_frame);
        x11_reparent_window(wfd, win_v1, wm_frame, 4, 20);
        {
            struct {
                uint8_t  opcode, revert_to;
                uint16_t length;
                uint32_t focus, time;
            } sf = { 42, 1, 3, win_v1, 0 }; /* X_SetInputFocus */
            write_all(wfd, &sf, sizeof(sf));
        }
        x11_sync(wfd);
        write_all(p_w2v[1], &wm_frame, sizeof(wm_frame));

        /* Wave 6A: holding ONLY window.manage must NOT authorize display.configure */
        {
            uint8_t w_disp_p = 0, w_disp_op = 0, w_disp_ev = 0;
            x11_query_extension(wfd, XSTANS_DISPLAY_NAME, &w_disp_p, &w_disp_op, &w_disp_ev);
            assert(w_disp_p == 1);

            xXstansDisplaySetOutputScaleReq ss =
                xstans_display_req_set_output_scale(w_disp_op, 0, 180);
            write_all(wfd, &ss, sizeof(ss));
            uint8_t err[32];
            read_all(wfd, err, sizeof(err));
            assert(err[0] == 0 && err[1] == 10); /* BadAccess */

            /* Explicitly acquire display.configure via ASK delegate -> SetOutputScale succeeds */
            cap_send_request(wfd, w_cap_op, XSTANS_CAP_ID_DISPLAY_CONFIGURE,
                             XSTANS_CAP_FLAG_SESSION, 0, "WM_DISPLAY_CFG", &rep);
            assert(rep.status == XSTANS_CAP_STATUS_PENDING);
            assert(wait_readable(wfd, 2000));
            read_all(wfd, &ev, sizeof(ev));
            assert(ev.status == XSTANS_CAP_STATUS_GRANTED);
            assert(ev.cap_id == XSTANS_CAP_ID_DISPLAY_CONFIGURE);

            write_all(wfd, &ss, sizeof(ss));
            x11_sync(wfd);
            ss = xstans_display_req_set_output_scale(w_disp_op, 0, 120);
            write_all(wfd, &ss, sizeof(ss));
            x11_sync(wfd);
        }

        /* Grant display.introspect to Attacker via GrantPeer */
        xXstansCapGrantPeerReq gp = xstans_cap_req_grant_peer(
            w_cap_op, XSTANS_CAP_ID_DISPLAY_INTROSPECT, (uint32_t) attacker_pid, true, 0, 0);
        write_all(wfd, &gp, sizeof(gp));
        x11_sync(wfd);

        sync_barrier_send(p_w2v[1], 1);
        assert(sync_barrier_recv(p_v2w[0]) == 1);

        /* Revoke display.introspect from Attacker via GrantPeer */
        gp = xstans_cap_req_grant_peer(
            w_cap_op, XSTANS_CAP_ID_DISPLAY_INTROSPECT, (uint32_t) attacker_pid, false, 0, 0);
        write_all(wfd, &gp, sizeof(gp));
        x11_sync(wfd);

        sync_barrier_send(p_w2v[1], 2);
        /* Stay connected until Attacker finishes checking post-revoke BadAccess on win_v1 */
        assert(sync_barrier_recv(p_v2w[0]) == 2);
        close(wfd);
        close(p_v2w[0]);
        close(p_w2v[1]);
        _exit(0);
    }

    close(p_v2w[0]);
    close(p_w2v[1]);

    uint32_t wm_frame_id = 0;
    read_all(p_w2v[0], &wm_frame_id, sizeof(wm_frame_id));
    assert(wm_frame_id != 0);
    assert(sync_barrier_recv(p_w2v[0]) == 1);

    /* --- 4. PR #4074 Reparenting-WM Projection Checks from Victim's perspective --- */
    {
        /* QueryTree(win_v1) projects parent == root_win even though real parent is WM frame F */
        uint32_t parent_id = 0;
        assert(x11_query_tree(vfd, win_v1, &parent_id, NULL, 0, NULL));
        assert(parent_id == root_win);

        /* QueryTree(root_win) still surfaces Victim's reparented win_v1 while hiding foreign windows */
        uint32_t kids[32];
        size_t nkids = 0;
        assert(x11_query_tree(vfd, root_win, NULL, kids, 32, &nkids));
        assert(nkids == 1 && kids[0] == win_v1);

        /* GetGeometry(win_v1) continues to succeed cleanly after reparenting */
        struct {
            uint8_t  opcode, pad0;
            uint16_t length;
            uint32_t drawable;
        } geo = { 14, 0, 2, win_v1 }; /* X_GetGeometry */
        write_all(vfd, &geo, sizeof(geo));
        uint8_t rep[32];
        read_all(vfd, rep, sizeof(rep));
        assert(rep[0] == 1);

        /* v1.0.3: QueryPointer & GetWindowAttributes on own reparenting WM frame succeed */
        struct {
            uint8_t  opcode, pad0;
            uint16_t length;
            uint32_t window;
        } qp = { 38, 0, 2, wm_frame_id }; /* X_QueryPointer */
        write_all(vfd, &qp, sizeof(qp));
        read_all(vfd, rep, sizeof(rep));
        assert(rep[0] == 1);

        struct {
            uint8_t  opcode, pad0;
            uint16_t length;
            uint32_t window;
        } gwa = { 3, 0, 2, wm_frame_id }; /* X_GetWindowAttributes */
        write_all(vfd, &gwa, sizeof(gwa));
        uint8_t attr_rep[44];
        read_all(vfd, attr_rep, sizeof(attr_rep));
        assert(attr_rep[0] == 1);

        /* v1.0.3: Focused Victim can GrabPointer & GrabKeyboard on its OWN window */
        struct {
            uint8_t  opcode, owner_events;
            uint16_t length;
            uint32_t grab_window;
            uint16_t event_mask;
            uint8_t  ptr_mode, kbd_mode;
            uint32_t confine_to, cursor, time;
        } gp_req = { 26, 0, 6, win_v1, 0, 1, 1, 0, 0, 0 }; /* X_GrabPointer */
        write_all(vfd, &gp_req, sizeof(gp_req));
        read_all(vfd, rep, sizeof(rep));
        assert(rep[0] == 1);

        struct {
            uint8_t  opcode, pad0;
            uint16_t length;
            uint32_t time;
        } ugp_req = { 27, 0, 2, 0 }; /* X_UngrabPointer */
        write_all(vfd, &ugp_req, sizeof(ugp_req));

        struct {
            uint8_t  opcode, owner_events;
            uint16_t length;
            uint32_t grab_window, time;
            uint8_t  ptr_mode, kbd_mode;
            uint16_t pad0;
        } gk_req = { 31, 0, 4, win_v1, 0, 1, 1, 0 }; /* X_GrabKeyboard */
        write_all(vfd, &gk_req, sizeof(gk_req));
        read_all(vfd, rep, sizeof(rep));
        assert(rep[0] == 1);

        struct {
            uint8_t  opcode, pad0;
            uint16_t length;
            uint32_t time;
        } ugk_req = { 32, 0, 2, 0 }; /* X_UngrabKeyboard */
        write_all(vfd, &ugk_req, sizeof(ugk_req));
        x11_sync(vfd);
    }

    /* Let Attacker verify GrantPeer(allow), then have WM revoke it */
    sync_barrier_send(p_v2a[1], 3);
    assert(sync_barrier_recv(p_a2v[0]) == 4);

    sync_barrier_send(p_v2w[1], 1);
    assert(sync_barrier_recv(p_w2v[0]) == 2);
    sync_barrier_send(p_v2a[1], 4);

    /* Reap Attacker first while WM still holds wm_frame/win_v1 alive, then release WM */
    int st = 0;
    assert(waitpid(attacker_pid, &st, 0) == attacker_pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    sync_barrier_send(p_v2w[1], 2);
    assert(waitpid(wm_pid, &st, 0) == wm_pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);

    kill(delegate_pid, SIGTERM);
    waitpid(delegate_pid, NULL, 0);
    unlink(delegate_sock);

    close(vfd);
    close(p_v2a[1]);
    close(p_a2v[0]);
    close(p_v2w[1]);
    close(p_w2v[0]);

    printf("xstans:cap-isolation-unit: all multi-process SO_PEERCRED adversarial & opt-in tests passed\n");
    return 0;
}
