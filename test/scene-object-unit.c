/* SPDX-License-Identifier: MIT
 *
 * Wave 6C test suite (ADR-006):
 *   1. xstans_buffer_t refcounting, multi-plane DMA-BUF + explicit-sync metadata,
 *      and CRTC-scanout-safe retirement callbacks outliving surface destruction.
 *   2. Double-buffered xstans_surface_t pending/committed swaps, viewport crop,
 *      1/120 fractional scale, damage accumulation + saturation coalescing,
 *      opaque region & presentation hints.
 *   3. xstans_scene_t multi-output intersection masks, Z-order sorting,
 *      per-output damage tracking, fullscreen opaque occlusion culling,
 *      direct-scanout candidate detection (respecting overlays/alpha/cursors),
 *      and recursive cascade teardown.
 *
 * Compiled strictly against xstans_public_inc and linked only against xstans_core_ctx.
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
#include "xstans/plane_alloc.h"
#include "xstans/scene.h"
#include "xstans/surface.h"

typedef struct {
    int      retired_count;
    uint64_t last_retired_id;
} retire_tracker_t;

static void
on_buf_retire(xstans_buffer_t *buf, void *user_data)
{
    retire_tracker_t *t = user_data;
    t->retired_count++;
    t->last_retired_id = buf->id;
}

static void
test_buffer_refcount_and_scanout_retirement(void)
{
    retire_tracker_t tracker = { 0 };

    /* Invalid zero dimensions rejected */
    assert(xstans_buffer_create(1, XSTANS_BUFFER_DMABUF, 0, 1080, 0x34325258u, 0) == NULL);

    xstans_buffer_t *buf1 =
        xstans_buffer_create(101, XSTANS_BUFFER_DMABUF, 1920, 1080, 0x3231564eu /* NV12 */, 0ULL);
    assert(buf1 != NULL);
    assert(xstans_buffer_refcount(buf1) == 1u);
    assert(xstans_buffer_set_plane(buf1, 0, 10, 1920, 0));
    assert(xstans_buffer_set_plane(buf1, 1, 10, 1920, 1920u * 1080u));
    assert(!xstans_buffer_set_plane(buf1, 4, 10, 1920, 0)); /* out-of-range plane */
    assert(buf1->num_planes == 2u);

    xstans_buffer_set_sync(buf1, 21, 7u, 22, 8u);
    assert(buf1->sync.acquire_syncobj_fd == 21 && buf1->sync.acquire_point == 7u);
    assert(buf1->sync.release_syncobj_fd == 22 && buf1->sync.release_point == 8u);

    xstans_buffer_set_retire_cb(buf1, on_buf_retire, &tracker);

    /* Surface attaches & commits buf1, then CRTC scanout takes an extra ref */
    xstans_surface_t surf;
    xstans_surface_init(&surf, 0x1001, 1);
    xstans_surface_attach_buffer(&surf, buf1); /* pending ref -> 2 */
    assert(xstans_buffer_refcount(buf1) == 2u);
    assert(xstans_surface_commit(&surf) == 1u); /* committed ref -> 3 */
    assert(xstans_buffer_refcount(buf1) == 3u);

    /* Simulate CRTC taking scanout ref, then creator & surface both releasing */
    xstans_buffer_ref(buf1); /* -> 4 */
    xstans_buffer_unref(buf1); /* creator drops -> 3 */
    xstans_surface_fini(&surf); /* pending + committed drop -> 1 */
    assert(xstans_buffer_refcount(buf1) == 1u);
    assert(tracker.retired_count == 0);

    /* Final CRTC flip completion unrefs buf1 -> retirement fires exactly once */
    xstans_buffer_unref(buf1);
    assert(tracker.retired_count == 1 && tracker.last_retired_id == 101u);
}

