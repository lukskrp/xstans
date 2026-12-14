/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 fallback implementation of the xstans-cap C ABI v3 (-Dcap_rust=false).
 * Compiled strictly against xstans_public_inc (include/ only) with full parity
 * against crates/xstans-cap (policy parser, TTL grants, object revocation, audit ring).
 */
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "xstans/cap.h"

#define XSTANS_AUDIT_CAP 256u
#define XSTANS_DEFAULT_ASK_TIMEOUT_MS 5000u

typedef struct xstans_cap_grant {
    uint32_t                 client_pid;
    uint32_t                 cap_id;
    uint64_t                 target_object_id;
    uint64_t                 expires_ms; /* 0 = session lifetime */
    struct xstans_cap_grant *next;
} xstans_cap_grant_t;

typedef struct xstans_cap_rule {
    bool                 has_uid;
    uint32_t             uid;
    char                *cgroup_prefix;
    char                *exe_path;
    char                *exe_basename;
    uint32_t             cap_id; /* 0 = wildcard *, UINT32_MAX = invalid */
    bool                 has_verdict;
    xstans_cap_verdict_t verdict;
    bool                 has_allow_share;
    bool                 allow_share;
    struct xstans_cap_rule *next;
} xstans_cap_rule_t;

typedef struct {
    xstans_cap_mode_t  mode;
    bool               focused_selection;
    uint32_t           ask_timeout_ms;
    bool               allow_share_object;
    xstans_cap_rule_t *rules_head;
    xstans_cap_rule_t *rules_tail;
} xstans_cap_policy_t;

struct xstans_cap_broker {
    pthread_mutex_t          lock;
    uint64_t                 epoch_ms;
    char                    *policy_path;
    xstans_cap_policy_t      policy;
    bool                     has_mode_override;
    xstans_cap_mode_t        mode_override;
    xstans_cap_grant_t      *grants;
    xstans_cap_audit_entry_t audit[XSTANS_AUDIT_CAP];
    size_t                   audit_head;
    size_t                   audit_count;
};

static const char *const k_cap_names[XSTANS_CAP_ID_MAX + 1] = {
    NULL,
    "window.manage",
    "display.introspect",
    "display.capture",
    "input.hotkey",
    "input.inject",
    "selection.bridge",
    "display.configure",
    "session.lock",
};

static uint64_t
monotonic_ms_raw(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 1;
    return (uint64_t) ts.tv_sec * 1000u + (uint64_t) (ts.tv_nsec / 1000000L);
}

static uint64_t
broker_now_ms(const xstans_cap_broker_t *broker)
{
    uint64_t raw = monotonic_ms_raw();
    return (raw >= broker->epoch_ms ? (raw - broker->epoch_ms) : 0) + 1u;
}

static void
policy_free(xstans_cap_policy_t *p)
{
    xstans_cap_rule_t *cur = p->rules_head;
    while (cur) {
        xstans_cap_rule_t *next = cur->next;
        free(cur->cgroup_prefix);
        free(cur->exe_path);
        free(cur->exe_basename);
        free(cur);
        cur = next;
    }
    p->rules_head = NULL;
    p->rules_tail = NULL;
}

static void
policy_init_defaults(xstans_cap_policy_t *p)
{
    memset(p, 0, sizeof(*p));
    p->mode = XSTANS_CAP_MODE_ENFORCE;
    p->focused_selection = true;
    p->ask_timeout_ms = XSTANS_DEFAULT_ASK_TIMEOUT_MS;
    p->allow_share_object = true;
}

static char *
trim_inplace(char *s)
{
    while (*s && isspace((unsigned char) *s))
        s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char) s[len - 1]))
        s[--len] = '\0';
    return s;
}

static char *
unquote_inplace(char *s)
{
    s = trim_inplace(s);
    size_t len = strlen(s);
    if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') ||
                     (s[0] == '\'' && s[len - 1] == '\''))) {
        s[len - 1] = '\0';
        return s + 1;
    }
    return s;
}

