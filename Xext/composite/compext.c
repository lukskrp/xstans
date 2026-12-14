/*
 * Copyright (c) 2006, Oracle and/or its affiliates.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Copyright © 2003 Keith Packard
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that
 * copyright notice and this permission notice appear in supporting
 * documentation, and that the name of Keith Packard not be used in
 * advertising or publicity pertaining to distribution of the software without
 * specific, written prior permission.  Keith Packard makes no
 * representations about the suitability of this software for any purpose.  It
 * is provided "as is" without express or implied warranty.
 *
 * KEITH PACKARD DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL KEITH PACKARD BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
 * DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
 * TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

#include <dix-config.h>

#include "dix/dix_priv.h"
#include "dix/request_priv.h"
#include "dix/resource_priv.h"
#include "dix/screenint_priv.h"
#include "miext/extinit_priv.h"

#include "compositeext_intern.h"
#include "compint.h"
#include "Xext/xstans_cap/xstans_cap_priv.h"
#include "xstans/client.h"
#include "xstans/server.h"
#include "xstans/surface_proto.h"
#include "compositeext_priv.h"
#include "xace.h"
#include "protocol-versions.h"

static DevPrivateKeyRec CompositeClientPrivateKeyRec;


#define CompositeClientPrivateKey (&CompositeClientPrivateKeyRec)
RESTYPE CompositeClientWindowType;
RESTYPE CompositeClientSubwindowsType;
RESTYPE CompositeClientOverlayType;

typedef struct _CompositeClient {
    int major_version;
    int minor_version;
} CompositeClientRec, *CompositeClientPtr;

#define GetCompositeClient(pClient) ((CompositeClientPtr) \
    dixLookupPrivate(&(pClient)->devPrivates, CompositeClientPrivateKey))

static int
FreeCompositeClientWindow(void *value, XID ccwid)
{
    WindowPtr pWin = value;

    compFreeClientWindow(pWin, ccwid);
    return Success;
}

static int
FreeCompositeClientSubwindows(void *value, XID ccwid)
{
    WindowPtr pWin = value;

    if (pWin && pWin == pWin->drawable.pScreen->root) {
        xstans_server_t *srv = xstans_server_default();
        ClientPtr owner = dixClientForXID(ccwid);
        if (owner && owner->xstans_client &&
            xstans_server_active_cm_pid(srv) == (uint32_t) owner->xstans_client->pid) {
            xstans_server_set_active_cm_pid(srv, 0u);
        }
    }

    compFreeClientSubwindows(pWin, ccwid);
    return Success;
}

static int
FreeCompositeClientOverlay(void *value, XID ccwid)
{
    CompOverlayClientPtr pOc = (CompOverlayClientPtr) value;

    compFreeOverlayClient(pOc);
    return Success;
}

static int
ProcCompositeQueryVersion(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeQueryVersionReq);
    X_REQUEST_FIELD_CARD32(majorVersion);
    X_REQUEST_FIELD_CARD32(minorVersion);

    CompositeClientPtr pCompositeClient = GetCompositeClient(client);

    xCompositeQueryVersionReply reply = {
        .majorVersion = SERVER_COMPOSITE_MAJOR_VERSION,
        .minorVersion = SERVER_COMPOSITE_MINOR_VERSION
    };

    /* if client asking for a lower version, use this one */
    if (stuff->majorVersion < SERVER_COMPOSITE_MAJOR_VERSION) {
        reply.majorVersion = stuff->majorVersion;
        reply.minorVersion = stuff->minorVersion;
    }

    pCompositeClient->major_version = reply.majorVersion;
    pCompositeClient->minor_version = reply.minorVersion;

    X_REPLY_FIELD_CARD32(majorVersion);
    X_REPLY_FIELD_CARD32(minorVersion);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

#define VERIFY_WINDOW(pWindow, wid, client, mode)                       \
    do {                                                                \
        int err;                                                        \
        err = dixLookupResourceByType((void **) &(pWindow), (wid),      \
                                      X11_RESTYPE_WINDOW, (client), (mode));\
        if (err != Success) {                                           \
            (client)->errorValue = (wid);                               \
            return err;                                                 \
        }                                                               \
    } while (0)

static int
SingleCompositeRedirectWindow(ClientPtr client, xCompositeRedirectWindowReq *stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client,
                  DixSetAttrAccess | DixManageAccess | DixBlendAccess);

    return compRedirectWindow(client, pWin, stuff->update);
}

