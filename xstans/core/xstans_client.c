/* SPDX-License-Identifier: MIT
 *
 * xstans Linux client identity implementation (SO_PEERCRED + cgroup v2 + /proc/<pid>/exe).
 * Compiled strictly against public-internal headers (include/xstans/).
 */
#define _GNU_SOURCE

#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "xstans/client.h"

xstans_client_t *
xstans_client_new(uint32_t client_id)
{
    xstans_client_t *client = calloc(1, sizeof(*client));
    if (!client)
        return NULL;

    client->client_id = client_id;
    client->uid = (uid_t) -1;
    client->gid = (gid_t) -1;
    client->pid = -1;
    client->has_peercred = false;
    client->cgroup_path = NULL;
    client->exe_path = NULL;
    return client;
}

void
xstans_client_free(xstans_client_t *client)
{
    if (!client)
        return;
    free(client->cgroup_path);
    free(client->exe_path);
    free(client);
}

char *
xstans_parse_cgroup_v2(const char *proc_cgroup_content)
{
    if (!proc_cgroup_content)
        return NULL;

    const char *p = proc_cgroup_content;
    while (*p != '\0') {
        const char *line_end = strchr(p, '\n');
        size_t line_len = line_end ? (size_t) (line_end - p) : strlen(p);

        /* Unified cgroup v2 hierarchy line: "0::<path>" */
        if (line_len >= 3 && p[0] == '0' && p[1] == ':' && p[2] == ':') {
            const char *path = p + 3;
            size_t path_len = line_len - 3;
            while (path_len > 0 && (path[path_len - 1] == '\r' || path[path_len - 1] == '\n'))
                path_len--;
            if (path_len == 0)
                return NULL;
            char *out = malloc(path_len + 1);
            if (!out)
                return NULL;
            memcpy(out, path, path_len);
            out[path_len] = '\0';
            return out;
        }

        if (!line_end)
            break;
        p = line_end + 1;
    }
    return NULL;
}

char *
xstans_read_cgroup_v2_path(pid_t pid)
{
    if (pid <= 0)
        return NULL;

    char proc_path[64];
    int n = snprintf(proc_path, sizeof(proc_path), "/proc/%ld/cgroup", (long) pid);
    if (n <= 0 || (size_t) n >= sizeof(proc_path))
        return NULL;

    int fd = open(proc_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;

    char buf[4096];
    ssize_t got = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (got <= 0)
        return NULL;

    buf[got] = '\0';
    return xstans_parse_cgroup_v2(buf);
}

char *
xstans_read_exe_path(pid_t pid)
{
    if (pid <= 0)
        return NULL;

    char proc_path[64];
    int n = snprintf(proc_path, sizeof(proc_path), "/proc/%ld/exe", (long) pid);
    if (n <= 0 || (size_t) n >= sizeof(proc_path))
        return NULL;

    char buf[PATH_MAX];
    ssize_t got = readlink(proc_path, buf, sizeof(buf) - 1);
    if (got <= 0)
        return NULL;

    buf[got] = '\0';
    /* Strip Linux " (deleted)" suffix if binary was replaced on disk */
    const char *deleted_suffix = " (deleted)";
    size_t slen = strlen(deleted_suffix);
    if ((size_t) got > slen && strcmp(buf + got - slen, deleted_suffix) == 0) {
        buf[got - slen] = '\0';
    }
    return strdup(buf);
}

bool
xstans_client_populate_peercred(xstans_client_t *client, int sock_fd)
{
    if (!client || sock_fd < 0)
        return false;

    struct ucred cred = { .pid = -1, .uid = (uid_t) -1, .gid = (gid_t) -1 };
    socklen_t len = sizeof(cred);

    if (getsockopt(sock_fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 ||
        len != sizeof(cred) || cred.pid <= 0) {
        return false;
    }

    client->uid = cred.uid;
    client->gid = cred.gid;
    client->pid = cred.pid;
    client->has_peercred = true;

    free(client->cgroup_path);
    client->cgroup_path = xstans_read_cgroup_v2_path(cred.pid);

    free(client->exe_path);
    client->exe_path = xstans_read_exe_path(cred.pid);
    return true;
}

uint32_t
xstans_client_id(const xstans_client_t *client)
{
    return client ? client->client_id : 0;
}

uid_t
xstans_client_uid(const xstans_client_t *client)
{
    return client ? client->uid : (uid_t) -1;
}

gid_t
xstans_client_gid(const xstans_client_t *client)
{
    return client ? client->gid : (gid_t) -1;
}

pid_t
xstans_client_pid(const xstans_client_t *client)
{
    return client ? client->pid : -1;
}

bool
xstans_client_has_peercred(const xstans_client_t *client)
{
    return client ? client->has_peercred : false;
}

const char *
xstans_client_cgroup_path(const xstans_client_t *client)
{
    return client ? client->cgroup_path : NULL;
}

const char *
xstans_client_exe_path(const xstans_client_t *client)
{
    return client ? client->exe_path : NULL;
}
