/* SPDX-License-Identifier: MIT
 *
 * Pixman CPU Native Scene Compositor fallback for non-Glamor KMS drivers
 * (bochs-drm, simpledrm, efifb, vesa) — ADR-005 / Phase 9 Wave 9C.
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <pixman.h>
#include <X11/Xatom.h>

#include "dix.h"
#include "dixstruct.h"
#include "dix/property_priv.h"
#include "damage.h"
#include "pixmapstr.h"
#include "propertyst.h"
#include "regionstr.h"
#include "resource.h"
#include "windowstr.h"

#include "xstans/buffer.h"
#include "xstans/scene.h"
#include "xstans/server.h"
#include "xstans/render/xstans_sw_scene.h"

struct xstans_sw_scene_ctx {
    ScreenPtr screen;
};

static pixman_format_code_t
pixmap_to_pixman_format(PixmapPtr pix)
{
    if (!pix)
        return 0;

    switch (pix->drawable.depth) {
    case 32:
        return (pix->drawable.bitsPerPixel == 32) ? PIXMAN_a8r8g8b8 : 0;
    case 24:
        return (pix->drawable.bitsPerPixel == 32) ? PIXMAN_x8r8g8b8 : 0;
    case 30:
        return (pix->drawable.bitsPerPixel == 32) ? PIXMAN_x2r10g10b10 : 0;
    case 16:
        return (pix->drawable.bitsPerPixel == 16) ? PIXMAN_r5g6b5 : 0;
    default:
        return 0;
    }
}

static pixman_image_t *
wrap_pixmap_image(PixmapPtr pix)
{
    if (!pix || !pix->devPrivate.ptr || pix->devKind <= 0)
        return NULL;

    pixman_format_code_t fmt = pixmap_to_pixman_format(pix);
    if (!fmt)
        return NULL;

    return pixman_image_create_bits(fmt,
                                    pix->drawable.width,
                                    pix->drawable.height,
                                    (uint32_t *) pix->devPrivate.ptr,
                                    pix->devKind);
}

static PixmapPtr
lookup_root_wallpaper_pixmap(ScreenPtr screen, PixmapPtr dst_pix)
{
    if (!screen || !screen->root || !serverClient)
        return NULL;

    WindowPtr root = screen->root;
    PixmapPtr pix = NULL;

    /* 1. Prefer desktop wallpaper pixmap advertised via _XROOTPMAP_ID */
    Atom xrootpmap = MakeAtom("_XROOTPMAP_ID", 13, FALSE);
    PropertyPtr prop = NULL;
    if (xrootpmap != BAD_RESOURCE &&
        dixLookupProperty(&prop, root, xrootpmap, serverClient, DixReadAccess) == Success &&
        prop != NULL &&
        prop->type == XA_PIXMAP &&
        prop->format == 32 &&
        prop->size >= 1 &&
        prop->data != NULL) {
        uint32_t pmap_id = *(const uint32_t *) prop->data;
        PixmapPtr p = NULL;
        if (pmap_id != None &&
            dixLookupResourceByType((void **) &p, (XID) pmap_id,
                                    X11_RESTYPE_PIXMAP, serverClient,
                                    DixReadAccess) == Success &&
            p != NULL && p != dst_pix) {
            pix = p;
        }
    }

    /* 2. Fall back to root->background.pixmap */
    if (!pix && root->backgroundState == BackgroundPixmap &&
        root->background.pixmap && root->background.pixmap != dst_pix) {
        pix = root->background.pixmap;
    }

    return pix;
}

static PixmapPtr
lookup_quad_pixmap(ScreenPtr screen,
                   const xstans_compositor_quad_t *q,
                   PixmapPtr dst_pix,
                   WindowPtr *out_win)
{
    if (out_win)
        *out_win = NULL;
    if (!screen || !q || !q->node || !serverClient)
        return NULL;

    WindowPtr pWin = NULL;
    if (q->node->x11_window_id != 0 &&
        dixLookupWindow(&pWin, (XID) q->node->x11_window_id,
                        serverClient, DixReadAccess) == Success &&
        pWin != NULL) {
        if (pWin->drawable.class == InputOnly ||
            pWin->parent != screen->root ||
            pWin->redirectDraw == RedirectDrawNone) {
            return NULL;
        }
        if (out_win)
            *out_win = pWin;
    }

    xstans_buffer_t *buf =
        (q->node->surface && q->node->surface->committed.buffer)
            ? q->node->surface->committed.buffer
            : NULL;

    if (buf && buf->x11_pixmap_id != 0) {
        PixmapPtr p = NULL;
        if (dixLookupResourceByType((void **) &p, (XID) buf->x11_pixmap_id,
                                    X11_RESTYPE_PIXMAP, serverClient,
                                    DixReadAccess) == Success &&
            p != NULL && p != dst_pix) {
            return p;
        }
    }

    if (pWin) {
        PixmapPtr p = (*screen->GetWindowPixmap)(pWin);
        if (p && p != dst_pix)
            return p;
    }
    return NULL;
}