static int
SingleRedirectSubwindows(ClientPtr client, xCompositeRedirectSubwindowsReq *stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client,
                  DixSetAttrAccess | DixManageAccess | DixBlendAccess);

    /* ADR-005 hard invariant: never allow an external compositor to claim
     * manual root redirection while native xstans compositor mode is active. */
    xstans_server_t *srv = xstans_server_default();
    if (pWin == pWin->drawable.pScreen->root &&
        stuff->update == CompositeRedirectManual &&
        xstans_server_compositor_mode(srv) == XSTANS_COMPOSITOR_MODE_NATIVE) {
        return BadAccess;
    }

    if (xstans_cap_enforcement_active() &&
        (pWin == pWin->drawable.pScreen->root ||
         !xstans_cap_same_principal(client, dixClientForWindow(pWin)))) {
        int cap_rc = xstans_cap_enforce_client(client, "window.manage", 0);
        if (cap_rc != Success)
            return cap_rc;
    }

    int rc = compRedirectSubwindows(client, pWin, stuff->update);
    if (rc == Success && pWin == pWin->drawable.pScreen->root &&
        stuff->update == CompositeRedirectManual &&
        client->xstans_client && client->xstans_client->has_peercred) {
        xstans_server_set_active_cm_pid(srv, (uint32_t) client->xstans_client->pid);
    }
    return rc;
}

static int
SingleCompositeUnredirectWindow(ClientPtr client, xCompositeUnredirectWindowReq *stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client,
                  DixSetAttrAccess | DixManageAccess | DixBlendAccess);

    return compUnredirectWindow(client, pWin, stuff->update);
}

static int
SingleCompositeUnredirectSubwindows(ClientPtr client, xCompositeUnredirectSubwindowsReq* stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client,
                  DixSetAttrAccess | DixManageAccess | DixBlendAccess);

    int rc = compUnredirectSubwindows(client, pWin, stuff->update);
    if (rc == Success && pWin == pWin->drawable.pScreen->root &&
        stuff->update == CompositeRedirectManual &&
        client->xstans_client) {
        xstans_server_t *srv = xstans_server_default();
        if (xstans_server_active_cm_pid(srv) == (uint32_t) client->xstans_client->pid)
            xstans_server_set_active_cm_pid(srv, 0u);
    }
    return rc;
}

static int
ProcCompositeCreateRegionFromBorderClip(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeCreateRegionFromBorderClipReq);
    X_REQUEST_FIELD_CARD32(region);
    X_REQUEST_FIELD_CARD32(window);

    WindowPtr pWin;
    VERIFY_WINDOW(pWin, stuff->window, client, DixGetAttrAccess);
    LEGAL_NEW_RESOURCE(stuff->region, client);

    CompWindowPtr cw = GetCompWindow(pWin);

    RegionPtr pBorderClip = (cw ? &cw->borderClip : &pWin->borderClip);

    RegionPtr pRegion = XFixesRegionCopy(pBorderClip);
    if (!pRegion) {
        return BadAlloc;
    }

    RegionTranslate(pRegion, -pWin->drawable.x, -pWin->drawable.y);

    if (!AddResource(stuff->region, RegionResType, (void *) pRegion)) {
        return BadAlloc;
    }

    return Success;
}

static int
SingleCompositeNameWindowPixmap(ClientPtr client, xCompositeNameWindowPixmapReq *stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client, DixGetAttrAccess);

    if (xstans_cap_enforcement_active() &&
        !xstans_cap_same_principal(client, dixClientForWindow(pWin)) &&
        !xstans_cap_client_has_cap(client, "window.manage", 0)) {
        int cap_rc = xstans_cap_enforce_client(client, "display.capture",
                                               (uint64_t) stuff->window);
        if (cap_rc != Success)
            return cap_rc;
    }

    ScreenPtr pScreen = pWin->drawable.pScreen;

    if (!pWin->viewable) {
        return BadMatch;
    }

    LEGAL_NEW_RESOURCE(stuff->pixmap, client);

    CompWindowPtr cw = GetCompWindow(pWin);
    if (!cw) {
        return BadMatch;
    }

    PixmapPtr pPixmap = pScreen->GetWindowPixmap(pWin);
    if (!pPixmap) {
        return BadMatch;
    }

    /* security creation/labeling check */
    int rc = XaceHookResourceAccess(client,
                                    stuff->pixmap,
                                    X11_RESTYPE_PIXMAP,
                                    pPixmap,
                                    X11_RESTYPE_WINDOW,
                                    pWin,
                                    DixCreateAccess);
    if (rc != Success) {
        return rc;
    }

    ++pPixmap->refcnt;

    if (!AddResource(stuff->pixmap, X11_RESTYPE_PIXMAP, (void *) pPixmap)) {
        return BadAlloc;
    }

    if (pScreen->NameWindowPixmap) {
        rc = pScreen->NameWindowPixmap(pWin, pPixmap, stuff->pixmap);
        if (rc != Success) {
            FreeResource(stuff->pixmap, X11_RESTYPE_NONE);
            return rc;
        }
    }

    return Success;
}

