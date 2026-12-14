/* SPDX-License-Identifier: MIT
 *
 * Wave 6D test suite (ADR-005 / ADR-006):
 *   1. Single-CRTC fullscreen opaque direct scanout (+ VRR & async tearing).
 *   2. HDR-vs-SDR color mismatch forces GPU composition fallback for tone-mapping.
 *   3. Zero-copy YUV NV12 video overlay promotion + hardware cursor plane.
 *   4. Multi-CRTC shared-overlay contention with simulated DRM_MODE_ATOMIC_TEST_ONLY
 *      bandwidth limit -> deterministic demotion of lower-priority overlay while
 *      preserving higher-priority NV12 video overlay.
 *   5. Incompatible DRM modifier rejection -> clean GPU composition fallback.
 *   6. xstans_plane_alloc_bind_flip() integration with xstans_flip_slot_t and
 *      xstans_buffer_t retirement callbacks (normal completion AND quarantine).
 *   7. XSTANS-SURFACE v2.0 wire struct builders & exact byte framing checks.
 *
 * Compiled strictly against xstans_public_inc.
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "xstans/buffer.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/pageflip.h"
#include "xstans/plane_alloc.h"
#include "xstans/scene.h"
#include "xstans/surface.h"
#include "xstans/surface_proto.h"

static void
build_dual_crtc_gpu(xstans_gpu_t *gpu)
{
    xstans_gpu_init(gpu, 0, "mock-amdgpu", -1);
    gpu->atomic_capable = true;
    gpu->async_flip_capable = true;
    gpu->addfb2_modifiers = true;

    xstans_gpu_add_crtc(gpu, 100, 0);
    xstans_gpu_add_crtc(gpu, 101, 1);

    /* CRTC 0 primary + cursor */
    xstans_plane_t *p0 = xstans_gpu_add_plane(gpu, 10, XSTANS_PLANE_PRIMARY, 1u << 0);
    xstans_plane_add_format(p0, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_plane_add_format(p0, XSTANS_FORMAT_XRGB2101010, 0ULL);
    p0->can_scale = false;

    xstans_plane_t *cur0 = xstans_gpu_add_plane(gpu, 11, XSTANS_PLANE_CURSOR, 1u << 0);
    xstans_plane_add_format(cur0, XSTANS_FORMAT_ARGB8888, 0ULL);
    cur0->can_alpha = true;

    /* CRTC 1 primary */
    xstans_plane_t *p1 = xstans_gpu_add_plane(gpu, 20, XSTANS_PLANE_PRIMARY, 1u << 1);
    xstans_plane_add_format(p1, XSTANS_FORMAT_XRGB8888, 0ULL);

    /* Two shared overlay planes usable on either CRTC 0 or CRTC 1 */
    for (uint32_t id = 30; id <= 31; id++) {
        xstans_plane_t *ov = xstans_gpu_add_plane(gpu, id, XSTANS_PLANE_OVERLAY, 0x3u);
        xstans_plane_add_format(ov, XSTANS_FORMAT_XRGB8888, 0ULL);
        xstans_plane_add_format(ov, XSTANS_FORMAT_NV12, 0ULL);
        xstans_plane_add_format(ov, XSTANS_FORMAT_P010, 0ULL);
        ov->can_scale = true;
        ov->can_alpha = false;
    }
}

/* Mock DRM_MODE_ATOMIC_TEST_ONLY that enforces a device-wide limit of at most
 * N simultaneous active OVERLAY planes across all CRTCs (simulating shared
 * display-controller memory bandwidth / scaler limits). */
static bool
mock_atomic_max_overlays(const xstans_gpu_t *gpu,
                         const xstans_gpu_plan_t *plan,
                         void *user_data)
{
    (void) gpu;
    size_t max_ov = *(const size_t *) user_data;
    size_t active_ov = 0;
    for (size_t i = 0; i < plan->num_assignments; i++) {
        if (plan->assignments[i].active && plan->assignments[i].is_overlay)
            active_ov++;
    }
    return active_ov <= max_ov;
}

static bool
mock_atomic_reject_direct_scanout(const xstans_gpu_t *gpu,
                                  const xstans_gpu_plan_t *plan,
                                  void *user_data)
{
    (void) gpu;
    (void) user_data;
    for (size_t i = 0; i < plan->num_assignments; i++) {
        if (plan->assignments[i].active && plan->assignments[i].is_direct_scanout)
            return false;
    }
    return true;
}

