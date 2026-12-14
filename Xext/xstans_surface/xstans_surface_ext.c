/* SPDX-License-Identifier: MIT
 *
 * XSTANS-SURFACE v2.0 server extension (ADR-005 / ADR-006, Phase 7 Wave 7A).
 *
 * Narrow surface & presentation control extension:
 *   - QueryVersion (2.0)
 *   - QueryCompositorMode (EXTERNAL vs. NATIVE + capabilities + active CM PID)
 *   - SetViewport (16.16 source crop, logical dst size, 1/120 scale, transform)
 *   - SetPresentation (tearing pref, VRR hint, idle-inhibit, feedback enable)
 *   - SetColorState (primaries, transfer, tonemap, HDR mastering luminance)
 *   - Commit (atomic pending -> committed promotion, resize serial, scene damage)
 *   - PresentationFeedbackEvent (delivered by Wave 7B/7C scanout completion)
 */
#include <dix-config.h>

#include <stdlib.h>
#include <string.h>

#include <X11/X.h>
#include <X11/Xproto.h>

#include "dix/dix_priv.h"
#include "os/client_priv.h"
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
#include "xstans/surface_proto.h"
#include "Xext/xstans_surface/xstans_surface_priv.h"

typedef struct {
    bool             configured;
    xstans_surface_t owned_surface;
} xstans_surface_ext_priv_t;

typedef struct xstans_surface_feedback_sub {
    ClientPtr                            client;
    XID                                  res_id;
    uint32_t                             window_id;
    bool                                 enabled;
    bool                                 pending_commit;
    uint64_t                             last_resize_serial;
    struct xstans_surface_feedback_sub  *next;
} xstans_surface_feedback_sub_t;

static int xstansSurfaceEventBase = 0;
static RESTYPE RT_XSTANS_SURFACE_FEEDBACK = 0;
static DevPrivateKeyRec xstansSurfaceExtWinKeyRec;
#define xstansSurfaceExtWinKey (&xstansSurfaceExtWinKeyRec)

static xstans_surface_feedback_sub_t **
feedback_head(void)
{
    void **slot = xstans_server_surface_feedback_slot(xstans_server_default());
    return (xstans_surface_feedback_sub_t **) slot;
}

static bool
valid_color_enums(uint8_t primaries, uint8_t transfer, uint8_t tonemap)
{
    return primaries <= XSTANS_PRIMARIES_BT2020 &&
           transfer <= XSTANS_TRANSFER_HLG &&
           tonemap <= XSTANS_TONEMAP_BT2390;
}

xstans_surface_t *
xstans_surface_ensure_for_window(WindowPtr pWin, ClientPtr client)
{
    if (!pWin || !dixPrivateKeyRegistered(xstansSurfaceExtWinKey))
        return NULL;

    xstans_server_t *srv = xstans_server_default();
    xstans_scene_t *scene = xstans_server_scene(srv);
    xstans_scene_node_t *node =
        scene ? xstans_scene_find_by_window(scene, (uint32_t) pWin->drawable.id) : NULL;

    /* Reuse surface already attached (e.g. from XSTANS-DISPLAY) so both
     * extensions operate on a single authoritative xstans_surface_t. */
    if (node && node->surface)
        return node->surface;

    xstans_surface_ext_priv_t *priv =
        dixLookupPrivate(&pWin->devPrivates, xstansSurfaceExtWinKey);
    if (!priv)
        return NULL;

    if (!priv->configured) {
        xstans_surface_init(&priv->owned_surface,
                            (uint64_t) pWin->drawable.id,
                            client ? (uint32_t) client->index : 0u);
        priv->owned_surface.x11_window_id = (uint32_t) pWin->drawable.id;
        xstans_surface_set_geometry(&priv->owned_surface,
                                    pWin->drawable.x, pWin->drawable.y,
                                    pWin->drawable.width, pWin->drawable.height,
                                    pWin->drawable.width, pWin->drawable.height);
        (void) xstans_surface_commit(&priv->owned_surface);
        priv->configured = true;
    }

    if (node)
        xstans_scene_node_attach_surface(node, &priv->owned_surface);

    return &priv->owned_surface;
}