static int
SingleCompositeGetOverlayWindow(ClientPtr client, xCompositeGetOverlayWindowReq *stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client, DixGetAttrAccess);
    ScreenPtr pScreen = pWin->drawable.pScreen;

    /*
     * Create an OverlayClient structure to mark this client's
     * interest in the overlay window
     */
    CompOverlayClientPtr pOc = compCreateOverlayClient(pScreen, client);
    if (pOc == NULL) {
        return BadAlloc;
    }

    /*
     * Make sure the overlay window exists
     */
    CompScreenPtr cs = GetCompScreen(pScreen);
    if (cs->pOverlayWin == NULL) {
        if (!compCreateOverlayWindow(pScreen)) {
            FreeResource(pOc->resource, X11_RESTYPE_NONE);
            return BadAlloc;
        }
    }

    int rc = XaceHookResourceAccess(client,
                                    cs->pOverlayWin->drawable.id,
                                    X11_RESTYPE_WINDOW,
                                    cs->pOverlayWin, X11_RESTYPE_NONE,
                                    NULL,
                                    DixGetAttrAccess);
    if (rc != Success) {
        FreeResource(pOc->resource, X11_RESTYPE_NONE);
        return rc;
    }

    xCompositeGetOverlayWindowReply reply = {
        .overlayWin = cs->pOverlayWin->drawable.id
    };

    X_REPLY_FIELD_CARD32(overlayWin);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
SingleCompositeReleaseOverlayWindow(ClientPtr client, xCompositeReleaseOverlayWindowReq *stuff)
{
    WindowPtr pWin;

    VERIFY_WINDOW(pWin, stuff->window, client, DixGetAttrAccess);

    /*
     * Has client queried a reference to the overlay window
     * on this screen? If not, generate an error.
     */
    CompOverlayClientPtr pOc = compFindOverlayClient(pWin->drawable.pScreen, client);
    if (pOc == NULL) {
        return BadMatch;
    }

    /* The delete function will free the client structure */
    FreeResource(pOc->resource, X11_RESTYPE_NONE);

    return Success;
}

static int ProcCompositeRedirectWindow(ClientPtr client);
static int ProcCompositeRedirectSubwindows(ClientPtr client);
static int ProcCompositeUnredirectWindow(ClientPtr client);
static int ProcCompositeReleaseOverlayWindow(ClientPtr client);
static int ProcCompositeUnredirectSubwindows(ClientPtr client);
static int ProcCompositeNameWindowPixmap(ClientPtr client);
static int ProcCompositeGetOverlayWindow(ClientPtr client);

static int
ProcCompositeDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
        case X_CompositeQueryVersion:
            return ProcCompositeQueryVersion(client);
        case X_CompositeRedirectWindow:
            return ProcCompositeRedirectWindow(client);
        case X_CompositeRedirectSubwindows:
            return ProcCompositeRedirectSubwindows(client);
        case X_CompositeUnredirectWindow:
            return ProcCompositeUnredirectWindow(client);
        case X_CompositeUnredirectSubwindows:
            return ProcCompositeUnredirectSubwindows(client);
        case X_CompositeCreateRegionFromBorderClip:
            return ProcCompositeCreateRegionFromBorderClip(client);
        case X_CompositeNameWindowPixmap:
            return ProcCompositeNameWindowPixmap(client);
        case X_CompositeGetOverlayWindow:
            return ProcCompositeGetOverlayWindow(client);
        case X_CompositeReleaseOverlayWindow:
            return ProcCompositeReleaseOverlayWindow(client);
        default:
            return BadRequest;
    }
}

/** @see GetDefaultBytes */
static SizeType coreGetWindowBytes;

