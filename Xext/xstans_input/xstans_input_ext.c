/* SPDX-License-Identifier: MIT
 *
 * XSTANS-INPUT v1.0 server extension (Phase 8 Wave 8A):
 *   - Scoped gaming pointer lock & confinement bound strictly to the focused
 *     owning window (zero focus stealing, zero cross-client leaks).
 *   - Unaccelerated raw relative motion delivery from built-in libinput.
 *   - Server-enforced automatic release on focus loss, window unmap/destroy,
 *     client disconnect, or session lock.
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
#include "inputstr.h"
#include "miext/extinit_priv.h"
#include "os/client_priv.h"
#include "resource.h"
#include "windowstr.h"

#include "Xext/xstans_cap/xstans_cap_priv.h"
#include "Xext/xstans_input/xstans_input_priv.h"
#include "xstans/input_proto.h"
#include "xstans/server.h"

typedef struct {
    ClientPtr client;
    XID       res_id;
    uint32_t  window_id;
    uint8_t   lock_mode;
    uint32_t  flags;
    int16_t   rect_x;
    int16_t   rect_y;
    uint16_t  rect_width;
    uint16_t  rect_height;
} xstans_input_lock_state_t;

static int     xstansInputEventBase = 0;
static RESTYPE RT_XSTANS_INPUT_LOCK = 0;

static xstans_input_lock_state_t **
lock_state_slot(void)
{
    void **slot = xstans_server_input_lock_slot(xstans_server_default());
    return (xstans_input_lock_state_t **) slot;
}

static void
emit_lock_changed(ClientPtr client, uint32_t win_id, uint8_t mode, uint8_t reason)
{
    if (!client || client->clientGone || xstansInputEventBase == 0)
        return;

    xXstansInputPointerLockChangedEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = (uint8_t) (xstansInputEventBase + XstansInputPointerLockChanged);
    ev.lock_mode = mode;
    ev.sequenceNumber = (uint16_t) client->sequence;
    ev.window = win_id;
    ev.reason = reason;

    WriteEventsToClient(client, 1, (xEvent *) &ev);
    FlushAllOutput();
}

static void
release_active_lock(uint8_t reason, bool free_resource)
{
    xstans_input_lock_state_t **slot = lock_state_slot();
    if (!slot || !*slot)
        return;

    xstans_input_lock_state_t *st = *slot;
    *slot = NULL;

    ClientPtr owner = st->client;
    uint32_t wid = st->window_id;
    XID rid = st->res_id;

    if (free_resource && rid != 0) {
        /* Clear client pointer before FreeResource so destructor doesn't double-emit */
        st->client = NULL;
        FreeResource(rid, RT_NONE);
    } else {
        free(st);
    }

    if (reason != XSTANS_INPUT_REASON_CLIENT_DISCONNECTED)
        emit_lock_changed(owner, wid, XSTANS_POINTER_MODE_NONE, reason);
}

static int
lock_resource_free_cb(void *value, XID id)
{
    (void) id;
    xstans_input_lock_state_t *st = value;
    if (!st)
        return 0;

    xstans_input_lock_state_t **slot = lock_state_slot();
    if (slot && *slot == st) {
        *slot = NULL;
        /* Client disconnected while holding lock */
    }
    free(st);
    return 0;
}

static bool
window_holds_focus(WindowPtr pWin)
{
    if (!pWin || !pWin->viewable)
        return false;
    DeviceIntPtr kbd = inputInfo.keyboard;
    if (!kbd || !kbd->focus)
        return false;

    WindowPtr focus_win = kbd->focus->win;
    if (focus_win == NoneWin || focus_win == NULL)
        return false;
    if (focus_win == PointerRootWin) {
        /* Under PointerRoot focus, accept any viewable top-level/client window
         * that currently contains the pointer sprite, or if headless default */
        DeviceIntPtr ptr = inputInfo.pointer;
        if (ptr && ptr->spriteInfo && ptr->spriteInfo->sprite) {
            WindowPtr sw = ptr->spriteInfo->sprite->win;
            for (WindowPtr w = sw; w != NULL; w = w->parent) {
                if (w == pWin)
                    return true;
            }
        }
        return false;
    }

    for (WindowPtr w = focus_win; w != NULL; w = w->parent) {
        if (w == pWin)
            return true;
    }
    return false;
}

static int32_t
double_to_fp16(double v)
{
    double scaled = v * 65536.0;
    if (scaled > (double) INT32_MAX)
        return INT32_MAX;
    if (scaled < (double) INT32_MIN)
        return INT32_MIN;
    return (int32_t) scaled;
}

