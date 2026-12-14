/* SPDX-License-Identifier: MIT
 *
 * XSTANS-DISPLAY v1.0 server extension: native per-output fractional scaling
 * (1/120 fixed-point units), per-output & per-surface HDR/color state, and
 * hotplug/change notifications.
 *
 * Wave 6B (ADR-006): all output slots and event listeners live inside
 * xstans_server_t (zero file-static globals); outputs represent real physical
 * DRM/RandR monitors (or virtual headless outputs) rather than ScreenRecs.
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
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/proto.h"
#include "xstans/scene.h"
#include "xstans/server.h"
#include "xstans/surface.h"
#include "Xext/xstans_cap/xstans_cap_priv.h"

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

static bool
valid_color_enums(uint8_t primaries, uint8_t transfer, uint8_t tonemap)
{
    return primaries <= XSTANS_PRIMARIES_BT2020 &&
           transfer <= XSTANS_TRANSFER_HLG &&
           tonemap <= XSTANS_TONEMAP_BT2390;
}

static xstans_display_listener_t **
listeners_head(void)
{
    void **slot = xstans_server_display_listeners_slot(xstans_server_default());
    return (xstans_display_listener_t **) slot;
}

/* Fallback population only when a minimal DDX did not register physical or
 * virtual outputs via xstans_server_upsert_output(). */
static size_t
ensure_outputs_populated(xstans_server_t *srv)
{
    size_t count = xstans_server_output_count(srv);
    if (count > 0)
        return count;

    size_t nscreens = xstans_server_num_outputs(srv);
    if (nscreens > XSTANS_MAX_OUTPUTS)
        nscreens = XSTANS_MAX_OUTPUTS;

    for (size_t i = 0; i < nscreens; i++) {
        ScreenPtr scr = xstans_server_get_screen(srv, i);
        if (!scr)
            continue;
        char cname[24];
        snprintf(cname, sizeof(cname), "VIRTUAL-%zu", i);
        xstans_output_t *out = xstans_server_upsert_output(srv, 0, (uint32_t) (i + 1u), cname);
        if (!out)
            break;
        uint32_t phys_w = (uint32_t) (scr->width > 0 ? scr->width : 1);
        uint32_t phys_h = (uint32_t) (scr->height > 0 ? scr->height : 1);
        uint32_t log_w = xstans_scale_physical_to_logical(phys_w, out->scale_120);
        uint32_t log_h = xstans_scale_physical_to_logical(phys_h, out->scale_120);
        xstans_output_set_geometry(out, scr->x, scr->y, log_w, log_h, phys_w, phys_h);
        out->connected = true;
    }

    return xstans_server_output_count(srv);
}

