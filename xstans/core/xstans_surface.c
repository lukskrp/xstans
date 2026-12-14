/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 double-buffered xstans_surface_t implementation (ADR-006, Wave 6C).
 * Compiled strictly against xstans_public_inc.
 */
#include <string.h>

#include "xstans/surface.h"

static void
surface_state_init_defaults(xstans_surface_state_t *st)
{
    memset(st, 0, sizeof(*st));
    st->scale_120 = XSTANS_SCALE_DENOM;
    st->transform = XSTANS_TRANSFORM_NORMAL;
    st->alpha_u16 = 0xFFFFu;
    st->color.primaries = XSTANS_PRIMARIES_SRGB;
    st->color.transfer = XSTANS_TRANSFER_SRGB;
    st->color.tonemap = XSTANS_TONEMAP_CLIP;
    st->color.min_luminance_nits = 0.2f;
    st->color.max_luminance_nits = 80.0f;
    st->color.reference_white_nits = 80.0f;
    st->color.hdr_enabled = false;
    st->tearing_pref = XSTANS_TEARING_AUTO;
}

static xstans_rect_t
rect_union(xstans_rect_t a, xstans_rect_t b)
{
    int64_t ax2 = (int64_t) a.x + (int64_t) a.width;
    int64_t ay2 = (int64_t) a.y + (int64_t) a.height;
    int64_t bx2 = (int64_t) b.x + (int64_t) b.width;
    int64_t by2 = (int64_t) b.y + (int64_t) b.height;

    int32_t x1 = a.x < b.x ? a.x : b.x;
    int32_t y1 = a.y < b.y ? a.y : b.y;
    int64_t x2 = ax2 > bx2 ? ax2 : bx2;
    int64_t y2 = ay2 > by2 ? ay2 : by2;

    xstans_rect_t out = {
        .x = x1,
        .y = y1,
        .width = (x2 > x1) ? (uint32_t) (x2 - x1) : 0u,
        .height = (y2 > y1) ? (uint32_t) (y2 - y1) : 0u,
    };
    return out;
}

void
xstans_surface_init(xstans_surface_t *surf, uint64_t id, uint32_t owner_client_id)
{
    if (!surf)
        return;

    memset(surf, 0, sizeof(*surf));
    surf->id = id;
    surf->owner_client_id = owner_client_id;
    surf->scale = 1.0;
    surface_state_init_defaults(&surf->pending);
    surface_state_init_defaults(&surf->committed);
    surf->color_state = &surf->committed.color;
}

void
xstans_surface_fini(xstans_surface_t *surf)
{
    if (!surf)
        return;

    if (surf->pending.buffer) {
        xstans_buffer_unref(surf->pending.buffer);
        surf->pending.buffer = NULL;
    }
    if (surf->committed.buffer) {
        xstans_buffer_unref(surf->committed.buffer);
        surf->committed.buffer = NULL;
    }
    surf->color_state = NULL;
}

void
xstans_surface_set_geometry(xstans_surface_t *surf,
                            int32_t x, int32_t y,
                            uint32_t logical_w, uint32_t logical_h,
                            uint32_t buffer_w, uint32_t buffer_h)
{
    if (!surf)
        return;

    surf->x = x;
    surf->y = y;
    surf->logical_width = logical_w;
    surf->logical_height = logical_h;
    surf->buffer_width = buffer_w;
    surf->buffer_height = buffer_h;
    surf->pending.dst_width = logical_w;
    surf->pending.dst_height = logical_h;
    surf->committed.dst_width = logical_w;
    surf->committed.dst_height = logical_h;
}

void
xstans_surface_set_scale(xstans_surface_t *surf, double scale)
{
    if (!surf)
        return;
    surf->scale = (scale > 0.0) ? scale : 1.0;
    uint32_t s120 = (uint32_t) (surf->scale * (double) XSTANS_SCALE_DENOM + 0.5);
    if (xstans_scale_120_valid(s120)) {
        surf->pending.scale_120 = s120;
        surf->committed.scale_120 = s120;
    }
}

double
xstans_surface_scale(const xstans_surface_t *surf)
{
    return (surf && surf->scale > 0.0) ? surf->scale : 1.0;
}

void
xstans_surface_attach_buffer(xstans_surface_t *surf, xstans_buffer_t *buf)
{
    if (!surf)
        return;

    if (buf)
        xstans_buffer_ref(buf);
    if (surf->pending.buffer)
        xstans_buffer_unref(surf->pending.buffer);
    surf->pending.buffer = buf;
}