void
xstans_surface_on_window_destroy(WindowPtr pWin)
{
    if (!pWin)
        return;

    xstans_server_t *srv = xstans_server_default();
    xstans_scene_t *scene = xstans_server_scene(srv);
    if (scene && pWin->drawable.id != None) {
        xstans_scene_node_t *node =
            xstans_scene_find_by_window(scene, (uint32_t) pWin->drawable.id);
        if (node && node->surface) {
            xstans_surface_fini(node->surface);
            node->surface = NULL;
        }
    }

    if (dixPrivateKeyRegistered(xstansSurfaceExtWinKey)) {
        xstans_surface_ext_priv_t *priv =
            dixLookupPrivate(&pWin->devPrivates, xstansSurfaceExtWinKey);
        if (priv && priv->configured) {
            xstans_surface_fini(&priv->owned_surface);
            priv->configured = false;
        }
    }
}

static xstans_surface_t *
ensure_surface_for_window(WindowPtr pWin, ClientPtr client)
{
    return xstans_surface_ensure_for_window(pWin, client);
}

static xstans_surface_feedback_sub_t *
find_feedback_sub(ClientPtr client, uint32_t win_id)
{
    xstans_surface_feedback_sub_t **head = feedback_head();
    if (!head)
        return NULL;
    for (xstans_surface_feedback_sub_t *s = *head; s != NULL; s = s->next) {
        if (s->window_id == win_id && (!client || s->client == client))
            return s;
    }
    return NULL;
}

static xstans_surface_feedback_sub_t *
ensure_feedback_sub(ClientPtr client, uint32_t win_id)
{
    xstans_surface_feedback_sub_t *existing = find_feedback_sub(client, win_id);
    if (existing)
        return existing;

    xstans_surface_feedback_sub_t **head = feedback_head();
    if (!head)
        return NULL;

    xstans_surface_feedback_sub_t *sub = calloc(1, sizeof(*sub));
    if (!sub)
        return NULL;

    sub->client = client;
    sub->window_id = win_id;
    sub->res_id = FakeClientID(client->index);
    if (!AddResource(sub->res_id, RT_XSTANS_SURFACE_FEEDBACK, sub)) {
        free(sub);
        return NULL;
    }

    sub->next = *head;
    *head = sub;
    return sub;
}