static void
test_direct_scanout_and_hdr_mismatch(void)
{
    xstans_gpu_t gpu;
    build_dual_crtc_gpu(&gpu);

    xstans_output_t out0;
    xstans_output_init(&out0, 0, "DP-1");
    xstans_output_set_geometry(&out0, 0, 0, 2560, 1440, 2560, 1440);
    out0.connected = true;
    out0.vrr_capable = true;

    xstans_buffer_t *gpu_fb =
        xstans_buffer_create(1, XSTANS_BUFFER_DMABUF, 2560, 1440, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_t *game_buf =
        xstans_buffer_create(2, XSTANS_BUFFER_DMABUF, 2560, 1440, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_t *cur_buf =
        xstans_buffer_create(3, XSTANS_BUFFER_DMABUF, 32, 32, XSTANS_FORMAT_ARGB8888, 0ULL);

    xstans_surface_t game_surf, cur_surf;
    xstans_surface_init(&game_surf, 10, 1);
    xstans_surface_attach_buffer(&game_surf, game_buf);
    xstans_surface_set_opaque_rect(&game_surf, true, (xstans_rect_t){ 0, 0, 2560, 1440 });
    xstans_surface_set_presentation(&game_surf, XSTANS_TEARING_PREFER_ASYNC, true, true);
    xstans_surface_commit(&game_surf);

    xstans_surface_init(&cur_surf, 11, 1);
    xstans_surface_attach_buffer(&cur_surf, cur_buf);
    xstans_surface_commit(&cur_surf);

    xstans_scene_t scene;
    xstans_scene_init(&scene);
    xstans_scene_node_t *game = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x10);
    xstans_scene_node_attach_surface(game, &game_surf);
    xstans_scene_node_set_geometry(game, 0, 0, 2560, 1440);
    xstans_scene_node_set_z_order(game, 10);
    xstans_scene_node_set_visible(game, true);

    xstans_scene_node_t *cursor = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_CURSOR, 0);
    xstans_scene_node_attach_surface(cursor, &cur_surf);
    xstans_scene_node_set_geometry(cursor, 200, 200, 32, 32);
    xstans_scene_node_set_z_order(cursor, 100);
    xstans_scene_node_set_visible(cursor, true);

    xstans_scene_update_visibility(&scene, &out0, 1);
    assert(scene.output_state[0].direct_scanout_node == game);

    xstans_scene_node_t *vis[8];
    size_t nvis = xstans_scene_collect_visible_for_output(&scene, 0, vis, 8);

    xstans_crtc_scene_input_t in0 = {
        .crtc_id = 100,
        .pipe_index = 0,
        .output = &out0,
        .visible_nodes = vis,
        .num_visible_nodes = nvis,
        .direct_scanout_node = scene.output_state[0].direct_scanout_node,
        .gpu_composite_buffer = gpu_fb,
    };

    /* Case 1: Fullscreen game gets direct scanout + VRR + async tearing + HW cursor */
    xstans_gpu_plan_t plan;
    assert(xstans_plane_alloc_solve(&gpu, &in0, 1, NULL, NULL, &plan));
    assert(plan.valid);
    assert(plan.crtcs[0].direct_scanout_active == true);
    assert(plan.crtcs[0].needs_gpu_composite == false);
    assert(plan.crtcs[0].vrr_requested == true);
    assert(plan.crtcs[0].async_flip_requested == true);
    assert(plan.crtcs[0].num_assigned_planes == 2u); /* primary + cursor */

    /* Case 2: Kernel atomic test rejects direct scanout -> deterministic GPU fallback */
    assert(xstans_plane_alloc_solve(&gpu, &in0, 1, mock_atomic_reject_direct_scanout, NULL, &plan));
    assert(plan.valid);
    assert(plan.demoted_direct_scanouts == 1u);
    assert(plan.crtcs[0].direct_scanout_active == false);
    assert(plan.crtcs[0].needs_gpu_composite == true);
    assert(plan.atomic_test_calls == 2u);

    /* Case 3: HDR surface on SDR output cannot bypass glamor_color -> GPU fallback */
    xstans_color_state_t hdr = game_surf.committed.color;
    hdr.primaries = XSTANS_PRIMARIES_BT2020;
    hdr.transfer = XSTANS_TRANSFER_PQ;
    hdr.hdr_enabled = true;
    xstans_surface_set_color(&game_surf, &hdr);
    xstans_surface_commit(&game_surf);

    assert(xstans_plane_alloc_solve(&gpu, &in0, 1, NULL, NULL, &plan));
    assert(plan.valid);
    assert(plan.crtcs[0].direct_scanout_active == false);
    assert(plan.crtcs[0].needs_gpu_composite == true);

    /* Case 4: Incompatible DRM modifier forces GPU fallback */
    xstans_color_state_t sdr = out0.color;
    xstans_surface_set_color(&game_surf, &sdr);
    xstans_buffer_t *tiled_buf =
        xstans_buffer_create(4, XSTANS_BUFFER_DMABUF, 2560, 1440,
                             XSTANS_FORMAT_XRGB8888, 0x0200000000000001ULL);
    xstans_surface_attach_buffer(&game_surf, tiled_buf);
    xstans_surface_commit(&game_surf);

    assert(xstans_plane_alloc_solve(&gpu, &in0, 1, NULL, NULL, &plan));
    assert(plan.valid && plan.crtcs[0].needs_gpu_composite == true);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&game_surf);
    xstans_surface_fini(&cur_surf);
    xstans_buffer_unref(tiled_buf);
    xstans_buffer_unref(cur_buf);
    xstans_buffer_unref(game_buf);
    xstans_buffer_unref(gpu_fb);
}

