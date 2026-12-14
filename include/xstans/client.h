/* SPDX-License-Identifier: MIT
 *
 * xstans Linux client identity handle (SO_PEERCRED + cgroup v2 + /proc/pid/exe).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct xstans_client {
    uint32_t client_id;
    uid_t    uid;
    gid_t    gid;
    pid_t    pid;
    bool     has_peercred;
    char    *cgroup_path;   /* Heap-allocated Linux cgroup v2 path, nullable */
    char    *exe_path;      /* Heap-allocated resolved /proc/<pid>/exe path, nullable */
} xstans_client_t;

xstans_client_t *xstans_client_new(uint32_t client_id);
void             xstans_client_free(xstans_client_t *client);

/* Populate kernel-verified uid/gid/pid via SO_PEERCRED, /proc/<pid>/cgroup, and /proc/<pid>/exe. */
bool             xstans_client_populate_peercred(xstans_client_t *client, int sock_fd);

/* Parse Linux unified cgroup v2 line ("0::<path>") from /proc/<pid>/cgroup text. */
char            *xstans_parse_cgroup_v2(const char *proc_cgroup_content);
char            *xstans_read_cgroup_v2_path(pid_t pid);
char            *xstans_read_exe_path(pid_t pid);

uint32_t         xstans_client_id(const xstans_client_t *client);
uid_t            xstans_client_uid(const xstans_client_t *client);
gid_t            xstans_client_gid(const xstans_client_t *client);
pid_t            xstans_client_pid(const xstans_client_t *client);
bool             xstans_client_has_peercred(const xstans_client_t *client);
const char      *xstans_client_cgroup_path(const xstans_client_t *client);
const char      *xstans_client_exe_path(const xstans_client_t *client);