static bool
parse_bool_val(const char *s, bool *out)
{
    if (strcasecmp(s, "true") == 0 || strcmp(s, "1") == 0 ||
        strcasecmp(s, "yes") == 0 || strcasecmp(s, "on") == 0) {
        *out = true;
        return true;
    }
    if (strcasecmp(s, "false") == 0 || strcmp(s, "0") == 0 ||
        strcasecmp(s, "no") == 0 || strcasecmp(s, "off") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static bool
policy_load_file(const char *path, xstans_cap_policy_t *out)
{
    policy_init_defaults(out);
    if (!path)
        return true;

    FILE *fp = fopen(path, "r");
    if (!fp)
        return false;

    enum { SEC_NONE, SEC_DEFAULTS, SEC_RULE } sec = SEC_NONE;
    xstans_cap_rule_t *cur = NULL;
    char line[1024];

    while (fgets(line, sizeof(line), fp) != NULL) {
        char *s = trim_inplace(line);
        if (*s == '\0' || *s == '#' || *s == ';')
            continue;

        if (strcmp(s, "[defaults]") == 0) {
            cur = NULL;
            sec = SEC_DEFAULTS;
            continue;
        }
        if (strcmp(s, "[[rule]]") == 0 || strcmp(s, "[rule]") == 0) {
            xstans_cap_rule_t *r = calloc(1, sizeof(*r));
            if (!r)
                continue;
            if (!out->rules_head) {
                out->rules_head = r;
                out->rules_tail = r;
            } else {
                out->rules_tail->next = r;
                out->rules_tail = r;
            }
            cur = r;
            sec = SEC_RULE;
            continue;
        }

        char *eq = strchr(s, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *key = trim_inplace(s);
        char *val = eq + 1;
        char *cm = strstr(val, " #");
        if (cm)
            *cm = '\0';
        cm = strstr(val, " ;");
        if (cm)
            *cm = '\0';
        val = unquote_inplace(val);

        if (sec == SEC_DEFAULTS) {
            if (strcasecmp(key, "mode") == 0) {
                if (strcasecmp(val, "disabled") == 0 || strcasecmp(val, "off") == 0)
                    out->mode = XSTANS_CAP_MODE_DISABLED;
                else if (strcasecmp(val, "permissive") == 0 || strcasecmp(val, "audit") == 0)
                    out->mode = XSTANS_CAP_MODE_PERMISSIVE;
                else if (strcasecmp(val, "enforce") == 0 || strcasecmp(val, "strict") == 0)
                    out->mode = XSTANS_CAP_MODE_ENFORCE;
            } else if (strcasecmp(key, "focused_selection") == 0) {
                bool b;
                if (parse_bool_val(val, &b))
                    out->focused_selection = b;
            } else if (strcasecmp(key, "ask_timeout_ms") == 0) {
                char *end = NULL;
                unsigned long ms = strtoul(val, &end, 10);
                if (end && *end == '\0') {
                    if (ms < 100ul) ms = 100ul;
                    if (ms > 60000ul) ms = 60000ul;
                    out->ask_timeout_ms = (uint32_t) ms;
                }
            } else if (strcasecmp(key, "allow_share_object") == 0) {
                bool b;
                if (parse_bool_val(val, &b))
                    out->allow_share_object = b;
            }
        } else if (sec == SEC_RULE && cur != NULL) {
            if (strcasecmp(key, "uid") == 0) {
                if (strcmp(val, "*") == 0) {
                    cur->has_uid = false;
                } else {
                    char *end = NULL;
                    unsigned long u = strtoul(val, &end, 10);
                    if (end && *end == '\0') {
                        cur->has_uid = true;
                        cur->uid = (uint32_t) u;
                    }
                }
            } else if (strcasecmp(key, "cgroup_prefix") == 0) {
                free(cur->cgroup_prefix);
                cur->cgroup_prefix = (*val && strcmp(val, "*") != 0) ? strdup(val) : NULL;
            } else if (strcasecmp(key, "exe_path") == 0) {
                free(cur->exe_path);
                cur->exe_path = (*val && strcmp(val, "*") != 0) ? strdup(val) : NULL;
            } else if (strcasecmp(key, "exe_basename") == 0) {
                free(cur->exe_basename);
                cur->exe_basename = (*val && strcmp(val, "*") != 0) ? strdup(val) : NULL;
            } else if (strcasecmp(key, "capability") == 0) {
                if (strcmp(val, "*") == 0) {
                    cur->cap_id = 0;
                } else {
                    uint32_t id = xstans_cap_name_to_id(val);
                    cur->cap_id = id ? id : UINT32_MAX;
                }
            } else if (strcasecmp(key, "verdict") == 0) {
                if (strcasecmp(val, "allow") == 0) {
                    cur->has_verdict = true;
                    cur->verdict = XSTANS_CAP_ALLOW;
                } else if (strcasecmp(val, "deny") == 0) {
                    cur->has_verdict = true;
                    cur->verdict = XSTANS_CAP_DENY;
                } else if (strcasecmp(val, "ask") == 0) {
                    cur->has_verdict = true;
                    cur->verdict = XSTANS_CAP_ASK;
                }
            } else if (strcasecmp(key, "allow_share_object") == 0) {
                bool b;
                if (parse_bool_val(val, &b)) {
                    cur->has_allow_share = true;
                    cur->allow_share = b;
                }
            }
        }
    }

    fclose(fp);
    return true;
}

static const char *
path_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static bool
rule_matches_principal(const xstans_cap_rule_t *r,
                       uint32_t uid,
                       const char *cgroup_path,
                       const char *exe_path)
{
    if (r->has_uid && r->uid != uid)
        return false;
    if (r->cgroup_prefix) {
        if (!cgroup_path || strncmp(cgroup_path, r->cgroup_prefix, strlen(r->cgroup_prefix)) != 0)
            return false;
    }
    if (r->exe_path) {
        if (!exe_path || strcmp(exe_path, r->exe_path) != 0)
            return false;
    }
    if (r->exe_basename) {
        if (!exe_path || strcmp(path_basename(exe_path), r->exe_basename) != 0)
            return false;
    }
    return true;
}

static void
audit_push_locked(xstans_cap_broker_t *broker,
                  uint32_t uid,
                  uint32_t pid,
                  uint32_t cap_id,
                  uint64_t target_object_id,
                  xstans_cap_verdict_t verdict,
                  xstans_cap_reason_t reason)
{
    size_t idx;
    if (broker->audit_count < XSTANS_AUDIT_CAP) {
        idx = (broker->audit_head + broker->audit_count) % XSTANS_AUDIT_CAP;
        broker->audit_count++;
    } else {
        idx = broker->audit_head;
        broker->audit_head = (broker->audit_head + 1u) % XSTANS_AUDIT_CAP;
    }
    broker->audit[idx] = (xstans_cap_audit_entry_t) {
        .timestamp_ms = broker_now_ms(broker),
        .client_uid = uid,
        .client_pid = pid,
        .cap_id = cap_id,
        .target_object_id = target_object_id,
        .verdict = (uint8_t) verdict,
        .reason = (uint8_t) reason,
        .pad0 = 0,
    };
}

static void
prune_expired_locked(xstans_cap_broker_t *broker, uint64_t now_ms)
{
    xstans_cap_grant_t **pp = &broker->grants;
    while (*pp) {
        xstans_cap_grant_t *cur = *pp;
        if (cur->expires_ms != 0 && cur->expires_ms <= now_ms) {
            *pp = cur->next;
            free(cur);
        } else {
            pp = &cur->next;
        }
    }
}

uint32_t
xstans_cap_abi_version(void)
{
    return XSTANS_CAP_ABI_VERSION;
}

const char *
xstans_cap_id_name(uint32_t cap_id)
{
    if (cap_id >= 1u && cap_id <= XSTANS_CAP_ID_MAX)
        return k_cap_names[cap_id];
    return NULL;
}

uint32_t
xstans_cap_name_to_id(const char *name)
{
    if (!name)
        return 0;
    for (uint32_t i = 1u; i <= XSTANS_CAP_ID_MAX; i++) {
        if (strcmp(name, k_cap_names[i]) == 0)
            return i;
    }
    return 0;
}

xstans_cap_broker_t *
xstans_cap_broker_new(const char *policy_path)
{
    xstans_cap_broker_t *broker = calloc(1, sizeof(*broker));
    if (!broker)
        return NULL;
    if (pthread_mutex_init(&broker->lock, NULL) != 0) {
        free(broker);
        return NULL;
    }
    broker->epoch_ms = monotonic_ms_raw();
    broker->policy_path = policy_path ? strdup(policy_path) : NULL;
    (void) policy_load_file(broker->policy_path, &broker->policy);
    return broker;
}

void
xstans_cap_broker_free(xstans_cap_broker_t *broker)
{
    if (!broker)
        return;

    pthread_mutex_lock(&broker->lock);
    xstans_cap_grant_t *cur = broker->grants;
    broker->grants = NULL;
    policy_free(&broker->policy);
    pthread_mutex_unlock(&broker->lock);

    while (cur) {
        xstans_cap_grant_t *next = cur->next;
        free(cur);
        cur = next;
    }
    free(broker->policy_path);
    pthread_mutex_destroy(&broker->lock);
    free(broker);
}

bool
xstans_cap_broker_reload(xstans_cap_broker_t *broker)
{
    if (!broker)
        return false;

    pthread_mutex_lock(&broker->lock);
    xstans_cap_policy_t next_policy;
    bool ok = policy_load_file(broker->policy_path, &next_policy);
    if (ok) {
        policy_free(&broker->policy);
        broker->policy = next_policy;
    } else {
        policy_free(&next_policy);
    }
    pthread_mutex_unlock(&broker->lock);
    return ok;
}

xstans_cap_mode_t
xstans_cap_broker_mode(xstans_cap_broker_t *broker)
{
    if (!broker)
        return XSTANS_CAP_MODE_ENFORCE;
    pthread_mutex_lock(&broker->lock);
    xstans_cap_mode_t m = broker->has_mode_override ? broker->mode_override : broker->policy.mode;
    pthread_mutex_unlock(&broker->lock);
    return m;
}

void
xstans_cap_broker_set_mode(xstans_cap_broker_t *broker, xstans_cap_mode_t mode)
{
    if (!broker)
        return;
    pthread_mutex_lock(&broker->lock);
    broker->has_mode_override = true;
    broker->mode_override = mode;
    pthread_mutex_unlock(&broker->lock);
}

bool
xstans_cap_broker_focused_selection(xstans_cap_broker_t *broker)
{
    if (!broker)
        return false;
    pthread_mutex_lock(&broker->lock);
    bool v = broker->policy.focused_selection;
    pthread_mutex_unlock(&broker->lock);
    return v;
}

uint32_t
xstans_cap_broker_ask_timeout_ms(xstans_cap_broker_t *broker)
{
    if (!broker)
        return XSTANS_DEFAULT_ASK_TIMEOUT_MS;
    pthread_mutex_lock(&broker->lock);
    uint32_t ms = broker->policy.ask_timeout_ms;
    pthread_mutex_unlock(&broker->lock);
    return ms;
}

bool
xstans_cap_broker_can_share_object(xstans_cap_broker_t *broker,
                                   uint32_t client_uid,
                                   const char *cgroup_path,
                                   const char *exe_path)
{
    if (!broker)
        return false;
    pthread_mutex_lock(&broker->lock);
    bool allowed = broker->policy.allow_share_object;
    for (const xstans_cap_rule_t *r = broker->policy.rules_head; r != NULL; r = r->next) {
        if (!r->has_allow_share)
            continue;
        if (rule_matches_principal(r, client_uid, cgroup_path, exe_path)) {
            allowed = r->allow_share;
            break;
        }
    }
    pthread_mutex_unlock(&broker->lock);
    return allowed;
}

xstans_cap_verdict_t
xstans_cap_check(xstans_cap_broker_t *broker, const xstans_cap_request_t *req)
{
    if (!broker || !req)
        return XSTANS_CAP_DENY;

    uint32_t cap_id = xstans_cap_name_to_id(req->capability);
    pthread_mutex_lock(&broker->lock);

    if (req->client_pid == 0 || cap_id == 0) {
        audit_push_locked(broker, req->client_uid, req->client_pid, cap_id,
                          req->target_object_id, XSTANS_CAP_DENY, XSTANS_CAP_REASON_INVALID_REQ);
        pthread_mutex_unlock(&broker->lock);
        return XSTANS_CAP_DENY;
    }

    uint64_t now_ms = broker_now_ms(broker);
    prune_expired_locked(broker, now_ms);

    /* 1. Active grants */
    for (const xstans_cap_grant_t *g = broker->grants; g != NULL; g = g->next) {
        if (g->client_pid == req->client_pid &&
            g->cap_id == cap_id &&
            (g->target_object_id == 0 || g->target_object_id == req->target_object_id)) {
            audit_push_locked(broker, req->client_uid, req->client_pid, cap_id,
                              req->target_object_id, XSTANS_CAP_ALLOW,
                              XSTANS_CAP_REASON_ACTIVE_GRANT);
            pthread_mutex_unlock(&broker->lock);
            return XSTANS_CAP_ALLOW;
        }
    }

    /* 2. Policy rules */
    for (const xstans_cap_rule_t *r = broker->policy.rules_head; r != NULL; r = r->next) {
        if (!r->has_verdict)
            continue;
        if (r->cap_id != 0 && r->cap_id != cap_id)
            continue;
        if (rule_matches_principal(r, req->client_uid, req->cgroup_path, req->exe_path)) {
            xstans_cap_verdict_t v = r->verdict;
            audit_push_locked(broker, req->client_uid, req->client_pid, cap_id,
                              req->target_object_id, v, XSTANS_CAP_REASON_POLICY_RULE);
            pthread_mutex_unlock(&broker->lock);
            return v;
        }
    }

    /* 3. Default deny */
    audit_push_locked(broker, req->client_uid, req->client_pid, cap_id,
                      req->target_object_id, XSTANS_CAP_DENY, XSTANS_CAP_REASON_DEFAULT_DENY);
    pthread_mutex_unlock(&broker->lock);
    return XSTANS_CAP_DENY;
}

bool
xstans_cap_grant_client(xstans_cap_broker_t *broker,
                        uint32_t client_pid,
                        const char *capability,
                        uint64_t target_object_id)
{
    return xstans_cap_grant_client_ttl(broker, client_pid, capability, target_object_id, 0);
}

bool
xstans_cap_grant_client_ttl(xstans_cap_broker_t *broker,
                            uint32_t client_pid,
                            const char *capability,
                            uint64_t target_object_id,
                            uint64_t ttl_ms)
{
    uint32_t cap_id = xstans_cap_name_to_id(capability);
    if (!broker || client_pid == 0 || cap_id == 0)
        return false;

    pthread_mutex_lock(&broker->lock);
    uint64_t expires = (ttl_ms == 0) ? 0 : (broker_now_ms(broker) + ttl_ms);

    for (xstans_cap_grant_t *g = broker->grants; g != NULL; g = g->next) {
        if (g->client_pid == client_pid &&
            g->cap_id == cap_id &&
            g->target_object_id == target_object_id) {
            g->expires_ms = expires;
            pthread_mutex_unlock(&broker->lock);
            return true;
        }
    }

    xstans_cap_grant_t *node = calloc(1, sizeof(*node));
    if (!node) {
        pthread_mutex_unlock(&broker->lock);
        return false;
    }
    node->client_pid = client_pid;
    node->cap_id = cap_id;
    node->target_object_id = target_object_id;
    node->expires_ms = expires;
    node->next = broker->grants;
    broker->grants = node;
    pthread_mutex_unlock(&broker->lock);
    return true;
}

bool
xstans_cap_revoke_grant(xstans_cap_broker_t *broker,
                        uint32_t client_pid,
                        const char *capability,
                        uint64_t target_object_id)
{
    uint32_t cap_id = xstans_cap_name_to_id(capability);
    if (!broker || client_pid == 0 || cap_id == 0)
        return false;

    bool removed = false;
    pthread_mutex_lock(&broker->lock);
    xstans_cap_grant_t **pp = &broker->grants;
    while (*pp) {
        xstans_cap_grant_t *cur = *pp;
        if (cur->client_pid == client_pid &&
            cur->cap_id == cap_id &&
            cur->target_object_id == target_object_id) {
            *pp = cur->next;
            free(cur);
            removed = true;
            break;
        }
        pp = &cur->next;
    }
    pthread_mutex_unlock(&broker->lock);
    return removed;
}

void
xstans_cap_revoke_client(xstans_cap_broker_t *broker, uint32_t client_pid)
{
    if (!broker || client_pid == 0)
        return;

    pthread_mutex_lock(&broker->lock);
    xstans_cap_grant_t **pp = &broker->grants;
    while (*pp) {
        xstans_cap_grant_t *cur = *pp;
        if (cur->client_pid == client_pid) {
            *pp = cur->next;
            free(cur);
        } else {
            pp = &cur->next;
        }
    }
    pthread_mutex_unlock(&broker->lock);
}

void
xstans_cap_revoke_object(xstans_cap_broker_t *broker, uint64_t target_object_id)
{
    if (!broker || target_object_id == 0)
        return;

    pthread_mutex_lock(&broker->lock);
    xstans_cap_grant_t **pp = &broker->grants;
    while (*pp) {
        xstans_cap_grant_t *cur = *pp;
        if (cur->target_object_id == target_object_id) {
            *pp = cur->next;
            free(cur);
        } else {
            pp = &cur->next;
        }
    }
    pthread_mutex_unlock(&broker->lock);
}

size_t
xstans_cap_list_grants(xstans_cap_broker_t *broker,
                       uint32_t client_pid,
                       xstans_cap_grant_info_t *out,
                       size_t max_entries)
{
    if (!broker || client_pid == 0 || !out || max_entries == 0)
        return 0;

    pthread_mutex_lock(&broker->lock);
    prune_expired_locked(broker, broker_now_ms(broker));

    size_t n = 0;
    for (const xstans_cap_grant_t *g = broker->grants; g != NULL && n < max_entries; g = g->next) {
        if (g->client_pid == client_pid) {
            out[n++] = (xstans_cap_grant_info_t) {
                .client_pid = g->client_pid,
                .cap_id = g->cap_id,
                .target_object_id = g->target_object_id,
                .expires_monotonic_ms = g->expires_ms,
            };
        }
    }
    pthread_mutex_unlock(&broker->lock);
    return n;
}

void
xstans_cap_audit_record(xstans_cap_broker_t *broker,
                        uint32_t client_uid,
                        uint32_t client_pid,
                        uint32_t cap_id,
                        uint64_t target_object_id,
                        xstans_cap_verdict_t verdict,
                        xstans_cap_reason_t reason)
{
    if (!broker)
        return;
    pthread_mutex_lock(&broker->lock);
    audit_push_locked(broker, client_uid, client_pid, cap_id, target_object_id, verdict, reason);
    pthread_mutex_unlock(&broker->lock);
}

size_t
xstans_cap_audit_read(xstans_cap_broker_t *broker,
                      xstans_cap_audit_entry_t *out,
                      size_t max_entries)
{
    if (!broker || !out || max_entries == 0)
        return 0;

    pthread_mutex_lock(&broker->lock);
    size_t count = broker->audit_count < max_entries ? broker->audit_count : max_entries;
    size_t skip = broker->audit_count - count;
    for (size_t i = 0; i < count; i++) {
        size_t idx = (broker->audit_head + skip + i) % XSTANS_AUDIT_CAP;
        out[i] = broker->audit[idx];
    }
    pthread_mutex_unlock(&broker->lock);
    return count;
}
