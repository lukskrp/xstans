/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 fallback implementation of the xstans-cap C ABI (-Dcap_rust=false).
 * Compiled strictly against xstans_public_inc (include/ only).
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "xstans/cap.h"

typedef struct xstans_cap_grant {
    uint32_t                 client_pid;
    uint64_t                 target_object_id;
    char                     capability[32];
    struct xstans_cap_grant *next;
} xstans_cap_grant_t;

struct xstans_cap_broker {
    pthread_mutex_t     lock;
    xstans_cap_grant_t *grants;
};

static bool
is_known_capability(const char *cap)
{
    static const char *const k_caps[] = {
        "window.manage",
        "display.introspect",
        "display.capture",
        "input.hotkey",
        "input.inject",
        "selection.bridge",
    };

    if (!cap)
        return false;
    for (size_t i = 0; i < sizeof(k_caps) / sizeof(k_caps[0]); i++) {
        if (strcmp(cap, k_caps[i]) == 0)
            return true;
    }
    return false;
}

uint32_t
xstans_cap_abi_version(void)
{
    return XSTANS_CAP_ABI_VERSION;
}

xstans_cap_broker_t *
xstans_cap_broker_new(const char *policy_path)
{
    (void) policy_path;
    xstans_cap_broker_t *broker = calloc(1, sizeof(*broker));
    if (!broker)
        return NULL;
    if (pthread_mutex_init(&broker->lock, NULL) != 0) {
        free(broker);
        return NULL;
    }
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
    pthread_mutex_unlock(&broker->lock);

    while (cur) {
        xstans_cap_grant_t *next = cur->next;
        free(cur);
        cur = next;
    }
    pthread_mutex_destroy(&broker->lock);
    free(broker);
}

xstans_cap_verdict_t
xstans_cap_check(xstans_cap_broker_t *broker, const xstans_cap_request_t *req)
{
    if (!broker || !req || req->client_pid == 0 || !is_known_capability(req->capability))
        return XSTANS_CAP_DENY;

    xstans_cap_verdict_t verdict = XSTANS_CAP_DENY;
    pthread_mutex_lock(&broker->lock);
    for (const xstans_cap_grant_t *g = broker->grants; g != NULL; g = g->next) {
        if (g->client_pid == req->client_pid &&
            strcmp(g->capability, req->capability) == 0 &&
            (g->target_object_id == 0 || g->target_object_id == req->target_object_id)) {
            verdict = XSTANS_CAP_ALLOW;
            break;
        }
    }
    pthread_mutex_unlock(&broker->lock);
    return verdict;
}

bool
xstans_cap_grant_client(xstans_cap_broker_t *broker,
                        uint32_t client_pid,
                        const char *capability,
                        uint64_t target_object_id)
{
    if (!broker || client_pid == 0 || !is_known_capability(capability))
        return false;

    pthread_mutex_lock(&broker->lock);
    for (const xstans_cap_grant_t *g = broker->grants; g != NULL; g = g->next) {
        if (g->client_pid == client_pid &&
            g->target_object_id == target_object_id &&
            strcmp(g->capability, capability) == 0) {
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
    node->target_object_id = target_object_id;
    strncpy(node->capability, capability, sizeof(node->capability) - 1);
    node->next = broker->grants;
    broker->grants = node;
    pthread_mutex_unlock(&broker->lock);
    return true;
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
