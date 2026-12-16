/* SPDX-License-Identifier: MIT
 *
 * Live modesetting Atomic KMS Native Presenter (ADR-005 / ADR-006, Wave 7C / Wave 9B).
 *
 * Wires xstans_compositor + xstans_plane_alloc_solve (with real
 * DRM_MODE_ATOMIC_TEST_ONLY validation) + glamor_xstans_scene (RGBA16F HDR/SDR
 * and 8-bit/10-bit/FP16 per-CRTC GBM scanout BOs) + true multi-plane
 * drmModeAtomicCommit(DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT) with
 * IN_FENCE_FD / OUT_FENCE_PTR explicit sync and dynamic hardware HDR connector
 * properties into modesetting's DRM event loop when -compositor native is active.
 */
#include <dix-config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <drm_mode.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "dix.h"
#include "windowstr.h"
#include "dix/selection_priv.h"
#include "damage.h"
#include "xf86.h"
#include "xf86Crtc.h"

#include "Xext/composite/compositeext_priv.h"
#include "Xext/xstans_surface/xstans_surface_priv.h"
#include "xstans/color.h"
#include "xstans/compositor.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/pageflip.h"
#include "xstans/plane_alloc.h"
#include "xstans/scene.h"
#include "xstans/server.h"
#include "xstans/surface_proto.h"

#ifdef GLAMOR
#include "glamor/glamor_xstans_scene.h"
#endif
#include "xstans/render/xstans_sw_scene.h"

#include "driver.h"
#include "drmmode_display.h"
#include "xstans_kms_present.h"

typedef struct {
    uint32_t plane_id;
    uint32_t prop_fb_id;
    uint32_t prop_crtc_id;
    uint32_t prop_src_x;
    uint32_t prop_src_y;
    uint32_t prop_src_w;
    uint32_t prop_src_h;
    uint32_t prop_crtc_x;
    uint32_t prop_crtc_y;
    uint32_t prop_crtc_w;
    uint32_t prop_crtc_h;
    uint32_t prop_in_fence_fd;
    uint32_t prop_alpha;
    uint32_t prop_rotation;
    bool     valid;
} cached_plane_props_t;

typedef struct {
    uint32_t crtc_id;
    uint32_t prop_out_fence_ptr;
    uint32_t prop_vrr_enabled;
    bool     probed;
} cached_crtc_props_t;

typedef struct {
    xstans_kms_present_t     *pres;
    size_t                    crtc_idx;
    uint32_t                  crtc_bit;
    uint32_t                  gpu_scanout_fb;
    bool                      transient_busy;
    xstans_gpu_plan_t         plan;
    xstans_compositor_pass_t  pass;
    bool                      has_pass;
    xstans_plan_flip_bundle_t bundle;
    xstans_plan_flip_bundle_t scanout_bundle;
} kms_flip_req_t;

struct xstans_kms_present {
    ScreenPtr                 screen;
    modesettingPtr            ms;
    xstans_compositor_t       comp;
    xstans_flip_slot_t        flip_slots[XSTANS_MAX_CRTCS];
    xstans_buffer_t          *gpu_fb_bufs[XSTANS_MAX_CRTCS];
    xstans_plan_flip_bundle_t prev_scanout_bundles[XSTANS_MAX_CRTCS];
    uint32_t                  active_planes[XSTANS_MAX_CRTCS][XSTANS_MAX_PLANES];
    size_t                    num_active_planes[XSTANS_MAX_CRTCS];
    bool                      vrr_applied[XSTANS_MAX_CRTCS];
    bool                      quarantined[XSTANS_MAX_CRTCS];
    xstans_color_state_t      applied_hdr_color[XSTANS_MAX_CRTCS];
    bool                      applied_hdr_valid[XSTANS_MAX_CRTCS];
    bool                      auto_hdr_active[XSTANS_MAX_CRTCS];
    uint32_t                  applied_hdr_output_id[XSTANS_MAX_CRTCS];
    uint64_t                  next_flip_seq;
    bool                      root_hooks_installed;
    bool                      manual_backing;
    DamagePtr                 root_damage;
    cached_plane_props_t      plane_props[XSTANS_MAX_PLANES];
    size_t                    num_plane_props;
    cached_crtc_props_t       crtc_props[XSTANS_MAX_CRTCS];
    size_t                    num_crtc_props;
#ifdef GLAMOR
    glamor_xstans_scene_ctx_t *glamor_scene;
#endif
    xstans_sw_scene_ctx_t     *sw_scene;
};

static uint64_t
monotonic_now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t) ts.tv_sec * 1000000000ull + (uint64_t) ts.tv_nsec;
}

static uint64_t
transform_to_drm_rotation(xstans_transform_t tf)
{
    switch (tf) {
    case XSTANS_TRANSFORM_ROT_90:
        return DRM_MODE_ROTATE_90;
    case XSTANS_TRANSFORM_ROT_180:
        return DRM_MODE_ROTATE_180;
    case XSTANS_TRANSFORM_ROT_270:
        return DRM_MODE_ROTATE_270;
    case XSTANS_TRANSFORM_FLIPPED:
        return DRM_MODE_ROTATE_0 | DRM_MODE_REFLECT_X;
    case XSTANS_TRANSFORM_FLIPPED_90:
        return DRM_MODE_ROTATE_90 | DRM_MODE_REFLECT_X;
    case XSTANS_TRANSFORM_FLIPPED_180:
        return DRM_MODE_ROTATE_180 | DRM_MODE_REFLECT_X;
    case XSTANS_TRANSFORM_FLIPPED_270:
        return DRM_MODE_ROTATE_270 | DRM_MODE_REFLECT_X;
    case XSTANS_TRANSFORM_NORMAL:
    default:
        return DRM_MODE_ROTATE_0;
    }
}

static void
kms_present_feedback_cb(uint32_t win_id,
                        uint32_t output_id,
                        uint64_t presented_ns,
                        uint32_t refresh_ns,
                        uint32_t seq_lo,
                        uint32_t present_flags,
                        void *user_data)
{
    (void) user_data;
    xstans_surface_emit_feedback(win_id, output_id, presented_ns,
                                 refresh_ns, seq_lo, present_flags);
}

