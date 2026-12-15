/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 Native Scene Compositor core (ADR-005 / ADR-006, Phase 7 Wave 7B).
 * Compiled strictly against xstans_public_inc inside xstans-render.
 */
#include <string.h>

#include "xstans/compositor.h"

static uint64_t
refresh_mhz_to_ns(uint32_t refresh_mhz)
{
    if (refresh_mhz == 0u)
        refresh_mhz = 60000u;
    return 1000000000000ULL / (uint64_t) refresh_mhz;
}

static int32_t
scale_coord_logical_to_physical(int32_t logical_offset, uint32_t scale_120)
{
    if (!xstans_scale_120_valid(scale_120))
        return logical_offset;
    int64_t num = (int64_t) logical_offset * (int64_t) scale_120;
    if (num >= 0)
        return (int32_t) ((num + (int64_t) (XSTANS_SCALE_DENOM / 2u)) / (int64_t) XSTANS_SCALE_DENOM);
    return (int32_t) ((num - (int64_t) (XSTANS_SCALE_DENOM / 2u)) / (int64_t) XSTANS_SCALE_DENOM);
}

static bool
colors_differ(const xstans_color_state_t *src, const xstans_color_state_t *dst)
{
    if (!src || !dst)
        return false;
    return src->hdr_enabled != dst->hdr_enabled ||
           src->primaries != dst->primaries ||
           src->transfer != dst->transfer;
}

void
xstans_compositor_init(xstans_compositor_t *comp)
{
    if (!comp)
        return;
    memset(comp, 0, sizeof(*comp));
}

void
xstans_compositor_set_feedback_cb(xstans_compositor_t *comp,
                                  xstans_compositor_feedback_fn fn,
                                  void *user_data)
{
    if (!comp)
        return;
    comp->on_feedback = fn;
    comp->feedback_user_data = user_data;
}

bool
xstans_compositor_configure_crtc(xstans_compositor_t *comp,
                                 size_t crtc_idx,
                                 uint32_t crtc_id,
                                 uint32_t output_id,
                                 uint32_t refresh_mhz,
                                 bool vrr_active)
{
    if (!comp || crtc_idx >= XSTANS_MAX_CRTCS)
        return false;

    xstans_crtc_clock_t *clk = &comp->clocks[crtc_idx];
    clk->crtc_id = crtc_id;
    clk->output_id = output_id;
    clk->refresh_mhz = refresh_mhz ? refresh_mhz : 60000u;
    clk->refresh_ns = refresh_mhz_to_ns(clk->refresh_mhz);
    clk->vrr_active = vrr_active;
    clk->configured = true;
    if (crtc_idx + 1u > comp->num_clocks)
        comp->num_clocks = crtc_idx + 1u;
    return true;
}

void
xstans_compositor_mark_crtc_dirty(xstans_compositor_t *comp, size_t crtc_idx)
{
    if (!comp || crtc_idx >= XSTANS_MAX_CRTCS)
        return;
    comp->clocks[crtc_idx].damage_dirty = true;
}

bool
xstans_compositor_crtc_due(const xstans_compositor_t *comp,
                           size_t crtc_idx,
                           uint64_t now_ns)
{
    if (!comp || crtc_idx >= XSTANS_MAX_CRTCS)
        return false;
    const xstans_crtc_clock_t *clk = &comp->clocks[crtc_idx];
    if (!clk->configured || !clk->damage_dirty || clk->flip_in_flight)
        return false;
    if (clk->vrr_active || clk->last_present_ns == 0u)
        return true;
    return now_ns >= clk->next_deadline_ns;
}

void
xstans_compositor_mark_flip_submitted(xstans_compositor_t *comp, size_t crtc_idx)
{
    if (!comp || crtc_idx >= XSTANS_MAX_CRTCS)
        return;
    comp->clocks[crtc_idx].flip_in_flight = true;
}

