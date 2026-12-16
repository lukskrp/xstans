/* SPDX-License-Identifier: MIT
 *
 * xstans-cap default-deny cross-client isolation & DIX/XACE enforcement engine
 * (Phase 4, Wave 4B).
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <X11/X.h>
#include <X11/Xproto.h>
#include <X11/extensions/XIproto.h>
#include <X11/extensions/XI2proto.h>
#include <X11/extensions/XKB.h>
#include <X11/extensions/recordproto.h>
#include <X11/extensions/composite.h>
#include <X11/extensions/dri3proto.h>
#include <X11/extensions/shmproto.h>
#include <X11/extensions/xtestproto.h>

#include "dix/client_priv.h"
#include "dix/devices_priv.h"
#include "dix/dix_priv.h"
#include "dix/extension_priv.h"
#include "dix/resource_priv.h"
#include "dix/selection_priv.h"
#include "include/dixstruct.h"
#include "include/extnsionst.h"
#include "include/inputstr.h"
#include "include/propertyst.h"
#include "include/scrnintstr.h"
#include "include/windowstr.h"
#include "miext/extinit_priv.h"
#include "Xext/xacestr.h"

#include "xstans/cap.h"
#include "xstans/client.h"
#include "xstans/server.h"

#include "xstans_cap_priv.h"
#include "Xext/xstans_lock/xstans_lock_priv.h"

static bool g_cap_hooks_registered = false;

static bool client_owns_keyboard_focus(ClientPtr client);
static bool client_owns_pointer_sprite(ClientPtr client);

static bool
is_root_window(WindowPtr pWin)
{
    return pWin != NULL && pWin->drawable.pScreen != NULL &&
           pWin == pWin->drawable.pScreen->root;
}

static xstans_cap_broker_t *
active_broker(void)
{
    return xstans_server_cap_broker(xstans_server_default());
}

bool
xstans_cap_enforcement_active(void)
{
    if (!g_cap_hooks_registered)
        return false;
    xstans_cap_broker_t *broker = active_broker();
    if (!broker)
        return false;
    return xstans_cap_broker_mode(broker) != XSTANS_CAP_MODE_DISABLED;
}

bool
xstans_cap_same_principal(ClientPtr subject, ClientPtr owner)
{
    if (!subject || subject == serverClient)
        return true;
    if (subject == owner)
        return true;
    if (!owner)
        return false;

    const xstans_client_t *sc = subject->xstans_client;
    const xstans_client_t *oc = owner->xstans_client;
    if (sc && oc &&
        xstans_client_has_peercred(sc) &&
        xstans_client_has_peercred(oc)) {
        pid_t sp = xstans_client_pid(sc);
        pid_t op = xstans_client_pid(oc);
        if (sp > 0 && sp == op)
            return true;
    }
    return false;
}

static xstans_cap_verdict_t
eval_client_cap(ClientPtr client, const char *capability, uint64_t target_object_id)
{
    xstans_cap_broker_t *broker = active_broker();
    if (!broker)
        return XSTANS_CAP_ALLOW;
    if (!client || client == serverClient)
        return XSTANS_CAP_ALLOW;
    if (xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_DISABLED)
        return XSTANS_CAP_ALLOW;

    const xstans_client_t *xc = client->xstans_client;
    if (!xc || !xstans_client_has_peercred(xc))
        return XSTANS_CAP_DENY;

    xstans_cap_request_t req = {
        .client_uid = (uint32_t) xstans_client_uid(xc),
        .client_pid = (uint32_t) xstans_client_pid(xc),
        .cgroup_path = xstans_client_cgroup_path(xc),
        .exe_path = xstans_client_exe_path(xc),
        .capability = capability,
        .target_object_id = target_object_id,
    };
    return xstans_cap_check(broker, &req);
}

bool
xstans_cap_client_has_cap(ClientPtr client,
                          const char *capability,
                          uint64_t target_object_id)
{
    return eval_client_cap(client, capability, target_object_id) == XSTANS_CAP_ALLOW;
}

int
xstans_cap_enforce_client(ClientPtr client,
                          const char *capability,
                          uint64_t target_object_id)
{
    xstans_cap_broker_t *broker = active_broker();
    if (!broker || !client || client == serverClient)
        return Success;

    xstans_cap_mode_t mode = xstans_cap_broker_mode(broker);
    if (mode == XSTANS_CAP_MODE_DISABLED)
        return Success;

    xstans_cap_verdict_t v = eval_client_cap(client, capability, target_object_id);
    if (v == XSTANS_CAP_ALLOW)
        return Success;

    if (mode == XSTANS_CAP_MODE_PERMISSIVE) {
        const xstans_client_t *xc = client->xstans_client;
        uint32_t uid = (xc && xstans_client_has_peercred(xc)) ? (uint32_t) xstans_client_uid(xc) : 0;
        uint32_t pid = (xc && xstans_client_has_peercred(xc)) ? (uint32_t) xstans_client_pid(xc) : 0;
        xstans_cap_audit_record(broker, uid, pid, xstans_cap_name_to_id(capability),
                                target_object_id, XSTANS_CAP_ALLOW,
                                XSTANS_CAP_REASON_PERMISSIVE);
        return Success;
    }

    return BadAccess;
}

bool
xstans_cap_is_wm_client(ClientPtr client)
{
    if (!client || client == serverClient)
        return false;
    return xstans_cap_client_has_cap(client, "window.manage", 0);
}

bool
xstans_cap_client_can_see_window(ClientPtr client, WindowPtr pWin)
{
    if (!pWin || !client || client == serverClient)
        return true;
    if (!xstans_cap_enforcement_active())
        return true;

    ClientPtr owner = dixClientForWindow(pWin);
    if (xstans_cap_same_principal(client, owner))
        return true;
    if (xstans_cap_client_has_cap(client, "window.manage", 0))
        return true;
    if (xstans_cap_client_has_cap(client, "display.introspect", (uint64_t) pWin->drawable.id))
        return true;
    return false;
}

static bool
check_allowed_mask(Mask requested, Mask allowed)
{
    return (requested & allowed) == requested;
}

static bool
is_safe_root_read_property(const char *name)
{
    if (!name)
        return false;
    /* Per-output ICC color profiles read unconditionally by Qt 6 / GTK / browsers */
    if (strcmp(name, "_ICC_PROFILE") == 0 ||
        strncmp(name, "_ICC_PROFILE_", 13) == 0)
        return true;
    static const char *const k_safe[] = {
        "RESOURCE_MANAGER",
        "_NET_SUPPORTED",
        "_NET_SUPPORTING_WM_CHECK",
        "_NET_DESKTOP_GEOMETRY",
        "_NET_DESKTOP_VIEWPORT",
        "_NET_CURRENT_DESKTOP",
        "_NET_NUMBER_OF_DESKTOPS",
        "_NET_DESKTOP_NAMES",
        "_NET_SHOWING_DESKTOP",
        "_NET_WORKAREA",
        "_XKB_RULES_NAMES",
        "XFree86_VT",
        "EDID",
    };
    for (size_t i = 0; i < sizeof(k_safe) / sizeof(k_safe[0]); i++) {
        if (strcmp(name, k_safe[i]) == 0)
            return true;
    }
    return false;
}