static void
kms_root_damage_report(DamagePtr pDamage, RegionPtr pRegion, void *closure)
{
    (void) pDamage;
    xstans_kms_present_t *pres = closure;
    if (!pres || !pRegion)
        return;

    xstans_server_t *srv = xstans_server_default();
    xstans_scene_t *scene = xstans_server_scene(srv);
    if (!scene)
        return;

    BoxPtr ext = RegionExtents(pRegion);
    if (!ext || ext->x2 <= ext->x1 || ext->y2 <= ext->y1)
        return;

    xstans_rect_t dmg = {
        .x = ext->x1,
        .y = ext->y1,
        .width = (uint32_t) (ext->x2 - ext->x1),
        .height = (uint32_t) (ext->y2 - ext->y1),
    };

    size_t nout = xstans_server_output_count(srv);
    if (nout > XSTANS_MAX_OUTPUTS)
        nout = XSTANS_MAX_OUTPUTS;

    xstans_output_t outs[XSTANS_MAX_OUTPUTS];
    size_t filled = 0;
    for (size_t i = 0; i < nout; i++) {
        xstans_output_t *o = xstans_server_output_at(srv, i);
        if (o)
            outs[filled++] = *o;
    }
    if (filled > 0)
        xstans_scene_add_damage(scene, outs, filled, dmg);

    for (size_t c = 0; c < pres->comp.num_clocks; c++)
        xstans_compositor_mark_crtc_dirty(&pres->comp, c);
}

static void
kms_root_damage_destroy(DamagePtr pDamage, void *closure)
{
    (void) pDamage;
    xstans_kms_present_t *pres = closure;
    if (pres)
        pres->root_damage = NULL;
}

static const cached_plane_props_t *
lookup_plane_props(xstans_kms_present_t *pres, uint32_t plane_id)
{
    if (!pres || !pres->ms || pres->ms->fd < 0 || plane_id == 0)
        return NULL;

    for (size_t i = 0; i < pres->num_plane_props; i++) {
        if (pres->plane_props[i].plane_id == plane_id)
            return pres->plane_props[i].valid ? &pres->plane_props[i] : NULL;
    }

    if (pres->num_plane_props >= XSTANS_MAX_PLANES)
        return NULL;

    cached_plane_props_t *slot = &pres->plane_props[pres->num_plane_props++];
    memset(slot, 0, sizeof(*slot));
    slot->plane_id = plane_id;

    drmModeObjectPropertiesPtr props =
        drmModeObjectGetProperties(pres->ms->fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (!props)
        return NULL;

    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(pres->ms->fd, props->props[i]);
        if (!p)
            continue;
        if (strcmp(p->name, "FB_ID") == 0)
            slot->prop_fb_id = p->prop_id;
        else if (strcmp(p->name, "CRTC_ID") == 0)
            slot->prop_crtc_id = p->prop_id;
        else if (strcmp(p->name, "SRC_X") == 0)
            slot->prop_src_x = p->prop_id;
        else if (strcmp(p->name, "SRC_Y") == 0)
            slot->prop_src_y = p->prop_id;
        else if (strcmp(p->name, "SRC_W") == 0)
            slot->prop_src_w = p->prop_id;
        else if (strcmp(p->name, "SRC_H") == 0)
            slot->prop_src_h = p->prop_id;
        else if (strcmp(p->name, "CRTC_X") == 0)
            slot->prop_crtc_x = p->prop_id;
        else if (strcmp(p->name, "CRTC_Y") == 0)
            slot->prop_crtc_y = p->prop_id;
        else if (strcmp(p->name, "CRTC_W") == 0)
            slot->prop_crtc_w = p->prop_id;
        else if (strcmp(p->name, "CRTC_H") == 0)
            slot->prop_crtc_h = p->prop_id;
        else if (strcmp(p->name, "IN_FENCE_FD") == 0)
            slot->prop_in_fence_fd = p->prop_id;
        else if (strcmp(p->name, "alpha") == 0)
            slot->prop_alpha = p->prop_id;
        else if (strcmp(p->name, "rotation") == 0)
            slot->prop_rotation = p->prop_id;
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);

    slot->valid = (slot->prop_fb_id != 0 && slot->prop_crtc_id != 0 &&
                   slot->prop_src_w != 0 && slot->prop_src_h != 0 &&
                   slot->prop_crtc_w != 0 && slot->prop_crtc_h != 0);
    return slot->valid ? slot : NULL;
}

static const cached_crtc_props_t *
lookup_crtc_props(xstans_kms_present_t *pres, uint32_t crtc_id)
{
    if (!pres || !pres->ms || pres->ms->fd < 0 || crtc_id == 0)
        return NULL;

    for (size_t i = 0; i < pres->num_crtc_props; i++) {
        if (pres->crtc_props[i].crtc_id == crtc_id)
            return &pres->crtc_props[i];
    }

    if (pres->num_crtc_props >= XSTANS_MAX_CRTCS)
        return NULL;

    cached_crtc_props_t *slot = &pres->crtc_props[pres->num_crtc_props++];
    memset(slot, 0, sizeof(*slot));
    slot->crtc_id = crtc_id;
    slot->probed = true;

    drmModeObjectPropertiesPtr props =
        drmModeObjectGetProperties(pres->ms->fd, crtc_id, DRM_MODE_OBJECT_CRTC);
    if (!props)
        return slot;

    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(pres->ms->fd, props->props[i]);
        if (!p)
            continue;
        if (strcmp(p->name, "OUT_FENCE_PTR") == 0)
            slot->prop_out_fence_ptr = p->prop_id;
        else if (strcmp(p->name, "VRR_ENABLED") == 0)
            slot->prop_vrr_enabled = p->prop_id;
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    return slot;
}