xstans_sw_scene_ctx_t *
xstans_sw_scene_create(ScreenPtr screen)
{
    if (!screen)
        return NULL;

    xstans_sw_scene_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx)
        return NULL;

    ctx->screen = screen;
    return ctx;
}

void
xstans_sw_scene_destroy(xstans_sw_scene_ctx_t *ctx)
{
    free(ctx);
}

bool
xstans_sw_scene_render_pass(xstans_sw_scene_ctx_t *ctx,
                            const xstans_compositor_pass_t *pass,
                            int32_t crtc_x,
                            int32_t crtc_y)
{
    if (!ctx || !ctx->screen || !pass ||
        pass->physical_width == 0 || pass->physical_height == 0) {
        return false;
    }

    PixmapPtr dst_pix = (*ctx->screen->GetScreenPixmap)(ctx->screen);
    if (!dst_pix)
        return false;

    pixman_image_t *dst_img = wrap_pixmap_image(dst_pix);
    if (!dst_img)
        return false;

    pixman_box32_t crtc_box = {
        .x1 = crtc_x,
        .y1 = crtc_y,
        .x2 = crtc_x + (int32_t) pass->physical_width,
        .y2 = crtc_y + (int32_t) pass->physical_height,
    };
    pixman_region32_t crtc_clip;
    pixman_region32_init_rect(&crtc_clip, crtc_box.x1, crtc_box.y1,
                              pass->physical_width, pass->physical_height);
    pixman_image_set_clip_region32(dst_img, &crtc_clip);

    /* 1. Clear CRTC output to opaque black (also serves as session-lock blank) */
    pixman_color_t black = { 0, 0, 0, 0xFFFF };
    pixman_image_t *solid_black = pixman_image_create_solid_fill(&black);
    if (solid_black) {
        pixman_image_composite32(PIXMAN_OP_SRC, solid_black, NULL, dst_img,
                                 0, 0, 0, 0,
                                 crtc_x, crtc_y,
                                 (int32_t) pass->physical_width,
                                 (int32_t) pass->physical_height);
        pixman_image_unref(solid_black);
    }

    /* 2. Composite root wallpaper when unlocked */
    xstans_scene_t *xscene = xstans_server_scene(xstans_server_default());
    if (!xscene || !xscene->session_locked) {
        PixmapPtr wp = lookup_root_wallpaper_pixmap(ctx->screen, dst_pix);
        if (wp) {
            pixman_image_t *wp_img = wrap_pixmap_image(wp);
            if (wp_img) {
                if (wp->drawable.width != pass->physical_width ||
                    wp->drawable.height != pass->physical_height) {
                    pixman_transform_t tf;
                    pixman_transform_init_scale(
                        &tf,
                        pixman_double_to_fixed((double) wp->drawable.width /
                                               (double) pass->physical_width),
                        pixman_double_to_fixed((double) wp->drawable.height /
                                               (double) pass->physical_height));
                    pixman_image_set_transform(wp_img, &tf);
                    pixman_image_set_filter(wp_img, PIXMAN_FILTER_BILINEAR, NULL, 0);
                }
                pixman_image_composite32(PIXMAN_OP_SRC, wp_img, NULL, dst_img,
                                         0, 0, 0, 0,
                                         crtc_x, crtc_y,
                                         (int32_t) pass->physical_width,
                                         (int32_t) pass->physical_height);
                pixman_image_unref(wp_img);
            }
        }
    }

    /* 3. Composite all non-offloaded visible quads bottom-to-top */
    for (size_t i = 0; i < pass->num_quads; i++) {
        const xstans_compositor_quad_t *q = &pass->quads[i];
        if (!q->node || q->dst_width == 0 || q->dst_height == 0)
            continue;

        WindowPtr pWin = NULL;
        PixmapPtr src_pix = lookup_quad_pixmap(ctx->screen, q, dst_pix, &pWin);
        if (!src_pix)
            continue;

        pixman_image_t *src_img = wrap_pixmap_image(src_pix);
        if (!src_img)
            continue;

        double src_x0 = (double) q->u0 * (double) src_pix->drawable.width;
        double src_y0 = (double) q->v0 * (double) src_pix->drawable.height;
        double src_w = (double) (q->u1 - q->u0) * (double) src_pix->drawable.width;
        double src_h = (double) (q->v1 - q->v0) * (double) src_pix->drawable.height;
        if (src_w <= 0.0 || src_h <= 0.0) {
            pixman_image_unref(src_img);
            continue;
        }

        bool needs_tf = (src_x0 != 0.0 || src_y0 != 0.0 ||
                         src_w != (double) q->dst_width ||
                         src_h != (double) q->dst_height);
        if (needs_tf) {
            pixman_transform_t tf;
            pixman_transform_init_identity(&tf);
            tf.matrix[0][0] = pixman_double_to_fixed(src_w / (double) q->dst_width);
            tf.matrix[0][2] = pixman_double_to_fixed(src_x0);
            tf.matrix[1][1] = pixman_double_to_fixed(src_h / (double) q->dst_height);
            tf.matrix[1][2] = pixman_double_to_fixed(src_y0);
            pixman_image_set_transform(src_img, &tf);
            pixman_image_set_filter(src_img,
                                    q->needs_linear_filter
                                        ? PIXMAN_FILTER_BILINEAR
                                        : PIXMAN_FILTER_NEAREST,
                                    NULL, 0);
        }

        int32_t dx = crtc_x + q->dst_x;
        int32_t dy = crtc_y + q->dst_y;

        /* Apply XShape boundingShape clip if present, intersected with CRTC clip */
        pixman_region32_t quad_clip;
        bool custom_clip = false;
        if (pWin && pWin->optional && pWin->optional->boundingShape) {
            RegionPtr shape = pWin->optional->boundingShape;
            int nboxes = RegionNumRects(shape);
            BoxPtr boxes = RegionRects(shape);
            if (nboxes <= 0) {
                pixman_image_unref(src_img);
                continue;
            }
            pixman_region32_init(&quad_clip);
            double sx_scale = (q->node->logical_width > 0)
                ? ((double) q->dst_width / (double) q->node->logical_width) : 1.0;
            double sy_scale = (q->node->logical_height > 0)
                ? ((double) q->dst_height / (double) q->node->logical_height) : 1.0;
            double win_bw = (double) wBorderWidth(pWin);
            for (int bi = 0; bi < nboxes; bi++) {
                int32_t bx = dx + (int32_t) ((win_bw + (double) boxes[bi].x1) * sx_scale);
                int32_t by = dy + (int32_t) ((win_bw + (double) boxes[bi].y1) * sy_scale);
                uint32_t bw = (uint32_t) ((double) (boxes[bi].x2 - boxes[bi].x1) * sx_scale + 0.5);
                uint32_t bh = (uint32_t) ((double) (boxes[bi].y2 - boxes[bi].y1) * sy_scale + 0.5);
                if (bw > 0 && bh > 0)
                    pixman_region32_union_rect(&quad_clip, &quad_clip, bx, by, bw, bh);
            }
            pixman_region32_intersect(&quad_clip, &quad_clip, &crtc_clip);
            pixman_image_set_clip_region32(dst_img, &quad_clip);
            custom_clip = true;
        }

        bool use_blend = (q->alpha_u16 < 0xFFFFu) ||
                         (pWin ? (pWin->drawable.depth == 32) : q->has_alpha_blend);
        pixman_image_t *mask_img = NULL;
        if (q->alpha_u16 < 0xFFFFu) {
            pixman_color_t ac = { 0, 0, 0, q->alpha_u16 };
            mask_img = pixman_image_create_solid_fill(&ac);
        }

        pixman_image_composite32(use_blend ? PIXMAN_OP_OVER : PIXMAN_OP_SRC,
                                 src_img, mask_img, dst_img,
                                 0, 0, 0, 0,
                                 dx, dy,
                                 (int32_t) q->dst_width,
                                 (int32_t) q->dst_height);

        if (mask_img)
            pixman_image_unref(mask_img);
        if (custom_clip) {
            pixman_image_set_clip_region32(dst_img, &crtc_clip);
            pixman_region32_fini(&quad_clip);
        }
        pixman_image_unref(src_img);

        if (q->node->surface && q->node->surface->committed.buffer)
            xstans_buffer_signal_release(q->node->surface->committed.buffer);
    }

    pixman_region32_fini(&crtc_clip);
    pixman_image_unref(dst_img);

    /* Notify modesetting shadow/dirtyfb layers that screenPixmap changed */
    BoxRec dbox = {
        .x1 = (short) crtc_x,
        .y1 = (short) crtc_y,
        .x2 = (short) (crtc_x + (int32_t) pass->physical_width),
        .y2 = (short) (crtc_y + (int32_t) pass->physical_height),
    };
    RegionRec dreg;
    RegionInit(&dreg, &dbox, 1);
    DamageRegionAppend(&dst_pix->drawable, &dreg);
    DamageRegionProcessPending(&dst_pix->drawable);
    RegionUninit(&dreg);

    return true;
}