bool
xstans_cap_is_own_reparented_frame(ClientPtr client, WindowPtr pWin)
{
    if (!pWin || !client)
        return false;
    ClientPtr owner = dixClientForWindow(pWin);
    if (!xstans_cap_is_wm_client(owner))
        return false;
    for (WindowPtr ch = pWin->firstChild; ch != NULL; ch = ch->nextSib) {
        if (xstans_cap_same_principal(client, dixClientForWindow(ch)))
            return true;
    }
    return false;
}

static void
cap_hook_resource_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    XaceResourceAccessRec *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;

    ClientPtr owner = dixLookupXIDOwner(param->id);
    if (xstans_cap_same_principal(client, owner))
        return;

    /* Real root window operations */
    if (param->rtype == X11_RESTYPE_WINDOW && is_root_window((WindowPtr) param->res)) {
        switch (client->majorOp) {
        case X_CreateWindow:
            if (check_allowed_mask(param->access_mode, DixAddAccess))
                return;
            break;
        case X_CreateGC:
        case X_CreatePixmap:
        case X_CreateColormap:
        case X_GetGeometry:
        case X_GetWindowAttributes:
            if (check_allowed_mask(param->access_mode, DixGetAttrAccess | DixReadAccess))
                return;
            break;
        case X_DestroyWindow:
            if (param->access_mode == DixRemoveAccess)
                return;
            break;
        case X_TranslateCoords:
        case X_QueryTree:
            /* QueryTree filters root children in dix/dispatch.c */
            return;
        case X_SendEvent:
            /* Evaluated cleanly by XACE_SEND_ACCESS */
            return;
        case X_GetProperty:
            /* Evaluated per-property by XACE_PROPERTY_ACCESS (is_safe_root_read_property) */
            if (check_allowed_mask(param->access_mode,
                                   DixGetPropAccess | DixReadAccess | DixGetAttrAccess))
                return;
            break;
        case X_GetImage:
            if (xstans_lock_is_active() && !xstans_lock_client_allowed(client)) {
                param->status = BadAccess;
                return;
            }
            param->status = xstans_cap_enforce_client(client, "display.capture", 0);
            return;
        case X_QueryPointer:
            if (client_owns_keyboard_focus(client) || client_owns_pointer_sprite(client))
                return;
            param->status = xstans_cap_enforce_client(client, "display.introspect", 0);
            return;
        case X_ChangeWindowAttributes:
            param->status = xstans_cap_enforce_client(client, "window.manage", 0);
            return;
        case X_GrabKey:
        case X_GrabKeyboard:
        case X_GrabPointer:
            if (xstans_cap_client_has_cap(client, "window.manage", 0))
                return;
            param->status = xstans_cap_enforce_client(client, "input.hotkey", 0);
            return;
        case EXTENSION_MAJOR_SHM:
            if (client->minorOp == X_ShmGetImage) {
                if (xstans_lock_is_active() && !xstans_lock_client_allowed(client)) {
                    param->status = BadAccess;
                    return;
                }
                param->status = xstans_cap_enforce_client(client, "display.capture", 0);
                return;
            }
            if (check_allowed_mask(param->access_mode, DixGetAttrAccess))
                return;
            break;
        case EXTENSION_MAJOR_XINPUT:
            if (client->minorOp == X_XISelectEvents) {
                /* Raw keyboard/pointer events are gated in XACE_RECEIVE_ACCESS */
                return;
            }
            if (client->minorOp == X_XIQueryPointer &&
                (client_owns_keyboard_focus(client) || client_owns_pointer_sprite(client))) {
                return;
            }
            break;
        case EXTENSION_MAJOR_COMPOSITE:
            if (client->minorOp == X_CompositeNameWindowPixmap) {
                if (xstans_lock_is_active() && !xstans_lock_client_allowed(client)) {
                    param->status = BadAccess;
                    return;
                }
                if (xstans_cap_client_has_cap(client, "window.manage", 0))
                    return;
                param->status = xstans_cap_enforce_client(client, "display.capture", 0);
                return;
            }
            param->status = xstans_cap_enforce_client(client, "window.manage", 0);
            return;
        case EXTENSION_MAJOR_RANDR:
        case EXTENSION_MAJOR_DAMAGE:
        case EXTENSION_MAJOR_PRESENT:
        case EXTENSION_MAJOR_DRI3:
        case EXTENSION_MAJOR_XFIXES:
        case EXTENSION_MAJOR_GLX:
        case EXTENSION_MAJOR_RENDER:
            if (check_allowed_mask(param->access_mode,
                                   DixGetAttrAccess | DixReadAccess | DixReceiveAccess))
                return;
            break;
        default:
            break;
        }
        param->status = xstans_cap_enforce_client(client, "window.manage", 0);
        return;
    }

    /* Server-owned shared resources (default colormaps, built-in cursors/fonts) */
    if (owner == serverClient) {
        if (param->rtype == X11_RESTYPE_COLORMAP &&
            check_allowed_mask(param->access_mode,
                               DixReadAccess | DixGetPropAccess | DixUseAccess |
                               DixGetAttrAccess | DixAddAccess))
            return;
        if (param->rtype != X11_RESTYPE_WINDOW &&
            check_allowed_mask(param->access_mode,
                               DixReadAccess | DixGetAttrAccess | DixUseAccess))
            return;
    }

    /* Cross-client SendEvent is authorized cleanly in XACE_SEND_ACCESS (input.inject) */
    if (client->majorOp == X_SendEvent && param->access_mode == DixSendAccess)
        return;

    /* Pixel & DMA-BUF capture on foreign windows/pixmaps (fail-closed during XSTANS-LOCK) */
    if (client->majorOp == X_GetImage ||
        (client->majorOp == EXTENSION_MAJOR_SHM && client->minorOp == X_ShmGetImage) ||
        (client->majorOp == EXTENSION_MAJOR_DRI3 &&
         (client->minorOp == X_DRI3BufferFromPixmap ||
          client->minorOp == xDRI3BuffersFromPixmap))) {
        if (xstans_lock_is_active() && !xstans_lock_client_allowed(client)) {
            param->status = BadAccess;
            return;
        }
        param->status = xstans_cap_enforce_client(client, "display.capture", (uint64_t) param->id);
        return;
    }

    if (client->majorOp == EXTENSION_MAJOR_COMPOSITE &&
        client->minorOp == X_CompositeNameWindowPixmap) {
        if (xstans_lock_is_active() && !xstans_lock_client_allowed(client)) {
            param->status = BadAccess;
            return;
        }
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        param->status = xstans_cap_enforce_client(client, "display.capture", (uint64_t) param->id);
        return;
    }

    /* Reparenting-WM frame tolerance for own window geometry, attributes,
     * and pointer tree walks (PR #4074 + GTK3 gdk_x11_device_xi2_window_at_position). */
    if (param->rtype == X11_RESTYPE_WINDOW &&
        (client->majorOp == X_TranslateCoords ||
         client->majorOp == X_GetGeometry ||
         client->majorOp == X_GetWindowAttributes ||
         client->majorOp == X_QueryPointer ||
         (client->majorOp == EXTENSION_MAJOR_XINPUT &&
          client->minorOp == X_XIQueryPointer)) &&
        xstans_cap_is_own_reparented_frame(client, (WindowPtr) param->res)) {
        return;
    }

    /* Foreign resource read-only introspection vs mutation */
    const Mask read_only_mask = DixReadAccess | DixGetAttrAccess | DixListAccess |
                                DixGetPropAccess | DixListPropAccess;
    if (check_allowed_mask(param->access_mode, read_only_mask)) {
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        param->status = xstans_cap_enforce_client(client, "display.introspect",
                                                  (uint64_t) param->id);
        return;
    }

    param->status = xstans_cap_enforce_client(client, "window.manage", (uint64_t) param->id);
}

