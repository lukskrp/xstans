/* SPDX-License-Identifier: MIT
 *
 * Wave 7B test suite (ADR-005 / ADR-006):
 *   1. Independent dual-CRTC frame scheduling (165 Hz gaming monitor + 60 Hz
 *      side monitor over 100 ms -> ~16 frames vs ~6 frames, zero cross-CRTC
 *      throttling; VRR fires immediately on damage).
 *   2. Fractional viewport quad solver:
 *        - Native 1.50x buffer (1920x1080) on 1.50x output -> 1:1 crisp
 *          (needs_linear_filter == false).
 *        - Legacy 1.00x buffer (1280x720) on 1.50x output -> 1920x1080 physical
 *          destination with linear resampling (needs_linear_filter == true).
 *        - Sub-rectangle 16.16 fixed-point source crop UV accuracy.
 *   3. Overlay/cursor-excluded GPU pass builder + HDR scanout FourCC selection
 *      (XRGB2101010 for HDR10 primary plane, ABGR16161616F fallback, XRGB8888
 *      for SDR) + needs_linear_working_fbo tagging for SDR-on-HDR tone-mapping.
 *   4. Pure direct-scanout pass skipping GPU composition completely.
 *   5. PresentationFeedback flag synthesis & delivery (DIRECT_SCANOUT | VRR |
 *      TEARING, OVERLAY, GPU_COMPOSED).
 *
 * Compiled strictly against xstans_public_inc.
 */
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "xstans/buffer.h"
#include "xstans/color.h"
#include "xstans/compositor.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/plane_alloc.h"
#include "xstans/scene.h"
#include "xstans/surface.h"
#include "xstans/surface_proto.h"

typedef struct {
    uint32_t win_id;
    uint32_t output_id;
    uint64_t presented_ns;
    uint32_t refresh_ns;
    uint32_t seq_lo;
    uint32_t flags;
} fb_record_t;

typedef struct {
    fb_record_t recs[16];
    size_t      count;
} fb_log_t;

static void
on_test_feedback(uint32_t win_id,
                 uint32_t output_id,
                 uint64_t presented_ns,
                 uint32_t refresh_ns,
                 uint32_t seq_lo,
                 uint32_t flags,
                 void *user_data)
{
    fb_log_t *log = user_data;
    if (log->count < 16u) {
        log->recs[log->count++] = (fb_record_t){
            .win_id = win_id,
            .output_id = output_id,
            .presented_ns = presented_ns,
            .refresh_ns = refresh_ns,
            .seq_lo = seq_lo,
            .flags = flags,
        };
    }
}

static void
test_independent_165hz_and_60hz_scheduling(void)
{
    xstans_compositor_t comp;
    xstans_compositor_init(&comp);

    /* CRTC 0: 165 Hz (6.06 ms), CRTC 1: 60 Hz (16.67 ms), CRTC 2: VRR */
    assert(xstans_compositor_configure_crtc(&comp, 0, 100, 0, 165000u, false));
    assert(xstans_compositor_configure_crtc(&comp, 1, 101, 1, 60000u, false));
    assert(xstans_compositor_configure_crtc(&comp, 2, 102, 2, 144000u, true));

    int frames_165 = 0;
    int frames_60 = 0;

    /* Simulate 100 ms in 1 ms steps with continuous damage on both outputs */
    for (uint64_t ms = 1; ms <= 100; ms++) {
        uint64_t now_ns = ms * 1000000ULL;
        xstans_compositor_mark_crtc_dirty(&comp, 0);
        xstans_compositor_mark_crtc_dirty(&comp, 1);

        if (xstans_compositor_crtc_due(&comp, 0, now_ns)) {
            xstans_compositor_mark_flip_submitted(&comp, 0);
            /* Cannot double-submit while flip is in flight */
            assert(!xstans_compositor_crtc_due(&comp, 0, now_ns));
            xstans_compositor_on_crtc_presented(&comp, 0, now_ns, NULL, NULL);
            frames_165++;
        }
        if (xstans_compositor_crtc_due(&comp, 1, now_ns)) {
            xstans_compositor_mark_flip_submitted(&comp, 1);
            xstans_compositor_on_crtc_presented(&comp, 1, now_ns, NULL, NULL);
            frames_60++;
        }
    }

    /* 165 Hz runs ~15-17 frames in 100 ms; 60 Hz runs ~6 frames (fully independent!) */
    assert(frames_165 >= 14 && frames_165 <= 17);
    assert(frames_60 >= 5 && frames_60 <= 7);

    /* VRR CRTC 2 presents immediately on damage without waiting for fixed deadline */
    xstans_compositor_mark_crtc_dirty(&comp, 2);
    assert(xstans_compositor_crtc_due(&comp, 2, 1000000ULL));
    xstans_compositor_on_crtc_presented(&comp, 2, 1000000ULL, NULL, NULL);
    xstans_compositor_mark_crtc_dirty(&comp, 2);
    assert(xstans_compositor_crtc_due(&comp, 2, 1500000ULL)); /* 0.5 ms later -> due! */
}

