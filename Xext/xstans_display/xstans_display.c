/* SPDX-License-Identifier: MIT
 *
 * XSTANS-DISPLAY v1.0 server extension: native per-output fractional scaling
 * (1/120 fixed-point units), per-output & per-surface HDR/color state, and
 * hotplug/change notifications.
 */
#include <dix-config.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/X.h>
#include <X11/Xproto.h>

#include "dix/dix_priv.h"
#include "dix/request_priv.h"
#include "dix/resource_priv.h"
#include "dix/window_priv.h"
#include "miext/extinit_priv.h"

#include "dixstruct.h"
#include "extnsionst.h"
#include "privates.h"
#include "resource.h"
#include "scrnintstr.h"
#include "windowstr.h"

#include "xstans/color.h"
#include "xstans/output.h"
#include "xstans/proto.h"
#include "xstans/server.h"
#include "xstans/surface.h"
#include "Xext/xstans_cap/xstans_cap_priv.h"

#define XSTANS_MAX_TRACKED_OUTPUTS 32u

typedef struct {
    bool                 initialized;
    uint32_t             scale_120;
    uint32_t             flags;
    xstans_output_t      output;
    xstans_color_state_t color;
} xstans_display_output_slot_t;

typedef struct {
    bool                 configured;
    uint32_t             scale_120;
    xstans_surface_t     surface;
    xstans_color_state_t color;
} xstans_window_surface_priv_t;

typedef struct xstans_display_listener {
    ClientPtr                       client;
    XID                             res_id;
    struct xstans_display_listener *next;
} xstans_display_listener_t;

static int xstansDisplayEventBase = 0;
static RESTYPE RT_XSTANS_DISPLAY_LISTENER = 0;
static DevPrivateKeyRec xstansSurfaceWinKeyRec;
#define xstansSurfaceWinKey (&xstansSurfaceWinKeyRec)

static xstans_display_output_slot_t g_outputs[XSTANS_MAX_TRACKED_OUTPUTS];
static xstans_display_listener_t   *g_listeners = NULL;

static bool
valid_color_enums(uint8_t primaries, uint8_t transfer, uint8_t tonemap)
{
    return primaries <= XSTANS_PRIMARIES_BT2020 &&
           transfer <= XSTANS_TRANSFER_HLG &&
           tonemap <= XSTANS_TONEMAP_BT2390;
}

static size_t
sync_outputs_from_server(void)
{
    const xstans_server_t *srv = xstans_server_default();
    size_t count = xstans_server_num_outputs(srv);
    if (count > XSTANS_MAX_TRACKED_OUTPUTS)
        count = XSTANS_MAX_TRACKED_OUTPUTS;

    for (size_t i = 0; i < count; i++) {
        ScreenPtr scr = xstans_server_get_screen(srv, i);
        xstans_display_output_slot_t *slot = &g_outputs[i];

        if (!slot->initialized) {
            char cname[20];
            snprintf(cname, sizeof(cname), "OUTPUT-%zu", i);
            xstans_output_init(&slot->output, (uint32_t) i, cname);
            slot->color = xstans_color_state_srgb();
            slot->output.color_state = &slot->color;
            slot->scale_120 = XSTANS_SCALE_DENOM;
            slot->flags = 0;
            slot->initialized = true;
        }

        if (scr) {
            uint32_t phys_w = (uint32_t) (scr->width > 0 ? scr->width : 1);
            uint32_t phys_h = (uint32_t) (scr->height > 0 ? scr->height : 1);
            uint32_t log_w = xstans_scale_physical_to_logical(phys_w, slot->scale_120);
            uint32_t log_h = xstans_scale_physical_to_logical(phys_h, slot->scale_120);
            xstans_output_set_geometry(&slot->output, scr->x, scr->y,
                                       log_w, log_h, phys_w, phys_h);
            xstans_output_set_scale(&slot->output,
                                    (double) slot->scale_120 / (double) XSTANS_SCALE_DENOM);
            slot->output.connected = true;
        }
    }
    return count;
}