static void
test_surface_double_buffering_and_damage(void)
{
    xstans_surface_t surf;
    xstans_surface_init(&surf, 0x2002, 4);

    xstans_buffer_t *b =
        xstans_buffer_create(202, XSTANS_BUFFER_DMABUF, 3840, 2160, 0x30335258u /* XR30 */, 0ULL);
    assert(b != NULL);
    xstans_surface_attach_buffer(&surf, b);

    xstans_rect_fp16_t crop = { 0, 0, 3840u << 16, 2160u << 16 };
    assert(xstans_surface_set_viewport(&surf, &crop, 2560, 1440, 180, XSTANS_TRANSFORM_NORMAL));
    assert(!xstans_surface_set_viewport(&surf, NULL, 2560, 1440, 0, XSTANS_TRANSFORM_NORMAL));

    /* Pending changes must NOT affect committed snapshot before commit() */
    assert(surf.committed.buffer == NULL);
    assert(surf.committed.scale_120 == 120u);

    /* Add 20 damage rects to force bounding-box coalescing (> XSTANS_SURFACE_MAX_DAMAGE) */
    for (int i = 0; i < 20; i++) {
        xstans_rect_t r = { i * 10, i * 5, 20, 10 };
        xstans_surface_add_damage(&surf, r);
    }
    assert(surf.pending.num_damage >= 1 && surf.pending.num_damage <= XSTANS_SURFACE_MAX_DAMAGE);

    xstans_rect_t opq = { 0, 0, 2560, 1440 };
    xstans_surface_set_opaque_rect(&surf, true, opq);
    xstans_surface_set_alpha(&surf, 0xFFFFu);
    xstans_surface_set_presentation(&surf, XSTANS_TEARING_PREFER_ASYNC, true, true);

    assert(xstans_surface_commit(&surf) == 1u);
    assert(surf.committed.buffer == b);
    assert(surf.committed.scale_120 == 180u);
    assert(surf.logical_width == 2560u && surf.logical_height == 1440u);
    assert(surf.buffer_width == 3840u && surf.buffer_height == 2160u);
    assert(surf.committed.tearing_pref == XSTANS_TEARING_PREFER_ASYNC);
    assert(surf.committed.vrr_hint && surf.committed.idle_inhibit);
    assert(surf.pending.num_damage == 0u);
    assert(xstans_surface_is_opaque_full(&surf, 2560, 1440));

    /* Translucent alpha disables full opacity */
    xstans_surface_set_alpha(&surf, 0x8000u);
    assert(xstans_surface_commit(&surf) == 2u);
    assert(!xstans_surface_is_opaque_full(&surf, 2560, 1440));

    xstans_surface_fini(&surf);
    xstans_buffer_unref(b);
}