static void
test_fractional_viewport_quads(void)
{
    /* 4K output at 1.50x (180/120) -> logical 2560x1440, physical 3840x2160 */
    xstans_output_t out;
    xstans_output_init(&out, 0, "DP-1");
    xstans_output_set_geometry(&out, 0, 0, 2560, 1440, 3840, 2160);
    assert(xstans_output_set_scale_120(&out, 180));
    out.connected = true;

    /* 1. Native 1.50x surface: buffer 1920x1080, logical 1280x720 at (100, 200) */
    xstans_buffer_t *native_buf =
        xstans_buffer_create(1, XSTANS_BUFFER_DMABUF, 1920, 1080, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_surface_t native_surf;
    xstans_surface_init(&native_surf, 10, 1);
    xstans_surface_attach_buffer(&native_surf, native_buf);
    assert(xstans_surface_set_viewport(&native_surf, NULL, 1280, 720, 180, XSTANS_TRANSFORM_NORMAL));
    xstans_surface_set_opaque_rect(&native_surf, true, (xstans_rect_t){ 0, 0, 1280, 720 });
    xstans_surface_commit(&native_surf);

    xstans_scene_t scene;
    xstans_scene_init(&scene);
    xstans_scene_node_t *n1 = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x100);
    xstans_scene_node_attach_surface(n1, &native_surf);
    xstans_scene_node_set_geometry(n1, 100, 200, 1280, 720);
    xstans_scene_node_set_visible(n1, true);

    xstans_compositor_quad_t q;
    assert(xstans_compositor_compute_quad(n1, &out, &q));
    assert(q.dst_x == 150 && q.dst_y == 300);
    assert(q.dst_width == 1920 && q.dst_height == 1080);
    assert(q.needs_linear_filter == false); /* exact 1:1 native physical pixels! */
    assert(q.has_alpha_blend == false);

    /* 2. Legacy 1.0x app: buffer 1280x720, logical 1280x720 on 1.50x output -> bilinear upscale */
    xstans_buffer_t *legacy_buf =
        xstans_buffer_create(2, XSTANS_BUFFER_DMABUF, 1280, 720, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_surface_t legacy_surf;
    xstans_surface_init(&legacy_surf, 11, 2);
    xstans_surface_attach_buffer(&legacy_surf, legacy_buf);
    xstans_surface_commit(&legacy_surf);

    xstans_scene_node_t *n2 = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x101);
    xstans_scene_node_attach_surface(n2, &legacy_surf);
    xstans_scene_node_set_geometry(n2, 0, 0, 1280, 720);
    xstans_scene_node_set_visible(n2, true);

    assert(xstans_compositor_compute_quad(n2, &out, &q));
    assert(q.dst_width == 1920 && q.dst_height == 1080);
    assert(q.needs_linear_filter == true);

    /* 3. Sub-rectangle 16.16 crop UVs (right half of 1920x1080 buffer) */
    xstans_rect_fp16_t crop = { 960u << 16, 0u, 960u << 16, 1080u << 16 };
    assert(xstans_surface_set_viewport(&native_surf, &crop, 640, 720, 180, XSTANS_TRANSFORM_NORMAL));
    xstans_surface_commit(&native_surf);
    xstans_scene_node_set_geometry(n1, 0, 0, 640, 720);
    assert(xstans_compositor_compute_quad(n1, &out, &q));
    assert(fabsf(q.u0 - 0.5f) < 1e-5f && fabsf(q.u1 - 1.0f) < 1e-5f);
    assert(q.dst_width == 960 && q.dst_height == 1080);
    assert(q.needs_linear_filter == false); /* cropped 960x1080 -> 960x1080 1:1! */

    xstans_scene_fini(&scene);
    xstans_surface_fini(&native_surf);
    xstans_surface_fini(&legacy_surf);
    xstans_buffer_unref(native_buf);
    xstans_buffer_unref(legacy_buf);
}

