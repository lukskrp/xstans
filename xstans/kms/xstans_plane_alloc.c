/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 DRM-device-level Global Atomic Plane Allocator (ADR-005 / ADR-006,
 * Phase 6 Wave 6D). Compiled strictly against xstans_public_inc.
 */
#include <string.h>
#include <unistd.h>

#include "xstans/plane_alloc.h"

static bool
is_yuv_video_format(uint32_t fourcc)
{
    return fourcc == XSTANS_FORMAT_NV12 || fourcc == XSTANS_FORMAT_P010;
}

static bool
surface_color_matches_output(const xstans_surface_t *surf,
                             const xstans_output_t *out)
{
    if (!surf || !out)
        return true;

    const xstans_color_state_t *sc = &surf->committed.color;
    const xstans_color_state_t *oc = &out->color;

    if (sc->hdr_enabled != oc->hdr_enabled)
        return false;
    if (sc->primaries != oc->primaries || sc->transfer != oc->transfer)
        return false;
    return true;
}

static uint32_t
transform_to_rot_bit(xstans_transform_t t)
{
    /* Matches Linux DRM_MODE_ROTATE_* / DRM_MODE_REFLECT_* bit layout */
    switch (t) {
    case XSTANS_TRANSFORM_NORMAL:      return 1u << 0;
    case XSTANS_TRANSFORM_ROT_90:      return 1u << 1;
    case XSTANS_TRANSFORM_ROT_180:     return 1u << 2;
    case XSTANS_TRANSFORM_ROT_270:     return 1u << 3;
    case XSTANS_TRANSFORM_FLIPPED:     return (1u << 4) | (1u << 0);
    case XSTANS_TRANSFORM_FLIPPED_90:  return (1u << 4) | (1u << 1);
    case XSTANS_TRANSFORM_FLIPPED_180: return (1u << 4) | (1u << 2);
    case XSTANS_TRANSFORM_FLIPPED_270: return (1u << 4) | (1u << 3);
    default:                           return 0u;
    }
}

static xstans_rect_fp16_t
node_src_rect(const xstans_scene_node_t *node, const xstans_buffer_t *buf)
{
    if (node && node->surface && node->surface->committed.has_src_rect)
        return node->surface->committed.src_rect;

    xstans_rect_fp16_t full = {
        .x = 0u,
        .y = 0u,
        .width = buf ? (buf->width << 16) : 0u,
        .height = buf ? (buf->height << 16) : 0u,
    };
    return full;
}

static xstans_rect_t
node_dst_rect_in_output(const xstans_scene_node_t *node,
                        const xstans_output_t *out)
{
    xstans_rect_t dst = {
        .x = node->logical_x - (out ? out->logical_x : 0),
        .y = node->logical_y - (out ? out->logical_y : 0),
        .width = node->logical_width,
        .height = node->logical_height,
    };
    return dst;
}

static bool
plane_has_explicit_format_modifier(const xstans_plane_t *plane,
                                   uint32_t fourcc, uint64_t modifier)
{
    if (!plane || fourcc == 0)
        return false;
    for (size_t i = 0; i < plane->num_formats; i++) {
        if (plane->formats[i].fourcc == fourcc &&
            plane->formats[i].modifier == modifier)
            return true;
    }
    return false;
}