static void
test_scene_graph_multi_output_occlusion_and_scanout(void)
{
    xstans_output_t outputs[2];
    xstans_output_init(&outputs[0], 0, "DP-1");
    xstans_output_set_geometry(&outputs[0], 0, 0, 2560, 1440, 3840, 2160);
    outputs[0].connected = true;

    xstans_output_init(&outputs[1], 1, "HDMI-A-1");
    xstans_output_set_geometry(&outputs[1], 2560, 0, 1920, 1080, 1920, 1080);
    outputs[1].connected = true;

    xstans_scene_t scene;
    xstans_scene_init(&scene);
    assert(scene.root != NULL && scene.node_count == 1u);

    /* Background desktop surface spanning across BOTH outputs (z=0) */
    xstans_surface_t bg_surf;
    xstans_surface_init(&bg_surf, 10, 1);
    xstans_surface_set_opaque_rect(&bg_surf, true, (xstans_rect_t){ 0, 0, 4480, 1440 });
    xstans_surface_commit(&bg_surf);

    xstans_scene_node_t *bg = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x10);
    xstans_scene_node_attach_surface(bg, &bg_surf);
    xstans_scene_node_set_geometry(bg, 0, 0, 4480, 1440);
    xstans_scene_node_set_z_order(bg, 0);
    xstans_scene_node_set_visible(bg, true);

    /* Fullscreen opaque game surface covering ONLY DP-1 (outputs[0], z=10) */
    xstans_surface_t game_surf;
    xstans_surface_init(&game_surf, 20, 2);
    xstans_surface_set_opaque_rect(&game_surf, true, (xstans_rect_t){ 0, 0, 2560, 1440 });
    xstans_surface_commit(&game_surf);

    xstans_scene_node_t *game = xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x20);
    xstans_scene_node_attach_surface(game, &game_surf);
    xstans_scene_node_set_geometry(game, 0, 0, 2560, 1440);
    xstans_scene_node_set_z_order(game, 10);
    xstans_scene_node_set_visible(game, true);

    /* Small app window completely covered by game on DP-1 (z=5) */
    xstans_scene_node_t *hidden_app =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x30);
    xstans_scene_node_set_geometry(hidden_app, 100, 100, 800, 600);
    xstans_scene_node_set_z_order(hidden_app, 5);
    xstans_scene_node_set_visible(hidden_app, true);

    /* Hardware cursor on DP-1 (z=1000) must NOT break direct scanout */
    xstans_scene_node_t *cursor =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_CURSOR, 0);
    xstans_scene_node_set_geometry(cursor, 500, 500, 32, 32);
    xstans_scene_node_set_z_order(cursor, 1000);
    xstans_scene_node_set_visible(cursor, true);

    xstans_scene_update_visibility(&scene, outputs, 2);

    /* DP-1: game is direct_scanout_node; hidden_app is occluded; bg still visible on HDMI-A-1! */
    assert(scene.output_state[0].direct_scanout_node == game);
    assert(hidden_app->occluded == true);
    assert(bg->occluded == false);
    assert(bg->output_mask == (1u << 1)); /* occluded on output 0, visible on output 1 */
    assert(game->output_mask == (1u << 0));

    xstans_scene_node_t *vis0[8];
    size_t n0 = xstans_scene_collect_visible_for_output(&scene, 0, vis0, 8);
    assert(n0 == 2u && vis0[0] == game && vis0[1] == cursor);

    /* Translucent notification popup above game (z=50) disables direct scanout on DP-1 */
    xstans_scene_node_t *notif =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x40);
    xstans_scene_node_set_geometry(notif, 2100, 40, 400, 120);
    xstans_scene_node_set_z_order(notif, 50);
    xstans_scene_node_set_visible(notif, true);

    xstans_scene_update_visibility(&scene, outputs, 2);
    assert(scene.output_state[0].direct_scanout_node == NULL);

    /* Per-output damage tracking */
    xstans_scene_add_damage(&scene, outputs, 2, (xstans_rect_t){ 2500, 100, 200, 100 });
    assert(scene.output_state[0].has_damage && scene.output_state[1].has_damage);
    xstans_scene_clear_output_damage(&scene, 0);
    assert(!scene.output_state[0].has_damage && scene.output_state[1].has_damage);

    /* Cascade teardown via window ID removes parent + children cleanly */
    xstans_scene_node_t *child =
        xstans_scene_add_node(&scene, game, XSTANS_SCENE_NODE_SURFACE, 0x21);
    assert(child != NULL && xstans_scene_find_by_window(&scene, 0x21) == child);
    assert(xstans_scene_remove_by_window(&scene, 0x20));
    assert(xstans_scene_find_by_window(&scene, 0x20) == NULL);
    assert(xstans_scene_find_by_window(&scene, 0x21) == NULL);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&game_surf);
    xstans_surface_fini(&bg_surf);
}

typedef struct {
    int release_count;
    int last_release_fd;
    int retire_count;
    int order_release_before_retire;
} sync_release_tracker_t;

