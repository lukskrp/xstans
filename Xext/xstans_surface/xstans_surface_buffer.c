/* SPDX-License-Identifier: MIT
 *
 * Live DRI3/Present -> xstans_buffer_t & KMS FB bridge (ADR-006, Phase 9 Wave 9A).
 *
 * Bridges PresentPixmap submissions under -compositor native into refcounted
 * xstans_buffer_t objects with:
 *   - DRM FourCC / modifier / multi-plane metadata
 *   - Safe GBM-refcounted drmModeAddFB2WithModifiers() kms_fb_id import
 *   - Explicit DRM_SYNCOBJ acquire fence export & guaranteed release signaling
 *   - Scene-graph attachment & per-output damage accumulation
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#ifdef GLAMOR_HAS_GBM
#include <gbm.h>
#endif

#include <X11/X.h>

#include "dix.h"
#include "dixstruct.h"
#include "pixmapstr.h"
#include "privates.h"
#include "scrnintstr.h"
#include "windowstr.h"

#ifdef GLAMOR
#include "glamor.h"
#endif

#ifdef DRI3
#include "dri3.h"
#include "Xext/dri3/dri3_priv.h"
#endif

#include "Xext/present/present_priv.h"
#include "Xext/xstans_surface/xstans_surface_priv.h"

#include "xstans/buffer.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/scene.h"
#include "xstans/server.h"
#include "xstans/surface.h"

typedef struct {
    PixmapPtr            pixmap;
    XID                  window_id;
    uint32_t             serial;
    bool                 defer_idle;
    struct present_fence *idle_fence;
#ifdef DRI3
    struct dri3_syncobj *release_syncobj;
    uint64_t             release_point;
#endif
} xstans_present_retire_ctx_t;

static uint64_t g_next_present_buffer_id = 1u;

static uint32_t
pixmap_depth_to_fourcc(const PixmapPtr pixmap)
{
    if (!pixmap)
        return DRM_FORMAT_XRGB8888;

    switch (pixmap->drawable.depth) {
    case 32:
        return DRM_FORMAT_ARGB8888;
    case 30:
        return DRM_FORMAT_XRGB2101010;
    case 16:
        return DRM_FORMAT_RGB565;
    case 24:
    default:
        return DRM_FORMAT_XRGB8888;
    }
}

static bool
screen_has_dri3_export(ScreenPtr screen)
{
#ifdef DRI3
    if (!screen || !dixPrivateKeyRegistered(&dri3_screen_private_key))
        return false;

    dri3_screen_priv_ptr ds = dri3_screen_priv(screen);
    if (!ds || !ds->info)
        return false;

    return ((ds->info->version >= 2 && ds->info->fds_from_pixmap != NULL) ||
            ds->info->fd_from_pixmap != NULL);
#else
    (void) screen;
    return false;
#endif
}

static void
present_buffer_on_release(xstans_buffer_t *buf, int release_fence_fd, void *user_data)
{
    (void) buf;
    xstans_present_retire_ctx_t *ctx = user_data;
    if (!ctx)
        return;

#ifdef DRI3
    if (ctx->release_syncobj) {
        if (release_fence_fd >= 0 && ctx->release_syncobj->import_fence) {
            int dup_fd = dup(release_fence_fd);
            if (dup_fd >= 0) {
                /* import_fence takes ownership of dup_fd and closes it. */
                ctx->release_syncobj->import_fence(ctx->release_syncobj,
                                                   ctx->release_point,
                                                   dup_fd);
                return;
            }
        }
        if (ctx->release_syncobj->signal)
            ctx->release_syncobj->signal(ctx->release_syncobj, ctx->release_point);
        return;
    }
#else
    (void) release_fence_fd;
#endif

    if (ctx->defer_idle) {
        WindowPtr pWin = NULL;
        if (ctx->window_id != None && serverClient &&
            dixLookupWindow(&pWin, ctx->window_id, serverClient, DixReadAccess) == Success &&
            pWin != NULL) {
            present_pixmap_idle(ctx->pixmap, pWin, ctx->serial, ctx->idle_fence);
        } else if (ctx->idle_fence) {
            present_fence_set_triggered(ctx->idle_fence);
        }
    }
}