static bool
plane_can_display_node(const xstans_gpu_t *gpu,
                       const xstans_plane_t *plane,
                       uint32_t pipe_index,
                       const xstans_scene_node_t *node,
                       const xstans_output_t *out,
                       const xstans_buffer_t *buf)
{
    if (!gpu || !plane || !buf)
        return false;
    if ((plane->possible_crtcs & (1u << pipe_index)) == 0u)
        return false;

    /* Cross-GPU PRIME safety (Phase 11 Wave 11B): never scan out a foreign-GPU
     * buffer directly onto this GPU's hardware plane unless the buffer is linear
     * and the plane explicitly advertises (fourcc, LINEAR) in IN_FORMATS.
     * Tiled cross-GPU buffers (e.g. NVIDIA dGPU -> Intel/AMD iGPU) route cleanly
     * through Glamor DMA-BUF import + GPU composite. */
    if (buf->origin_gpu_id != XSTANS_GPU_ID_ANY &&
        buf->origin_gpu_id != gpu->gpu_id) {
        if (buf->modifier != XSTANS_FORMAT_MOD_LINEAR)
            return false;
        if (!plane_has_explicit_format_modifier(plane, buf->fourcc, XSTANS_FORMAT_MOD_LINEAR))
            return false;
    }

    if (!xstans_plane_supports_format(plane, buf->fourcc, buf->modifier))
        return false;

    if (!node)
        return true;

    const xstans_surface_t *surf = node->surface;
    if (surf) {
        if (!surface_color_matches_output(surf, out))
            return false;

        if (surf->committed.alpha_u16 < 0xFFFFu && !plane->can_alpha)
            return false;

        if (surf->committed.transform != XSTANS_TRANSFORM_NORMAL) {
            uint32_t need = transform_to_rot_bit(surf->committed.transform);
            if ((plane->supported_rotations & need) != need)
                return false;
        }
    }

    xstans_rect_fp16_t src = node_src_rect(node, buf);
    xstans_rect_t dst = node_dst_rect_in_output(node, out);
    uint32_t src_w = src.width >> 16;
    uint32_t src_h = src.height >> 16;
    bool needs_scale = (src_w != dst.width) || (src_h != dst.height) ||
                       ((src.width & 0xFFFFu) != 0u) || ((src.height & 0xFFFFu) != 0u);
    if (needs_scale && !plane->can_scale)
        return false;

    return true;
}

static const xstans_plane_t *
claim_free_plane(const xstans_gpu_t *gpu,
                 bool *plane_claimed,
                 xstans_plane_type_t type,
                 uint32_t pipe_index,
                 const xstans_scene_node_t *node,
                 const xstans_output_t *out,
                 const xstans_buffer_t *buf,
                 size_t *out_plane_idx)
{
    for (size_t i = 0; i < gpu->num_planes; i++) {
        if (plane_claimed[i])
            continue;
        const xstans_plane_t *p = &gpu->planes[i];
        if (p->type != type)
            continue;
        if (!plane_can_display_node(gpu, p, pipe_index, node, out, buf))
            continue;
        plane_claimed[i] = true;
        if (out_plane_idx)
            *out_plane_idx = i;
        return p;
    }
    return NULL;
}

static uint32_t
score_overlay_candidate(const xstans_scene_node_t *node, const xstans_buffer_t *buf)
{
    /* Highest priority to zero-copy hardware YUV video (NV12/P010), then area */
    uint32_t score = is_yuv_video_format(buf->fourcc) ? 100000000u : 1000000u;
    uint64_t area = (uint64_t) node->logical_width * (uint64_t) node->logical_height;
    score += (uint32_t) (area > 50000000u ? 50000000u : area);
    return score;
}

static void
recompute_crtc_summaries(xstans_gpu_plan_t *plan)
{
    for (size_t c = 0; c < plan->num_crtcs; c++) {
        xstans_crtc_plan_t *cp = &plan->crtcs[c];
        cp->num_assigned_planes = 0;
        cp->direct_scanout_active = false;
        bool has_gpu_fb = false;

        for (size_t a = 0; a < plan->num_assignments; a++) {
            const xstans_plane_assignment_t *as = &plan->assignments[a];
            if (!as->active || as->crtc_id != cp->crtc_id)
                continue;
            cp->num_assigned_planes++;
            if (as->is_direct_scanout)
                cp->direct_scanout_active = true;
            if (as->is_gpu_fallback)
                has_gpu_fb = true;
        }
        if (has_gpu_fb)
            cp->needs_gpu_composite = true;
    }
}

typedef struct {
    size_t               crtc_idx;
    xstans_scene_node_t *node;
    xstans_buffer_t     *buffer;
    uint32_t             priority;
} overlay_candidate_t;