void
xstans_compositor_abort_flip(xstans_compositor_t *comp, size_t crtc_idx)
{
    if (!comp || crtc_idx >= XSTANS_MAX_CRTCS)
        return;
    comp->clocks[crtc_idx].flip_in_flight = false;
    comp->clocks[crtc_idx].damage_dirty = true;
}

bool
xstans_compositor_compute_quad(const xstans_scene_node_t *node,
                               const xstans_output_t *output,
                               xstans_compositor_quad_t *out_quad)
{
    if (!node || !output || !out_quad)
        return false;
    if (node->logical_width == 0u || node->logical_height == 0u)
        return false;

    memset(out_quad, 0, sizeof(*out_quad));
    out_quad->node = (xstans_scene_node_t *) node;
    out_quad->surface = node->surface;
    out_quad->buffer = (node->surface) ? node->surface->committed.buffer : NULL;

    uint32_t out_scale = xstans_scale_120_valid(output->scale_120)
                             ? output->scale_120
                             : XSTANS_SCALE_DENOM;

    int32_t rel_x = node->logical_x - output->logical_x;
    int32_t rel_y = node->logical_y - output->logical_y;

    out_quad->dst_x = scale_coord_logical_to_physical(rel_x, out_scale);
    out_quad->dst_y = scale_coord_logical_to_physical(rel_y, out_scale);
    out_quad->dst_width = xstans_scale_logical_to_physical(node->logical_width, out_scale);
    out_quad->dst_height = xstans_scale_logical_to_physical(node->logical_height, out_scale);

    uint32_t buf_w = out_quad->buffer ? out_quad->buffer->width
                                      : (node->surface && node->surface->buffer_width > 0
                                             ? node->surface->buffer_width
                                             : node->logical_width);
    uint32_t buf_h = out_quad->buffer ? out_quad->buffer->height
                                      : (node->surface && node->surface->buffer_height > 0
                                             ? node->surface->buffer_height
                                             : node->logical_height);

    float src_w_px = (float) buf_w;
    float src_h_px = (float) buf_h;
    out_quad->u0 = 0.0f;
    out_quad->v0 = 0.0f;
    out_quad->u1 = 1.0f;
    out_quad->v1 = 1.0f;

    if (node->surface && node->surface->committed.has_src_rect && buf_w > 0 && buf_h > 0) {
        const xstans_rect_fp16_t *sr = &node->surface->committed.src_rect;
        float sx = (float) sr->x / 65536.0f;
        float sy = (float) sr->y / 65536.0f;
        src_w_px = (float) sr->width / 65536.0f;
        src_h_px = (float) sr->height / 65536.0f;
        out_quad->u0 = sx / (float) buf_w;
        out_quad->v0 = sy / (float) buf_h;
        out_quad->u1 = (sx + src_w_px) / (float) buf_w;
        out_quad->v1 = (sy + src_h_px) / (float) buf_h;
    }

    out_quad->transform = node->surface ? node->surface->committed.transform
                                        : XSTANS_TRANSFORM_NORMAL;
    out_quad->alpha_u16 = node->surface ? node->surface->committed.alpha_u16 : 0xFFFFu;

    /* 1:1 pixel match (e.g. native 1.50x buffer on 1.50x output) uses crisp
     * nearest sampling; mismatched buffer/physical sizes (e.g. legacy 1.0x app
     * on 1.50x output) use linear resampling. */
    bool exact_1to1 = (out_quad->transform == XSTANS_TRANSFORM_NORMAL) &&
                      (src_w_px == (float) out_quad->dst_width) &&
                      (src_h_px == (float) out_quad->dst_height);
    out_quad->needs_linear_filter = !exact_1to1;

    if (node->surface) {
        out_quad->src_color = node->surface->committed.color;
    } else {
        out_quad->src_color = xstans_color_state_srgb();
    }
    out_quad->dst_color = output->color;
    out_quad->needs_color_transform = colors_differ(&out_quad->src_color, &out_quad->dst_color);

    bool opaque_full = node->surface &&
                       xstans_surface_is_opaque_full(node->surface,
                                                     node->logical_width,
                                                     node->logical_height);
    out_quad->has_alpha_blend = (out_quad->alpha_u16 < 0xFFFFu) || !opaque_full;
    return true;
}