static void
GetCompositeWindowBytes(void *value, XID id, ResourceSizePtr size)
{
    WindowPtr window = value;

    /* call down */
    coreGetWindowBytes(value, id, size);

    /* account for redirection */
    if (window->redirectDraw != RedirectDrawNone)
    {
        SizeType pixmapSizeFunc = GetResourceTypeSizeFunc(X11_RESTYPE_PIXMAP);
        ResourceSizeRec pixmapSize = { 0, 0 };
        ScreenPtr pScreen = window->drawable.pScreen;
        PixmapPtr pixmap = pScreen->GetWindowPixmap(window);
        pixmapSizeFunc(pixmap, pixmap->drawable.id, &pixmapSize);
        size->pixmapRefSize += pixmapSize.pixmapRefSize;
    }
}

void
CompositeExtensionInit(void)
{
    /* Assume initialization is going to fail */
    noCompositeExtension = TRUE;

    DIX_FOR_EACH_SCREEN({

        /* Composite on 8bpp pseudocolor root windows appears to fail, so
         * just disable it on anything pseudocolor for safety.
         */
        VisualPtr vis;
        for (vis = walkScreen->visuals; vis->vid != walkScreen->rootVisual; vis++);
        if ((vis->class | DynamicClass) == PseudoColor) {
            return;
        }

        /* Ensure that Render is initialized, which is required for automatic
         * compositing.
         */
        if (GetPictureScreenIfSet(walkScreen) == NULL) {
            return;
        }
    });

    CompositeClientWindowType = CreateNewResourceType
        (FreeCompositeClientWindow, "CompositeClientWindow");
    if (!CompositeClientWindowType) {
        return;
    }

    coreGetWindowBytes = GetResourceTypeSizeFunc(X11_RESTYPE_WINDOW);
    SetResourceTypeSizeFunc(X11_RESTYPE_WINDOW, GetCompositeWindowBytes);

    CompositeClientSubwindowsType = CreateNewResourceType
        (FreeCompositeClientSubwindows, "CompositeClientSubwindows");
    if (!CompositeClientSubwindowsType) {
        return;
    }

    CompositeClientOverlayType = CreateNewResourceType
        (FreeCompositeClientOverlay, "CompositeClientOverlay");
    if (!CompositeClientOverlayType) {
        return;
    }

    if (!dixRegisterPrivateKey(&CompositeClientPrivateKeyRec, PRIVATE_CLIENT,
                               sizeof(CompositeClientRec))) {
        return;
    }

    DIX_FOR_EACH_SCREEN({
        if (!compScreenInit(walkScreen)) {
            return;
        }
    });

    ExtensionEntry *extEntry = AddExtension(COMPOSITE_NAME, 0, 0,
                            ProcCompositeDispatch,
                            ProcCompositeDispatch,
                            NULL, StandardMinorOpcode);
    if (!extEntry) {
        return;
    }

    /* Initialization succeeded */
    noCompositeExtension = FALSE;
}

static int
ProcCompositeRedirectWindow(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeRedirectWindowReq);
    X_REQUEST_FIELD_CARD32(window);

    return SingleCompositeRedirectWindow(client, stuff);
}

static int
ProcCompositeRedirectSubwindows(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeRedirectSubwindowsReq);
    X_REQUEST_FIELD_CARD32(window);

    return SingleRedirectSubwindows(client, stuff);
}

static int
ProcCompositeUnredirectWindow(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeUnredirectWindowReq);
    X_REQUEST_FIELD_CARD32(window);

    return SingleCompositeUnredirectWindow(client, stuff);
}

static int
ProcCompositeUnredirectSubwindows(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeUnredirectSubwindowsReq);
    X_REQUEST_FIELD_CARD32(window);

    return SingleCompositeUnredirectSubwindows(client, stuff);
}

static int
ProcCompositeNameWindowPixmap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeNameWindowPixmapReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(pixmap);

    return SingleCompositeNameWindowPixmap(client, stuff);
}

static int
ProcCompositeGetOverlayWindow(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeGetOverlayWindowReq);
    X_REQUEST_FIELD_CARD32(window);

    return SingleCompositeGetOverlayWindow(client, stuff);
}

static int
ProcCompositeReleaseOverlayWindow(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCompositeReleaseOverlayWindowReq);
    X_REQUEST_FIELD_CARD32(window);

    return SingleCompositeReleaseOverlayWindow(client, stuff);
}


int
xstans_comp_enable_native_backing(ScreenPtr pScreen, Bool manual)
{
    if (!pScreen || !pScreen->root || !serverClient)
        return BadValue;

    return compRedirectSubwindows(serverClient,
                                  pScreen->root,
                                  manual ? CompositeRedirectManual
                                         : CompositeRedirectAutomatic);
}