static int
append_assignment_atomic_props(xstans_kms_present_t *pres,
                               drmModeAtomicReq *req,
                               const xstans_plane_assignment_t *a,
                               uint32_t fb_id,
                               int in_fence_fd)
{
    const cached_plane_props_t *pp = lookup_plane_props(pres, a->plane_id);
    if (!pp)
        return -1;

    int ret = 0;
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_fb_id, fb_id) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_crtc_id,
                                     fb_id ? a->crtc_id : 0) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_src_x,
                                     (uint64_t) a->src_rect.x) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_src_y,
                                     (uint64_t) a->src_rect.y) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_src_w,
                                     (uint64_t) a->src_rect.width) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_src_h,
                                     (uint64_t) a->src_rect.height) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_crtc_x,
                                     (uint64_t) (int64_t) a->dst_rect.x) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_crtc_y,
                                     (uint64_t) (int64_t) a->dst_rect.y) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_crtc_w,
                                     (uint64_t) a->dst_rect.width) <= 0);
    ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_crtc_h,
                                     (uint64_t) a->dst_rect.height) <= 0);
    if (pp->prop_alpha != 0) {
        ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_alpha,
                                         (uint64_t) a->alpha_u16) <= 0);
    }
    if (pp->prop_rotation != 0) {
        ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_rotation,
                                         transform_to_drm_rotation(a->transform)) <= 0);
    }
    if (pp->prop_in_fence_fd != 0 && in_fence_fd >= 0) {
        ret |= (drmModeAtomicAddProperty(req, a->plane_id, pp->prop_in_fence_fd,
                                         (uint64_t) (int64_t) in_fence_fd) <= 0);
    }
    return ret ? -1 : 0;
}

static int
append_plane_disable_props(xstans_kms_present_t *pres,
                           drmModeAtomicReq *req,
                           uint32_t plane_id)
{
    const cached_plane_props_t *pp = lookup_plane_props(pres, plane_id);
    if (!pp)
        return 0;

    int ret = 0;
    ret |= (drmModeAtomicAddProperty(req, plane_id, pp->prop_fb_id, 0) <= 0);
    ret |= (drmModeAtomicAddProperty(req, plane_id, pp->prop_crtc_id, 0) <= 0);
    return ret ? -1 : 0;
}

static bool
plan_uses_plane_on_crtc(const xstans_gpu_plan_t *plan, uint32_t crtc_id, uint32_t plane_id)
{
    for (size_t i = 0; i < plan->num_assignments; i++) {
        const xstans_plane_assignment_t *a = &plan->assignments[i];
        if (a->active && a->crtc_id == crtc_id && a->plane_id == plane_id)
            return true;
    }
    return false;
}

/* Real DRM_MODE_ATOMIC_TEST_ONLY callback wired into xstans_plane_alloc_solve() */
static bool
kms_atomic_test_plan(const xstans_gpu_t *gpu,
                     const xstans_gpu_plan_t *plan,
                     void *user_data)
{
    xstans_kms_present_t *pres = user_data;
    if (!pres || !pres->ms || !plan)
        return false;

    modesettingPtr ms = pres->ms;
    if (!ms->atomic_modeset) {
        /* Legacy non-atomic KMS supports primary planes only; demote overlays */
        for (size_t i = 0; i < plan->num_assignments; i++) {
            if (plan->assignments[i].active && plan->assignments[i].is_overlay)
                return false;
        }
        return true;
    }

    drmModeAtomicReq *req = drmModeAtomicAlloc();
    if (!req)
        return false;

    bool have_props = false;
    bool ok = true;
    for (size_t i = 0; i < plan->num_assignments; i++) {
        const xstans_plane_assignment_t *a = &plan->assignments[i];
        if (!a->active)
            continue;
        uint32_t fb_id = (a->buffer && a->buffer->kms_fb_id)
            ? a->buffer->kms_fb_id
            : ms->drmmode.fb_id;
        if (fb_id == 0)
            continue;
        if (append_assignment_atomic_props(pres, req, a, fb_id, -1) != 0) {
            ok = false;
            break;
        }
        have_props = true;
    }

    /* Include disable properties for previously active planes leaving the scene */
    if (ok && gpu) {
        for (size_t c = 0; c < gpu->num_crtcs && c < XSTANS_MAX_CRTCS; c++) {
            uint32_t cid = gpu->crtcs[c].crtc_id;
            for (size_t p = 0; p < pres->num_active_planes[c]; p++) {
                uint32_t pid = pres->active_planes[c][p];
                if (!plan_uses_plane_on_crtc(plan, cid, pid)) {
                    if (append_plane_disable_props(pres, req, pid) != 0) {
                        ok = false;
                        break;
                    }
                    have_props = true;
                }
            }
            if (!ok)
                break;
        }
    }

    if (ok && have_props) {
        ok = (drmModeAtomicCommit(ms->fd, req, DRM_MODE_ATOMIC_TEST_ONLY, NULL) == 0);
    }

    drmModeAtomicFree(req);
    return ok;
}

static xf86CrtcPtr
find_xf86_crtc_by_id(ScrnInfoPtr pScrn, uint32_t crtc_id)
{
    if (!pScrn)
        return NULL;
    xf86CrtcConfigPtr xf86_config = XF86_CRTC_CONFIG_PTR(pScrn);
    if (!xf86_config)
        return NULL;

    for (int i = 0; i < xf86_config->num_crtc; i++) {
        xf86CrtcPtr crtc = xf86_config->crtc[i];
        if (!crtc || !crtc->driver_private)
            continue;
        drmmode_crtc_private_ptr dc = crtc->driver_private;
        if (dc->mode_crtc && dc->mode_crtc->crtc_id == crtc_id)
            return crtc;
    }
    return NULL;
}

static void
ms_xstans_flip_handler(uint64_t msc, uint64_t usec, void *data)
{
    (void) msc;
    kms_flip_req_t *req = data;
    if (!req)
        return;

    xstans_kms_present_t *pres = req->pres;
    if (pres && req->crtc_idx < XSTANS_MAX_CRTCS) {
        /* Previous frame is off-screen now; release its scanout refs and
         * promote the newly latched frame's scanout bundle as active owner. */
        xstans_plan_flip_bundle_release_all(&pres->prev_scanout_bundles[req->crtc_idx]);
        pres->prev_scanout_bundles[req->crtc_idx] = req->scanout_bundle;
        memset(&req->scanout_bundle, 0, sizeof(req->scanout_bundle));

#ifdef GLAMOR
        if (pres->glamor_scene && req->gpu_scanout_fb != 0)
            glamor_xstans_scene_note_flip_completed(pres->glamor_scene,
                                                    req->crtc_idx,
                                                    req->gpu_scanout_fb);
#endif
        xstans_flip_complete_crtc(&pres->flip_slots[req->crtc_idx], req->crtc_bit);
        uint64_t presented_ns = usec ? (usec * 1000ull) : monotonic_now_ns();
        xstans_compositor_on_crtc_presented(&pres->comp,
                                            req->crtc_idx,
                                            presented_ns,
                                            &req->plan,
                                            req->has_pass ? &req->pass : NULL);
        pres->quarantined[req->crtc_idx] = false;
    } else {
        xstans_plan_flip_bundle_release_all(&req->scanout_bundle);
    }
    free(req);
}