static void
cap_hook_property_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    XacePropertyAccessRec *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;
    if (!param->pWin || !param->ppProp || !(*param->ppProp))
        return;

    ClientPtr owner = dixClientForWindow(param->pWin);
    if (xstans_cap_same_principal(client, owner))
        return;

    const Mask read_only_mask = DixReadAccess | DixGetAttrAccess | DixGetPropAccess;
    bool is_read = check_allowed_mask(param->access_mode, read_only_mask);

    if (is_root_window(param->pWin) && is_read) {
        const char *prop_name = NameForAtom((*param->ppProp)->propertyName);
        if (is_safe_root_read_property(prop_name))
            return;
    }

    if (is_read) {
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        param->status = xstans_cap_enforce_client(client, "display.introspect",
                                                  (uint64_t) param->pWin->drawable.id);
        return;
    }

    param->status = xstans_cap_enforce_client(client, "window.manage",
                                              (uint64_t) param->pWin->drawable.id);
}

static void
cap_hook_send_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    XaceSendAccessRec *param = calldata;
    ClientPtr client = param->client;

    /* Server-generated events (client == NULL) are always legitimate */
    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;
    if (!param->pWin)
        return;

    ClientPtr target_owner = dixClientForWindow(param->pWin);
    if (xstans_cap_same_principal(client, target_owner))
        return;

    /* Allow standard ICCCM/EWMH ClientMessage requests directed at the root window
     * (e.g. _NET_WM_STATE, _NET_ACTIVE_WINDOW) so regular desktop apps work cleanly
     * with standard WMs without needing input.inject. */
    if (is_root_window(param->pWin) && param->count > 0 && param->events != NULL) {
        bool all_client_msg = true;
        for (int i = 0; i < param->count; i++) {
            int etype = param->events[i].u.u.type & 0x7f;
            if (etype != ClientMessage) {
                all_client_msg = false;
                break;
            }
        }
        if (all_client_msg)
            return;
    }

    if (xstans_cap_client_has_cap(client, "window.manage", 0))
        return;

    param->status = xstans_cap_enforce_client(client, "input.inject",
                                              (uint64_t) param->pWin->drawable.id);
}