static void
present_buffer_on_retire(xstans_buffer_t *buf, void *user_data)
{
    xstans_present_retire_ctx_t *ctx = user_data;

    if (buf && buf->owns_kms_fb && buf->drm_fd >= 0 && buf->kms_fb_id != 0) {
        (void) drmModeRmFB(buf->drm_fd, buf->kms_fb_id);
        buf->kms_fb_id = 0;
        buf->owns_kms_fb = false;
    }

    if (!ctx)
        return;

#ifdef DRI3
    if (ctx->release_syncobj) {
        if (--ctx->release_syncobj->refcount == 0)
            ctx->release_syncobj->free(ctx->release_syncobj);
        ctx->release_syncobj = NULL;
    }
#endif

    if (ctx->idle_fence) {
        present_fence_destroy(ctx->idle_fence);
        ctx->idle_fence = NULL;
    }

    if (ctx->pixmap) {
        dixDestroyPixmap(ctx->pixmap, ctx->pixmap->drawable.id);
        ctx->pixmap = NULL;
    }

    free(ctx);
}

bool
xstans_surface_can_zero_copy_present(WindowPtr pWin,
                                     PixmapPtr pixmap,
                                     bool is_full_update,
                                     int16_t x_off,
                                     int16_t y_off)
{
    if (!pWin || !pixmap || !is_full_update || x_off != 0 || y_off != 0)
        return false;

    ScreenPtr screen = pWin->drawable.pScreen;
    if (!screen || pWin->parent != screen->root ||
        pWin->redirectDraw == RedirectDrawNone ||
        (pWin->optional && pWin->optional->boundingShape)) {
        return false;
    }

    if (pixmap->drawable.width != pWin->drawable.width ||
        pixmap->drawable.height != pWin->drawable.height) {
        return false;
    }

    return screen_has_dri3_export(screen);
}