static void
test_multi_crtc_overlay_contention_and_nv12_priority(void)
{
    xstans_gpu_t gpu;
    build_dual_crtc_gpu(&gpu);

    xstans_output_t outs[2];
    xstans_output_init(&outs[0], 0, "DP-1");
    xstans_output_set_geometry(&outs[0], 0, 0, 1920, 1080, 1920, 1080);
    outs[0].connected = true;

    xstans_output_init(&outs[1], 1, "HDMI-A-1");
    xstans_output_set_geometry(&outs[1], 1920, 0, 1920, 1080, 1920, 1080);
    outs[1].connected = true;

    xstans_buffer_t *fb0 = xstans_buffer_create(10, XSTANS_BUFFER_DMABUF, 1920, 1080, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_t *fb1 = xstans_buffer_create(11, XSTANS_BUFFER_DMABUF, 1920, 1080, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_t *vid_buf = xstans_buffer_create(12, XSTANS_BUFFER_DMABUF, 1280, 720, XSTANS_FORMAT_NV12, 0ULL);
    xstans_buffer_t *rgb_buf = xstans_buffer_create(13, XSTANS_BUFFER_DMABUF, 800, 600, XSTANS_FORMAT_XRGB8888, 0ULL);

    xstans_surface_t vid_surf, rgb_surf;
    xstans_surface_init(&vid_surf, 50, 1);
    xstans_surface_attach_buffer(&vid_surf, vid_buf);
    xstans_surface_commit(&vid_surf);

    xstans_surface_init(&rgb_surf, 51, 2);
    xstans_surface_attach_buffer(&rgb_surf, rgb_buf);
    xstans_surface_commit(&rgb_surf);

    xstans_scene_t scene;
    xstans_scene_init(&scene);
    /* CRTC 0 has a hardware-decoded NV12 video window */
    xstans_scene_node_t *vid_node = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x50);
    xstans_scene_node_attach_surface(vid_node, &vid_surf);
    xstans_scene_node_set_geometry(vid_node, 100, 100, 1280, 720);
    xstans_scene_node_set_visible(vid_node, true);

    /* CRTC 1 has a regular RGB window */
    xstans_scene_node_t *rgb_node = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x51);
    xstans_scene_node_attach_surface(rgb_node, &rgb_surf);
    xstans_scene_node_set_geometry(rgb_node, 2020, 100, 800, 600);
    xstans_scene_node_set_visible(rgb_node, true);

    xstans_scene_update_visibility(&scene, outs, 2);
    xstans_scene_node_t *vis0[4], *vis1[4];
    size_t n0 = xstans_scene_collect_visible_for_output(&scene, 0, vis0, 4);
    size_t n1 = xstans_scene_collect_visible_for_output(&scene, 1, vis1, 4);

    xstans_crtc_scene_input_t inputs[2] = {
        { .crtc_id = 100, .pipe_index = 0, .output = &outs[0],
          .visible_nodes = vis0, .num_visible_nodes = n0, .gpu_composite_buffer = fb0 },
        { .crtc_id = 101, .pipe_index = 1, .output = &outs[1],
          .visible_nodes = vis1, .num_visible_nodes = n1, .gpu_composite_buffer = fb1 },
    };

    /* Device-wide atomic limit = 1 simultaneous overlay across both CRTCs:
     * allocator must keep CRTC 0's NV12 video overlay and demote CRTC 1's RGB overlay! */
    size_t max_ov = 1u;
    xstans_gpu_plan_t plan;
    assert(xstans_plane_alloc_solve(&gpu, inputs, 2, mock_atomic_max_overlays, &max_ov, &plan));
    assert(plan.valid);
    assert(plan.demoted_overlays == 1u);
    assert(plan.atomic_test_calls == 2u);

    bool nv12_kept = false, rgb_kept = false;
    for (size_t i = 0; i < plan.num_assignments; i++) {
        if (!plan.assignments[i].active || !plan.assignments[i].is_overlay)
            continue;
        if (plan.assignments[i].node == vid_node)
            nv12_kept = true;
        if (plan.assignments[i].node == rgb_node)
            rgb_kept = true;
    }
    assert(nv12_kept == true);
    assert(rgb_kept == false);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&vid_surf);
    xstans_surface_fini(&rgb_surf);
    xstans_buffer_unref(fb0);
    xstans_buffer_unref(fb1);
    xstans_buffer_unref(vid_buf);
    xstans_buffer_unref(rgb_buf);
}