static void
broadcast_output_changed(const xstans_display_output_slot_t *slot)
{
    if (!slot || !g_listeners)
        return;

    xXstansDisplayOutputChangedEvent ev = {
        .type = (uint8_t) (xstansDisplayEventBase + XstansDisplayOutputChanged),
        .detail = 0,
        .sequenceNumber = 0,
        .output_id = slot->output.id,
        .scale_120 = slot->scale_120,
        .logical_width = slot->output.logical_width,
        .logical_height = slot->output.logical_height,
        .flags = slot->flags,
        .primaries = (uint8_t) slot->color.primaries,
        .transfer = (uint8_t) slot->color.transfer,
        .tonemap = (uint8_t) slot->color.tonemap,
        .pad0 = 0,
        .max_luminance_nits_x100 = (uint32_t) (slot->color.max_luminance_nits * 100.0f),
    };

    for (xstans_display_listener_t *l = g_listeners; l != NULL; l = l->next) {
        if (l->client && !l->client->clientGone) {
            ev.sequenceNumber = (uint16_t) l->client->sequence;
            WriteEventsToClient(l->client, 1, (xEvent *) &ev);
        }
    }
}

static int
listener_free_cb(void *value, XID id)
{
    (void) id;
    xstans_display_listener_t *target = value;
    xstans_display_listener_t **pp = &g_listeners;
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

static int
ProcXstansDisplayQueryVersion(ClientPtr client)
{
    REQUEST(xXstansDisplayQueryVersionReq);
    REQUEST_SIZE_MATCH(xXstansDisplayQueryVersionReq);
    (void) stuff;

    xXstansDisplayQueryVersionReply rep = {
        .type = X_Reply,
        .pad0 = 0,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = 0,
        .major_version = XSTANS_DISPLAY_MAJOR_VERSION,
        .minor_version = XSTANS_DISPLAY_MINOR_VERSION,
    };
    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansDisplayListOutputs(ClientPtr client)
{
    REQUEST(xXstansDisplayListOutputsReq);
    REQUEST_SIZE_MATCH(xXstansDisplayListOutputsReq);
    (void) stuff;

    size_t count = sync_outputs_from_server();
    size_t payload_bytes = count * sizeof(xXstansDisplayOutputWire);

    xXstansDisplayListOutputsReply rep = {
        .type = X_Reply,
        .pad0 = 0,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = (uint32_t) (payload_bytes / 4u),
        .num_outputs = (uint32_t) count,
    };

    xXstansDisplayOutputWire wire[XSTANS_MAX_TRACKED_OUTPUTS];
    for (size_t i = 0; i < count; i++) {
        const xstans_display_output_slot_t *slot = &g_outputs[i];
        memset(&wire[i], 0, sizeof(wire[i]));
        wire[i].output_id = slot->output.id;
        wire[i].logical_x = slot->output.logical_x;
        wire[i].logical_y = slot->output.logical_y;
        wire[i].logical_width = slot->output.logical_width;
        wire[i].logical_height = slot->output.logical_height;
        wire[i].physical_width = slot->output.physical_width;
        wire[i].physical_height = slot->output.physical_height;
        wire[i].scale_120 = slot->scale_120;
        wire[i].flags = slot->flags;
        wire[i].primaries = (uint8_t) slot->color.primaries;
        wire[i].transfer = (uint8_t) slot->color.transfer;
        wire[i].tonemap = (uint8_t) slot->color.tonemap;
        wire[i].max_luminance_nits_x100 = (uint32_t) (slot->color.max_luminance_nits * 100.0f);
        snprintf(wire[i].connector_name, sizeof(wire[i].connector_name),
                 "%s", slot->output.name);
    }

    dixWriteToClient(client, sizeof(rep), &rep);
    if (payload_bytes > 0)
        dixWriteToClient(client, (int) payload_bytes, wire);
    return Success;
}

static int
ProcXstansDisplaySetOutputScale(ClientPtr client)
{
    REQUEST(xXstansDisplaySetOutputScaleReq);
    REQUEST_SIZE_MATCH(xXstansDisplaySetOutputScaleReq);

    int cap_rc = xstans_cap_enforce_client(client, "display.configure", stuff->output_id);
    if (cap_rc != Success)
        return cap_rc;

    if (!xstans_scale_120_valid(stuff->scale_120)) {
        client->errorValue = stuff->scale_120;
        return BadValue;
    }

    size_t count = sync_outputs_from_server();
    if (stuff->output_id >= count) {
        client->errorValue = stuff->output_id;
        return BadValue;
    }

    xstans_display_output_slot_t *slot = &g_outputs[stuff->output_id];
    slot->scale_120 = stuff->scale_120;
    sync_outputs_from_server();
    broadcast_output_changed(slot);
    return Success;
}

static int
ProcXstansDisplaySetOutputColorMode(ClientPtr client)
{
    REQUEST(xXstansDisplaySetOutputColorModeReq);
    REQUEST_SIZE_MATCH(xXstansDisplaySetOutputColorModeReq);

    int cap_rc = xstans_cap_enforce_client(client, "display.configure", stuff->output_id);
    if (cap_rc != Success)
        return cap_rc;

    if (!valid_color_enums(stuff->primaries, stuff->transfer, stuff->tonemap)) {
        client->errorValue = stuff->primaries;
        return BadValue;
    }

    size_t count = sync_outputs_from_server();
    if (stuff->output_id >= count) {
        client->errorValue = stuff->output_id;
        return BadValue;
    }

    xstans_display_output_slot_t *slot = &g_outputs[stuff->output_id];
    slot->color.primaries = (xstans_primaries_t) stuff->primaries;
    slot->color.transfer = (xstans_transfer_t) stuff->transfer;
    slot->color.tonemap = (xstans_tonemap_t) stuff->tonemap;
    slot->color.hdr_enabled = stuff->hdr_enabled != 0;
    if (stuff->max_luminance_nits_x100 > 0)
        slot->color.max_luminance_nits = (float) stuff->max_luminance_nits_x100 / 100.0f;
    if (stuff->min_luminance_nits_x10000 > 0)
        slot->color.min_luminance_nits = (float) stuff->min_luminance_nits_x10000 / 10000.0f;
    slot->color.reference_white_nits = slot->color.hdr_enabled ? 203.0f : 80.0f;

    if (slot->color.hdr_enabled)
        slot->flags |= XSTANS_OUTPUT_FLAG_HDR_ENABLED;
    else
        slot->flags &= ~XSTANS_OUTPUT_FLAG_HDR_ENABLED;

    broadcast_output_changed(slot);
    return Success;
}

static xstans_window_surface_priv_t *
ensure_window_surface(WindowPtr pWin, ClientPtr client)
{
    xstans_window_surface_priv_t *priv =
        dixLookupPrivate(&pWin->devPrivates, xstansSurfaceWinKey);
    if (!priv->configured) {
        xstans_surface_init(&priv->surface, (uint64_t) pWin->drawable.id,
                            (uint32_t) client->index);
        priv->color = xstans_color_state_srgb();
        priv->surface.color_state = &priv->color;
        priv->scale_120 = XSTANS_SCALE_DENOM;
        priv->configured = true;
    }
    return priv;
}

static int
ProcXstansDisplaySetSurfaceScale(ClientPtr client)
{
    REQUEST(xXstansDisplaySetSurfaceScaleReq);
    REQUEST_SIZE_MATCH(xXstansDisplaySetSurfaceScaleReq);

    if (!xstans_scale_120_valid(stuff->scale_120)) {
        client->errorValue = stuff->scale_120;
        return BadValue;
    }

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    xstans_window_surface_priv_t *priv = ensure_window_surface(pWin, client);
    priv->scale_120 = stuff->scale_120;
    xstans_surface_set_scale(&priv->surface,
                             (double) stuff->scale_120 / (double) XSTANS_SCALE_DENOM);
    xstans_surface_set_geometry(
        &priv->surface,
        pWin->drawable.x, pWin->drawable.y,
        xstans_scale_physical_to_logical(pWin->drawable.width, stuff->scale_120),
        xstans_scale_physical_to_logical(pWin->drawable.height, stuff->scale_120),
        pWin->drawable.width, pWin->drawable.height);
    return Success;
}

static int
ProcXstansDisplaySetSurfaceColorState(ClientPtr client)
{
    REQUEST(xXstansDisplaySetSurfaceColorStateReq);
    REQUEST_SIZE_MATCH(xXstansDisplaySetSurfaceColorStateReq);

    if (!valid_color_enums(stuff->primaries, stuff->transfer, stuff->tonemap)) {
        client->errorValue = stuff->primaries;
        return BadValue;
    }

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    xstans_window_surface_priv_t *priv = ensure_window_surface(pWin, client);
    priv->color.primaries = (xstans_primaries_t) stuff->primaries;
    priv->color.transfer = (xstans_transfer_t) stuff->transfer;
    priv->color.tonemap = (xstans_tonemap_t) stuff->tonemap;
    priv->color.hdr_enabled = stuff->hdr_enabled != 0;
    if (stuff->max_luminance_nits_x100 > 0)
        priv->color.max_luminance_nits = (float) stuff->max_luminance_nits_x100 / 100.0f;
    if (stuff->min_luminance_nits_x10000 > 0)
        priv->color.min_luminance_nits = (float) stuff->min_luminance_nits_x10000 / 10000.0f;
    priv->color.reference_white_nits = priv->color.hdr_enabled ? 203.0f : 80.0f;
    return Success;
}

static int
ProcXstansDisplaySelectInput(ClientPtr client)
{
    REQUEST(xXstansDisplaySelectInputReq);
    REQUEST_SIZE_MATCH(xXstansDisplaySelectInputReq);

    xstans_display_listener_t *existing = NULL;
    for (xstans_display_listener_t *l = g_listeners; l != NULL; l = l->next) {
        if (l->client == client) {
            existing = l;
            break;
        }
    }

    if (stuff->enable) {
        if (!existing) {
            xstans_display_listener_t *l = calloc(1, sizeof(*l));
            if (!l)
                return BadAlloc;
            l->client = client;
            l->res_id = FakeClientID(client->index);
            if (!AddResource(l->res_id, RT_XSTANS_DISPLAY_LISTENER, l)) {
                free(l);
                return BadAlloc;
            }
            l->next = g_listeners;
            g_listeners = l;
        }
    } else if (existing) {
        FreeResource(existing->res_id, RT_NONE);
    }

    return Success;
}

static int
ProcXstansDisplayDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
    case X_XstansDisplayQueryVersion:
        return ProcXstansDisplayQueryVersion(client);
    case X_XstansDisplayListOutputs:
        return ProcXstansDisplayListOutputs(client);
    case X_XstansDisplaySetOutputScale:
        return ProcXstansDisplaySetOutputScale(client);
    case X_XstansDisplaySetOutputColorMode:
        return ProcXstansDisplaySetOutputColorMode(client);
    case X_XstansDisplaySetSurfaceScale:
        return ProcXstansDisplaySetSurfaceScale(client);
    case X_XstansDisplaySetSurfaceColorState:
        return ProcXstansDisplaySetSurfaceColorState(client);
    case X_XstansDisplaySelectInput:
        return ProcXstansDisplaySelectInput(client);
    default:
        return BadRequest;
    }
}