static int
feedback_sub_free_cb(void *value, XID id)
{
    (void) id;
    xstans_surface_feedback_sub_t *target = value;
    xstans_surface_feedback_sub_t **pp = feedback_head();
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

void
xstans_surface_emit_feedback(uint32_t win_id,
                             uint32_t output_id,
                             uint64_t presented_ns,
                             uint32_t refresh_ns,
                             uint32_t seq_lo,
                             uint32_t flags)
{
    xstans_surface_feedback_sub_t **head = feedback_head();
    if (!head || !*head || xstansSurfaceEventBase == 0)
        return;

    for (xstans_surface_feedback_sub_t *s = *head; s != NULL; s = s->next) {
        if (s->window_id != win_id || (!s->enabled && !s->pending_commit))
            continue;
        if (!s->client || s->client->clientGone)
            continue;

        xXstansSurfacePresentationFeedbackEvent ev = {
            .type = (uint8_t) (xstansSurfaceEventBase + XstansSurfacePresentationFeedback),
            .pad0 = 0,
            .sequenceNumber = (uint16_t) s->client->sequence,
            .window = win_id,
            .presented_ns = presented_ns,
            .refresh_ns = refresh_ns,
            .seq_lo = seq_lo,
            .flags = flags,
            .output_id = output_id,
        };
        WriteEventsToClient(s->client, 1, (xEvent *) &ev);
        s->pending_commit = false;
    }
    FlushAllOutput();
}

bool
xstans_surface_has_pending_feedback(uint32_t win_id)
{
    xstans_surface_feedback_sub_t **head = feedback_head();
    if (!head)
        return false;
    for (xstans_surface_feedback_sub_t *s = *head; s != NULL; s = s->next) {
        if (s->window_id == win_id && (s->enabled || s->pending_commit))
            return true;
    }
    return false;
}

static int
ProcXstansSurfaceQueryVersion(ClientPtr client)
{
    REQUEST(xXstansSurfaceQueryVersionReq);
    REQUEST_SIZE_MATCH(xXstansSurfaceQueryVersionReq);
    (void) stuff;

    xXstansSurfaceQueryVersionReply rep = {
        .type = X_Reply,
        .pad0 = 0,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = 0,
        .major_version = XSTANS_SURFACE_MAJOR_VERSION,
        .minor_version = XSTANS_SURFACE_MINOR_VERSION,
    };
    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansSurfaceQueryCompositorMode(ClientPtr client)
{
    REQUEST(xXstansSurfaceQueryCompositorModeReq);
    REQUEST_SIZE_MATCH(xXstansSurfaceQueryCompositorModeReq);
    (void) stuff;

    const xstans_server_t *srv = xstans_server_default();
    uint8_t mode = xstans_server_compositor_mode(srv);
    uint32_t caps = 0u;
    if (mode == XSTANS_COMPOSITOR_MODE_NATIVE) {
        caps = XSTANS_CM_CAP_PER_CRTC_REFRESH |
               XSTANS_CM_CAP_OVERLAY_PLANES |
               XSTANS_CM_CAP_HDR_SCANOUT |
               XSTANS_CM_CAP_FRACTIONAL_VIEWPORT |
               XSTANS_CM_CAP_ATOMIC_RESIZE;
    }

    xXstansSurfaceQueryCompositorModeReply rep = {
        .type = X_Reply,
        .compositor_mode = mode,
        .sequenceNumber = (uint16_t) client->sequence,
        .length = 0,
        .capabilities = caps,
        .active_cm_pid = (mode == XSTANS_COMPOSITOR_MODE_NATIVE)
                             ? 0u
                             : xstans_server_active_cm_pid(srv),
    };
    dixWriteToClient(client, sizeof(rep), &rep);
    return Success;
}

static int
ProcXstansSurfaceSetViewport(ClientPtr client)
{
    REQUEST(xXstansSurfaceSetViewportReq);
    REQUEST_SIZE_MATCH(xXstansSurfaceSetViewportReq);

    if (!xstans_scale_120_valid(stuff->scale_120) ||
        stuff->transform > XSTANS_TRANSFORM_FLIPPED_270) {
        client->errorValue = stuff->scale_120;
        return BadValue;
    }

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    xstans_surface_t *surf = ensure_surface_for_window(pWin, client);
    xstans_rect_fp16_t crop = {
        .x = stuff->src_x_fp16,
        .y = stuff->src_y_fp16,
        .width = stuff->src_w_fp16,
        .height = stuff->src_h_fp16,
    };
    if (!xstans_surface_set_viewport(surf,
                                     stuff->has_src_rect ? &crop : NULL,
                                     stuff->dst_width,
                                     stuff->dst_height,
                                     stuff->scale_120,
                                     (xstans_transform_t) stuff->transform))
        return BadValue;

    return Success;
}

static int
ProcXstansSurfaceSetPresentation(ClientPtr client)
{
    REQUEST(xXstansSurfaceSetPresentationReq);
    REQUEST_SIZE_MATCH(xXstansSurfaceSetPresentationReq);

    if (stuff->tearing_pref > XSTANS_TEARING_NEVER) {
        client->errorValue = stuff->tearing_pref;
        return BadValue;
    }

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    xstans_surface_t *surf = ensure_surface_for_window(pWin, client);
    xstans_surface_set_presentation(surf,
                                    (xstans_tearing_pref_t) stuff->tearing_pref,
                                    stuff->vrr_hint != 0,
                                    stuff->idle_inhibit != 0);

    if (stuff->feedback_enable) {
        xstans_surface_feedback_sub_t *sub =
            ensure_feedback_sub(client, (uint32_t) pWin->drawable.id);
        if (!sub)
            return BadAlloc;
        sub->enabled = true;
    } else {
        xstans_surface_feedback_sub_t *sub =
            find_feedback_sub(client, (uint32_t) pWin->drawable.id);
        if (sub)
            sub->enabled = false;
    }
    return Success;
}

static int
ProcXstansSurfaceSetColorState(ClientPtr client)
{
    REQUEST(xXstansSurfaceSetColorStateReq);
    REQUEST_SIZE_MATCH(xXstansSurfaceSetColorStateReq);

    if (!valid_color_enums(stuff->primaries, stuff->transfer, stuff->tonemap)) {
        client->errorValue = stuff->primaries;
        return BadValue;
    }

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    xstans_surface_t *surf = ensure_surface_for_window(pWin, client);
    xstans_color_state_t col = surf->pending.color;
    col.primaries = (xstans_primaries_t) stuff->primaries;
    col.transfer = (xstans_transfer_t) stuff->transfer;
    col.tonemap = (xstans_tonemap_t) stuff->tonemap;
    col.hdr_enabled = stuff->hdr_enabled != 0;
    if (stuff->max_luminance_nits_x100 > 0)
        col.max_luminance_nits = (float) stuff->max_luminance_nits_x100 / 100.0f;
    if (stuff->min_luminance_nits_x10000 > 0)
        col.min_luminance_nits = (float) stuff->min_luminance_nits_x10000 / 10000.0f;
    col.reference_white_nits = col.hdr_enabled ? 203.0f : 80.0f;
    xstans_surface_set_color(surf, &col);
    return Success;
}

static int
ProcXstansSurfaceCommit(ClientPtr client)
{
    REQUEST(xXstansSurfaceCommitReq);
    REQUEST_SIZE_MATCH(xXstansSurfaceCommitReq);

    WindowPtr pWin = NULL;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    xstans_surface_t *surf = ensure_surface_for_window(pWin, client);
    (void) xstans_surface_commit(surf);

    if (stuff->commit_flags & (XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK | XSTANS_COMMIT_FLAG_RESIZE_ACK)) {
        xstans_surface_feedback_sub_t *sub =
            ensure_feedback_sub(client, (uint32_t) pWin->drawable.id);
        if (!sub)
            return BadAlloc;
        if (stuff->commit_flags & XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK)
            sub->pending_commit = true;
        if (stuff->commit_flags & XSTANS_COMMIT_FLAG_RESIZE_ACK)
            sub->last_resize_serial = stuff->resize_serial;
    }

    /* Update scene node geometry & accumulate per-output damage */
    xstans_server_t *srv = xstans_server_default();
    xstans_scene_t *scene = xstans_server_scene(srv);
    if (scene) {
        xstans_scene_node_t *node =
            xstans_scene_find_by_window(scene, (uint32_t) pWin->drawable.id);
        if (node) {
            uint32_t lw = surf->logical_width ? surf->logical_width : pWin->drawable.width;
            uint32_t lh = surf->logical_height ? surf->logical_height : pWin->drawable.height;
            xstans_scene_node_set_geometry(node, pWin->drawable.x, pWin->drawable.y, lw, lh);

            size_t nout = xstans_server_output_count(srv);
            if (nout > 0) {
                xstans_output_t outs[XSTANS_MAX_OUTPUTS];
                if (nout > XSTANS_MAX_OUTPUTS)
                    nout = XSTANS_MAX_OUTPUTS;
                for (size_t i = 0; i < nout; i++) {
                    const xstans_output_t *o = xstans_server_output_at(srv, i);
                    if (o)
                        outs[i] = *o;
                }
                xstans_rect_t dmg = {
                    .x = node->logical_x,
                    .y = node->logical_y,
                    .width = node->logical_width,
                    .height = node->logical_height,
                };
                xstans_scene_add_damage(scene, outs, nout, dmg);
            }
        }
    }

    return Success;
}

static int
ProcXstansSurfaceDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
    case X_XstansSurfaceQueryVersion:
        return ProcXstansSurfaceQueryVersion(client);
    case X_XstansSurfaceQueryCompositorMode:
        return ProcXstansSurfaceQueryCompositorMode(client);
    case X_XstansSurfaceSetViewport:
        return ProcXstansSurfaceSetViewport(client);
    case X_XstansSurfaceSetPresentation:
        return ProcXstansSurfaceSetPresentation(client);
    case X_XstansSurfaceSetColorState:
        return ProcXstansSurfaceSetColorState(client);
    case X_XstansSurfaceCommit:
        return ProcXstansSurfaceCommit(client);
    default:
        return BadRequest;
    }
}

