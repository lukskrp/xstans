/* SPDX-License-Identifier: MIT
 *
 * XSTANS-CAP v1.0 opt-in inter-app capability bus X11 extension (Phase 4, Wave 4C).
 *
 * Exposes QueryVersion, QuerySelf, RequestCapability (sync ALLOW/DENY + async
 * non-blocking ASK delegation), RevokeSelf, ShareObject (single-step owner opt-in),
 * GrantPeer (window.manage supervisor), SelectInput, and XstansCapChangedNotify.
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <X11/X.h>
#include <X11/Xproto.h>

#include "dix/dix_priv.h"
#include "dix/request_priv.h"
#include "dix/resource_priv.h"
#include "include/dixstruct.h"
#include "include/extnsionst.h"
#include "include/resource.h"
#include "miext/extinit_priv.h"

#include "xstans/cap.h"
#include "xstans/cap_proto.h"
#include "xstans/client.h"
#include "xstans/server.h"

#include "xstans_cap_priv.h"

#define XSTANS_CAP_MAX_LIST_GRANTS 64u

typedef struct xstans_cap_listener {
    ClientPtr                   client;
    XID                         res_id;
    struct xstans_cap_listener *next;
} xstans_cap_listener_t;

static int                    xstansCapEventBase = 0;
static RESTYPE                RT_XSTANS_CAP_LISTENER = 0;
static xstans_cap_listener_t *g_cap_listeners = NULL;
static bool                   g_client_state_cb_registered = false;

static bool
is_shareable_cap(uint32_t cap_id)
{
    return cap_id == XSTANS_CAP_ID_DISPLAY_INTROSPECT ||
           cap_id == XSTANS_CAP_ID_DISPLAY_CAPTURE ||
           cap_id == XSTANS_CAP_ID_SELECTION_BRIDGE;
}

static void
send_cap_changed_to_client(ClientPtr client,
                           uint32_t request_id,
                           uint32_t cap_id,
                           uint8_t status,
                           uint64_t target_object_id)
{
    if (!client || client->clientGone || xstansCapEventBase == 0)
        return;

    xXstansCapChangedEvent ev = {
        .type = (uint8_t) (xstansCapEventBase + XstansCapChanged),
        .status = status,
        .sequenceNumber = (uint16_t) client->sequence,
        .request_id = request_id,
        .cap_id = cap_id,
        .pad0 = 0,
        .target_object_id = target_object_id,
        .pad1 = 0,
        .pad2 = 0,
    };
    WriteEventsToClient(client, 1, (xEvent *) &ev);
}

void
xstans_cap_notify_client(ClientPtr client,
                         uint32_t request_id,
                         uint32_t cap_id,
                         uint8_t status,
                         uint64_t target_object_id)
{
    for (xstans_cap_listener_t *l = g_cap_listeners; l != NULL; l = l->next) {
        if (l->client == client) {
            send_cap_changed_to_client(client, request_id, cap_id, status, target_object_id);
            break;
        }
    }
}

void
xstans_cap_notify_pid(uint32_t client_pid,
                      uint32_t request_id,
                      uint32_t cap_id,
                      uint8_t status,
                      uint64_t target_object_id)
{
    if (client_pid == 0)
        return;
    for (xstans_cap_listener_t *l = g_cap_listeners; l != NULL; l = l->next) {
        if (!l->client || l->client->clientGone || !l->client->xstans_client)
            continue;
        if (xstans_client_has_peercred(l->client->xstans_client) &&
            (uint32_t) xstans_client_pid(l->client->xstans_client) == client_pid) {
            send_cap_changed_to_client(l->client, request_id, cap_id, status, target_object_id);
        }
    }
}

static int
cap_listener_free_cb(void *value, XID id)
{
    (void) id;
    xstans_cap_listener_t *target = value;
    xstans_cap_listener_t **pp = &g_cap_listeners;
    while (*pp) {
        if (*pp == target) {
            *pp = target->next;
            free(target);
            break;
        }
        pp = &(*pp)->next;
    }
    return Success;
}

static void
cap_client_state_cb(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    NewClientInfoRec *info = calldata;
    if (info && info->client && info->client->clientState == ClientStateGone) {
        xstans_cap_delegate_cancel_client(info->client);
    }
}

static int
ProcXstansCapQueryVersion(ClientPtr client)
{
    REQUEST(xXstansCapQueryVersionReq);
    REQUEST_SIZE_MATCH(xXstansCapQueryVersionReq);
    (void) stuff;

    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    xstans_cap_mode_t cap_mode = broker ? xstans_cap_broker_mode(broker)
                                        : XSTANS_CAP_MODE_DISABLED;
    uint8_t mode = (uint8_t) cap_mode;

    xXstansCapQueryVersionReply rep = {
        .type = X_Reply,
        .enforcement_mode = mode,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = 0,
        .major_version = XSTANS_CAP_MAJOR_VERSION,
        .minor_version = XSTANS_CAP_MINOR_VERSION,
        .abi_version = xstans_cap_abi_version(),
    };
    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansCapQuerySelf(ClientPtr client)
{
    REQUEST(xXstansCapQuerySelfReq);
    REQUEST_SIZE_MATCH(xXstansCapQuerySelfReq);
    (void) stuff;

    const xstans_client_t *xc = client->xstans_client;
    bool has_cred = (xc != NULL && xstans_client_has_peercred(xc));
    uint32_t uid = has_cred ? (uint32_t) xstans_client_uid(xc) : 0;
    uint32_t pid = has_cred ? (uint32_t) xstans_client_pid(xc) : 0;

    xstans_cap_grant_info_t info[XSTANS_CAP_MAX_LIST_GRANTS];
    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    size_t count = (broker && pid > 0)
        ? xstans_cap_list_grants(broker, pid, info, XSTANS_CAP_MAX_LIST_GRANTS)
        : 0;

    xXstansCapGrantWire wire[XSTANS_CAP_MAX_LIST_GRANTS];
    for (size_t i = 0; i < count; i++) {
        wire[i] = (xXstansCapGrantWire) {
            .cap_id = info[i].cap_id,
            .pad0 = 0,
            .target_object_id = info[i].target_object_id,
            .expires_monotonic_ms = info[i].expires_monotonic_ms,
        };
    }

    size_t payload_bytes = count * sizeof(xXstansCapGrantWire);
    xXstansCapQuerySelfReply rep = {
        .type = X_Reply,
        .has_peercred = has_cred ? 1u : 0u,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = (uint32_t) (payload_bytes / 4u),
        .client_uid = uid,
        .client_pid = pid,
        .num_grants = (uint32_t) count,
    };

    dixWriteToClient(client, sizeof(rep), &rep);
    if (payload_bytes > 0)
        dixWriteToClient(client, (int) payload_bytes, wire);
    return Success;
}

static int
ProcXstansCapRequest(ClientPtr client)
{
    REQUEST(xXstansCapRequestReq);
    REQUEST_AT_LEAST_SIZE(xXstansCapRequestReq);

    const char *cap_name = xstans_cap_id_name(stuff->cap_id);
    if (!cap_name) {
        client->errorValue = stuff->cap_id;
        return BadValue;
    }

    if (stuff->reason_len > XSTANS_CAP_MAX_REASON_LEN) {
        client->errorValue = stuff->reason_len;
        return BadValue;
    }

    size_t expected_bytes = sizeof(xXstansCapRequestReq) +
                            (((size_t) stuff->reason_len + 3u) & ~(size_t) 3u);
    if ((size_t) client->req_len * 4u != expected_bytes)
        return BadLength;

    char reason[XSTANS_CAP_MAX_REASON_LEN + 1];
    memset(reason, 0, sizeof(reason));
    if (stuff->reason_len > 0) {
        memcpy(reason, (const char *) (stuff + 1), stuff->reason_len);
        reason[stuff->reason_len] = '\0';
    }

    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    const xstans_client_t *xc = client->xstans_client;

    uint8_t status = XSTANS_CAP_STATUS_DENIED;
    uint32_t req_id = 0;

    if (broker && xc && xstans_client_has_peercred(xc)) {
        uint32_t uid = (uint32_t) xstans_client_uid(xc);
        uint32_t pid = (uint32_t) xstans_client_pid(xc);

        if (xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_DISABLED) {
            status = XSTANS_CAP_STATUS_GRANTED;
        } else {
            xstans_cap_request_t req = {
                .client_uid = uid,
                .client_pid = pid,
                .cgroup_path = xstans_client_cgroup_path(xc),
                .exe_path = xstans_client_exe_path(xc),
                .capability = cap_name,
                .target_object_id = stuff->target_object_id,
            };
            xstans_cap_verdict_t v = xstans_cap_check(broker, &req);
            if (v == XSTANS_CAP_ALLOW) {
                (void) xstans_cap_grant_client_ttl(broker, pid, cap_name,
                                                   stuff->target_object_id, 0);
                status = XSTANS_CAP_STATUS_GRANTED;
            } else if (v == XSTANS_CAP_ASK) {
                if (xstans_cap_delegate_start(client, stuff->cap_id, stuff->flags,
                                              stuff->target_object_id, reason, &req_id)) {
                    status = XSTANS_CAP_STATUS_PENDING;
                } else {
                    /* Fail closed if no delegate is reachable */
                    status = XSTANS_CAP_STATUS_DENIED;
                }
            } else {
                status = XSTANS_CAP_STATUS_DENIED;
            }
        }
    }

    xXstansCapRequestReply rep = {
        .type = X_Reply,
        .status = status,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = 0,
        .request_id = req_id,
        .cap_id = stuff->cap_id,
        .target_object_id = stuff->target_object_id,
    };
    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansCapRevokeSelf(ClientPtr client)
{
    REQUEST(xXstansCapRevokeSelfReq);
    REQUEST_SIZE_MATCH(xXstansCapRevokeSelfReq);

    const char *cap_name = xstans_cap_id_name(stuff->cap_id);
    if (!cap_name) {
        client->errorValue = stuff->cap_id;
        return BadValue;
    }

    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    const xstans_client_t *xc = client->xstans_client;
    if (broker && xc && xstans_client_has_peercred(xc)) {
        uint32_t pid = (uint32_t) xstans_client_pid(xc);
        if (xstans_cap_revoke_grant(broker, pid, cap_name, stuff->target_object_id)) {
            xstans_cap_notify_pid(pid, 0, stuff->cap_id,
                                  XSTANS_CAP_STATUS_REVOKED, stuff->target_object_id);
        }
    }
    return Success;
}