static const xstans_output_t *
find_output_for_node(const xstans_scene_node_t *node,
                     const xstans_output_t *outputs,
                     size_t num_outputs)
{
    if (!node || !outputs || num_outputs == 0)
        return NULL;

    int64_t cx = (int64_t) node->logical_x + (int64_t) (node->logical_width / 2u);
    int64_t cy = (int64_t) node->logical_y + (int64_t) (node->logical_height / 2u);

    for (size_t i = 0; i < num_outputs; i++) {
        const xstans_output_t *o = &outputs[i];
        if (!o->connected || o->logical_width == 0 || o->logical_height == 0)
            continue;
        if (cx >= (int64_t) o->logical_x &&
            cx < (int64_t) o->logical_x + (int64_t) o->logical_width &&
            cy >= (int64_t) o->logical_y &&
            cy < (int64_t) o->logical_y + (int64_t) o->logical_height) {
            return o;
        }
    }

    int64_t nx1 = (int64_t) node->logical_x;
    int64_t ny1 = (int64_t) node->logical_y;
    int64_t nx2 = nx1 + (int64_t) node->logical_width;
    int64_t ny2 = ny1 + (int64_t) node->logical_height;

    for (size_t i = 0; i < num_outputs; i++) {
        const xstans_output_t *o = &outputs[i];
        if (!o->connected || o->logical_width == 0 || o->logical_height == 0)
            continue;
        int64_t ox1 = (int64_t) o->logical_x;
        int64_t oy1 = (int64_t) o->logical_y;
        int64_t ox2 = ox1 + (int64_t) o->logical_width;
        int64_t oy2 = oy1 + (int64_t) o->logical_height;
        if (nx1 < ox2 && nx2 > ox1 && ny1 < oy2 && ny2 > oy1)
            return o;
    }

    return &outputs[0];
}

bool
xstans_compositor_node_visual_rect(const xstans_scene_node_t *node,
                                   const xstans_output_t *outputs,
                                   size_t num_outputs,
                                   int32_t *out_vis_x,
                                   int32_t *out_vis_y,
                                   uint32_t *out_vis_w,
                                   uint32_t *out_vis_h)
{
    if (!node || node->logical_width == 0u || node->logical_height == 0u)
        return false;

    const xstans_output_t *out = find_output_for_node(node, outputs, num_outputs);
    uint32_t out_scale = (out && xstans_scale_120_valid(out->scale_120))
                             ? out->scale_120
                             : XSTANS_SCALE_DENOM;

    int32_t origin_x = out ? out->logical_x : 0;
    int32_t origin_y = out ? out->logical_y : 0;
    int32_t rel_x = node->logical_x - origin_x;
    int32_t rel_y = node->logical_y - origin_y;

    if (out_vis_x)
        *out_vis_x = origin_x + scale_coord_logical_to_physical(rel_x, out_scale);
    if (out_vis_y)
        *out_vis_y = origin_y + scale_coord_logical_to_physical(rel_y, out_scale);
    if (out_vis_w)
        *out_vis_w = xstans_scale_logical_to_physical(node->logical_width, out_scale);
    if (out_vis_h)
        *out_vis_h = xstans_scale_logical_to_physical(node->logical_height, out_scale);
    return true;
}