static void
XstansDisplayResetProc(ExtensionEntry *extEntry)
{
    (void) extEntry;
    memset(g_outputs, 0, sizeof(g_outputs));
    g_listeners = NULL;
    if (xstansDisplayEventBase) {
        EventSwapVector[xstansDisplayEventBase + XstansDisplayOutputChanged] = NotImplemented;
        xstansDisplayEventBase = 0;
    }
}

void
XstansDisplayExtensionInit(void)
{
    if (!dixRegisterPrivateKey(&xstansSurfaceWinKeyRec, PRIVATE_WINDOW,
                               sizeof(xstans_window_surface_priv_t)))
        return;

    RT_XSTANS_DISPLAY_LISTENER =
        CreateNewResourceType(listener_free_cb, "XstansDisplayListener");
    if (!RT_XSTANS_DISPLAY_LISTENER)
        return;

    ExtensionEntry *ext = AddExtension(XSTANS_DISPLAY_NAME,
                                       XSTANS_DISPLAY_NUM_EVENTS,
                                       0,
                                       ProcXstansDisplayDispatch,
                                       ProcXstansDisplayDispatch,
                                       XstansDisplayResetProc,
                                       StandardMinorOpcode);
    if (!ext)
        return;

    xstansDisplayEventBase = ext->eventBase;
    EventSwapVector[xstansDisplayEventBase + XstansDisplayOutputChanged] = EventNoSwap;
    memset(g_outputs, 0, sizeof(g_outputs));
    sync_outputs_from_server();
}
