/* SPDX-License-Identifier: MIT
 *
 * XSTANS-LOCK v1.0 server extension (Phase 8 Wave 8B):
 * Server-enforced, fail-closed session locking gated on `session.lock` (ABI v3).
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <X11/X.h>
#include <X11/Xproto.h>

#include "dix.h"
#include "dix/dix_priv.h"
#include "dix/request_priv.h"
#include "dix/resource_priv.h"
#include "dixstruct.h"
#include "extnsionst.h"
#include "miext/extinit_priv.h"
#include "os/client_priv.h"
#include "resource.h"
#include "windowstr.h"

#include "Xext/xstans_cap/xstans_cap_priv.h"
#include "Xext/xstans_input/xstans_input_priv.h"
#include "Xext/xstans_lock/xstans_lock_priv.h"
#include "xstans/client.h"
#include "xstans/lock_proto.h"
#include "xstans/output.h"
#include "xstans/scene.h"
#include "xstans/server.h"

typedef struct {
    uint8_t   state;         /* XSTANS_LOCK_STATE_* */
    ClientPtr owner_client;
    XID       owner_res_id;
    uint32_t  owner_pid;
    uint32_t  lock_window;
    uint32_t  flags;
} xstans_lock_mgr_t;

typedef struct xstans_lock_listener {
    ClientPtr                    client;
    XID                          res_id;
    struct xstans_lock_listener *next;
} xstans_lock_listener_t;

static int     xstansLockEventBase = 0;
static RESTYPE RT_XSTANS_LOCK_OWNER = 0;
static RESTYPE RT_XSTANS_LOCK_LISTENER = 0;

static xstans_lock_mgr_t *
ensure_lock_mgr(void)
{
    void **slot = xstans_server_lock_state_slot(xstans_server_default());
    if (!slot)
        return NULL;
    if (!*slot) {
        xstans_lock_mgr_t *m = calloc(1, sizeof(*m));
        if (!m)
            return NULL;
        m->state = XSTANS_LOCK_STATE_UNLOCKED;
        *slot = m;
    }
    return (xstans_lock_mgr_t *) *slot;
}

static xstans_lock_mgr_t *
get_lock_mgr_ro(void)
{
    void **slot = xstans_server_lock_state_slot(xstans_server_default());
    return (slot && *slot) ? (xstans_lock_mgr_t *) *slot : NULL;
}

static xstans_lock_listener_t **
listeners_head(void)
{
    void **slot = xstans_server_lock_listeners_slot(xstans_server_default());
    return (xstans_lock_listener_t **) slot;
}

static void
damage_all_outputs(void)
{
    xstans_server_t *srv = xstans_server_default();
    xstans_scene_t *scene = xstans_server_scene(srv);
    if (!scene)
        return;

    size_t nout = xstans_server_output_count(srv);
    if (nout == 0)
        return;
    if (nout > XSTANS_MAX_OUTPUTS)
        nout = XSTANS_MAX_OUTPUTS;

    xstans_output_t outs[XSTANS_MAX_OUTPUTS];
    size_t filled = 0;
    for (size_t i = 0; i < nout; i++) {
        xstans_output_t *o = xstans_server_output_at(srv, i);
        if (o)
            outs[filled++] = *o;
    }
    for (size_t i = 0; i < filled; i++) {
        xstans_rect_t full = {
            .x = outs[i].logical_x,
            .y = outs[i].logical_y,
            .width = outs[i].logical_width,
            .height = outs[i].logical_height,
        };
        xstans_scene_add_damage(scene, outs, filled, full);
    }
}

static void
broadcast_lock_state(const xstans_lock_mgr_t *m, uint8_t reason)
{
    if (!m || xstansLockEventBase == 0)
        return;

    xstans_lock_listener_t **head = listeners_head();
    if (!head || !*head)
        return;

    for (xstans_lock_listener_t *l = *head; l != NULL; l = l->next) {
        if (!l->client || l->client->clientGone)
            continue;
        xXstansLockStateChangedEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = (uint8_t) (xstansLockEventBase + XstansLockStateChanged);
        ev.lock_state = m->state;
        ev.sequenceNumber = (uint16_t) l->client->sequence;
        ev.lock_window = m->lock_window;
        ev.owner_pid = m->owner_pid;
        ev.reason = reason;
        WriteEventsToClient(l->client, 1, (xEvent *) &ev);
    }
    FlushAllOutput();
}