static int
ProcXstansCapShareObject(ClientPtr client)
{
    REQUEST(xXstansCapShareObjectReq);
    REQUEST_SIZE_MATCH(xXstansCapShareObjectReq);

    if (!is_shareable_cap(stuff->cap_id)) {
        client->errorValue = stuff->cap_id;
        return BadValue;
    }
    if (stuff->peer_pid == 0 || stuff->object_id == None) {
        client->errorValue = stuff->object_id;
        return BadValue;
    }

    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    const xstans_client_t *xc = client->xstans_client;
    if (!broker || !xc || !xstans_client_has_peercred(xc))
        return BadAccess;

    /* Policy can disallow ShareObject for untrusted sandboxes (e.g. Starah agents) */
    if (!xstans_cap_broker_can_share_object(broker,
                                            (uint32_t) xstans_client_uid(xc),
                                            xstans_client_cgroup_path(xc),
                                            xstans_client_exe_path(xc))) {
        return BadAccess;
    }

    /* Verify caller actually owns the window/resource being shared */
    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->object_id, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    ClientPtr owner = dixClientForWindow(pWin);
    if (!xstans_cap_same_principal(client, owner))
        return BadAccess;

    const char *cap_name = xstans_cap_id_name(stuff->cap_id);
    if (!xstans_cap_grant_client_ttl(broker, stuff->peer_pid, cap_name,
                                     (uint64_t) stuff->object_id, stuff->ttl_ms)) {
        return BadAlloc;
    }

    xstans_cap_notify_pid(stuff->peer_pid, 0, stuff->cap_id,
                          XSTANS_CAP_STATUS_GRANTED, (uint64_t) stuff->object_id);
    return Success;
}