static void
on_buf_release_cb(xstans_buffer_t *buf, int release_fence_fd, void *user_data)
{
    (void) buf;
    sync_release_tracker_t *t = user_data;
    t->release_count++;
    t->last_release_fd = release_fence_fd;
    if (t->retire_count == 0)
        t->order_release_before_retire = 1;
}

static void
on_buf_retire_sync_cb(xstans_buffer_t *buf, void *user_data)
{
    (void) buf;
    sync_release_tracker_t *t = user_data;
    t->retire_count++;
}

static bool
fd_is_closed(int fd)
{
    errno = 0;
    return fcntl(fd, F_GETFD) == -1 && errno == EBADF;
}

static void
test_buffer_explicit_sync_fences_and_release(void)
{
    /* 1. Acquire fence lifecycle: replace closes old FD, take transfers ownership */
    int p1[2], p2[2];
    assert(pipe(p1) == 0);
    assert(pipe(p2) == 0);

    xstans_buffer_t *buf =
        xstans_buffer_create(301, XSTANS_BUFFER_DMABUF, 1920, 1080,
                             XSTANS_FORMAT_XRGB8888, 0ULL);
    assert(buf != NULL);
    assert(buf->acquire_fence_fd == -1 && buf->release_fence_fd == -1);
    assert(!buf->release_signaled);

    xstans_buffer_set_acquire_fence(buf, p1[0]);
    assert(buf->acquire_fence_fd == p1[0]);
    /* Replacing acquire fence must close previous FD */
    xstans_buffer_set_acquire_fence(buf, p2[0]);
    assert(fd_is_closed(p1[0]));
    assert(buf->acquire_fence_fd == p2[0]);

    int taken = xstans_buffer_take_acquire_fence(buf);
    assert(taken == p2[0]);
    assert(buf->acquire_fence_fd == -1);
    assert(xstans_buffer_take_acquire_fence(buf) == -1);
    close(taken);
    close(p1[1]);
    close(p2[1]);

    /* 2. Release fence attachment + single-fire xstans_buffer_signal_release() */
    int r1[2], r2[2], r3[2];
    assert(pipe(r1) == 0 && pipe(r2) == 0 && pipe(r3) == 0);

    sync_release_tracker_t t1 = { 0, -1, 0, 0 };
    xstans_buffer_set_release_cb(buf, on_buf_release_cb, &t1);
    xstans_buffer_set_retire_cb(buf, on_buf_retire_sync_cb, &t1);

    xstans_buffer_attach_release_fence(buf, r1[0]);
    assert(buf->release_fence_fd == r1[0]);
    /* Attaching second non-sync_file FD falls back cleanly without leaking r1[0] */
    xstans_buffer_attach_release_fence(buf, r2[0]);
    assert(fd_is_closed(r1[0]));
    assert(buf->release_fence_fd == r2[0]);

    xstans_buffer_signal_release(buf);
    assert(t1.release_count == 1 && t1.last_release_fd == r2[0]);
    assert(t1.retire_count == 0);
    /* Second signal must be a no-op (single-fire guarantee) */
    xstans_buffer_signal_release(buf);
    assert(t1.release_count == 1);
    /* Attaching a fence after already signaled must immediately close it */
    xstans_buffer_attach_release_fence(buf, r3[0]);
    assert(fd_is_closed(r3[0]));

    xstans_buffer_unref(buf);
    assert(t1.release_count == 1 && t1.retire_count == 1);
    assert(t1.order_release_before_retire == 1);
    assert(fd_is_closed(r2[0]));
    close(r1[1]);
    close(r2[1]);
    close(r3[1]);

    /* 3. Dropped frame: xstans_buffer_unref() guarantees release fires before retire */
    int a_drop[2];
    assert(pipe(a_drop) == 0);
    xstans_buffer_t *dropped =
        xstans_buffer_create(302, XSTANS_BUFFER_DMABUF, 1280, 720,
                             XSTANS_FORMAT_XRGB8888, 0ULL);
    assert(dropped != NULL);
    xstans_buffer_set_acquire_fence(dropped, a_drop[0]);

    sync_release_tracker_t t2 = { 0, -1, 0, 0 };
    xstans_buffer_set_release_cb(dropped, on_buf_release_cb, &t2);
    xstans_buffer_set_retire_cb(dropped, on_buf_retire_sync_cb, &t2);
    xstans_buffer_unref(dropped);

    assert(t2.release_count == 1);
    assert(t2.retire_count == 1);
    assert(t2.order_release_before_retire == 1);
    assert(fd_is_closed(a_drop[0]));
    close(a_drop[1]);
}