bool
xstans_input_on_relative_motion(double dx, double dy,
                                double dx_unaccel, double dy_unaccel,
                                uint64_t time_us)
{
    xstans_input_lock_state_t **slot = lock_state_slot();
    if (!slot || !*slot)
        return false;

    xstans_input_lock_state_t *st = *slot;
    if (!st->client || st->client->clientGone) {
        release_active_lock(XSTANS_INPUT_REASON_CLIENT_DISCONNECTED, true);
        return false;
    }

    if ((st->flags & XSTANS_INPUT_FLAG_RELATIVE_EVENTS) && xstansInputEventBase != 0) {
        xXstansInputRelativeMotionEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = (uint8_t) (xstansInputEventBase + XstansInputRelativeMotion);
        ev.flags = (uint8_t) (st->flags & 0xFFu);
        ev.sequenceNumber = (uint16_t) st->client->sequence;
        ev.window = st->window_id;
        ev.time_us = time_us;
        ev.dx_fp16 = double_to_fp16(dx);
        ev.dy_fp16 = double_to_fp16(dy);
        ev.dx_unaccel_fp16 = double_to_fp16(dx_unaccel);
        ev.dy_unaccel_fp16 = double_to_fp16(dy_unaccel);

        WriteEventsToClient(st->client, 1, (xEvent *) &ev);
        FlushAllOutput();
    }

    return (st->lock_mode == XSTANS_POINTER_MODE_LOCKED);
}

void
xstans_input_on_focus_change(WindowPtr new_focus)
{
    xstans_input_lock_state_t **slot = lock_state_slot();
    if (!slot || !*slot)
        return;

    uint32_t locked_wid = (*slot)->window_id;
    if (new_focus && new_focus != NoneWin && new_focus != PointerRootWin) {
        for (WindowPtr w = new_focus; w != NULL; w = w->parent) {
            if ((uint32_t) w->drawable.id == locked_wid)
                return; /* Focus stayed inside locked window hierarchy */
        }
    }
    release_active_lock(XSTANS_INPUT_REASON_FOCUS_LOST, true);
}

void
xstans_input_on_window_gone(uint32_t win_id, uint8_t reason)
{
    xstans_input_lock_state_t **slot = lock_state_slot();
    if (!slot || !*slot)
        return;
    if ((*slot)->window_id == win_id)
        release_active_lock(reason, true);
}

void
xstans_input_release_for_session_lock(void)
{
    release_active_lock(XSTANS_INPUT_REASON_SESSION_LOCKED, true);
}