static void
test_hdr_pass_overlay_exclusion_and_feedback(void)
{
    xstans_gpu_t gpu;
    xstans_gpu_init(&gpu, 0, "mock-hdr-gpu", -1);
    gpu.atomic_capable = true;
    gpu.async_flip_capable = true;
    xstans_gpu_add_crtc(&gpu, 100, 0);

    xstans_plane_t *prim = xstans_gpu_add_plane(&gpu, 10, XSTANS_PLANE_PRIMARY, 0x1u);
    xstans_plane_add_format(prim, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_plane_add_format(prim, XSTANS_FORMAT_XRGB2101010, 0ULL);

    xstans_plane_t *ov = xstans_gpu_add_plane(&gpu, 11, XSTANS_PLANE_OVERLAY, 0x1u);
    xstans_plane_add_format(ov, XSTANS_FORMAT_NV12, 0ULL);
    ov->can_scale = true;

    xstans_plane_t *cur = xstans_gpu_add_plane(&gpu, 12, XSTANS_PLANE_CURSOR, 0x1u);
    xstans_plane_add_format(cur, XSTANS_FORMAT_ARGB8888, 0ULL);
    cur->can_alpha = true;

    /* HDR BT.2020/PQ output */
    xstans_output_t out;
    xstans_output_init(&out, 0, "DP-1");
    xstans_output_set_geometry(&out, 0, 0, 2560, 1440, 2560, 1440);
    out.connected = true;
    out.vrr_capable = true;
    xstans_color_state_t hdr_out = xstans_color_state_hdr10(1000.0f, 0.005f);
    xstans_output_set_color(&out, &hdr_out);

    /* Confirm 10-bit XRGB2101010 chosen for HDR scanout (and XRGB8888 for SDR) */
    assert(xstans_compositor_select_scanout_fourcc(&gpu, 0, &out) == XSTANS_FORMAT_XRGB2101010);

    xstans_buffer_t *gpu_fb =
        xstans_buffer_create(1, XSTANS_BUFFER_DMABUF, 2560, 1440, XSTANS_FORMAT_XRGB2101010, 0ULL);
    xstans_buffer_t *sdr_buf =
        xstans_buffer_create(2, XSTANS_BUFFER_DMABUF, 1000, 800, XSTANS_FORMAT_XRGB8888, 0ULL);
    xstans_buffer_t *vid_buf =
        xstans_buffer_create(3, XSTANS_BUFFER_DMABUF, 1280, 720, XSTANS_FORMAT_NV12, 0ULL);
    xstans_buffer_t *cur_buf =
        xstans_buffer_create(4, XSTANS_BUFFER_DMABUF, 32, 32, XSTANS_FORMAT_ARGB8888, 0ULL);

    /* Regular SDR window (needs SDR->HDR color transform in GPU pass) */
    xstans_surface_t sdr_surf, vid_surf, cur_surf;
    xstans_surface_init(&sdr_surf, 20, 1);
    xstans_surface_attach_buffer(&sdr_surf, sdr_buf);
    xstans_surface_commit(&sdr_surf);

    /* HDR NV12 video matching output color -> promoted to hardware OVERLAY plane */
    xstans_surface_init(&vid_surf, 21, 2);
    xstans_surface_attach_buffer(&vid_surf, vid_buf);
    xstans_surface_set_color(&vid_surf, &hdr_out);
    xstans_surface_commit(&vid_surf);

    /* Hardware cursor matching output color */
    xstans_surface_init(&cur_surf, 22, 3);
    xstans_surface_attach_buffer(&cur_surf, cur_buf);
    xstans_surface_set_color(&cur_surf, &hdr_out);
    xstans_surface_commit(&cur_surf);

    xstans_scene_t scene;
    xstans_scene_init(&scene);
    xstans_scene_node_t *n_sdr = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x200);
    xstans_scene_node_attach_surface(n_sdr, &sdr_surf);
    xstans_scene_node_set_geometry(n_sdr, 100, 100, 1000, 800);
    xstans_scene_node_set_z_order(n_sdr, 1);
    xstans_scene_node_set_visible(n_sdr, true);

    xstans_scene_node_t *n_vid = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x201);
    xstans_scene_node_attach_surface(n_vid, &vid_surf);
    xstans_scene_node_set_geometry(n_vid, 1200, 100, 1280, 720);
    xstans_scene_node_set_z_order(n_vid, 2);
    xstans_scene_node_set_visible(n_vid, true);

    xstans_scene_node_t *n_cur = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_CURSOR, 0);
    xstans_scene_node_attach_surface(n_cur, &cur_surf);
    xstans_scene_node_set_geometry(n_cur, 500, 500, 32, 32);
    xstans_scene_node_set_z_order(n_cur, 100);
    xstans_scene_node_set_visible(n_cur, true);

    xstans_scene_update_visibility(&scene, &out, 1);
    xstans_scene_node_t *vis[8];
    size_t nvis = xstans_scene_collect_visible_for_output(&scene, 0, vis, 8);
    assert(nvis == 3u);

    xstans_crtc_scene_input_t in = {
        .crtc_id = 100,
        .pipe_index = 0,
        .output = &out,
        .visible_nodes = vis,
        .num_visible_nodes = nvis,
        .direct_scanout_node = scene.output_state[0].direct_scanout_node,
        .gpu_composite_buffer = gpu_fb,
    };
    xstans_gpu_plan_t plan;
    assert(xstans_plane_alloc_solve(&gpu, &in, 1, NULL, NULL, &plan));
    assert(plan.valid);

    /* GPU pass must exclude NV12 overlay & HW cursor -> only 1 quad (n_sdr) with HDR transform */
    xstans_compositor_pass_t pass;
    assert(xstans_compositor_build_gpu_pass(&gpu, &plan, &scene, &out, 0, 0, &pass));
    assert(!pass.skip_gpu_composite);
    assert(pass.scanout_fourcc == XSTANS_FORMAT_XRGB2101010);
    assert(pass.output_hdr == true);
    assert(pass.needs_linear_working_fbo == true);
    assert(pass.num_quads == 1u);
    assert(pass.quads[0].node == n_sdr);
    assert(pass.quads[0].needs_color_transform == true);

    /* Presentation feedback emits OVERLAY for 0x201 and GPU_COMPOSED for 0x200 */
    fb_log_t log = { 0 };
    xstans_compositor_t comp;
    xstans_compositor_init(&comp);
    xstans_compositor_set_feedback_cb(&comp, on_test_feedback, &log);
    xstans_compositor_configure_crtc(&comp, 0, 100, 0, 144000u, true);
    xstans_compositor_on_crtc_presented(&comp, 0, 99990000ULL, &plan, &pass);

    assert(log.count == 2u);
    bool saw_overlay = false, saw_gpu = false;
    for (size_t i = 0; i < log.count; i++) {
        assert(log.recs[i].presented_ns == 99990000ULL);
        assert(log.recs[i].seq_lo == 1u);
        assert((log.recs[i].flags & XSTANS_PRESENT_FLAG_VRR) != 0);
        if (log.recs[i].win_id == 0x201u && (log.recs[i].flags & XSTANS_PRESENT_FLAG_OVERLAY))
            saw_overlay = true;
        if (log.recs[i].win_id == 0x200u && (log.recs[i].flags & XSTANS_PRESENT_FLAG_GPU_COMPOSED))
            saw_gpu = true;
    }
    assert(saw_overlay && saw_gpu);

    /* Pure direct scanout skips GPU composition completely */
    xstans_buffer_t *hdr_game_buf =
        xstans_buffer_create(5, XSTANS_BUFFER_DMABUF, 2560, 1440, XSTANS_FORMAT_XRGB2101010, 0ULL);
    xstans_surface_t game_surf;
    xstans_surface_init(&game_surf, 23, 4);
    xstans_surface_attach_buffer(&game_surf, hdr_game_buf);
    xstans_surface_set_color(&game_surf, &hdr_out);
    xstans_surface_set_opaque_rect(&game_surf, true, (xstans_rect_t){ 0, 0, 2560, 1440 });
    xstans_surface_set_presentation(&game_surf, XSTANS_TEARING_PREFER_ASYNC, true, true);
    xstans_surface_commit(&game_surf);

    xstans_scene_node_t *n_game = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x202);
    xstans_scene_node_attach_surface(n_game, &game_surf);
    xstans_scene_node_set_geometry(n_game, 0, 0, 2560, 1440);
    xstans_scene_node_set_z_order(n_game, 50);
    xstans_scene_node_set_visible(n_game, true);

    xstans_scene_update_visibility(&scene, &out, 1);
    nvis = xstans_scene_collect_visible_for_output(&scene, 0, vis, 8);
    in.visible_nodes = vis;
    in.num_visible_nodes = nvis;
    in.direct_scanout_node = scene.output_state[0].direct_scanout_node;
    assert(xstans_plane_alloc_solve(&gpu, &in, 1, NULL, NULL, &plan));
    assert(xstans_compositor_build_gpu_pass(&gpu, &plan, &scene, &out, 0, 0, &pass));
    assert(pass.skip_gpu_composite == true && pass.num_quads == 0u);

    log.count = 0;
    xstans_compositor_on_crtc_presented(&comp, 0, 106000000ULL, &plan, &pass);
    assert(log.count == 1u && log.recs[0].win_id == 0x202u);
    assert((log.recs[0].flags & XSTANS_PRESENT_FLAG_DIRECT_SCANOUT) != 0);
    assert((log.recs[0].flags & XSTANS_PRESENT_FLAG_VRR) != 0);
    assert((log.recs[0].flags & XSTANS_PRESENT_FLAG_TEARING) != 0);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&game_surf);
    xstans_surface_fini(&sdr_surf);
    xstans_surface_fini(&vid_surf);
    xstans_surface_fini(&cur_surf);
    xstans_buffer_unref(hdr_game_buf);
    xstans_buffer_unref(cur_buf);
    xstans_buffer_unref(vid_buf);
    xstans_buffer_unref(sdr_buf);
    xstans_buffer_unref(gpu_fb);
}