bool
xstans_plane_alloc_solve(const xstans_gpu_t *gpu,
                         const xstans_crtc_scene_input_t *inputs,
                         size_t num_inputs,
                         xstans_atomic_test_fn atomic_test_fn,
                         void *test_user_data,
                         xstans_gpu_plan_t *out_plan)
{
    if (!gpu || !inputs || num_inputs == 0 || !out_plan)
        return false;
    if (num_inputs > XSTANS_MAX_CRTCS)
        num_inputs = XSTANS_MAX_CRTCS;

    memset(out_plan, 0, sizeof(*out_plan));
    out_plan->gpu_id = gpu->gpu_id;
    out_plan->num_crtcs = num_inputs;

    bool plane_claimed[XSTANS_MAX_PLANES];
    memset(plane_claimed, 0, sizeof(plane_claimed));

    /* Step A & B: Allocate primary plane (direct scanout or GPU fallback) +
     * hardware cursor plane for each active CRTC. */
    overlay_candidate_t ov_cands[XSTANS_MAX_PLANES];
    size_t num_ov_cands = 0;

    for (size_t c = 0; c < num_inputs; c++) {
        const xstans_crtc_scene_input_t *in = &inputs[c];
        xstans_crtc_plan_t *cp = &out_plan->crtcs[c];
        cp->crtc_id = in->crtc_id;
        cp->pipe_index = in->pipe_index;
        cp->needs_gpu_composite = true;

        bool assigned_primary = false;

        /* Step A1: Try zero-copy primary-plane direct scanout */
        if (in->direct_scanout_node &&
            in->direct_scanout_node->surface &&
            in->direct_scanout_node->surface->committed.buffer) {
            xstans_scene_node_t *ds = in->direct_scanout_node;
            xstans_buffer_t *ds_buf = ds->surface->committed.buffer;
            const xstans_plane_t *prim = claim_free_plane(
                gpu, plane_claimed, XSTANS_PLANE_PRIMARY, in->pipe_index,
                ds, in->output, ds_buf, NULL);
            if (prim && out_plan->num_assignments < XSTANS_MAX_PLANES) {
                xstans_plane_assignment_t *as =
                    &out_plan->assignments[out_plan->num_assignments++];
                memset(as, 0, sizeof(*as));
                as->plane_id = prim->plane_id;
                as->plane_type = XSTANS_PLANE_PRIMARY;
                as->crtc_id = in->crtc_id;
                as->pipe_index = in->pipe_index;
                as->node = ds;
                as->buffer = ds_buf;
                as->src_rect = node_src_rect(ds, ds_buf);
                as->dst_rect = node_dst_rect_in_output(ds, in->output);
                as->alpha_u16 = ds->surface->committed.alpha_u16;
                as->transform = ds->surface->committed.transform;
                as->priority = 200000000u;
                as->is_direct_scanout = true;
                as->active = true;

                cp->needs_gpu_composite = false;
                cp->direct_scanout_active = true;
                cp->vrr_requested = ds->surface->committed.vrr_hint &&
                                    (in->output ? in->output->vrr_capable : false);
                cp->async_flip_requested =
                    (ds->surface->committed.tearing_pref == XSTANS_TEARING_PREFER_ASYNC) &&
                    gpu->async_flip_capable;
                assigned_primary = true;
            }
        }

        /* Step A2: Fall back to GPU composite framebuffer on primary plane */
        if (!assigned_primary && in->gpu_composite_buffer) {
            const xstans_plane_t *prim = claim_free_plane(
                gpu, plane_claimed, XSTANS_PLANE_PRIMARY, in->pipe_index,
                NULL, in->output, in->gpu_composite_buffer, NULL);
            if (!prim) {
                out_plan->valid = false;
                return false;
            }
            if (out_plan->num_assignments < XSTANS_MAX_PLANES) {
                xstans_plane_assignment_t *as =
                    &out_plan->assignments[out_plan->num_assignments++];
                memset(as, 0, sizeof(*as));
                as->plane_id = prim->plane_id;
                as->plane_type = XSTANS_PLANE_PRIMARY;
                as->crtc_id = in->crtc_id;
                as->pipe_index = in->pipe_index;
                as->node = NULL;
                as->buffer = in->gpu_composite_buffer;
                as->src_rect = node_src_rect(NULL, in->gpu_composite_buffer);
                as->dst_rect.width = in->output ? in->output->physical_width
                                                : in->gpu_composite_buffer->width;
                as->dst_rect.height = in->output ? in->output->physical_height
                                                 : in->gpu_composite_buffer->height;
                as->alpha_u16 = 0xFFFFu;
                as->transform = XSTANS_TRANSFORM_NORMAL;
                as->priority = 0u;
                as->is_gpu_fallback = true;
                as->active = true;
                assigned_primary = true;
            }
        }

        if (!assigned_primary) {
            out_plan->valid = false;
            return false;
        }

        /* Step B: Hardware cursor plane + gather overlay candidates */
        for (size_t k = 0; k < in->num_visible_nodes; k++) {
            xstans_scene_node_t *n = in->visible_nodes[k];
            if (!n || !n->visible || n->occluded)
                continue;
            if (!n->surface || !n->surface->committed.buffer)
                continue;
            xstans_buffer_t *nbuf = n->surface->committed.buffer;

            if (n->kind == XSTANS_SCENE_NODE_CURSOR) {
                const xstans_plane_t *cur = claim_free_plane(
                    gpu, plane_claimed, XSTANS_PLANE_CURSOR, in->pipe_index,
                    n, in->output, nbuf, NULL);
                if (cur && out_plan->num_assignments < XSTANS_MAX_PLANES) {
                    xstans_plane_assignment_t *as =
                        &out_plan->assignments[out_plan->num_assignments++];
                    memset(as, 0, sizeof(*as));
                    as->plane_id = cur->plane_id;
                    as->plane_type = XSTANS_PLANE_CURSOR;
                    as->crtc_id = in->crtc_id;
                    as->pipe_index = in->pipe_index;
                    as->node = n;
                    as->buffer = nbuf;
                    as->src_rect = node_src_rect(n, nbuf);
                    as->dst_rect = node_dst_rect_in_output(n, in->output);
                    as->alpha_u16 = n->surface->committed.alpha_u16;
                    as->transform = n->surface->committed.transform;
                    as->priority = 150000000u;
                    as->is_cursor = true;
                    as->active = true;
                }
                continue;
            }

            /* Overlay candidates: only when not already direct-scanned on primary */
            if (n->kind == XSTANS_SCENE_NODE_SURFACE &&
                n != in->direct_scanout_node &&
                num_ov_cands < XSTANS_MAX_PLANES) {
                ov_cands[num_ov_cands].crtc_idx = c;
                ov_cands[num_ov_cands].node = n;
                ov_cands[num_ov_cands].buffer = nbuf;
                ov_cands[num_ov_cands].priority = score_overlay_candidate(n, nbuf);
                num_ov_cands++;
            }
        }
    }

    /* Step C: Sort global overlay candidates descending by priority across ALL
     * CRTCs on the GPU and allocate shared DRM overlay planes. */
    for (size_t i = 1; i < num_ov_cands; i++) {
        overlay_candidate_t key = ov_cands[i];
        size_t j = i;
        while (j > 0 && ov_cands[j - 1].priority < key.priority) {
            ov_cands[j] = ov_cands[j - 1];
            j--;
        }
        ov_cands[j] = key;
    }

    for (size_t i = 0; i < num_ov_cands; i++) {
        const xstans_crtc_scene_input_t *in = &inputs[ov_cands[i].crtc_idx];
        const xstans_plane_t *ov = claim_free_plane(
            gpu, plane_claimed, XSTANS_PLANE_OVERLAY, in->pipe_index,
            ov_cands[i].node, in->output, ov_cands[i].buffer, NULL);
        if (!ov || out_plan->num_assignments >= XSTANS_MAX_PLANES)
            continue;

        xstans_plane_assignment_t *as =
            &out_plan->assignments[out_plan->num_assignments++];
        memset(as, 0, sizeof(*as));
        as->plane_id = ov->plane_id;
        as->plane_type = XSTANS_PLANE_OVERLAY;
        as->crtc_id = in->crtc_id;
        as->pipe_index = in->pipe_index;
        as->node = ov_cands[i].node;
        as->buffer = ov_cands[i].buffer;
        as->src_rect = node_src_rect(ov_cands[i].node, ov_cands[i].buffer);
        as->dst_rect = node_dst_rect_in_output(ov_cands[i].node, in->output);
        as->alpha_u16 = ov_cands[i].node->surface->committed.alpha_u16;
        as->transform = ov_cands[i].node->surface->committed.transform;
        as->priority = ov_cands[i].priority;
        as->is_overlay = true;
        as->active = true;
    }

    /* Step D: Device-level global atomic validation loop with deterministic
     * fallback (overlays -> direct scanout -> hardware cursor). */
    for (;;) {
        recompute_crtc_summaries(out_plan);

        if (!atomic_test_fn) {
            out_plan->valid = true;
            return true;
        }

        out_plan->atomic_test_calls++;
        if (atomic_test_fn(gpu, out_plan, test_user_data)) {
            out_plan->valid = true;
            return true;
        }

        /* 1. Demote lowest-priority active OVERLAY plane across entire GPU */
        size_t victim_idx = XSTANS_MAX_PLANES;
        uint32_t lowest_prio = UINT32_MAX;
        for (size_t a = 0; a < out_plan->num_assignments; a++) {
            const xstans_plane_assignment_t *as = &out_plan->assignments[a];
            if (as->active && as->is_overlay && as->priority < lowest_prio) {
                lowest_prio = as->priority;
                victim_idx = a;
            }
        }
        if (victim_idx < XSTANS_MAX_PLANES) {
            out_plan->assignments[victim_idx].active = false;
            out_plan->demoted_overlays++;
            for (size_t c = 0; c < out_plan->num_crtcs; c++) {
                if (out_plan->crtcs[c].crtc_id == out_plan->assignments[victim_idx].crtc_id)
                    out_plan->crtcs[c].needs_gpu_composite = true;
            }
            continue;
        }

        /* 2. Demote any primary-plane direct scanout to GPU composite buffer */
        bool demoted_ds = false;
        for (size_t a = 0; a < out_plan->num_assignments; a++) {
            xstans_plane_assignment_t *as = &out_plan->assignments[a];
            if (!as->active || !as->is_direct_scanout)
                continue;
            for (size_t c = 0; c < num_inputs; c++) {
                if (inputs[c].crtc_id == as->crtc_id && inputs[c].gpu_composite_buffer) {
                    as->node = NULL;
                    as->buffer = inputs[c].gpu_composite_buffer;
                    as->src_rect = node_src_rect(NULL, as->buffer);
                    as->dst_rect.x = 0;
                    as->dst_rect.y = 0;
                    as->dst_rect.width = inputs[c].output ? inputs[c].output->physical_width
                                                          : as->buffer->width;
                    as->dst_rect.height = inputs[c].output ? inputs[c].output->physical_height
                                                           : as->buffer->height;
                    as->is_direct_scanout = false;
                    as->is_gpu_fallback = true;
                    out_plan->crtcs[c].needs_gpu_composite = true;
                    out_plan->crtcs[c].direct_scanout_active = false;
                    out_plan->crtcs[c].async_flip_requested = false;
                    out_plan->demoted_direct_scanouts++;
                    demoted_ds = true;
                    break;
                }
            }
            if (demoted_ds)
                break;
        }
        if (demoted_ds)
            continue;

        /* 3. Demote hardware cursor plane to software cursor */
        bool demoted_cur = false;
        for (size_t a = 0; a < out_plan->num_assignments; a++) {
            xstans_plane_assignment_t *as = &out_plan->assignments[a];
            if (as->active && as->is_cursor) {
                as->active = false;
                out_plan->demoted_cursors++;
                for (size_t c = 0; c < out_plan->num_crtcs; c++) {
                    if (out_plan->crtcs[c].crtc_id == as->crtc_id)
                        out_plan->crtcs[c].needs_gpu_composite = true;
                }
                demoted_cur = true;
                break;
            }
        }
        if (demoted_cur)
            continue;

        /* Even baseline GPU primary-plane configuration was rejected */
        out_plan->valid = false;
        return false;
    }
}