static int
ProcXstansInputQueryVersion(ClientPtr client)
{
    REQUEST(xXstansInputQueryVersionReq);
    REQUEST_SIZE_MATCH(xXstansInputQueryVersionReq);
    (void) stuff;

    xXstansInputQueryVersionReply rep;
    memset(&rep, 0, sizeof(rep));
    rep.type = X_Reply;
    rep.sequenceNumber = (uint16_t) client->sequence;
    rep.major_version = XSTANS_INPUT_MAJOR_VERSION;
    rep.minor_version = XSTANS_INPUT_MINOR_VERSION;

    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
acquire_scoped_lock(ClientPtr client, uint32_t win_id, uint8_t mode,
                    uint32_t flags, int16_t rx, int16_t ry,
                    uint16_t rw, uint16_t rh)
{
    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, (XID) win_id, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    /* Strictly scoped: caller must own the window AND window must hold focus */
    if (dixClientForWindow(pWin) != client)
        return BadAccess;
    if (!window_holds_focus(pWin))
        return BadAccess;

    xstans_input_lock_state_t **slot = lock_state_slot();
    if (!slot)
        return BadImplementation;

    if (*slot)
        release_active_lock(XSTANS_INPUT_REASON_FOCUS_LOST, true);

    xstans_input_lock_state_t *st = calloc(1, sizeof(*st));
    if (!st)
        return BadAlloc;

    st->client = client;
    st->res_id = FakeClientID(client->index);
    st->window_id = win_id;
    st->lock_mode = mode;
    st->flags = flags;
    st->rect_x = rx;
    st->rect_y = ry;
    st->rect_width = rw;
    st->rect_height = rh;

    if (!AddResource(st->res_id, RT_XSTANS_INPUT_LOCK, st)) {
        free(st);
        return BadAlloc;
    }

    *slot = st;
    emit_lock_changed(client, win_id, mode, XSTANS_INPUT_REASON_GRANTED);
    return Success;
}

static int
ProcXstansInputLockPointer(ClientPtr client)
{
    REQUEST(xXstansInputLockPointerReq);
    REQUEST_SIZE_MATCH(xXstansInputLockPointerReq);

    return acquire_scoped_lock(client, stuff->window, XSTANS_POINTER_MODE_LOCKED,
                               stuff->flags, 0, 0, 0, 0);
}

static int
ProcXstansInputConfinePointer(ClientPtr client)
{
    REQUEST(xXstansInputConfinePointerReq);
    REQUEST_SIZE_MATCH(xXstansInputConfinePointerReq);

    return acquire_scoped_lock(client, stuff->window, XSTANS_POINTER_MODE_CONFINED,
                               stuff->flags, stuff->rect_x, stuff->rect_y,
                               stuff->rect_width, stuff->rect_height);
}

static int
ProcXstansInputUnlockPointer(ClientPtr client)
{
    REQUEST(xXstansInputUnlockPointerReq);
    REQUEST_SIZE_MATCH(xXstansInputUnlockPointerReq);

    xstans_input_lock_state_t **slot = lock_state_slot();
    if (!slot || !*slot)
        return Success;

    if ((*slot)->client != client)
        return BadAccess;
    if (stuff->window != 0 && (*slot)->window_id != stuff->window)
        return BadMatch;

    release_active_lock(XSTANS_INPUT_REASON_CLIENT_UNLOCK, true);
    return Success;
}

static int
ProcXstansInputQueryPointerLock(ClientPtr client)
{
    REQUEST(xXstansInputQueryPointerLockReq);
    REQUEST_SIZE_MATCH(xXstansInputQueryPointerLockReq);
    (void) stuff;

    xXstansInputQueryPointerLockReply rep;
    memset(&rep, 0, sizeof(rep));
    rep.type = X_Reply;
    rep.sequenceNumber = (uint16_t) client->sequence;
    rep.lock_mode = XSTANS_POINTER_MODE_NONE;

    xstans_input_lock_state_t **slot = lock_state_slot();
    if (slot && *slot) {
        xstans_input_lock_state_t *st = *slot;
        bool allowed = (st->client == client) ||
                       (xstans_cap_enforce_client(client, "window.manage", 0) == Success);
        if (allowed) {
            rep.lock_mode = st->lock_mode;
            rep.window = st->window_id;
            rep.flags = st->flags;
            rep.rect_x = st->rect_x;
            rep.rect_y = st->rect_y;
            rep.rect_width = st->rect_width;
            rep.rect_height = st->rect_height;
        }
    }

    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansInputDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
    case X_XstansInputQueryVersion:
        return ProcXstansInputQueryVersion(client);
    case X_XstansInputLockPointer:
        return ProcXstansInputLockPointer(client);
    case X_XstansInputConfinePointer:
        return ProcXstansInputConfinePointer(client);
    case X_XstansInputUnlockPointer:
        return ProcXstansInputUnlockPointer(client);
    case X_XstansInputQueryPointerLock:
        return ProcXstansInputQueryPointerLock(client);
    default:
        return BadRequest;
    }
}

static void
XstansInputResetProc(ExtensionEntry *extEntry)
{
    (void) extEntry;
    xstans_input_lock_state_t **slot = lock_state_slot();
    if (slot)
        *slot = NULL;
    if (xstansInputEventBase) {
        EventSwapVector[xstansInputEventBase + XstansInputRelativeMotion] = NotImplemented;
        EventSwapVector[xstansInputEventBase + XstansInputPointerLockChanged] = NotImplemented;
        xstansInputEventBase = 0;
    }
}

void
XstansInputExtensionInit(void)
{
    RT_XSTANS_INPUT_LOCK =
        CreateNewResourceType(lock_resource_free_cb, "XstansInputLock");
    if (!RT_XSTANS_INPUT_LOCK)
        return;

    ExtensionEntry *ext = AddExtension(XSTANS_INPUT_EXT_NAME,
                                       XSTANS_INPUT_NUM_EVENTS,
                                       0,
                                       ProcXstansInputDispatch,
                                       ProcXstansInputDispatch,
                                       XstansInputResetProc,
                                       StandardMinorOpcode);
    if (!ext)
        return;

    xstansInputEventBase = ext->eventBase;
    EventSwapVector[xstansInputEventBase + XstansInputRelativeMotion] = EventNoSwap;
    EventSwapVector[xstansInputEventBase + XstansInputPointerLockChanged] = EventNoSwap;
}
