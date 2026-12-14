/* SPDX-License-Identifier: MIT
 *
 * Non-blocking AF_UNIX XSTANS_CAP_ASK delegation engine (Phase 4, Wave 4C).
 *
 * Connects asynchronously to the configured -cap-delegate Unix socket
 * (standalone desktop prompt helper or TulsiOS starahd bridge), sends a
 * single-line JSON request, monitors the socket with SetNotifyFd(), and
 * enforces a strict fail-closed timeout via a single reusable OsTimerPtr.
 * Never blocks the display server dispatch loop.
 */
#include <dix-config.h>

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "include/dixstruct.h"
#include "include/os.h"

#include "xstans/cap.h"
#include "xstans/cap_proto.h"
#include "xstans/client.h"
#include "xstans/server.h"

#include "xstans_cap_priv.h"

#define DELEGATE_MAX_PENDING 64u
#define DELEGATE_REQ_BUF_SZ  1536u
#define DELEGATE_REP_BUF_SZ  1024u
#define DELEGATE_ONCE_DEFAULT_TTL_MS 5000u

typedef struct xstans_cap_pending {
    uint32_t                   request_id;
    ClientPtr                  client;
    uint32_t                   client_uid;
    uint32_t                   client_pid;
    uint32_t                   cap_id;
    uint32_t                   flags;
    uint64_t                   target_object_id;
    int                        fd;
    CARD32                     deadline_ms;
    char                       send_buf[DELEGATE_REQ_BUF_SZ];
    size_t                     send_len;
    size_t                     send_off;
    char                       recv_buf[DELEGATE_REP_BUF_SZ];
    size_t                     recv_len;
    struct xstans_cap_pending *next;
} xstans_cap_pending_t;

static xstans_cap_pending_t *g_pending = NULL;
static size_t                g_pending_count = 0;
static uint32_t              g_next_request_id = 1u;
static OsTimerPtr            g_sweep_timer = NULL;

static void delegate_notify_cb(int fd, int ready, void *data);
static CARD32 delegate_sweep_cb(OsTimerPtr timer, CARD32 now, void *arg);

static size_t
json_append_escaped(char *dst, size_t dst_sz, size_t off, const char *src)
{
    if (!src)
        src = "";
    for (const unsigned char *p = (const unsigned char *) src; *p != '\0'; p++) {
        char esc[2] = { 0, 0 };
        size_t need = 1;
        if (*p == '"' || *p == '\\') {
            esc[0] = '\\';
            esc[1] = (char) *p;
            need = 2;
        } else if (*p < 0x20u || *p == 0x7fu) {
            esc[0] = ' ';
        } else {
            esc[0] = (char) *p;
        }
        if (off + need + 1u >= dst_sz)
            break;
        dst[off++] = esc[0];
        if (need == 2)
            dst[off++] = esc[1];
    }
    if (off < dst_sz)
        dst[off] = '\0';
    return off;
}

static size_t
format_delegate_json(char *buf,
                     size_t buf_sz,
                     uint32_t request_id,
                     uint32_t uid,
                     uint32_t pid,
                     const char *cgroup,
                     const char *exe,
                     const char *cap_name,
                     uint64_t target_id,
                     uint32_t flags,
                     const char *reason)
{
    int n = snprintf(buf, buf_sz,
                     "{\"version\":1,\"request_id\":%u,\"uid\":%u,\"pid\":%u,"
                     "\"target\":%llu,\"flags\":%u,\"capability\":\"",
                     request_id, uid, pid,
                     (unsigned long long) target_id, flags);
    if (n <= 0 || (size_t) n >= buf_sz)
        return 0;
    size_t off = (size_t) n;
    off = json_append_escaped(buf, buf_sz, off, cap_name);

    const char *k_cg = "\",\"cgroup\":\"";
    if (off + strlen(k_cg) + 2u >= buf_sz) return 0;
    memcpy(buf + off, k_cg, strlen(k_cg));
    off += strlen(k_cg);
    off = json_append_escaped(buf, buf_sz, off, cgroup);

    const char *k_exe = "\",\"exe\":\"";
    if (off + strlen(k_exe) + 2u >= buf_sz) return 0;
    memcpy(buf + off, k_exe, strlen(k_exe));
    off += strlen(k_exe);
    off = json_append_escaped(buf, buf_sz, off, exe);

    const char *k_reason = "\",\"reason\":\"";
    if (off + strlen(k_reason) + 4u >= buf_sz) return 0;
    memcpy(buf + off, k_reason, strlen(k_reason));
    off += strlen(k_reason);
    off = json_append_escaped(buf, buf_sz, off, reason);

    const char *tail = "\"}\n";
    if (off + strlen(tail) + 1u >= buf_sz) return 0;
    memcpy(buf + off, tail, strlen(tail) + 1u);
    off += strlen(tail);
    return off;
}

/* Minimal fail-closed JSON field extractors (zero external dependencies) */
static bool
json_find_string(const char *json, const char *key, char *out, size_t out_sz)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (!p)
        return false;
    p += strlen(needle);
    while (*p && (isspace((unsigned char) *p) || *p == ':'))
        p++;
    if (*p != '"')
        return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1u < out_sz) {
        if (*p == '\\' && p[1] != '\0')
            p++;
        out[i++] = *p++;
    }
    if (*p != '"')
        return false;
    out[i] = '\0';
    return true;
}