static void
bundle_flip_release_cb(uint64_t seq,
                       uint64_t release_point,
                       bool quarantined,
                       void *user_data)
{
    xstans_plan_flip_bundle_t *bundle = user_data;
    if (!bundle)
        return;

    for (size_t i = 0; i < bundle->num_buffers; i++) {
        if (bundle->buffers[i]) {
            xstans_buffer_unref(bundle->buffers[i]);
            bundle->buffers[i] = NULL;
        }
    }
    bundle->num_buffers = 0;

    if (bundle->inner_release)
        bundle->inner_release(seq, release_point, quarantined, bundle->inner_user_data);
}

bool
xstans_plane_alloc_bind_flip(xstans_flip_slot_t *slot,
                             xstans_plan_flip_bundle_t *bundle,
                             const xstans_gpu_plan_t *plan,
                             uint64_t seq,
                             uint32_t fb_id,
                             uint32_t crtc_mask,
                             uint64_t release_syncobj_point,
                             xstans_flip_release_fn on_release,
                             void *user_data)
{
    if (!slot || !bundle || !plan || !plan->valid)
        return false;

    memset(bundle, 0, sizeof(*bundle));
    bundle->inner_release = on_release;
    bundle->inner_user_data = user_data;

    bool async_flip = false;
    bool vrr_active = false;
    for (size_t c = 0; c < plan->num_crtcs; c++) {
        if (plan->crtcs[c].async_flip_requested)
            async_flip = true;
        if (plan->crtcs[c].vrr_requested)
            vrr_active = true;
    }

    for (size_t a = 0; a < plan->num_assignments && bundle->num_buffers < XSTANS_MAX_PLANES; a++) {
        const xstans_plane_assignment_t *as = &plan->assignments[a];
        if (!as->active || !as->buffer)
            continue;
        bundle->buffers[bundle->num_buffers++] = xstans_buffer_ref(as->buffer);
    }

    if (!xstans_flip_queue(slot, seq, fb_id, crtc_mask, release_syncobj_point,
                           async_flip, vrr_active, bundle_flip_release_cb, bundle)) {
        for (size_t i = 0; i < bundle->num_buffers; i++) {
            xstans_buffer_unref(bundle->buffers[i]);
            bundle->buffers[i] = NULL;
        }
        bundle->num_buffers = 0;
        return false;
    }
    return true;
}