bool
xstans_surface_set_viewport(xstans_surface_t *surf,
                            const xstans_rect_fp16_t *src_rect,
                            uint32_t dst_width,
                            uint32_t dst_height,
                            uint32_t scale_120,
                            xstans_transform_t transform)
{
    if (!surf || !xstans_scale_120_valid(scale_120))
        return false;

    if (src_rect) {
        surf->pending.has_src_rect = true;
        surf->pending.src_rect = *src_rect;
    } else {
        surf->pending.has_src_rect = false;
        memset(&surf->pending.src_rect, 0, sizeof(surf->pending.src_rect));
    }
    surf->pending.dst_width = dst_width;
    surf->pending.dst_height = dst_height;
    surf->pending.scale_120 = scale_120;
    surf->pending.transform = transform;
    return true;
}

void
xstans_surface_add_damage(xstans_surface_t *surf, xstans_rect_t rect)
{
    if (!surf || rect.width == 0 || rect.height == 0)
        return;

    if (surf->pending.num_damage < XSTANS_SURFACE_MAX_DAMAGE) {
        surf->pending.damage[surf->pending.num_damage++] = rect;
    } else {
        /* Coalesce into bounding box at slot 0 when damage list saturates */
        xstans_rect_t bbox = surf->pending.damage[0];
        for (size_t i = 1; i < surf->pending.num_damage; i++)
            bbox = rect_union(bbox, surf->pending.damage[i]);
        bbox = rect_union(bbox, rect);
        surf->pending.damage[0] = bbox;
        surf->pending.num_damage = 1u;
    }
}

void
xstans_surface_set_opaque_rect(xstans_surface_t *surf,
                               bool has_opaque,
                               xstans_rect_t rect)
{
    if (!surf)
        return;

    surf->pending.has_opaque_rect = has_opaque;
    if (has_opaque)
        surf->pending.opaque_rect = rect;
    else
        memset(&surf->pending.opaque_rect, 0, sizeof(surf->pending.opaque_rect));
}

void
xstans_surface_set_alpha(xstans_surface_t *surf, uint16_t alpha_u16)
{
    if (!surf)
        return;
    surf->pending.alpha_u16 = alpha_u16;
}

void
xstans_surface_set_color(xstans_surface_t *surf, const xstans_color_state_t *color)
{
    if (!surf || !color)
        return;
    surf->pending.color = *color;
}

void
xstans_surface_set_presentation(xstans_surface_t *surf,
                                xstans_tearing_pref_t tearing_pref,
                                bool vrr_hint,
                                bool idle_inhibit)
{
    if (!surf)
        return;
    surf->pending.tearing_pref = tearing_pref;
    surf->pending.vrr_hint = vrr_hint;
    surf->pending.idle_inhibit = idle_inhibit;
}

uint64_t
xstans_surface_commit(xstans_surface_t *surf)
{
    if (!surf)
        return 0;

    xstans_buffer_t *old_committed = surf->committed.buffer;
    xstans_buffer_t *new_buf = surf->pending.buffer;
    if (new_buf)
        xstans_buffer_ref(new_buf);

    surf->committed = surf->pending;
    surf->committed.buffer = new_buf;
    surf->commit_count++;
    surf->committed.serial = surf->commit_count;

    if (old_committed)
        xstans_buffer_unref(old_committed);

    /* Clear pending damage after promoting to committed snapshot */
    surf->pending.num_damage = 0;

    /* Sync legacy mirror fields */
    surf->scale = (double) surf->committed.scale_120 / (double) XSTANS_SCALE_DENOM;
    if (surf->committed.buffer) {
        surf->buffer_width = surf->committed.buffer->width;
        surf->buffer_height = surf->committed.buffer->height;
    }
    if (surf->committed.dst_width > 0 && surf->committed.dst_height > 0) {
        surf->logical_width = surf->committed.dst_width;
        surf->logical_height = surf->committed.dst_height;
    } else if (surf->buffer_width > 0 && surf->buffer_height > 0) {
        surf->logical_width =
            xstans_scale_physical_to_logical(surf->buffer_width, surf->committed.scale_120);
        surf->logical_height =
            xstans_scale_physical_to_logical(surf->buffer_height, surf->committed.scale_120);
    }
    surf->color_state = &surf->committed.color;
    return surf->commit_count;
}

bool
xstans_surface_is_opaque_full(const xstans_surface_t *surf,
                              uint32_t width,
                              uint32_t height)
{
    if (!surf || width == 0 || height == 0)
        return false;
    if (surf->committed.alpha_u16 != 0xFFFFu)
        return false;
    if (!surf->committed.has_opaque_rect)
        return false;
    const xstans_rect_t *r = &surf->committed.opaque_rect;
    return r->x <= 0 && r->y <= 0 &&
           (int64_t) r->x + (int64_t) r->width >= (int64_t) width &&
           (int64_t) r->y + (int64_t) r->height >= (int64_t) height;
}