static void
ms_xstans_flip_abort(void *data)
{
    kms_flip_req_t *req = data;
    if (!req)
        return;

    xstans_plan_flip_bundle_release_all(&req->scanout_bundle);

    xstans_kms_present_t *pres = req->pres;
    if (pres && req->crtc_idx < XSTANS_MAX_CRTCS) {
#ifdef GLAMOR
        if (pres->glamor_scene && req->gpu_scanout_fb != 0)
            glamor_xstans_scene_note_flip_aborted(pres->glamor_scene,
                                                  req->crtc_idx,
                                                  req->gpu_scanout_fb);
#endif
        xstans_compositor_abort_flip(&pres->comp, req->crtc_idx);
        if (!req->transient_busy) {
            xstans_flip_quarantine(&pres->flip_slots[req->crtc_idx]);
            pres->quarantined[req->crtc_idx] = true;
        } else {
            xstans_flip_recover(&pres->flip_slots[req->crtc_idx]);
        }
    }
    free(req);
}

static void
sync_output_hdr_color(xstans_kms_present_t *pres,
                      xstans_server_t *srv,
                      size_t crtc_idx,
                      xstans_output_t *out_copy,
                      xstans_scene_node_t *const *vis_nodes,
                      size_t num_vis)
{
    if (!pres || !srv || !out_copy || crtc_idx >= XSTANS_MAX_CRTCS)
        return;

    xstans_output_t *live_out = xstans_server_output_by_id(srv, out_copy->id);
    if (!live_out || !live_out->hdr_capable || !live_out->commit_color_fn)
        return;

    /* Determine target output color state:
     *   1. Explicit HDR set via XSTANS-DISPLAY (live_out->color.hdr_enabled && !auto_hdr_active)
     *   2. Automatic HDR when any visible XSTANS-SURFACE on this CRTC has hdr_enabled
     *   3. Automatic return to SDR when all HDR surfaces close/unmap */
    xstans_color_state_t target = xstans_color_state_srgb();
    bool explicit_hdr = live_out->color.hdr_enabled && !pres->auto_hdr_active[crtc_idx];

    if (explicit_hdr) {
        target = live_out->color;
    } else {
        bool found_hdr_surface = false;
        for (size_t i = 0; i < num_vis; i++) {
            const xstans_scene_node_t *n = vis_nodes[i];
            if (n && n->surface && n->surface->committed.color.hdr_enabled) {
                target = n->surface->committed.color;
                found_hdr_surface = true;
                break;
            }
        }
        pres->auto_hdr_active[crtc_idx] = found_hdr_surface;
        if (!found_hdr_surface)
            target = xstans_color_state_srgb();
    }

    /* Update our local output snapshot so the Glamor HDR pass matches the link */
    xstans_output_set_color(out_copy, &target);

    if (!pres->applied_hdr_valid[crtc_idx] ||
        !xstans_color_state_equal(&pres->applied_hdr_color[crtc_idx], &target)) {
        if (live_out->commit_color_fn(live_out, &target, live_out->driver_priv)) {
            pres->applied_hdr_color[crtc_idx] = target;
            pres->applied_hdr_valid[crtc_idx] = true;
            pres->applied_hdr_output_id[crtc_idx] = live_out->id;
        }
    }
}

/* Submit a true non-blocking multi-plane atomic KMS commit for a single CRTC,
 * wiring IN_FENCE_FD on client planes, disabling stale overlays, setting inline
 * VRR_ENABLED, and exporting CRTC OUT_FENCE_PTR for previous-frame release. */