static bool
json_find_u64(const char *json, const char *key, uint64_t *out)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (!p)
        return false;
    p += strlen(needle);
    while (*p && (isspace((unsigned char) *p) || *p == ':'))
        p++;
    if (!isdigit((unsigned char) *p))
        return false;
    char *end = NULL;
    unsigned long long val = strtoull(p, &end, 10);
    if (!end || end == p)
        return false;
    *out = (uint64_t) val;
    return true;
}

static void
unlink_and_free_pending(xstans_cap_pending_t *target)
{
    if (!target)
        return;

    if (target->fd >= 0) {
        RemoveNotifyFd(target->fd);
        close(target->fd);
        target->fd = -1;
    }

    xstans_cap_pending_t **pp = &g_pending;
    while (*pp) {
        if (*pp == target) {
            *pp = target->next;
            if (g_pending_count > 0)
                g_pending_count--;
            break;
        }
        pp = &(*pp)->next;
    }
    free(target);
}

static void
complete_pending(xstans_cap_pending_t *p, bool allow, uint64_t ttl_ms, bool notify_client)
{
    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    const char *cap_name = xstans_cap_id_name(p->cap_id);
    uint8_t status = XSTANS_CAP_STATUS_DENIED;

    if (allow && broker && cap_name && p->client_pid > 0) {
        if (xstans_cap_grant_client_ttl(broker, p->client_pid, cap_name,
                                        p->target_object_id, ttl_ms)) {
            status = XSTANS_CAP_STATUS_GRANTED;
        }
    }

    if (broker) {
        xstans_cap_audit_record(broker, p->client_uid, p->client_pid,
                                p->cap_id, p->target_object_id,
                                status == XSTANS_CAP_STATUS_GRANTED
                                    ? XSTANS_CAP_ALLOW
                                    : XSTANS_CAP_DENY,
                                XSTANS_CAP_REASON_DELEGATE);
    }

    ClientPtr client = p->client;
    uint32_t req_id = p->request_id;
    uint32_t cap_id = p->cap_id;
    uint64_t target_id = p->target_object_id;

    unlink_and_free_pending(p);

    if (notify_client && client && !client->clientGone) {
        xstans_cap_notify_client(client, req_id, cap_id, status, target_id);
    }
}

static void
handle_reply_line(xstans_cap_pending_t *p)
{
    uint64_t rep_id = 0;
    if (json_find_u64(p->recv_buf, "request_id", &rep_id) &&
        rep_id != (uint64_t) p->request_id) {
        complete_pending(p, false, 0, true);
        return;
    }

    char verdict[32] = { 0 };
    if (!json_find_string(p->recv_buf, "verdict", verdict, sizeof(verdict))) {
        complete_pending(p, false, 0, true);
        return;
    }

    if (strcmp(verdict, "allow") != 0) {
        complete_pending(p, false, 0, true);
        return;
    }

    uint64_t ttl_ms = 0;
    (void) json_find_u64(p->recv_buf, "ttl_ms", &ttl_ms);

    char scope[32] = { 0 };
    if (json_find_string(p->recv_buf, "scope", scope, sizeof(scope))) {
        if (strcmp(scope, "once") == 0 && ttl_ms == 0)
            ttl_ms = DELEGATE_ONCE_DEFAULT_TTL_MS;
    } else if ((p->flags & XSTANS_CAP_FLAG_ONCE) && ttl_ms == 0) {
        ttl_ms = DELEGATE_ONCE_DEFAULT_TTL_MS;
    }

    complete_pending(p, true, ttl_ms, true);
}

static void
delegate_notify_cb(int fd, int ready, void *data)
{
    xstans_cap_pending_t *p = data;
    if (!p || p->fd != fd)
        return;

    /* Finish writing request payload if still in write phase */
    if (p->send_off < p->send_len && (ready & X_NOTIFY_WRITE)) {
        ssize_t n = write(fd, p->send_buf + p->send_off, p->send_len - p->send_off);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                return;
            complete_pending(p, false, 0, true);
            return;
        }
        p->send_off += (size_t) n;
        if (p->send_off == p->send_len) {
            SetNotifyFd(fd, delegate_notify_cb, X_NOTIFY_READ, p);
        }
        return;
    }

    if (ready & (X_NOTIFY_READ | X_NOTIFY_ERROR)) {
        for (;;) {
            size_t space = sizeof(p->recv_buf) - 1u - p->recv_len;
            if (space == 0) {
                /* Oversized malformed reply -> fail closed */
                complete_pending(p, false, 0, true);
                return;
            }
            ssize_t n = read(fd, p->recv_buf + p->recv_len, space);
            if (n > 0) {
                p->recv_len += (size_t) n;
                p->recv_buf[p->recv_len] = '\0';
                char *nl = strchr(p->recv_buf, '\n');
                if (nl) {
                    *nl = '\0';
                    handle_reply_line(p);
                    return;
                }
            } else if (n == 0) {
                /* EOF: parse if complete JSON object arrived without trailing newline, else deny */
                if (p->recv_len > 0 && p->recv_buf[0] == '{')
                    handle_reply_line(p);
                else
                    complete_pending(p, false, 0, true);
                return;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    return;
                if (errno == EINTR)
                    continue;
                complete_pending(p, false, 0, true);
                return;
            }
        }
    }
}