static int
lock_owner_free_cb(void *value, XID id)
{
    xstans_lock_mgr_t *m = value;
    if (!m || m->owner_res_id != id)
        return 0;

    /* If the owning client disconnected / crashed WITHOUT calling Unlock,
     * fail CLOSED into XSTANS_LOCK_STATE_DEAD_LOCKED — never reveal the desktop! */
    if (m->state == XSTANS_LOCK_STATE_LOCKED) {
        m->state = XSTANS_LOCK_STATE_DEAD_LOCKED;
        m->owner_client = NULL;
        m->owner_res_id = 0;
        m->owner_pid = 0;
        m->lock_window = 0;

        xstans_scene_t *scene = xstans_server_scene(xstans_server_default());
        if (scene)
            xstans_scene_set_session_lock_owner(scene, true, 0u, 0u);
        damage_all_outputs();
        broadcast_lock_state(m, XSTANS_LOCK_REASON_LOCKER_CRASHED);
    }
    return 0;
}

static int
lock_listener_free_cb(void *value, XID id)
{
    (void) id;
    xstans_lock_listener_t *target = value;
    xstans_lock_listener_t **pp = listeners_head();
    if (pp) {
        while (*pp) {
            if (*pp == target) {
                *pp = target->next;
                break;
            }
            pp = &(*pp)->next;
        }
    }
    free(target);
    return 0;
}

bool
xstans_lock_is_active(void)
{
    const xstans_lock_mgr_t *m = get_lock_mgr_ro();
    return m && m->state != XSTANS_LOCK_STATE_UNLOCKED;
}

bool
xstans_lock_client_allowed(ClientPtr client)
{
    const xstans_lock_mgr_t *m = get_lock_mgr_ro();
    if (!m || m->state == XSTANS_LOCK_STATE_UNLOCKED)
        return true;
    if (m->state == XSTANS_LOCK_STATE_DEAD_LOCKED)
        return false;
    return (client != NULL && client == m->owner_client);
}

static int
ProcXstansLockQueryVersion(ClientPtr client)
{
    REQUEST(xXstansLockQueryVersionReq);
    REQUEST_SIZE_MATCH(xXstansLockQueryVersionReq);
    (void) stuff;

    xXstansLockQueryVersionReply rep;
    memset(&rep, 0, sizeof(rep));
    rep.type = X_Reply;
    rep.sequenceNumber = (uint16_t) client->sequence;
    rep.major_version = XSTANS_LOCK_MAJOR_VERSION;
    rep.minor_version = XSTANS_LOCK_MINOR_VERSION;

    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansLockQueryState(ClientPtr client)
{
    REQUEST(xXstansLockQueryStateReq);
    REQUEST_SIZE_MATCH(xXstansLockQueryStateReq);
    (void) stuff;

    const xstans_lock_mgr_t *m = get_lock_mgr_ro();
    xXstansLockQueryStateReply rep;
    memset(&rep, 0, sizeof(rep));
    rep.type = X_Reply;
    rep.sequenceNumber = (uint16_t) client->sequence;
    rep.lock_state = m ? m->state : XSTANS_LOCK_STATE_UNLOCKED;
    rep.lock_window = m ? m->lock_window : 0u;
    rep.owner_pid = m ? m->owner_pid : 0u;
    rep.flags = m ? m->flags : 0u;

    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansLockAcquire(ClientPtr client)
{
    REQUEST(xXstansLockAcquireReq);
    REQUEST_SIZE_MATCH(xXstansLockAcquireReq);

    /* Requires session.lock (cap_id = 8 in xstans-cap ABI v3) */
    int cap_rc = xstans_cap_enforce_client(client, "session.lock", (uint64_t) stuff->window);
    if (cap_rc != Success)
        return cap_rc;

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, (XID) stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;
    if (dixClientForWindow(pWin) != client)
        return BadAccess;

    xstans_lock_mgr_t *m = ensure_lock_mgr();
    if (!m)
        return BadAlloc;

    /* Cannot hijack an active live lock held by a different client */
    if (m->state == XSTANS_LOCK_STATE_LOCKED && m->owner_client != client)
        return BadAccess;

    bool recovering = (m->state == XSTANS_LOCK_STATE_DEAD_LOCKED);

    /* If same client re-acquires with a new lock window, keep its existing owner resource */
    if (m->owner_client != client) {
        XID rid = FakeClientID(client->index);
        if (!AddResource(rid, RT_XSTANS_LOCK_OWNER, m))
            return BadAlloc;
        m->owner_client = client;
        m->owner_res_id = rid;
    }

    m->state = XSTANS_LOCK_STATE_LOCKED;
    m->lock_window = stuff->window;
    m->flags = stuff->flags;
    m->owner_pid = (client->xstans_client && client->xstans_client->has_peercred)
                       ? (uint32_t) client->xstans_client->pid
                       : 0u;

    /* Immediately release any active gaming pointer lock */
    xstans_input_release_for_session_lock();

    /* Elevate lock window and all sibling surfaces owned by the lock client into
     * the authoritative lock layer while suppressing all other clients. */
    xstans_scene_t *scene = xstans_server_scene(xstans_server_default());
    if (scene) {
        uint32_t owner_cid = (uint32_t) client->index;
        xstans_scene_set_session_lock_owner(scene, true, stuff->window, owner_cid);
        xstans_scene_node_t *node = xstans_scene_find_by_window(scene, stuff->window);
        if (node) {
            xstans_scene_node_set_owner_client(node, owner_cid);
            node->kind = XSTANS_SCENE_NODE_LOCK;
        }
    }
    damage_all_outputs();
    broadcast_lock_state(m, recovering ? XSTANS_LOCK_REASON_RECOVERED
                                       : XSTANS_LOCK_REASON_ACQUIRED);
    return Success;
}

static int
ProcXstansLockUnlock(ClientPtr client)
{
    REQUEST(xXstansLockUnlockReq);
    REQUEST_SIZE_MATCH(xXstansLockUnlockReq);
    (void) stuff;

    xstans_lock_mgr_t *m = get_lock_mgr_ro();
    if (!m || m->state == XSTANS_LOCK_STATE_UNLOCKED)
        return Success;

    /* Only the live lock owner may unlock; DEAD_LOCKED requires a recovery LockAcquire first */
    if (m->state != XSTANS_LOCK_STATE_LOCKED || m->owner_client != client)
        return BadAccess;

    uint32_t old_win = m->lock_window;
    XID old_rid = m->owner_res_id;

    /* Transition state BEFORE FreeResource so lock_owner_free_cb sees UNLOCKED */
    m->state = XSTANS_LOCK_STATE_UNLOCKED;
    m->owner_client = NULL;
    m->owner_res_id = 0;
    m->owner_pid = 0;
    m->lock_window = 0;
    m->flags = 0;

    if (old_rid != 0)
        FreeResource(old_rid, RT_NONE);

    xstans_scene_t *scene = xstans_server_scene(xstans_server_default());
    if (scene) {
        (void) old_win;
        xstans_scene_set_session_lock_owner(scene, false, 0u, 0u);
    }
    damage_all_outputs();
    broadcast_lock_state(m, XSTANS_LOCK_REASON_UNLOCKED);
    return Success;
}

static int
ProcXstansLockSelectInput(ClientPtr client)
{
    REQUEST(xXstansLockSelectInputReq);
    REQUEST_SIZE_MATCH(xXstansLockSelectInputReq);

    xstans_lock_listener_t **head = listeners_head();
    if (!head)
        return BadImplementation;

    for (xstans_lock_listener_t *l = *head; l != NULL; l = l->next) {
        if (l->client == client) {
            if (!stuff->enable)
                FreeResource(l->res_id, RT_NONE);
            return Success;
        }
    }

    if (!stuff->enable)
        return Success;

    xstans_lock_listener_t *l = calloc(1, sizeof(*l));
    if (!l)
        return BadAlloc;
    l->client = client;
    l->res_id = FakeClientID(client->index);
    if (!AddResource(l->res_id, RT_XSTANS_LOCK_LISTENER, l)) {
        free(l);
        return BadAlloc;
    }
    l->next = *head;
    *head = l;
    return Success;
}

static int
ProcXstansLockDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
    case X_XstansLockQueryVersion:
        return ProcXstansLockQueryVersion(client);
    case X_XstansLockQueryState:
        return ProcXstansLockQueryState(client);
    case X_XstansLockAcquire:
        return ProcXstansLockAcquire(client);
    case X_XstansLockUnlock:
        return ProcXstansLockUnlock(client);
    case X_XstansLockSelectInput:
        return ProcXstansLockSelectInput(client);
    default:
        return BadRequest;
    }
}