bool
xstans_surface_attach_present_pixmap(WindowPtr pWin,
                                     PixmapPtr pixmap,
                                     bool is_full_update,
                                     int16_t x_off,
                                     int16_t y_off,
                                     uint32_t serial,
                                     struct present_fence **idle_fence_inout,
                                     struct dri3_syncobj *acquire_syncobj,
                                     uint64_t acquire_point,
                                     struct dri3_syncobj *release_syncobj,
                                     uint64_t release_point,
                                     bool *out_zero_copy,
                                     xstans_buffer_t **out_buf)
{
    if (out_zero_copy)
        *out_zero_copy = false;
    if (out_buf)
        *out_buf = NULL;

    if (!pWin || !pixmap)
        return false;

    ScreenPtr screen = pWin->drawable.pScreen;
    xstans_server_t *srv = xstans_server_default();
    if (!screen || !srv)
        return false;

    xstans_surface_t *surf = xstans_surface_ensure_for_window(pWin, serverClient);
    if (!surf)
        return false;

    uint32_t width = pixmap->drawable.width;
    uint32_t height = pixmap->drawable.height;
    uint32_t fourcc = pixmap_depth_to_fourcc(pixmap);
    uint64_t modifier = DRM_FORMAT_MOD_INVALID;
    xstans_buffer_kind_t kind = XSTANS_BUFFER_PIXMAP;
    uint32_t strides[XSTANS_BUFFER_MAX_PLANES] = { 0 };
    uint32_t offsets[XSTANS_BUFFER_MAX_PLANES] = { 0 };
    uint32_t num_planes = 0;
    uint32_t kms_fb_id = 0;
    int kms_drm_fd = -1;
    bool is_dmabuf = false;

    xstans_gpu_t *gpu = xstans_server_find_gpu(srv, (uint32_t) screen->myNum);
    if (!gpu)
        gpu = xstans_server_gpu_at(srv, 0);
    int drm_fd = (gpu && gpu->drm_fd >= 0) ? gpu->drm_fd : -1;
    bool can_modifiers = (gpu != NULL && gpu->addfb2_modifiers);

    if (screen_has_dri3_export(screen)) {
#if defined(GLAMOR) && defined(GLAMOR_HAS_GBM)
        struct gbm_bo *bo = glamor_gbm_bo_from_pixmap(screen, pixmap);
        if (bo != NULL) {
            int nplanes = gbm_bo_get_plane_count(bo);
            if (nplanes > 0 && nplanes <= (int) XSTANS_BUFFER_MAX_PLANES) {
                uint32_t handles[XSTANS_BUFFER_MAX_PLANES] = { 0 };
                uint64_t modifiers[XSTANS_BUFFER_MAX_PLANES] = { 0 };
                uint32_t bo_fourcc = gbm_bo_get_format(bo);
                if (bo_fourcc != 0)
                    fourcc = bo_fourcc;
                modifier = gbm_bo_get_modifier(bo);

                for (int i = 0; i < nplanes; i++) {
                    handles[i] = gbm_bo_get_handle_for_plane(bo, i).u32;
                    strides[i] = gbm_bo_get_stride_for_plane(bo, i);
                    offsets[i] = gbm_bo_get_offset(bo, i);
                    modifiers[i] = modifier;
                }
                num_planes = (uint32_t) nplanes;
                kind = XSTANS_BUFFER_DMABUF;
                is_dmabuf = true;

                /* Import DRM framebuffer using GBM-refcounted handles (safe on
                 * shared drm_fd without raw DRM_IOCTL_GEM_CLOSE hazards). */
                if (drm_fd >= 0 && handles[0] != 0) {
                    int rc = -1;
                    if (can_modifiers && modifier != DRM_FORMAT_MOD_INVALID) {
                        rc = drmModeAddFB2WithModifiers(drm_fd, width, height,
                                                        fourcc, handles, strides,
                                                        offsets, modifiers,
                                                        &kms_fb_id,
                                                        DRM_MODE_FB_MODIFIERS);
                    }
                    if (rc != 0) {
                        rc = drmModeAddFB2(drm_fd, width, height,
                                           fourcc, handles, strides, offsets,
                                           &kms_fb_id, 0);
                    }
                    if (rc == 0 && kms_fb_id != 0)
                        kms_drm_fd = drm_fd;
                    else
                        kms_fb_id = 0;
                }
            }
            gbm_bo_destroy(bo);
        }
#endif
#ifdef DRI3
        if (!is_dmabuf) {
            int fds[XSTANS_BUFFER_MAX_PLANES] = { -1, -1, -1, -1 };
            int nfds = dri3_fds_from_pixmap(pixmap, fds, strides, offsets, &modifier);
            if (nfds > 0 && nfds <= (int) XSTANS_BUFFER_MAX_PLANES) {
                num_planes = (uint32_t) nfds;
                kind = XSTANS_BUFFER_DMABUF;
                is_dmabuf = true;
            }
            for (int i = 0; i < nfds && i < (int) XSTANS_BUFFER_MAX_PLANES; i++) {
                if (fds[i] >= 0)
                    close(fds[i]);
            }
        }
#endif
    }

    xstans_buffer_t *buf = xstans_buffer_create(g_next_present_buffer_id++,
                                                kind, width, height,
                                                fourcc, modifier);
    if (!buf) {
        if (kms_fb_id != 0 && kms_drm_fd >= 0)
            (void) drmModeRmFB(kms_drm_fd, kms_fb_id);
        return false;
    }

    for (uint32_t i = 0; i < num_planes; i++) {
        if (strides[i] > 0)
            (void) xstans_buffer_set_plane(buf, i, -1, strides[i], offsets[i]);
    }
    if (kms_fb_id != 0 && kms_drm_fd >= 0) {
        buf->kms_fb_id = kms_fb_id;
        buf->drm_fd = kms_drm_fd;
        buf->owns_kms_fb = true;
    }

    bool is_toplevel = (pWin->parent == screen->root &&
                        pWin->redirectDraw != RedirectDrawNone);
    bool is_shaped = (pWin->optional && pWin->optional->boundingShape != NULL);
    bool zero_copy = is_dmabuf && is_full_update &&
                     is_toplevel && !is_shaped &&
                     x_off == 0 && y_off == 0 &&
                     width == pWin->drawable.width &&
                     height == pWin->drawable.height;
    if (zero_copy)
        buf->x11_pixmap_id = (uint32_t) pixmap->drawable.id;

    xstans_present_retire_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        if (buf->owns_kms_fb && buf->drm_fd >= 0 && buf->kms_fb_id != 0)
            (void) drmModeRmFB(buf->drm_fd, buf->kms_fb_id);
        xstans_buffer_unref(buf);
        return false;
    }

    pixmap->refcnt++;
    ctx->pixmap = pixmap;
    ctx->window_id = pWin->drawable.id;
    ctx->serial = serial;
    ctx->defer_idle = zero_copy;

    if (zero_copy && idle_fence_inout && *idle_fence_inout) {
        ctx->idle_fence = *idle_fence_inout;
        *idle_fence_inout = NULL;
    }