static void
cap_hook_receive_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    XaceReceiveAccessRec *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;
    if (!param->pWin || !param->events || param->count <= 0)
        return;

    for (int i = 0; i < param->count; i++) {
        int type = param->events[i].u.u.type & 0x7f;
        if (type == GenericEvent) {
            xGenericEvent *gev = (xGenericEvent *) &param->events[i].u;
            if (gev->extension == EXTENSION_MAJOR_XINPUT) {
                switch (gev->evtype) {
                case XI_RawKeyPress:
                case XI_RawKeyRelease:
                case XI_RawButtonPress:
                case XI_RawButtonRelease:
                case XI_RawMotion:
                    if (is_root_window(param->pWin)) {
                        int rc = xstans_cap_enforce_client(client, "input.hotkey", 0);
                        if (rc != Success) {
                            param->status = rc;
                            return;
                        }
                    }
                    break;
                default:
                    break;
                }
            }
        }
    }
}

static bool
client_owns_keyboard_focus(ClientPtr client)
{
    if (!inputInfo.keyboard || !inputInfo.keyboard->focus)
        return false;
    WindowPtr focus_win = inputInfo.keyboard->focus->win;
    if (focus_win == NullWindow || focus_win == NoneWin || focus_win == PointerRootWin)
        return false;
    return xstans_cap_same_principal(client, dixClientForWindow(focus_win));
}