bool
xstans_compositor_map_input_to_window(const xstans_scene_node_t *node,
                                      const xstans_output_t *outputs,
                                      size_t num_outputs,
                                      uint32_t client_w,
                                      uint32_t client_h,
                                      double root_x,
                                      double root_y,
                                      double *out_event_x,
                                      double *out_event_y)
{
    if (!node || !out_event_x || !out_event_y || client_w == 0u || client_h == 0u)
        return false;

    int32_t vis_x = 0, vis_y = 0;
    uint32_t vis_w = 0, vis_h = 0;
    if (!xstans_compositor_node_visual_rect(node, outputs, num_outputs,
                                            &vis_x, &vis_y, &vis_w, &vis_h) ||
        vis_w == 0u || vis_h == 0u) {
        return false;
    }

    /* Fast identity path: 1.00x output & unscaled window */
    if (vis_w == client_w && vis_h == client_h &&
        vis_x == node->logical_x && vis_y == node->logical_y) {
        return false;
    }

    *out_event_x = (root_x - (double) vis_x) * ((double) client_w / (double) vis_w);
    *out_event_y = (root_y - (double) vis_y) * ((double) client_h / (double) vis_h);
    return true;
}

uint32_t
xstans_compositor_select_scanout_fourcc(const xstans_gpu_t *gpu,
                                        uint32_t pipe_index,
                                        const xstans_output_t *output)
{
    if (!gpu || !output || !output->color.hdr_enabled)
        return XSTANS_FORMAT_XRGB8888;

    bool supports_fp16 = false;
    bool supports_10bit = false;

    for (size_t i = 0; i < gpu->num_planes; i++) {
        const xstans_plane_t *p = &gpu->planes[i];
        if (p->type != XSTANS_PLANE_PRIMARY)
            continue;
        if ((p->possible_crtcs & (1u << pipe_index)) == 0u)
            continue;
        for (size_t f = 0; f < p->num_formats; f++) {
            if (p->formats[f].fourcc == XSTANS_FORMAT_ABGR16161616F)
                supports_fp16 = true;
            else if (p->formats[f].fourcc == XSTANS_FORMAT_XRGB2101010)
                supports_10bit = true;
        }
    }

    /* Prefer 10-bit XRGB2101010 for standard PQ/HLG HDR10 scanout, falling back
     * to FP16 ABGR16161616F if only FP16 is exposed, else XRGB8888. */
    if (supports_10bit)
        return XSTANS_FORMAT_XRGB2101010;
    if (supports_fp16)
        return XSTANS_FORMAT_ABGR16161616F;
    return XSTANS_FORMAT_XRGB8888;
}

static bool
node_offloaded_to_hw_plane(const xstans_gpu_plan_t *plan,
                           uint32_t crtc_id,
                           const xstans_scene_node_t *node)
{
    if (!plan || !node)
        return false;
    for (size_t i = 0; i < plan->num_assignments; i++) {
        const xstans_plane_assignment_t *as = &plan->assignments[i];
        if (!as->active || as->crtc_id != crtc_id)
            continue;
        if ((as->is_overlay || as->is_cursor) && as->node == node)
            return true;
    }
    return false;
}

bool
xstans_compositor_build_gpu_pass(const xstans_gpu_t *gpu,
                                 const xstans_gpu_plan_t *plan,
                                 const xstans_scene_t *scene,
                                 const xstans_output_t *output,
                                 size_t output_idx,
                                 size_t crtc_plan_idx,
                                 xstans_compositor_pass_t *out_pass)
{
    if (!plan || !scene || !output || !out_pass)
        return false;
    if (crtc_plan_idx >= plan->num_crtcs)
        return false;

    const xstans_crtc_plan_t *cp = &plan->crtcs[crtc_plan_idx];
    memset(out_pass, 0, sizeof(*out_pass));
    out_pass->crtc_id = cp->crtc_id;
    out_pass->output_id = output->id;
    out_pass->physical_width = output->physical_width;
    out_pass->physical_height = output->physical_height;
    out_pass->output_hdr = output->color.hdr_enabled;
    out_pass->output_color = output->color;
    out_pass->scanout_fourcc =
        xstans_compositor_select_scanout_fourcc(gpu, cp->pipe_index, output);

    if (!cp->needs_gpu_composite) {
        out_pass->skip_gpu_composite = true;
        return true;
    }

    xstans_scene_node_t *vis[XSTANS_COMPOSITOR_MAX_QUADS];
    size_t nvis = xstans_scene_collect_visible_for_output(scene, output_idx,
                                                          vis, XSTANS_COMPOSITOR_MAX_QUADS);
    for (size_t i = 0; i < nvis && out_pass->num_quads < XSTANS_COMPOSITOR_MAX_QUADS; i++) {
        if (node_offloaded_to_hw_plane(plan, cp->crtc_id, vis[i]))
            continue;
        xstans_compositor_quad_t q;
        if (!xstans_compositor_compute_quad(vis[i], output, &q))
            continue;
        if (q.needs_color_transform || out_pass->output_hdr)
            out_pass->needs_linear_working_fbo = true;
        out_pass->quads[out_pass->num_quads++] = q;
    }

    return true;
}