static int
kms_atomic_commit_crtc(xstans_kms_present_t *pres,
                       size_t crtc_idx,
                       uint32_t crtc_id,
                       const xstans_gpu_plan_t *plan,
                       uint32_t gpu_scanout_fb_id,
                       bool want_vrr,
                       bool async_flip,
                       uint32_t qseq)
{
    if (!pres || !pres->ms || !pres->ms->atomic_modeset || !plan)
        return -ENOTSUP;

    modesettingPtr ms = pres->ms;
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    if (!req)
        return -ENOMEM;

    int in_fences[XSTANS_MAX_PLANES];
    size_t num_in_fences = 0;
    uint32_t new_planes[XSTANS_MAX_PLANES];
    size_t num_new_planes = 0;
    int64_t out_fence_fd = -1;
    bool have_plane = false;
    int prep_err = 0;

    for (size_t i = 0; i < plan->num_assignments; i++) {
        const xstans_plane_assignment_t *a = &plan->assignments[i];
        if (!a->active || a->crtc_id != crtc_id)
            continue;

        uint32_t pfb = 0;
        if (a->is_gpu_fallback && gpu_scanout_fb_id != 0)
            pfb = gpu_scanout_fb_id;
        else if (a->buffer && a->buffer->kms_fb_id != 0)
            pfb = a->buffer->kms_fb_id;
        else
            pfb = gpu_scanout_fb_id ? gpu_scanout_fb_id : ms->drmmode.fb_id;

        if (pfb == 0) {
            prep_err = -EINVAL;
            break;
        }

        int in_fd = -1;
        if (!a->is_gpu_fallback && a->buffer) {
            in_fd = xstans_buffer_take_acquire_fence(a->buffer);
            if (in_fd >= 0 && num_in_fences < XSTANS_MAX_PLANES)
                in_fences[num_in_fences++] = in_fd;
        }

        if (append_assignment_atomic_props(pres, req, a, pfb, in_fd) != 0) {
            prep_err = -EINVAL;
            break;
        }
        if (num_new_planes < XSTANS_MAX_PLANES)
            new_planes[num_new_planes++] = a->plane_id;
        have_plane = true;
    }

    /* Atomically disable any plane previously active on this CRTC now unused */
    if (prep_err == 0 && have_plane) {
        for (size_t p = 0; p < pres->num_active_planes[crtc_idx]; p++) {
            uint32_t prev_pid = pres->active_planes[crtc_idx][p];
            if (!plan_uses_plane_on_crtc(plan, crtc_id, prev_pid)) {
                if (append_plane_disable_props(pres, req, prev_pid) != 0) {
                    prep_err = -EINVAL;
                    break;
                }
            }
        }
    }

    const cached_crtc_props_t *cp = lookup_crtc_props(pres, crtc_id);
    bool set_vrr_inline = false;
    if (prep_err == 0 && have_plane && cp) {
        if (cp->prop_vrr_enabled != 0 && want_vrr != pres->vrr_applied[crtc_idx]) {
            if (drmModeAtomicAddProperty(req, crtc_id, cp->prop_vrr_enabled,
                                         want_vrr ? 1u : 0u) > 0) {
                set_vrr_inline = true;
            }
        }
        if (cp->prop_out_fence_ptr != 0) {
            (void) drmModeAtomicAddProperty(req, crtc_id, cp->prop_out_fence_ptr,
                                            (uint64_t) (uintptr_t) &out_fence_fd);
        }
    }

    int rc = -EINVAL;
    if (prep_err == 0 && have_plane) {
        uint32_t flags = DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT;
        if (async_flip && ms->drmmode.can_async_flip)
            flags |= DRM_MODE_PAGE_FLIP_ASYNC;
        rc = drmModeAtomicCommit(ms->fd, req, flags, (void *) (uintptr_t) qseq);
    }

    for (size_t i = 0; i < num_in_fences; i++) {
        if (in_fences[i] >= 0)
            close(in_fences[i]);
    }
    drmModeAtomicFree(req);

    if (rc == 0) {
        if (set_vrr_inline)
            pres->vrr_applied[crtc_idx] = want_vrr;

        pres->num_active_planes[crtc_idx] = num_new_planes;
        if (num_new_planes > 0) {
            memcpy(pres->active_planes[crtc_idx], new_planes,
                   num_new_planes * sizeof(uint32_t));
        }

        /* Attach kernel OUT_FENCE_PTR to every buffer scanned out in the
         * previous frame so clients get zero-CPU-stall KMS release fences. */
        xstans_plan_flip_bundle_signal_release(&pres->prev_scanout_bundles[crtc_idx],
                                               (int) out_fence_fd);
    }

    if (out_fence_fd >= 0)
        close((int) out_fence_fd);

    return rc;
}

static void
ensure_root_hooks(ScreenPtr pScreen, xstans_kms_present_t *pres)
{
    if (!pScreen || !pScreen->root || !pres || pres->root_hooks_installed)
        return;

    Bool use_manual = FALSE;
#ifdef GLAMOR
    if (pres->glamor_scene != NULL)
        use_manual = TRUE;
#endif
    if (pres->sw_scene != NULL)
        use_manual = TRUE;

    if (xstans_comp_enable_native_backing(pScreen, use_manual) == Success)
        pres->manual_backing = (use_manual != FALSE);

    pres->root_damage = DamageCreate(kms_root_damage_report,
                                     kms_root_damage_destroy,
                                     DamageReportRawRegion, TRUE,
                                     pScreen, pres);
    if (pres->root_damage) {
        DamageRegister(&pScreen->root->drawable, pres->root_damage);
        DamageSetReportAfterOp(pres->root_damage, TRUE);
    }

    /* Advertise EWMH _NET_WM_CM_S<n> owned by the server root window so
     * toolkits (GTK3 nemo-desktop, Qt6, Electron) enable ARGB32 transparency
     * under -compositor native. */
    {
        char cm_name[32];
        snprintf(cm_name, sizeof(cm_name), "_NET_WM_CM_S%d", pScreen->myNum);
        Atom cm_atom = MakeAtom(cm_name, strlen(cm_name), TRUE);
        if (cm_atom != BAD_RESOURCE && serverClient) {
            Selection *pSel = NULL;
            if (dixLookupSelection(&pSel, cm_atom, serverClient,
                                   DixSetAttrAccess) == Success && pSel) {
                pSel->window = pScreen->root->drawable.id;
                pSel->pWin = pScreen->root;
                pSel->client = serverClient;
                pSel->lastTimeChanged = currentTime;
            }
        }
    }

    pres->root_hooks_installed = true;

    for (size_t c = 0; c < pres->comp.num_clocks; c++)
        xstans_compositor_mark_crtc_dirty(&pres->comp, c);
}

void
xstans_kms_present_init(ScreenPtr pScreen, modesettingPtr ms)
{
    if (!pScreen || !ms)
        return;

    xstans_server_t *srv = xstans_server_default();
    if (!srv || xstans_server_compositor_mode(srv) != XSTANS_COMPOSITOR_MODE_NATIVE)
        return;

    ScrnInfoPtr pScrnCheck = xf86ScreenToScrn(pScreen);
    if (pScrnCheck && pScrnCheck->is_gpu)
        return;

    if (ms->xstans_present)
        return;

    xstans_kms_present_t *pres = calloc(1, sizeof(*pres));
    if (!pres)
        return;

    pres->screen = pScreen;
    pres->ms = ms;
    pres->next_flip_seq = 1u;

    xstans_compositor_init(&pres->comp);
    xstans_compositor_set_feedback_cb(&pres->comp, kms_present_feedback_cb, pres);
    for (size_t c = 0; c < XSTANS_MAX_CRTCS; c++)
        xstans_flip_init(&pres->flip_slots[c]);

#ifdef GLAMOR
    if (ms->drmmode.glamor && ms->drmmode.glamor_gbm && ms->drmmode.gbm) {
        pres->glamor_scene = glamor_xstans_scene_create(pScreen,
                                                        ms->drmmode.gbm,
                                                        ms->fd);
    }
    if (!pres->glamor_scene)
        pres->sw_scene = xstans_sw_scene_create(pScreen);
#else
    pres->sw_scene = xstans_sw_scene_create(pScreen);
#endif

    ms->xstans_present = pres;
    xstans_kms_present_sync_crtcs(ms);

    ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
    xf86DrvMsg(pScrn->scrnIndex, X_INFO,
               "xstans native scene compositor active (renderer=%s, atomic=%s)\n",
#ifdef GLAMOR
               pres->glamor_scene ? "glamor-gpu" : (pres->sw_scene ? "pixman-sw" : "none"),
#else
               pres->sw_scene ? "pixman-sw" : "none",
#endif
               ms->atomic_modeset ? "yes" : "no");
}