static void
test_client_buffer_direct_scanout_and_plane_alloc(void)
{
    xstans_gpu_t gpu;
    xstans_gpu_init(&gpu, 0, "test-gpu", -1);
    xstans_crtc_t *crtc = xstans_gpu_add_crtc(&gpu, 31, 0);
    assert(crtc != NULL);
    crtc->active = true;
    crtc->mode_width = 2560;
    crtc->mode_height = 1440;
    crtc->refresh_mhz = 144000;

    xstans_plane_t *pri = xstans_gpu_add_plane(&gpu, 41, XSTANS_PLANE_PRIMARY, 1u);
    assert(pri != NULL);
    assert(xstans_plane_add_format(pri, XSTANS_FORMAT_XRGB8888, 0ULL));

    xstans_output_t out;
    xstans_output_init(&out, 1, "DP-1");
    xstans_output_set_geometry(&out, 0, 0, 2560, 1440, 2560, 1440);
    out.connected = true;
    out.crtc_id = 31;

    xstans_scene_t scene;
    xstans_scene_init(&scene);

    xstans_buffer_t *client_buf =
        xstans_buffer_create(401, XSTANS_BUFFER_DMABUF, 2560, 1440,
                             XSTANS_FORMAT_XRGB8888, 0ULL);
    assert(client_buf != NULL);
    client_buf->kms_fb_id = 999u;
    client_buf->x11_pixmap_id = 0x40001u;

    xstans_surface_t surf;
    xstans_surface_init(&surf, 0x40000u, 3);
    xstans_surface_set_geometry(&surf, 0, 0, 2560, 1440, 2560, 1440);
    xstans_surface_set_opaque_rect(&surf, true, (xstans_rect_t){ 0, 0, 2560, 1440 });
    xstans_surface_attach_buffer(&surf, client_buf);
    (void) xstans_surface_commit(&surf);

    xstans_scene_node_t *node =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x40000u);
    xstans_scene_node_attach_surface(node, &surf);
    xstans_scene_node_set_geometry(node, 0, 0, 2560, 1440);
    xstans_scene_node_set_z_order(node, 10);
    xstans_scene_node_set_visible(node, true);

    xstans_scene_update_visibility(&scene, &out, 1);
    assert(scene.output_state[0].direct_scanout_node == node);

    xstans_buffer_t *gpu_fb =
        xstans_buffer_create(402, XSTANS_BUFFER_DMABUF, 2560, 1440,
                             XSTANS_FORMAT_XRGB8888, 0ULL);
    assert(gpu_fb != NULL);
    gpu_fb->kms_fb_id = 100u;

    xstans_scene_node_t *vis[4];
    size_t nvis = xstans_scene_collect_visible_for_output(&scene, 0, vis, 4);
    assert(nvis == 1u && vis[0] == node);

    xstans_crtc_scene_input_t in = {
        .crtc_id = 31,
        .pipe_index = 0,
        .output = &out,
        .visible_nodes = vis,
        .num_visible_nodes = nvis,
        .direct_scanout_node = scene.output_state[0].direct_scanout_node,
        .gpu_composite_buffer = gpu_fb,
    };
    xstans_gpu_plan_t plan;
    assert(xstans_plane_alloc_solve(&gpu, &in, 1, NULL, NULL, &plan));
    assert(plan.num_crtcs == 1u);
    assert(plan.crtcs[0].direct_scanout_active == true);
    assert(plan.crtcs[0].needs_gpu_composite == false);
    assert(plan.crtcs[0].num_assigned_planes == 1u);
    assert(plan.num_assignments == 1u);
    assert(plan.assignments[0].buffer == client_buf);
    assert(plan.assignments[0].buffer->kms_fb_id == 999u);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&surf);
    xstans_buffer_unref(client_buf);
    xstans_buffer_unref(gpu_fb);
}