#ifdef DRI3
    if (acquire_syncobj && acquire_syncobj->export_fence) {
        int acq_fd = acquire_syncobj->export_fence(acquire_syncobj, acquire_point);
        if (acq_fd >= 0)
            xstans_buffer_set_acquire_fence(buf, acq_fd);
    }
    xstans_buffer_set_sync(buf, -1, acquire_point, -1, release_point);

    if (release_syncobj) {
        release_syncobj->refcount++;
        ctx->release_syncobj = release_syncobj;
        ctx->release_point = release_point;
    }
#else
    (void) acquire_syncobj;
    (void) acquire_point;
    (void) release_syncobj;
    (void) release_point;
#endif

    xstans_buffer_set_release_cb(buf, present_buffer_on_release, ctx);
    xstans_buffer_set_retire_cb(buf, present_buffer_on_retire, ctx);

    /* Promote buffer into window's authoritative xstans_surface_t. */
    xstans_surface_set_geometry(surf,
                                pWin->drawable.x, pWin->drawable.y,
                                pWin->drawable.width, pWin->drawable.height,
                                width, height);
    if (is_shaped) {
        xstans_rect_t empty = { 0, 0, 0, 0 };
        xstans_surface_set_opaque_rect(surf, false, empty);
    } else if ((pWin->drawable.depth == 24 || pWin->drawable.depth == 30) &&
               !surf->committed.has_opaque_rect && !surf->pending.has_opaque_rect) {
        xstans_rect_t full = { 0, 0, pWin->drawable.width, pWin->drawable.height };
        xstans_surface_set_opaque_rect(surf, true, full);
    }

    xstans_surface_attach_buffer(surf, buf);
    (void) xstans_surface_commit(surf);

    /* Update scene node geometry (for top-level windows) & accumulate damage
     * on the window or its top-level ancestor frame. */
    xstans_scene_t *scene = xstans_server_scene(srv);
    if (scene) {
        WindowPtr dmg_win = pWin;
        while (dmg_win && dmg_win->parent && dmg_win->parent != screen->root)
            dmg_win = dmg_win->parent;

        xstans_scene_node_t *node =
            xstans_scene_find_by_window(scene, (uint32_t) pWin->drawable.id);
        if (node) {
            if (node->surface != surf)
                xstans_scene_node_attach_surface(node, surf);
            if (is_toplevel) {
                int bw = (int) wBorderWidth(pWin);
                uint32_t lw = (uint32_t) pWin->drawable.width + (uint32_t) (2 * bw);
                uint32_t lh = (uint32_t) pWin->drawable.height + (uint32_t) (2 * bw);
                xstans_scene_node_set_geometry(node,
                                               (int32_t) pWin->drawable.x - bw,
                                               (int32_t) pWin->drawable.y - bw,
                                               lw, lh);
            }
        }

        if (dmg_win) {
            size_t nout = xstans_server_output_count(srv);
            if (nout > 0) {
                xstans_output_t outs[XSTANS_MAX_OUTPUTS];
                if (nout > XSTANS_MAX_OUTPUTS)
                    nout = XSTANS_MAX_OUTPUTS;
                size_t filled = 0;
                for (size_t i = 0; i < nout; i++) {
                    const xstans_output_t *o = xstans_server_output_at(srv, i);
                    if (o)
                        outs[filled++] = *o;
                }
                if (filled > 0) {
                    int bw = (int) wBorderWidth(dmg_win);
                    xstans_rect_t dmg = {
                        .x = (int32_t) dmg_win->drawable.x - bw,
                        .y = (int32_t) dmg_win->drawable.y - bw,
                        .width = (uint32_t) dmg_win->drawable.width + (uint32_t) (2 * bw),
                        .height = (uint32_t) dmg_win->drawable.height + (uint32_t) (2 * bw),
                    };
                    xstans_scene_add_damage(scene, outs, filled, dmg);
                }
            }
        }
    }

    if (out_zero_copy)
        *out_zero_copy = zero_copy;
    if (out_buf) {
        /* Transfer our creation reference to caller. */
        *out_buf = buf;
    } else {
        xstans_buffer_unref(buf);
    }
    return true;
}