void
xstans_kms_present_fini(modesettingPtr ms)
{
    if (!ms || !ms->xstans_present)
        return;

    xstans_kms_present_t *pres = ms->xstans_present;

    if (pres->root_damage) {
        DamagePtr dmg = pres->root_damage;
        pres->root_damage = NULL;
        if (pres->screen && pres->screen->root)
            DamageUnregister(dmg);
        DamageDestroy(dmg);
    }

    xstans_server_t *srv = xstans_server_default();
    xstans_color_state_t sdr = xstans_color_state_srgb();

    for (size_t c = 0; c < XSTANS_MAX_CRTCS; c++) {
        if (pres->applied_hdr_valid[c] && pres->applied_hdr_color[c].hdr_enabled && srv) {
            xstans_output_t *out = xstans_server_output_by_id(srv, pres->applied_hdr_output_id[c]);
            if (out && out->commit_color_fn)
                (void) out->commit_color_fn(out, &sdr, out->driver_priv);
        }
        xstans_plan_flip_bundle_signal_release(&pres->prev_scanout_bundles[c], -1);
        xstans_plan_flip_bundle_release_all(&pres->prev_scanout_bundles[c]);

        if (pres->flip_slots[c].phase == XSTANS_FLIP_PENDING_KMS ||
            pres->flip_slots[c].phase == XSTANS_FLIP_QUEUED) {
            xstans_flip_quarantine(&pres->flip_slots[c]);
        }
        if (pres->gpu_fb_bufs[c]) {
            xstans_buffer_unref(pres->gpu_fb_bufs[c]);
            pres->gpu_fb_bufs[c] = NULL;
        }
    }

#ifdef GLAMOR
    if (pres->glamor_scene) {
        glamor_xstans_scene_destroy(pres->glamor_scene);
        pres->glamor_scene = NULL;
    }
#endif
    if (pres->sw_scene) {
        xstans_sw_scene_destroy(pres->sw_scene);
        pres->sw_scene = NULL;
    }

    free(pres);
    ms->xstans_present = NULL;
}

void
xstans_kms_present_sync_crtcs(modesettingPtr ms)
{
    if (!ms || !ms->xstans_present)
        return;

    xstans_kms_present_t *pres = ms->xstans_present;
    xstans_server_t *srv = xstans_server_default();
    if (!srv)
        return;

    ScrnInfoPtr pScrn = xf86ScreenToScrn(pres->screen);
    uint32_t gpu_id = pScrn ? (uint32_t) pScrn->scrnIndex : 0u;
    xstans_gpu_t *gpu = xstans_server_find_gpu(srv, gpu_id);
    if (!gpu && xstans_server_gpu_count(srv) > 0)
        gpu = xstans_server_gpu_at(srv, 0);
    if (!gpu)
        return;

    size_t nout = xstans_server_output_count(srv);
    for (size_t c = 0; c < gpu->num_crtcs && c < XSTANS_MAX_CRTCS; c++) {
        const xstans_crtc_t *crtc = &gpu->crtcs[c];
        if (!crtc->active)
            continue;
        uint32_t out_id = 0;
        bool vrr = false;
        uint32_t refresh_mhz = crtc->refresh_mhz ? crtc->refresh_mhz : 60000u;
        for (size_t i = 0; i < nout; i++) {
            const xstans_output_t *o = xstans_server_output_at(srv, i);
            if (o && o->crtc_id == crtc->crtc_id) {
                out_id = o->id;
                vrr = o->vrr_enabled;
                if (o->refresh_mhz)
                    refresh_mhz = o->refresh_mhz;
                break;
            }
        }
        xstans_compositor_configure_crtc(&pres->comp, c, crtc->crtc_id,
                                         out_id, refresh_mhz, vrr);
        xstans_compositor_mark_crtc_dirty(&pres->comp, c);
    }
}