static void
test_session_lock_multi_monitor_owner_and_dead_locked(void)
{
    xstans_scene_t scene;
    xstans_scene_init(&scene);

    xstans_output_t outs[2];
    memset(outs, 0, sizeof(outs));
    outs[0].id = 1;
    outs[0].connected = true;
    outs[0].logical_x = 0;
    outs[0].logical_y = 0;
    outs[0].logical_width = 1920;
    outs[0].logical_height = 1080;

    outs[1].id = 2;
    outs[1].connected = true;
    outs[1].logical_x = 1920;
    outs[1].logical_y = 0;
    outs[1].logical_width = 1920;
    outs[1].logical_height = 1080;

    /* Regular desktop apps on both monitors (client 10) */
    xstans_scene_node_t *app0 =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x1001u);
    xstans_scene_node_set_owner_client(app0, 10u);
    xstans_scene_node_set_geometry(app0, 100, 100, 800, 600);
    xstans_scene_node_set_z_order(app0, 1);
    xstans_scene_node_set_visible(app0, true);

    xstans_scene_node_t *app1 =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x1002u);
    xstans_scene_node_set_owner_client(app1, 10u);
    xstans_scene_node_set_geometry(app1, 2020, 100, 800, 600);
    xstans_scene_node_set_z_order(app1, 1);
    xstans_scene_node_set_visible(app1, true);

    /* Multi-monitor locker (client 42): primary view on out0 + secondary view on out1 */
    xstans_scene_node_t *lock0 =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_LOCK, 0x5001u);
    xstans_scene_node_set_owner_client(lock0, 42u);
    xstans_scene_node_set_geometry(lock0, 0, 0, 1920, 1080);
    xstans_scene_node_set_z_order(lock0, 100);
    xstans_scene_node_set_visible(lock0, true);

    xstans_surface_t lock1_surf;
    xstans_surface_init(&lock1_surf, 5002u, 42u);
    xstans_scene_node_t *lock1 =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x5002u);
    xstans_scene_node_attach_surface(lock1, &lock1_surf);
    xstans_scene_node_set_geometry(lock1, 1920, 0, 1920, 1080);
    xstans_scene_node_set_z_order(lock1, 100);
    xstans_scene_node_set_visible(lock1, true);

    /* Lock acquired by client 42: BOTH lock views visible, BOTH apps hidden */
    xstans_scene_set_session_lock_owner(&scene, true, 0x5001u, 42u);
    xstans_scene_update_visibility(&scene, outs, 2);

    xstans_scene_node_t *vis[8];
    assert(xstans_scene_collect_visible_for_output(&scene, 0, vis, 8) == 1u);
    assert(vis[0] == lock0);
    assert(xstans_scene_collect_visible_for_output(&scene, 1, vis, 8) == 1u);
    assert(vis[0] == lock1);

    /* Fail-closed DEAD_LOCKED: zero windows visible on either monitor */
    xstans_scene_set_session_lock_owner(&scene, true, 0u, 0u);
    xstans_scene_update_visibility(&scene, outs, 2);
    assert(xstans_scene_collect_visible_for_output(&scene, 0, vis, 8) == 0u);
    assert(xstans_scene_collect_visible_for_output(&scene, 1, vis, 8) == 0u);
    assert(lock0->kind == XSTANS_SCENE_NODE_SURFACE);

    /* Unlock: apps return on both monitors */
    xstans_scene_set_session_lock_owner(&scene, false, 0u, 0u);
    xstans_scene_node_set_visible(lock0, false);
    xstans_scene_node_set_visible(lock1, false);
    xstans_scene_update_visibility(&scene, outs, 2);
    assert(xstans_scene_collect_visible_for_output(&scene, 0, vis, 8) == 1u);
    assert(vis[0] == app0);
    assert(xstans_scene_collect_visible_for_output(&scene, 1, vis, 8) == 1u);
    assert(vis[0] == app1);

    xstans_surface_fini(&lock1_surf);
    xstans_scene_fini(&scene);
}