static int
ProcXstansCapGrantPeer(ClientPtr client)
{
    REQUEST(xXstansCapGrantPeerReq);
    REQUEST_SIZE_MATCH(xXstansCapGrantPeerReq);

    int cap_rc = xstans_cap_enforce_client(client, "window.manage", 0);
    if (cap_rc != Success)
        return cap_rc;

    const char *cap_name = xstans_cap_id_name(stuff->cap_id);
    if (!cap_name || stuff->peer_pid == 0) {
        client->errorValue = stuff->cap_id;
        return BadValue;
    }

    xstans_cap_broker_t *broker = xstans_server_cap_broker(xstans_server_default());
    if (!broker)
        return BadAccess;

    if (stuff->grant) {
        if (!xstans_cap_grant_client_ttl(broker, stuff->peer_pid, cap_name,
                                         stuff->target_object_id, stuff->ttl_ms))
            return BadAlloc;
        xstans_cap_notify_pid(stuff->peer_pid, 0, stuff->cap_id,
                              XSTANS_CAP_STATUS_GRANTED, stuff->target_object_id);
    } else {
        if (xstans_cap_revoke_grant(broker, stuff->peer_pid, cap_name,
                                    stuff->target_object_id)) {
            xstans_cap_notify_pid(stuff->peer_pid, 0, stuff->cap_id,
                                  XSTANS_CAP_STATUS_REVOKED, stuff->target_object_id);
        }
    }
    return Success;
}