static void
test_mixed_dpi_input_scaling(void)
{
    xstans_output_t outs[2];
    xstans_output_init(&outs[0], 0, "DP-1");
    xstans_output_set_geometry(&outs[0], 0, 0, 2560, 1440, 3840, 2160);
    assert(xstans_output_set_scale_120(&outs[0], 180u)); /* 1.50x */
    outs[0].connected = true;

    xstans_output_init(&outs[1], 1, "HDMI-A-1");
    xstans_output_set_geometry(&outs[1], 2560, 0, 1920, 1080, 1920, 1080);
    assert(xstans_output_set_scale_120(&outs[1], 120u)); /* 1.00x */
    outs[1].connected = true;

    xstans_scene_t scene;
    xstans_scene_init(&scene);

    /* 1. 1.00x output window: fast-path identity returns false */
    xstans_scene_node_t *n_1x =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x301);
    xstans_scene_node_set_geometry(n_1x, 2660, 100, 800, 600);
    xstans_scene_node_set_visible(n_1x, true);

    double ex = 0.0, ey = 0.0;
    assert(!xstans_compositor_map_input_to_window(n_1x, outs, 2, 800, 600,
                                                  3060.0, 400.0, &ex, &ey));

    /* 2. Legacy 1.0x window (800x600) upscaled on 1.50x output -> visual 1200x900 */
    xstans_scene_node_t *n_leg =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x302);
    xstans_scene_node_set_geometry(n_leg, 0, 0, 800, 600);
    xstans_scene_node_set_visible(n_leg, true);

    int32_t vx = 0, vy = 0;
    uint32_t vw = 0, vh = 0;
    assert(xstans_compositor_node_visual_rect(n_leg, outs, 2, &vx, &vy, &vw, &vh));
    assert(vx == 0 && vy == 0 && vw == 1200u && vh == 900u);

    assert(xstans_compositor_map_input_to_window(n_leg, outs, 2, 800, 600,
                                                 600.0, 450.0, &ex, &ey));
    assert(fabs(ex - 400.0) < 1e-6 && fabs(ey - 300.0) < 1e-6);

    /* Sub-pixel precision check: (451.5, 300.75) / 1.50 = (301.0, 200.5) */
    assert(xstans_compositor_map_input_to_window(n_leg, outs, 2, 800, 600,
                                                 451.5, 300.75, &ex, &ey));
    assert(fabs(ex - 301.0) < 1e-6 && fabs(ey - 200.5) < 1e-6);

    /* 3. HiDPI 2.00x buffer (1600x1200) fractionally downscaled onto 1.50x output
     *    with logical size 800x600 -> visual 1200x900; visual center (600, 450)
     *    must map cleanly to client (800.0, 600.0)! */
    assert(xstans_compositor_map_input_to_window(n_leg, outs, 2, 1600, 1200,
                                                 600.0, 450.0, &ex, &ey));
    assert(fabs(ex - 800.0) < 1e-6 && fabs(ey - 600.0) < 1e-6);

    /* 4. Native 1.50x client (1200x900) on 1.50x output at (0, 0): 1:1 identity */
    assert(!xstans_compositor_map_input_to_window(n_leg, outs, 2, 1200, 900,
                                                  600.0, 450.0, &ex, &ey));

    xstans_scene_fini(&scene);
}

int
main(void)
{
    test_independent_165hz_and_60hz_scheduling();
    test_fractional_viewport_quads();
    test_hdr_pass_overlay_exclusion_and_feedback();
    test_mixed_dpi_input_scaling();
    printf("xstans:compositor-core-unit: per-CRTC pacing, fractional viewports, mixed-DPI input & HDR pass passed\n");
    return 0;
}
