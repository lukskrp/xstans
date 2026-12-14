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
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "xstans/buffer.h"
#include "xstans/output.h"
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

int
main(void)
{
    test_buffer_refcount_and_scanout_retirement();
    test_surface_double_buffering_and_damage();
    test_scene_graph_multi_output_occlusion_and_scanout();
    printf("xstans:scene-object-unit: buffer/surface/scene-graph lifecycle & occlusion passed\n");
    return 0;
}