void
xstans_compositor_on_crtc_presented(xstans_compositor_t *comp,
                                    size_t crtc_idx,
                                    uint64_t presented_ns,
                                    const xstans_gpu_plan_t *plan,
                                    const xstans_compositor_pass_t *pass)
{
    if (!comp || crtc_idx >= XSTANS_MAX_CRTCS)
        return;

    xstans_crtc_clock_t *clk = &comp->clocks[crtc_idx];
    clk->flip_in_flight = false;
    clk->damage_dirty = false;
    clk->last_present_ns = presented_ns;
    clk->next_deadline_ns = presented_ns + clk->refresh_ns;
    clk->frame_seq++;

    if (!comp->on_feedback)
        return;

    uint32_t refresh_ns_32 = (clk->refresh_ns > UINT32_MAX)
                                 ? UINT32_MAX
                                 : (uint32_t) clk->refresh_ns;
    uint32_t seq_lo = (uint32_t) (clk->frame_seq & 0xFFFFFFFFu);

    uint32_t crtc_common_flags = 0u;
    if (plan) {
        for (size_t c = 0; c < plan->num_crtcs; c++) {
            if (plan->crtcs[c].crtc_id != clk->crtc_id)
                continue;
            if (plan->crtcs[c].vrr_requested || clk->vrr_active)
                crtc_common_flags |= XSTANS_PRESENT_FLAG_VRR;
            if (plan->crtcs[c].async_flip_requested)
                crtc_common_flags |= XSTANS_PRESENT_FLAG_TEARING;
            break;
        }

        /* Emit feedback for direct-scanout and hardware-overlay nodes */
        for (size_t i = 0; i < plan->num_assignments; i++) {
            const xstans_plane_assignment_t *as = &plan->assignments[i];
            if (!as->active || as->crtc_id != clk->crtc_id || !as->node)
                continue;
            if (as->node->x11_window_id == 0u)
                continue;
            uint32_t flags = crtc_common_flags;
            if (as->is_direct_scanout)
                flags |= XSTANS_PRESENT_FLAG_DIRECT_SCANOUT;
            else if (as->is_overlay)
                flags |= XSTANS_PRESENT_FLAG_OVERLAY;
            else
                continue;

            comp->on_feedback(as->node->x11_window_id, clk->output_id,
                              presented_ns, refresh_ns_32, seq_lo, flags,
                              comp->feedback_user_data);
        }
    }

    /* Emit feedback for GPU-composited nodes */
    if (pass && !pass->skip_gpu_composite) {
        for (size_t i = 0; i < pass->num_quads; i++) {
            const xstans_scene_node_t *n = pass->quads[i].node;
            if (!n || n->x11_window_id == 0u)
                continue;
            uint32_t flags = crtc_common_flags | XSTANS_PRESENT_FLAG_GPU_COMPOSED;
            comp->on_feedback(n->x11_window_id, clk->output_id,
                              presented_ns, refresh_ns_32, seq_lo, flags,
                              comp->feedback_user_data);
        }
    }
}