void
xstans_kms_present_block_handler(ScreenPtr pScreen,
                                 modesettingPtr ms,
                                 void *timeout)
{
    if (!pScreen || !ms || !ms->xstans_present)
        return;

    ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
    if (!pScrn || !pScrn->vtSema)
        return;

    xstans_server_t *srv = xstans_server_default();
    if (!srv || xstans_server_compositor_mode(srv) != XSTANS_COMPOSITOR_MODE_NATIVE)
        return;

    xstans_kms_present_t *pres = ms->xstans_present;
    ensure_root_hooks(pScreen, pres);

    xstans_scene_t *scene = xstans_server_scene(srv);
    if (!scene)
        return;

    xstans_gpu_t *gpu = xstans_server_find_gpu(srv, (uint32_t) pScrn->scrnIndex);
    if (!gpu && xstans_server_gpu_count(srv) > 0)
        gpu = xstans_server_gpu_at(srv, 0);
    if (!gpu || gpu->num_crtcs == 0)
        return;

    size_t nout = xstans_server_output_count(srv);
    if (nout == 0)
        return;
    if (nout > XSTANS_MAX_OUTPUTS)
        nout = XSTANS_MAX_OUTPUTS;

    xstans_output_t outs[XSTANS_MAX_OUTPUTS];
    size_t filled_outs = 0;
    for (size_t i = 0; i < nout; i++) {
        const xstans_output_t *o = xstans_server_output_at(srv, i);
        if (o)
            outs[filled_outs++] = *o;
    }
    if (filled_outs == 0)
        return;

    /* Propagate scene output damage into per-CRTC dirty flags */
    for (size_t oi = 0; oi < filled_outs && oi < scene->num_output_states; oi++) {
        if (!scene->output_state[oi].has_damage)
            continue;
        for (size_t c = 0; c < pres->comp.num_clocks; c++) {
            if (pres->comp.clocks[c].configured &&
                pres->comp.clocks[c].output_id == outs[oi].id) {
                xstans_compositor_mark_crtc_dirty(&pres->comp, c);
            }
        }
    }

    uint64_t now_ns = monotonic_now_ns();
    bool any_due = false;
    uint64_t earliest_wait_ns = UINT64_MAX;

    for (size_t c = 0; c < pres->comp.num_clocks; c++) {
        const xstans_crtc_clock_t *clk = &pres->comp.clocks[c];
        if (!clk->configured || clk->flip_in_flight || !clk->damage_dirty)
            continue;
        if (xstans_compositor_crtc_due(&pres->comp, c, now_ns)) {
            any_due = true;
        } else if (clk->next_deadline_ns > now_ns) {
            uint64_t rem = clk->next_deadline_ns - now_ns;
            if (rem < earliest_wait_ns)
                earliest_wait_ns = rem;
        }
    }

    if (!any_due) {
        if (earliest_wait_ns != UINT64_MAX) {
            unsigned long delay_ms = (unsigned long) ((earliest_wait_ns + 999999ull) / 1000000ull);
            if (delay_ms < 1ul)
                delay_ms = 1ul;
            AdjustWaitForDelay(timeout, delay_ms);
        }
        return;
    }

    xstans_scene_update_visibility(scene, outs, filled_outs);

    /* Build per-CRTC scene inputs for the DRM-device-level plane allocator */
    xstans_crtc_scene_input_t inputs[XSTANS_MAX_CRTCS];
    xstans_scene_node_t *vis_storage[XSTANS_MAX_CRTCS][XSTANS_COMPOSITOR_MAX_QUADS];
    size_t out_index_for_input[XSTANS_MAX_CRTCS];
    size_t crtc_index_for_input[XSTANS_MAX_CRTCS];
    size_t num_inputs = 0;

    for (size_t c = 0; c < gpu->num_crtcs && c < XSTANS_MAX_CRTCS; c++) {
        if (!gpu->crtcs[c].active)
            continue;
        size_t oi = filled_outs;
        for (size_t k = 0; k < filled_outs; k++) {
            if (outs[k].crtc_id == gpu->crtcs[c].crtc_id) {
                oi = k;
                break;
            }
        }
        if (oi >= filled_outs)
            continue;

        size_t nvis = xstans_scene_collect_visible_for_output(
            scene, oi, vis_storage[num_inputs], XSTANS_COMPOSITOR_MAX_QUADS);

        /* Synchronize hardware HDR_OUTPUT_METADATA / Colorspace / max bpc
         * before selecting 8-bit/10-bit/FP16 scanout format & solving planes. */
        sync_output_hdr_color(pres, srv, c, &outs[oi], vis_storage[num_inputs], nvis);

        memset(&inputs[num_inputs], 0, sizeof(inputs[num_inputs]));
        inputs[num_inputs].crtc_id = gpu->crtcs[c].crtc_id;
        inputs[num_inputs].pipe_index = gpu->crtcs[c].pipe_index;
        inputs[num_inputs].output = &outs[oi];
        inputs[num_inputs].visible_nodes = vis_storage[num_inputs];
        inputs[num_inputs].num_visible_nodes = nvis;
        uint32_t fb_fourcc = xstans_compositor_select_scanout_fourcc(
            gpu, gpu->crtcs[c].pipe_index, &outs[oi]);
        if (!pres->gpu_fb_bufs[c] ||
            pres->gpu_fb_bufs[c]->width != outs[oi].physical_width ||
            pres->gpu_fb_bufs[c]->height != outs[oi].physical_height ||
            pres->gpu_fb_bufs[c]->fourcc != fb_fourcc) {
            if (pres->gpu_fb_bufs[c])
                xstans_buffer_unref(pres->gpu_fb_bufs[c]);
            pres->gpu_fb_bufs[c] = xstans_buffer_create(
                (uint64_t) (c + 1u), XSTANS_BUFFER_DMABUF,
                outs[oi].physical_width, outs[oi].physical_height,
                fb_fourcc, 0);
        }
        if (pres->gpu_fb_bufs[c])
            pres->gpu_fb_bufs[c]->kms_fb_id = ms->drmmode.fb_id;
        xstans_scene_node_t *ds_node =
            (oi < scene->num_output_states) ? scene->output_state[oi].direct_scanout_node : NULL;
        if (ds_node && ds_node->x11_window_id != 0 && serverClient) {
            WindowPtr ds_win = NULL;
            if (dixLookupWindow(&ds_win, (XID) ds_node->x11_window_id,
                                serverClient, DixReadAccess) == Success &&
                ds_win && ds_win->optional && ds_win->optional->boundingShape) {
                ds_node = NULL;
            }
        }
        inputs[num_inputs].direct_scanout_node = ds_node;
        inputs[num_inputs].gpu_composite_buffer = pres->gpu_fb_bufs[c];
        out_index_for_input[num_inputs] = oi;
        crtc_index_for_input[num_inputs] = c;
        num_inputs++;
    }

    if (num_inputs == 0)
        return;

    xstans_gpu_plan_t plan;
    if (!xstans_plane_alloc_solve(gpu, inputs, num_inputs,
                                  kms_atomic_test_plan, pres, &plan)) {
        return;
    }

    for (size_t idx = 0; idx < num_inputs; idx++) {
        size_t c = crtc_index_for_input[idx];
        size_t oi = out_index_for_input[idx];
        if (!xstans_compositor_crtc_due(&pres->comp, c, now_ns))
            continue;

        xf86CrtcPtr xf_crtc = find_xf86_crtc_by_id(pScrn, gpu->crtcs[c].crtc_id);
        if (!xf_crtc || !xf_crtc->enabled) {
            xstans_scene_clear_output_damage(scene, oi);
            continue;
        }

        kms_flip_req_t *freq = calloc(1, sizeof(*freq));
        if (!freq)
            continue;
        freq->pres = pres;
        freq->crtc_idx = c;
        freq->crtc_bit = 1u << (unsigned) gpu->crtcs[c].pipe_index;
        freq->plan = plan;

        uint32_t fb_id = ms->drmmode.fb_id;
        uint32_t gpu_scanout_fb = 0;
        bool rendered_native = false;

        /* Resolve direct-scanout client kms_fb_id when GPU composition is bypassed */
        if (plan.crtcs[idx].direct_scanout_active) {
            for (size_t a = 0; a < plan.num_assignments; a++) {
                const xstans_plane_assignment_t *as = &plan.assignments[a];
                if (as->active && as->crtc_id == gpu->crtcs[c].crtc_id &&
                    as->is_direct_scanout && as->buffer && as->buffer->kms_fb_id != 0) {
                    fb_id = as->buffer->kms_fb_id;
                    rendered_native = true;
                    break;
                }
            }
        }

        if (xstans_compositor_build_gpu_pass(gpu, &plan, scene, &outs[oi],
                                             oi, idx, &freq->pass)) {
            freq->has_pass = true;
#ifdef GLAMOR
            if (pres->glamor_scene && !pres->quarantined[c] &&
                plan.crtcs[idx].needs_gpu_composite) {
                uint32_t scanout_fb = 0;
                struct gbm_bo *scanout_bo = NULL;
                if (glamor_xstans_scene_render_pass(pres->glamor_scene, c,
                                                    &freq->pass,
                                                    &scanout_fb, &scanout_bo) &&
                    scanout_fb != 0) {
                    fb_id = scanout_fb;
                    gpu_scanout_fb = scanout_fb;
                    freq->gpu_scanout_fb = scanout_fb;
                    rendered_native = true;
                } else {
                    xstans_flip_quarantine(&pres->flip_slots[c]);
                    pres->quarantined[c] = true;
                }
            }
#endif
            if (!rendered_native && pres->sw_scene &&
                plan.crtcs[idx].needs_gpu_composite) {
                if (xstans_sw_scene_render_pass(pres->sw_scene, &freq->pass,
                                                xf_crtc->x, xf_crtc->y)) {
                    rendered_native = true;
                }
            }
        }

        if (pres->flip_slots[c].phase == XSTANS_FLIP_QUARANTINED)
            xstans_flip_recover(&pres->flip_slots[c]);

        bool want_vrr = plan.crtcs[idx].vrr_requested && outs[oi].vrr_capable;
        uint32_t flip_flags = DRM_MODE_PAGE_FLIP_EVENT;
        if (plan.crtcs[idx].async_flip_requested && ms->drmmode.can_async_flip)
            flip_flags |= DRM_MODE_PAGE_FLIP_ASYNC;

        uint64_t flip_seq = pres->next_flip_seq++;
        xstans_plane_alloc_bind_flip(&pres->flip_slots[c],
                                     &freq->bundle,
                                     &plan,
                                     flip_seq,
                                     fb_id,
                                     freq->crtc_bit,
                                     0,
                                     NULL,
                                     NULL);
        xstans_plan_flip_bundle_capture_crtc(&freq->scanout_bundle,
                                             &plan,
                                             gpu->crtcs[c].crtc_id);

        uint32_t qseq = ms_drm_queue_alloc(xf_crtc, freq,
                                           ms_xstans_flip_handler,
                                           ms_xstans_flip_abort);
        if (!qseq) {
            xstans_plan_flip_bundle_release_all(&freq->scanout_bundle);
            xstans_flip_quarantine(&pres->flip_slots[c]);
            free(freq);
            continue;
        }

        xstans_flip_mark_submitted(&pres->flip_slots[c]);
        xstans_compositor_mark_flip_submitted(&pres->comp, c);

        bool had_pass = freq->has_pass;
        xstans_compositor_pass_t fallback_pass;
        if (had_pass)
            fallback_pass = freq->pass;

        /* Primary path: true non-blocking multi-plane drmModeAtomicCommit
         * with IN_FENCE_FD, OUT_FENCE_PTR, inline VRR, and stale overlay disable. */
        int rc = -ENOTSUP;
        if (ms->atomic_modeset) {
            rc = kms_atomic_commit_crtc(pres, c, gpu->crtcs[c].crtc_id,
                                        &plan, gpu_scanout_fb, want_vrr,
                                        plan.crtcs[idx].async_flip_requested,
                                        qseq);
        }

        if (rc != 0) {
            /* Legacy / non-atomic fallback */
            if (want_vrr != pres->vrr_applied[c]) {
                drmmode_crtc_set_vrr(xf_crtc, want_vrr ? TRUE : FALSE);
                pres->vrr_applied[c] = want_vrr;
            }
            int src_x = rendered_native ? 0 : xf_crtc->x;
            int src_y = rendered_native ? 0 : xf_crtc->y;
            rc = drmmode_crtc_flip(xf_crtc, fb_id, src_x, src_y,
                                   flip_flags, (void *) (uintptr_t) qseq);
            if (rc == 0) {
                xstans_plan_flip_bundle_signal_release(&pres->prev_scanout_bundles[c], -1);
            }
        }

        if (rc == 0) {
#ifdef GLAMOR
            if (pres->glamor_scene && gpu_scanout_fb != 0)
                glamor_xstans_scene_note_flip_submitted(pres->glamor_scene,
                                                        c, gpu_scanout_fb);
#endif
            xstans_scene_clear_output_damage(scene, oi);
        } else if (rc == -EBUSY || (rc < 0 && errno == EBUSY)) {
            /* Transient KMS backpressure (common on non-atomic drivers such as
             * radeon when a previous vblank has not completed yet): do NOT
             * quarantine Glamor and do NOT drop scene damage — retry shortly. */
            freq->transient_busy = true;
            ms_drm_abort_seq(pScrn, qseq);
            AdjustWaitForDelay(timeout, 4);
        } else {
            ms_drm_abort_seq(pScrn, qseq);
            /* If pageflip is unavailable on a software KMS driver (e.g. bochs),
             * still advance compositor presentation feedback so clients never stall. */
            xstans_compositor_on_crtc_presented(&pres->comp, c, now_ns,
                                                &plan,
                                                had_pass ? &fallback_pass : NULL);
            xstans_scene_clear_output_damage(scene, oi);
        }
    }
}

Bool
xstans_kms_present_uses_sw_scene(modesettingPtr ms)
{
    if (!ms || !ms->xstans_present)
        return FALSE;
    return ms->xstans_present->sw_scene != NULL ? TRUE : FALSE;
}