static void
test_scene_reparent_and_toplevel_isolation(void)
{
    xstans_scene_t scene;
    xstans_scene_init(&scene);

    xstans_output_t out;
    memset(&out, 0, sizeof(out));
    out.id = 1u;
    out.logical_width = 1920u;
    out.logical_height = 1080u;
    out.physical_width = 1920u;
    out.physical_height = 1080u;
    out.connected = true;

    xstans_surface_t client_surf;
    xstans_surface_init(&client_surf, 7001u, 12u);

    /* Client creates top-level window W and attaches surface before WM reparents */
    xstans_scene_node_t *win =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x7001u);
    xstans_scene_node_attach_surface(win, &client_surf);
    xstans_scene_node_set_geometry(win, 100, 100, 640, 480);
    xstans_scene_node_set_z_order(win, 1);
    xstans_scene_node_set_visible(win, true);

    /* WM creates decoration frame F and reparents W into F */
    xstans_scene_node_t *frame =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x7002u);
    xstans_scene_node_set_geometry(frame, 96, 72, 648, 512);
    xstans_scene_node_set_z_order(frame, 2);
    xstans_scene_node_set_visible(frame, true);

    /* Cycle rejection: cannot reparent frame under itself or a descendant */
    assert(!xstans_scene_reparent_node(&scene, frame, frame));
    assert(xstans_scene_reparent_node(&scene, win, frame));
    assert(win->parent == frame);
    assert(win->surface == &client_surf);
    assert(!xstans_scene_reparent_node(&scene, frame, win));

    /* Mirror dix/window.c top-level invariant: reparented child is hidden */
    xstans_scene_node_set_visible(win, false);
    xstans_scene_node_set_z_order(win, 0);

    xstans_scene_update_visibility(&scene, &out, 1);
    xstans_scene_node_t *vis[8];
    assert(xstans_scene_collect_visible_for_output(&scene, 0, vis, 8) == 1u);
    assert(vis[0] == frame);

    /* Unreparent W back to root: surface stays intact and W becomes visible again */
    assert(xstans_scene_reparent_node(&scene, win, NULL));
    assert(win->parent == scene.root);
    assert(win->surface == &client_surf);
    xstans_scene_node_set_visible(win, true);
    xstans_scene_node_set_z_order(win, 3);
    xstans_scene_update_visibility(&scene, &out, 1);
    assert(xstans_scene_collect_visible_for_output(&scene, 0, vis, 8) == 2u);
    assert(vis[0] == frame && vis[1] == win);

    xstans_surface_fini(&client_surf);
    xstans_scene_fini(&scene);
}

int
main(void)
{
    test_buffer_refcount_and_scanout_retirement();
    test_surface_double_buffering_and_damage();
    test_scene_graph_multi_output_occlusion_and_scanout();
    test_buffer_explicit_sync_fences_and_release();
    test_client_buffer_direct_scanout_and_plane_alloc();
    test_session_lock_multi_monitor_owner_and_dead_locked();
    test_scene_reparent_and_toplevel_isolation();
    printf("xstans:scene-object-unit: buffer/surface/scene-graph/explicit-sync/lock/reparent & scanout passed\n");
    return 0;
}