static void
broadcast_output_changed(const xstans_output_t *out)
{
    xstans_display_listener_t **head = listeners_head();
    if (!out || !head || !*head)
        return;

    xXstansDisplayOutputChangedEvent ev = {
        .type = (uint8_t) (xstansDisplayEventBase + XstansDisplayOutputChanged),
        .detail = 0,
        .sequenceNumber = 0,
        .output_id = out->id,
        .scale_120 = out->scale_120,
        .logical_width = out->logical_width,
        .logical_height = out->logical_height,
        .flags = out->flags,
        .primaries = (uint8_t) out->color.primaries,
        .transfer = (uint8_t) out->color.transfer,
        .tonemap = (uint8_t) out->color.tonemap,
        .pad0 = 0,
        .max_luminance_nits_x100 = (uint32_t) (out->color.max_luminance_nits * 100.0f),
    };

    for (xstans_display_listener_t *l = *head; l != NULL; l = l->next) {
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
    xstans_display_listener_t **pp = listeners_head();
    if (!pp) {
        free(target);
        return Success;
    }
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

    xstans_server_t *srv = xstans_server_default();
    size_t count = ensure_outputs_populated(srv);
    if (count > XSTANS_MAX_OUTPUTS)
        count = XSTANS_MAX_OUTPUTS;

    size_t payload_bytes = count * sizeof(xXstansDisplayOutputWire);

    xXstansDisplayListOutputsReply rep = {
        .type = X_Reply,
        .pad0 = 0,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = (uint32_t) (payload_bytes / 4u),
        .num_outputs = (uint32_t) count,
    };

    xXstansDisplayOutputWire wire[XSTANS_MAX_OUTPUTS];
    for (size_t i = 0; i < count; i++) {
        const xstans_output_t *out = xstans_server_output_at(srv, i);
        memset(&wire[i], 0, sizeof(wire[i]));
        if (!out)
            continue;
        wire[i].output_id = out->id;
        wire[i].logical_x = out->logical_x;
        wire[i].logical_y = out->logical_y;
        wire[i].logical_width = out->logical_width;
        wire[i].logical_height = out->logical_height;
        wire[i].physical_width = out->physical_width;
        wire[i].physical_height = out->physical_height;
        wire[i].scale_120 = out->scale_120;
        wire[i].flags = out->flags;
        wire[i].primaries = (uint8_t) out->color.primaries;
        wire[i].transfer = (uint8_t) out->color.transfer;
        wire[i].tonemap = (uint8_t) out->color.tonemap;
        wire[i].max_luminance_nits_x100 = (uint32_t) (out->color.max_luminance_nits * 100.0f);
        snprintf(wire[i].connector_name, sizeof(wire[i].connector_name),
                 "%.19s", out->name);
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

    xstans_server_t *srv = xstans_server_default();
    ensure_outputs_populated(srv);
    xstans_output_t *out = xstans_server_output_by_id(srv, stuff->output_id);
    if (!out) {
        client->errorValue = stuff->output_id;
        return BadValue;
    }

    xstans_output_set_scale_120(out, stuff->scale_120);
    broadcast_output_changed(out);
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

    xstans_server_t *srv = xstans_server_default();
    ensure_outputs_populated(srv);
    xstans_output_t *out = xstans_server_output_by_id(srv, stuff->output_id);
    if (!out) {
        client->errorValue = stuff->output_id;
        return BadValue;
    }

    xstans_color_state_t next_color = out->color;
    next_color.primaries = (xstans_primaries_t) stuff->primaries;
    next_color.transfer = (xstans_transfer_t) stuff->transfer;
    next_color.tonemap = (xstans_tonemap_t) stuff->tonemap;
    next_color.hdr_enabled = stuff->hdr_enabled != 0;
    if (stuff->max_luminance_nits_x100 > 0)
        next_color.max_luminance_nits = (float) stuff->max_luminance_nits_x100 / 100.0f;
    if (stuff->min_luminance_nits_x10000 > 0)
        next_color.min_luminance_nits = (float) stuff->min_luminance_nits_x10000 / 10000.0f;
    next_color.reference_white_nits = next_color.hdr_enabled ? 203.0f : 80.0f;

    /* Commit to DRM/KMS connector if backed by a hardware driver; state is
     * always recorded on the output so headless/virtual outputs also reflect it. */
    (void) xstans_output_commit_color(out, &next_color);
    broadcast_output_changed(out);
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
        priv->surface.x11_window_id = (uint32_t) pWin->drawable.id;
        priv->color = xstans_color_state_srgb();
        xstans_surface_set_color(&priv->surface, &priv->color);
        (void) xstans_surface_commit(&priv->surface);
        priv->scale_120 = XSTANS_SCALE_DENOM;
        priv->configured = true;

        xstans_scene_t *scene = xstans_server_scene(xstans_server_default());
        xstans_scene_node_t *node =
            scene ? xstans_scene_find_by_window(scene, (uint32_t) pWin->drawable.id) : NULL;
        if (node)
            xstans_scene_node_attach_surface(node, &priv->surface);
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
    uint32_t lw = xstans_scale_physical_to_logical(pWin->drawable.width, stuff->scale_120);
    uint32_t lh = xstans_scale_physical_to_logical(pWin->drawable.height, stuff->scale_120);
    (void) xstans_surface_set_viewport(&priv->surface, NULL, lw, lh,
                                       stuff->scale_120, XSTANS_TRANSFORM_NORMAL);
    xstans_surface_set_geometry(&priv->surface,
                                pWin->drawable.x, pWin->drawable.y,
                                lw, lh,
                                pWin->drawable.width, pWin->drawable.height);
    (void) xstans_surface_commit(&priv->surface);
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
    xstans_surface_set_color(&priv->surface, &priv->color);
    (void) xstans_surface_commit(&priv->surface);
    return Success;
}

static int
ProcXstansDisplaySelectInput(ClientPtr client)
{
    REQUEST(xXstansDisplaySelectInputReq);
    REQUEST_SIZE_MATCH(xXstansDisplaySelectInputReq);

    xstans_display_listener_t **head = listeners_head();
    if (!head)
        return BadAlloc;

    xstans_display_listener_t *existing = NULL;
    for (xstans_display_listener_t *l = *head; l != NULL; l = l->next) {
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
            l->next = *head;
            *head = l;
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
    xstans_display_listener_t **head = listeners_head();
    if (head)
        *head = NULL;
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
    ensure_outputs_populated(xstans_server_default());
}