static bool
client_owns_pointer_sprite(ClientPtr client)
{
    if (!inputInfo.pointer || !inputInfo.pointer->spriteInfo ||
        !inputInfo.pointer->spriteInfo->sprite)
        return false;
    WindowPtr spr_win = inputInfo.pointer->spriteInfo->sprite->win;
    if (!spr_win || is_root_window(spr_win))
        return false;
    return xstans_cap_same_principal(client, dixClientForWindow(spr_win));
}

static bool
client_can_query_pointer_window(ClientPtr client, XID win_id)
{
    if (!client || win_id == None)
        return false;
    WindowPtr pWin = NULL;
    if (dixLookupWindow(&pWin, win_id, serverClient, DixGetAttrAccess) != Success || !pWin)
        return false;
    /* A client querying pointer coordinates relative to its own window or its
     * reparenting WM frame is required by GTK3/Qt/Xlib (e.g.,
     * gdk_x11_device_xi2_query_state and gdk_x11_device_xi2_window_at_position). */
    if (xstans_cap_same_principal(client, dixClientForWindow(pWin)) ||
        xstans_cap_is_own_reparented_frame(client, pWin))
        return true;
    /* Allow root-window pointer queries only while this client holds keyboard
     * focus or currently contains the pointer sprite (blocks background spies). */
    if (is_root_window(pWin))
        return client_owns_keyboard_focus(client) || client_owns_pointer_sprite(client);
    return false;
}

static bool
client_can_grab_own_window(ClientPtr client, XID win_id)
{
    if (!client || win_id == None)
        return false;
    WindowPtr pWin = NULL;
    if (dixLookupWindow(&pWin, win_id, serverClient, DixGetAttrAccess) != Success || !pWin)
        return false;
    if (is_root_window(pWin))
        return false;
    if (!xstans_cap_same_principal(client, dixClientForWindow(pWin)))
        return false;
    /* Only the actively focused or pointer-hovered foreground client may take
     * transient menu/popup/drag grabs on its own window (blocks background spies). */
    return client_owns_keyboard_focus(client) || client_owns_pointer_sprite(client);
}