static void
XstansSurfaceResetProc(ExtensionEntry *extEntry)
{
    (void) extEntry;
    xstans_surface_feedback_sub_t **head = feedback_head();
    if (head)
        *head = NULL;
    if (xstansSurfaceEventBase) {
        EventSwapVector[xstansSurfaceEventBase + XstansSurfacePresentationFeedback] =
            NotImplemented;
        xstansSurfaceEventBase = 0;
    }
}

void
XstansSurfaceExtensionInit(void)
{
    if (!dixRegisterPrivateKey(&xstansSurfaceExtWinKeyRec, PRIVATE_WINDOW,
                               sizeof(xstans_surface_ext_priv_t)))
        return;

    RT_XSTANS_SURFACE_FEEDBACK =
        CreateNewResourceType(feedback_sub_free_cb, "XstansSurfaceFeedback");
    if (!RT_XSTANS_SURFACE_FEEDBACK)
        return;

    ExtensionEntry *ext = AddExtension(XSTANS_SURFACE_EXT_NAME,
                                       XSTANS_SURFACE_NUM_EVENTS,
                                       0,
                                       ProcXstansSurfaceDispatch,
                                       ProcXstansSurfaceDispatch,
                                       XstansSurfaceResetProc,
                                       StandardMinorOpcode);
    if (!ext)
        return;

    xstansSurfaceEventBase = ext->eventBase;
    EventSwapVector[xstansSurfaceEventBase + XstansSurfacePresentationFeedback] = EventNoSwap;
}