static void
XstansLockResetProc(ExtensionEntry *extEntry)
{
    (void) extEntry;
    void **st_slot = xstans_server_lock_state_slot(xstans_server_default());
    if (st_slot && *st_slot) {
        free(*st_slot);
        *st_slot = NULL;
    }
    xstans_lock_listener_t **head = listeners_head();
    if (head)
        *head = NULL;
    if (xstansLockEventBase) {
        EventSwapVector[xstansLockEventBase + XstansLockStateChanged] = NotImplemented;
        xstansLockEventBase = 0;
    }
}

void
XstansLockExtensionInit(void)
{
    RT_XSTANS_LOCK_OWNER =
        CreateNewResourceType(lock_owner_free_cb, "XstansLockOwner");
    RT_XSTANS_LOCK_LISTENER =
        CreateNewResourceType(lock_listener_free_cb, "XstansLockListener");
    if (!RT_XSTANS_LOCK_OWNER || !RT_XSTANS_LOCK_LISTENER)
        return;

    ExtensionEntry *ext = AddExtension(XSTANS_LOCK_EXT_NAME,
                                       XSTANS_LOCK_NUM_EVENTS,
                                       0,
                                       ProcXstansLockDispatch,
                                       ProcXstansLockDispatch,
                                       XstansLockResetProc,
                                       StandardMinorOpcode);
    if (!ext)
        return;

    xstansLockEventBase = ext->eventBase;
    EventSwapVector[xstansLockEventBase + XstansLockStateChanged] = EventNoSwap;
}