static void
cap_hook_selection_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    XaceSelectionAccessRec *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;
    if (!param->ppSel || !(*param->ppSel))
        return;

    Selection *pSel = *param->ppSel;

    /* Acquiring selection ownership (SetSelectionOwner) does not read foreign data */
    if (client->majorOp == X_SetSelectionOwner)
        return;

    /* Unowned selection or same-principal owner */
    if (!pSel->client || xstans_cap_same_principal(client, pSel->client))
        return;

    /* Focused-window paste allowance (configurable via policy focused_selection) */
    xstans_cap_broker_t *broker = active_broker();
    if (broker && xstans_cap_broker_focused_selection(broker) &&
        client_owns_keyboard_focus(client))
        return;

    uint64_t target_id = pSel->window != None ? (uint64_t) pSel->window : 0;
    param->status = xstans_cap_enforce_client(client, "selection.bridge", target_id);
}

static void
cap_hook_device_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    DeviceAccessCallbackParam *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;

    switch (client->majorOp) {
    /* Safe per-client input queries */
    case X_GetInputFocus:
    case X_GetKeyboardMapping:
    case X_GetModifierMapping:
    case X_GetKeyboardControl:
    case X_GetPointerControl:
    case X_GetPointerMapping:
    case X_Bell:
    case X_GrabButton:
    case X_UngrabButton:
    case X_UngrabKey:
    case X_UngrabPointer:
    case X_UngrabKeyboard:
    case X_AllowEvents:
        return;

    case X_QueryPointer:
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        if (client->requestBuffer) {
            const xResourceReq *req = (const xResourceReq *) client->requestBuffer;
            if (client_can_query_pointer_window(client, req->id))
                return;
        }
        param->status = xstans_cap_enforce_client(client, "display.introspect", 0);
        return;

    /* Classic X11 keylogger vector + global passive key grabs */
    case X_QueryKeymap:
    case X_GrabKey:
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        param->status = xstans_cap_enforce_client(client, "input.hotkey", 0);
        return;

    case X_GrabKeyboard:
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        if (client->requestBuffer) {
            const xGrabKeyboardReq *req = (const xGrabKeyboardReq *) client->requestBuffer;
            if (client_can_grab_own_window(client, req->grabWindow))
                return;
        }
        param->status = xstans_cap_enforce_client(client, "input.hotkey", 0);
        return;

    case X_GrabPointer:
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        if (client->requestBuffer) {
            const xGrabPointerReq *req = (const xGrabPointerReq *) client->requestBuffer;
            if (client_can_grab_own_window(client, req->grabWindow))
                return;
        }
        param->status = xstans_cap_enforce_client(client, "input.hotkey", 0);
        return;

    case X_SetInputFocus:
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        /* Allow client to focus its own window if it currently holds focus;
         * cross-client focus stealing requires window.manage */
        if (client_owns_keyboard_focus(client))
            return;
        param->status = xstans_cap_enforce_client(client, "window.manage", 0);
        return;

    case X_WarpPointer:
        if (xstans_cap_client_has_cap(client, "window.manage", 0))
            return;
        param->status = xstans_cap_enforce_client(client, "input.inject", 0);
        return;

    case EXTENSION_MAJOR_XKEYBOARD:
        switch (client->minorOp) {
        case X_kbUseExtension:
        case X_kbSelectEvents:
        case X_kbBell:
        case X_kbGetState:
        case X_kbGetControls:
        case X_kbGetMap:
        case X_kbGetCompatMap:
        case X_kbGetIndicatorState:
        case X_kbGetIndicatorMap:
        case X_kbGetNamedIndicator:
        case X_kbGetNames:
        case X_kbGetGeometry:
        case X_kbPerClientFlags:
        case X_kbGetDeviceInfo:
            return;
        default:
            param->status = xstans_cap_enforce_client(client, "window.manage", 0);
            return;
        }

    case EXTENSION_MAJOR_XINPUT:
        switch (client->minorOp) {
        case X_ListInputDevices:
        case X_XIQueryVersion:
        case X_XIQueryDevice:
        case X_XIChangeCursor:
        case X_XISetClientPointer:
        case X_XIGetFocus:
        case X_XISelectEvents:
        case X_XIGetSelectedEvents:
        case X_XIGetClientPointer:
        case X_XIListProperties:
        case X_XIGetProperty:
        case X_XIUngrabDevice:
        case X_XIPassiveUngrabDevice:
        case X_XIAllowEvents:
            return;
        case X_XIQueryPointer:
            if (xstans_cap_client_has_cap(client, "window.manage", 0))
                return;
            if (client->requestBuffer) {
                const xXIQueryPointerReq *req =
                    (const xXIQueryPointerReq *) client->requestBuffer;
                if (client_can_query_pointer_window(client, req->win))
                    return;
            }
            param->status = xstans_cap_enforce_client(client, "display.introspect", 0);
            return;
        case X_XIWarpPointer:
            if (xstans_cap_client_has_cap(client, "window.manage", 0))
                return;
            param->status = xstans_cap_enforce_client(client, "input.inject", 0);
            return;
        case X_XIGrabDevice:
            if (xstans_cap_client_has_cap(client, "window.manage", 0))
                return;
            if (client->requestBuffer) {
                const xXIGrabDeviceReq *req = (const xXIGrabDeviceReq *) client->requestBuffer;
                if (client_can_grab_own_window(client, req->grab_window))
                    return;
            }
            param->status = xstans_cap_enforce_client(client, "input.hotkey", 0);
            return;
        case X_XIPassiveGrabDevice:
        case X_GrabDevice:
        case X_GrabDeviceKey:
        case X_GrabDeviceButton:
            if (xstans_cap_client_has_cap(client, "window.manage", 0))
                return;
            param->status = xstans_cap_enforce_client(client, "input.hotkey", 0);
            return;
        default:
            param->status = xstans_cap_enforce_client(client, "window.manage", 0);
            return;
        }

    default:
        return;
    }
}