static int
ProcXstansCapSelectInput(ClientPtr client)
{
    REQUEST(xXstansCapSelectInputReq);
    REQUEST_SIZE_MATCH(xXstansCapSelectInputReq);

    xstans_cap_listener_t *existing = NULL;
    for (xstans_cap_listener_t *l = g_cap_listeners; l != NULL; l = l->next) {
        if (l->client == client) {
            existing = l;
            break;
        }
    }

    if (stuff->enable) {
        if (!existing) {
            xstans_cap_listener_t *l = calloc(1, sizeof(*l));
            if (!l)
                return BadAlloc;
            l->client = client;
            l->res_id = FakeClientID(client->index);
            if (!AddResource(l->res_id, RT_XSTANS_CAP_LISTENER, l)) {
                free(l);
                return BadAlloc;
            }
            l->next = g_cap_listeners;
            g_cap_listeners = l;
        }
    } else if (existing) {
        FreeResource(existing->res_id, RT_NONE);
    }

    return Success;
}

static int
ProcXstansCapDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
    case X_XstansCapQueryVersion:
        return ProcXstansCapQueryVersion(client);
    case X_XstansCapQuerySelf:
        return ProcXstansCapQuerySelf(client);
    case X_XstansCapRequest:
        return ProcXstansCapRequest(client);
    case X_XstansCapRevokeSelf:
        return ProcXstansCapRevokeSelf(client);
    case X_XstansCapShareObject:
        return ProcXstansCapShareObject(client);
    case X_XstansCapGrantPeer:
        return ProcXstansCapGrantPeer(client);
    case X_XstansCapSelectInput:
        return ProcXstansCapSelectInput(client);
    default:
        return BadRequest;
    }
}

static void
XstansCapResetProc(ExtensionEntry *extEntry)
{
    (void) extEntry;
    xstans_cap_delegate_reset();
    g_cap_listeners = NULL;
    if (xstansCapEventBase) {
        EventSwapVector[xstansCapEventBase + XstansCapChanged] = NotImplemented;
        xstansCapEventBase = 0;
    }
}

void
xstans_cap_ext_init(void)
{
    RT_XSTANS_CAP_LISTENER =
        CreateNewResourceType(cap_listener_free_cb, "XstansCapListener");
    if (!RT_XSTANS_CAP_LISTENER)
        return;

    if (!g_client_state_cb_registered) {
        if (AddCallback(&ClientStateCallback, cap_client_state_cb, NULL))
            g_client_state_cb_registered = true;
    }

    ExtensionEntry *ext = AddExtension(XSTANS_CAP_EXT_NAME,
                                       XSTANS_CAP_NUM_EVENTS,
                                       0,
                                       ProcXstansCapDispatch,
                                       ProcXstansCapDispatch,
                                       XstansCapResetProc,
                                       StandardMinorOpcode);
    if (!ext)
        return;

    xstansCapEventBase = ext->eventBase;
    EventSwapVector[xstansCapEventBase + XstansCapChanged] = EventNoSwap;
}