void
xstans_plan_flip_bundle_capture_crtc(xstans_plan_flip_bundle_t *bundle,
                                     const xstans_gpu_plan_t *plan,
                                     uint32_t crtc_id)
{
    if (!bundle)
        return;

    memset(bundle, 0, sizeof(*bundle));
    if (!plan || !plan->valid || crtc_id == 0)
        return;

    for (size_t a = 0; a < plan->num_assignments && bundle->num_buffers < XSTANS_MAX_PLANES; a++) {
        const xstans_plane_assignment_t *as = &plan->assignments[a];
        if (!as->active || !as->buffer || as->crtc_id != crtc_id)
            continue;
        bundle->buffers[bundle->num_buffers++] = xstans_buffer_ref(as->buffer);
    }
}

void
xstans_plan_flip_bundle_signal_release(xstans_plan_flip_bundle_t *bundle,
                                       int out_fence_fd)
{
    if (!bundle)
        return;

    for (size_t i = 0; i < bundle->num_buffers; i++) {
        xstans_buffer_t *buf = bundle->buffers[i];
        if (!buf)
            continue;
        if (out_fence_fd >= 0) {
            int dup_fd = dup(out_fence_fd);
            if (dup_fd >= 0)
                xstans_buffer_attach_release_fence(buf, dup_fd);
        }
        xstans_buffer_signal_release(buf);
    }
}

void
xstans_plan_flip_bundle_release_all(xstans_plan_flip_bundle_t *bundle)
{
    if (!bundle)
        return;

    for (size_t i = 0; i < bundle->num_buffers; i++) {
        if (bundle->buffers[i]) {
            xstans_buffer_unref(bundle->buffers[i]);
            bundle->buffers[i] = NULL;
        }
    }
    bundle->num_buffers = 0;
}