static void
cap_hook_ext_dispatch(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    ExtensionAccessCallbackParam *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;

    switch (client->majorOp) {
    case EXTENSION_MAJOR_XTEST:
        if (client->minorOp == X_XTestGetVersion)
            return;
        param->status = xstans_cap_enforce_client(client, "input.inject", 0);
        return;

    case EXTENSION_MAJOR_RECORD:
        if (client->minorOp == X_RecordQueryVersion)
            return;
        /* RECORD can capture global keystrokes and protocol traffic */
        if (xstans_cap_enforce_client(client, "input.hotkey", 0) != Success) {
            param->status = BadAccess;
            return;
        }
        param->status = xstans_cap_enforce_client(client, "display.introspect", 0);
        return;

    default:
        return;
    }
}

static void
cap_hook_client_access(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    (void) pcbl;
    (void) unused;
    ClientAccessCallbackParam *param = calldata;
    ClientPtr client = param->client;

    if (!xstans_cap_enforcement_active() || !client || client == serverClient)
        return;
    if (xstans_cap_same_principal(client, param->target))
        return;

    if (param->access_mode & DixDestroyAccess) {
        param->status = xstans_cap_enforce_client(client, "window.manage", 0);
        return;
    }

    if (xstans_cap_client_has_cap(client, "window.manage", 0))
        return;
    param->status = xstans_cap_enforce_client(client, "display.introspect", 0);
}

void
XstansCapExtensionInit(void)
{
    g_cap_hooks_registered = false;

    /* Always register the XSTANS-CAP wire extension so clients can query
     * version, enforcement mode, and own identity regardless of mode. */
    xstans_cap_ext_init();

    xstans_cap_broker_t *broker = active_broker();
    if (!broker)
        return;

    if (xstans_cap_broker_mode(broker) == XSTANS_CAP_MODE_DISABLED)
        return;

    if (!(XaceRegisterCallback(XACE_RESOURCE_ACCESS, cap_hook_resource_access, NULL) &&
          XaceRegisterCallback(XACE_PROPERTY_ACCESS, cap_hook_property_access, NULL) &&
          XaceRegisterCallback(XACE_SEND_ACCESS, cap_hook_send_access, NULL) &&
          XaceRegisterCallback(XACE_RECEIVE_ACCESS, cap_hook_receive_access, NULL) &&
          XaceRegisterCallback(XACE_SELECTION_ACCESS, cap_hook_selection_access, NULL) &&
          AddCallback(&DeviceAccessCallback, cap_hook_device_access, NULL) &&
          AddCallback(&ExtensionDispatchCallback, cap_hook_ext_dispatch, NULL) &&
          AddCallback(&ClientAccessCallback, cap_hook_client_access, NULL))) {
        FatalError("XstansCapExtensionInit: failed to register enforcement hooks\n");
    }

    g_cap_hooks_registered = true;
}