static CARD32
delegate_sweep_cb(OsTimerPtr timer, CARD32 now, void *arg)
{
    (void) timer;
    (void) arg;

    CARD32 min_wait = 0;
    xstans_cap_pending_t *cur = g_pending;
    while (cur) {
        xstans_cap_pending_t *next = cur->next;
        int32_t rem = (int32_t) (cur->deadline_ms - now);
        if (rem <= 0) {
            /* Timed out -> fail closed */
            complete_pending(cur, false, 0, true);
        } else if (min_wait == 0 || (CARD32) rem < min_wait) {
            min_wait = (CARD32) rem;
        }
        cur = next;
    }
    return min_wait;
}

static void
arm_sweep_timer(uint32_t timeout_ms)
{
    if (timeout_ms < 50u)
        timeout_ms = 50u;
    g_sweep_timer = TimerSet(g_sweep_timer, 0, (CARD32) timeout_ms,
                             delegate_sweep_cb, NULL);
}

bool
xstans_cap_delegate_start(ClientPtr client,
                          uint32_t cap_id,
                          uint32_t flags,
                          uint64_t target_object_id,
                          const char *reason,
                          uint32_t *out_request_id)
{
    xstans_server_t *srv = xstans_server_default();
    const char *sock_path = xstans_server_cap_delegate_path(srv);
    xstans_cap_broker_t *broker = xstans_server_cap_broker(srv);
    const char *cap_name = xstans_cap_id_name(cap_id);

    if (!sock_path || sock_path[0] == '\0' || !broker || !cap_name ||
        !client || !client->xstans_client ||
        !xstans_client_has_peercred(client->xstans_client) ||
        g_pending_count >= DELEGATE_MAX_PENDING) {
        return false;
    }

    if (strlen(sock_path) >= sizeof(((struct sockaddr_un *) 0)->sun_path))
        return false;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);

    bool connect_in_progress = false;
    if (connect(fd, (struct sockaddr *) &addr, sizeof(addr)) != 0) {
        if (errno == EINPROGRESS) {
            connect_in_progress = true;
        } else {
            close(fd);
            return false;
        }
    }

    xstans_cap_pending_t *p = calloc(1, sizeof(*p));
    if (!p) {
        close(fd);
        return false;
    }

    uint32_t req_id = g_next_request_id++;
    if (req_id == 0)
        req_id = g_next_request_id++;

    const xstans_client_t *xc = client->xstans_client;
    p->request_id = req_id;
    p->client = client;
    p->client_uid = (uint32_t) xstans_client_uid(xc);
    p->client_pid = (uint32_t) xstans_client_pid(xc);
    p->cap_id = cap_id;
    p->flags = flags;
    p->target_object_id = target_object_id;
    p->fd = fd;

    p->send_len = format_delegate_json(
        p->send_buf, sizeof(p->send_buf),
        p->request_id, p->client_uid, p->client_pid,
        xstans_client_cgroup_path(xc), xstans_client_exe_path(xc),
        cap_name, target_object_id, flags, reason);
    if (p->send_len == 0) {
        close(fd);
        free(p);
        return false;
    }

    int notify_mask = X_NOTIFY_WRITE;
    if (!connect_in_progress) {
        ssize_t n = write(fd, p->send_buf, p->send_len);
        if (n > 0) {
            p->send_off = (size_t) n;
            if (p->send_off == p->send_len)
                notify_mask = X_NOTIFY_READ;
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            close(fd);
            free(p);
            return false;
        }
    }

    uint32_t timeout_ms = xstans_cap_broker_ask_timeout_ms(broker);
    p->deadline_ms = GetTimeInMillis() + (CARD32) timeout_ms;

    if (!SetNotifyFd(fd, delegate_notify_cb, notify_mask, p)) {
        close(fd);
        free(p);
        return false;
    }

    p->next = g_pending;
    g_pending = p;
    g_pending_count++;

    /* Keep sweep timer tight enough to fire near the earliest deadline */
    arm_sweep_timer(timeout_ms < 250u ? timeout_ms : 250u);

    if (out_request_id)
        *out_request_id = req_id;
    return true;
}

void
xstans_cap_delegate_cancel_client(ClientPtr client)
{
    if (!client)
        return;
    xstans_cap_pending_t *cur = g_pending;
    while (cur) {
        xstans_cap_pending_t *next = cur->next;
        if (cur->client == client)
            unlink_and_free_pending(cur);
        cur = next;
    }
}

void
xstans_cap_delegate_reset(void)
{
    while (g_pending)
        unlink_and_free_pending(g_pending);
    if (g_sweep_timer) {
        TimerFree(g_sweep_timer);
        g_sweep_timer = NULL;
    }
    g_next_request_id = 1u;
}