typedef struct {
    int  buf_retires;
    int  flip_releases;
    bool last_quarantined;
} flip_bind_tracker_t;

static void
on_bound_buf_retire(xstans_buffer_t *buf, void *user_data)
{
    flip_bind_tracker_t *t = user_data;
    (void) buf;
    t->buf_retires++;
}

static void
on_bound_flip_release(uint64_t seq, uint64_t release_point, bool quarantined, void *user_data)
{
    flip_bind_tracker_t *t = user_data;
    (void) seq;
    (void) release_point;
    t->flip_releases++;
    t->last_quarantined = quarantined;
}

static void
test_flip_bundle_retirement_and_quarantine(void)
{
    xstans_gpu_t gpu;
    build_dual_crtc_gpu(&gpu);

    xstans_output_t out0;
    xstans_output_init(&out0, 0, "DP-1");
    xstans_output_set_geometry(&out0, 0, 0, 1920, 1080, 1920, 1080);
    out0.connected = true;

    /* 1. Normal completion path */
    flip_bind_tracker_t t1 = { 0 };
    xstans_buffer_t *fb = xstans_buffer_create(77, XSTANS_BUFFER_DMABUF, 1920, 1080, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_set_retire_cb(fb, on_bound_buf_retire, &t1);

    xstans_crtc_scene_input_t in = {
        .crtc_id = 100, .pipe_index = 0, .output = &out0, .gpu_composite_buffer = fb
    };
    xstans_gpu_plan_t plan;
    assert(xstans_plane_alloc_solve(&gpu, &in, 1, NULL, NULL, &plan));

    xstans_flip_slot_t slot;
    xstans_plan_flip_bundle_t bundle;
    xstans_flip_init(&slot);
    assert(xstans_plane_alloc_bind_flip(&slot, &bundle, &plan, 1u, 900u, 0x1u, 42u,
                                        on_bound_flip_release, &t1));
    assert(xstans_buffer_refcount(fb) == 2u);
    xstans_buffer_unref(fb); /* caller drops ref; flip slot still keeps buffer alive */
    assert(t1.buf_retires == 0);

    assert(xstans_flip_mark_submitted(&slot));
    assert(xstans_flip_complete_crtc(&slot, 0x1u));
    assert(t1.buf_retires == 1 && t1.flip_releases == 1 && !t1.last_quarantined);

    /* 2. Quarantine fail-safe path (GPU reset / atomic commit error) */
    flip_bind_tracker_t t2 = { 0 };
    xstans_buffer_t *fb2 = xstans_buffer_create(78, XSTANS_BUFFER_DMABUF, 1920, 1080, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_set_retire_cb(fb2, on_bound_buf_retire, &t2);
    in.gpu_composite_buffer = fb2;
    assert(xstans_plane_alloc_solve(&gpu, &in, 1, NULL, NULL, &plan));

    xstans_flip_init(&slot);
    assert(xstans_plane_alloc_bind_flip(&slot, &bundle, &plan, 2u, 901u, 0x1u, 43u,
                                        on_bound_flip_release, &t2));
    xstans_buffer_unref(fb2);
    xstans_flip_quarantine(&slot);
    assert(t2.buf_retires == 1 && t2.flip_releases == 1 && t2.last_quarantined);
}

static void
test_surface_proto_v2_builders(void)
{
    xXstansSurfaceQueryVersionReq qv = xstans_surface_req_query_version(140);
    assert(qv.reqType == 140 && qv.surfaceReqType == X_XstansSurfaceQueryVersion && qv.length == 2);
    assert(qv.client_major == 2 && qv.client_minor == 0);

    xXstansSurfaceQueryCompositorModeReq qm = xstans_surface_req_query_compositor_mode(140);
    assert(qm.surfaceReqType == X_XstansSurfaceQueryCompositorMode && qm.length == 1);

    xXstansSurfaceSetViewportReq vp = xstans_surface_req_set_viewport(
        140, 0x400001u, true, 0, 0, 3840u << 16, 2160u << 16, 2560, 1440, 180, XSTANS_TRANSFORM_NORMAL);
    assert(vp.length == 10 && vp.scale_120 == 180 && vp.has_src_rect == 1);

    xXstansSurfaceSetPresentationReq pr =
        xstans_surface_req_set_presentation(140, 0x400001u, XSTANS_TEARING_PREFER_ASYNC, true, true, true);
    assert(pr.length == 3 && pr.tearing_pref == XSTANS_TEARING_PREFER_ASYNC && pr.vrr_hint == 1);

    xXstansSurfaceCommitReq cm = xstans_surface_req_commit(
        140, 0x400001u, XSTANS_COMMIT_FLAG_RESIZE_ACK | XSTANS_COMMIT_FLAG_REQUEST_FEEDBACK, 99u);
    assert(cm.length == 6 && cm.resize_serial == 99u);
}

typedef struct {
    int release_count;
    int got_valid_fd;
} out_fence_tracker_t;

static void
on_scanout_release_cb(xstans_buffer_t *buf, int release_fence_fd, void *user_data)
{
    (void) buf;
    out_fence_tracker_t *t = user_data;
    t->release_count++;
    if (release_fence_fd >= 0 && fcntl(release_fence_fd, F_GETFD) != -1)
        t->got_valid_fd = 1;
}

static void
test_in_formats_modifiers_and_out_fence_handoff(void)
{
    /* 1. Verify > 32 format-modifier pairs fit in 256-entry plane table + strict modifier matching */
    xstans_gpu_t gpu;
    xstans_gpu_init(&gpu, 0, "mod-gpu", -1);
    xstans_crtc_t *crtc = xstans_gpu_add_crtc(&gpu, 50, 0);
    assert(crtc != NULL);
    crtc->active = true;
    crtc->mode_width = 1920;
    crtc->mode_height = 1080;
    crtc->refresh_mhz = 144000;

    xstans_plane_t *pri = xstans_gpu_add_plane(&gpu, 60, XSTANS_PLANE_PRIMARY, 1u);
    assert(pri != NULL);
    const uint64_t mod_tiled = 0x0300000000000010ULL; /* GPU tiled modifier */
    const uint64_t mod_unsupported = 0x0300000000000099ULL;
    for (uint32_t i = 0; i < 40u; i++) {
        assert(xstans_plane_add_format(pri, XSTANS_FORMAT_XRGB8888, (uint64_t) i));
    }
    assert(xstans_plane_add_format(pri, XSTANS_FORMAT_XRGB8888, mod_tiled));
    assert(pri->num_formats == 41u);
    assert(xstans_plane_supports_format(pri, XSTANS_FORMAT_XRGB8888, mod_tiled));
    assert(!xstans_plane_supports_format(pri, XSTANS_FORMAT_XRGB8888, mod_unsupported));
    assert(xstans_plane_supports_format(pri, XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_INVALID));

    /* 2. Verify per-CRTC scanout bundle capture + OUT_FENCE_PTR handoff to previous frame */
    xstans_output_t out;
    xstans_output_init(&out, 0, "DP-1");
    xstans_output_set_geometry(&out, 0, 0, 1920, 1080, 1920, 1080);
    out.connected = true;
    out.crtc_id = 50;

    xstans_scene_t scene;
    xstans_scene_init(&scene);

    xstans_buffer_t *frame1_buf =
        xstans_buffer_create(801, XSTANS_BUFFER_DMABUF, 1920, 1080,
                             XSTANS_FORMAT_XRGB8888, mod_tiled);
    assert(frame1_buf != NULL);
    frame1_buf->kms_fb_id = 701u;
    out_fence_tracker_t trk = { 0, 0 };
    xstans_buffer_set_release_cb(frame1_buf, on_scanout_release_cb, &trk);

    xstans_surface_t surf;
    xstans_surface_init(&surf, 0x8001u, 1);
    xstans_surface_set_geometry(&surf, 0, 0, 1920, 1080, 1920, 1080);
    xstans_surface_set_opaque_rect(&surf, true, (xstans_rect_t){ 0, 0, 1920, 1080 });
    xstans_surface_attach_buffer(&surf, frame1_buf);
    (void) xstans_surface_commit(&surf);

    xstans_scene_node_t *node =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x8001u);
    xstans_scene_node_attach_surface(node, &surf);
    xstans_scene_node_set_geometry(node, 0, 0, 1920, 1080);
    xstans_scene_node_set_z_order(node, 10);
    xstans_scene_node_set_visible(node, true);

    xstans_scene_update_visibility(&scene, &out, 1);
    assert(scene.output_state[0].direct_scanout_node == node);

    xstans_buffer_t *gpu_fb =
        xstans_buffer_create(802, XSTANS_BUFFER_DMABUF, 1920, 1080,
                             XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_scene_node_t *vis[4];
    size_t nvis = xstans_scene_collect_visible_for_output(&scene, 0, vis, 4);
    xstans_crtc_scene_input_t in = {
        .crtc_id = 50,
        .pipe_index = 0,
        .output = &out,
        .visible_nodes = vis,
        .num_visible_nodes = nvis,
        .direct_scanout_node = node,
        .gpu_composite_buffer = gpu_fb,
    };
    xstans_gpu_plan_t plan;
    assert(xstans_plane_alloc_solve(&gpu, &in, 1, NULL, NULL, &plan));
    assert(plan.crtcs[0].direct_scanout_active == true);

    xstans_plan_flip_bundle_t prev_bundle;
    xstans_plan_flip_bundle_capture_crtc(&prev_bundle, &plan, 50);
    assert(prev_bundle.num_buffers == 1u && prev_bundle.buffers[0] == frame1_buf);

    /* Simulate frame 2 atomic commit returning OUT_FENCE_PTR fd */
    int fake_out_pipe[2];
    assert(pipe(fake_out_pipe) == 0);
    xstans_plan_flip_bundle_signal_release(&prev_bundle, fake_out_pipe[0]);
    close(fake_out_pipe[0]);
    close(fake_out_pipe[1]);

    assert(trk.release_count == 1 && trk.got_valid_fd == 1);

    /* Calling signal_release again must be a no-op (single-fire guarantee) */
    xstans_plan_flip_bundle_signal_release(&prev_bundle, -1);
    assert(trk.release_count == 1);

    xstans_plan_flip_bundle_release_all(&prev_bundle);
    assert(prev_bundle.num_buffers == 0u);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&surf);
    xstans_buffer_unref(frame1_buf);
    xstans_buffer_unref(gpu_fb);
}

int
main(void)
{
    test_direct_scanout_and_hdr_mismatch();
    test_multi_crtc_overlay_contention_and_nv12_priority();
    test_flip_bundle_retirement_and_quarantine();
    test_surface_proto_v2_builders();
    test_in_formats_modifiers_and_out_fence_handoff();
    printf("xstans:plane-alloc-unit: global DRM plane allocator, IN_FORMATS, OUT_FENCE & XSTANS-SURFACE v2 passed\n");
    return 0;
}
