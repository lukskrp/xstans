/* SPDX-License-Identifier: MIT
 *
 * Deterministic unit tests for NVIDIA proprietary DRM/KMS modifier matching,
 * multi-GPU PRIME cross-GPU fallback safety, and DRM_SYNCOBJ explicit-sync
 * buffer lifecycle (Phase 11 Wave 11B).
 *
 * Pure C17 against xstans_public_inc (zero legacy Xorg/DIX private includes).
 */
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "xstans/buffer.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/plane_alloc.h"
#include "xstans/scene.h"
#include "xstans/surface.h"

static bool g_release_called = false;
static int  g_release_fence_seen = -2;

static void
on_buf_release(xstans_buffer_t *buf, int release_fence_fd, void *user_data)
{
    (void) buf;
    (void) user_data;
    g_release_called = true;
    g_release_fence_seen = release_fence_fd;
}

static void
test_nvidia_modifier_strict_matching(void)
{
    xstans_gpu_t gpu;
    xstans_gpu_init(&gpu, 0, "drm-gpu-0", -1);
    gpu.is_nvidia_drm = true;
    gpu.addfb2_modifiers = true;
    gpu.syncobj_timeline_capable = true;

    /* Plane A: legacy plane advertising only wildcard INVALID modifier */
    xstans_plane_t *legacy_p = xstans_gpu_add_plane(&gpu, 10, XSTANS_PLANE_PRIMARY, 1u);
    assert(legacy_p != NULL);
    assert(xstans_plane_add_format(legacy_p, XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_INVALID));

    /* Non-linear NVIDIA block-linear modifier MUST NOT match wildcard INVALID */
    assert(xstans_modifier_is_vendor_tiled(XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK));
    assert(!xstans_plane_supports_format(legacy_p, XSTANS_FORMAT_XRGB8888,
                                         XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK));
    /* Linear modifier may still match legacy INVALID plane */
    assert(xstans_plane_supports_format(legacy_p, XSTANS_FORMAT_XRGB8888,
                                        XSTANS_FORMAT_MOD_LINEAR));

    /* Plane B: modern nvidia-drm plane explicitly advertising NVIDIA 16BX2 block modifier */
    xstans_plane_t *nv_p = xstans_gpu_add_plane(&gpu, 11, XSTANS_PLANE_PRIMARY, 1u);
    assert(nv_p != NULL);
    assert(xstans_plane_add_format(nv_p, XSTANS_FORMAT_XRGB8888,
                                   XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK));
    assert(xstans_plane_supports_format(nv_p, XSTANS_FORMAT_XRGB8888,
                                        XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK));
    assert(!xstans_plane_supports_format(nv_p, XSTANS_FORMAT_XRGB8888,
                                         XSTANS_FORMAT_MOD_LINEAR));
}

static void
test_nvidia_same_gpu_direct_scanout_and_prime_fallback(void)
{
    xstans_output_t out;
    memset(&out, 0, sizeof(out));
    out.id = 1;
    out.connected = true;
    out.logical_width = 2560;
    out.logical_height = 1440;
    out.physical_width = 2560;
    out.physical_height = 1440;
    out.scale_120 = 120;

    /* 1. Single-GPU NVIDIA direct scanout (gpu 0 -> gpu 0, NVIDIA 16BX2 modifier) */
    xstans_gpu_t nv_gpu;
    xstans_gpu_init(&nv_gpu, 0, "drm-gpu-0", -1);
    nv_gpu.atomic_capable = true;
    nv_gpu.addfb2_modifiers = true;
    nv_gpu.is_nvidia_drm = true;
    xstans_gpu_add_crtc(&nv_gpu, 31, 0);
    xstans_plane_t *nv_prim = xstans_gpu_add_plane(&nv_gpu, 41, XSTANS_PLANE_PRIMARY, 1u);
    assert(xstans_plane_add_format(nv_prim, XSTANS_FORMAT_XRGB8888,
                                   XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK));
    assert(xstans_plane_add_format(nv_prim, XSTANS_FORMAT_XRGB8888,
                                   XSTANS_FORMAT_MOD_LINEAR));

    xstans_buffer_t *nv_buf =
        xstans_buffer_create(1, XSTANS_BUFFER_DMABUF, 2560, 1440,
                             XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK);
    assert(nv_buf != NULL);
    nv_buf->origin_gpu_id = 0u;

    xstans_buffer_t *gpu_fb =
        xstans_buffer_create(2, XSTANS_BUFFER_DMABUF, 2560, 1440,
                             XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_LINEAR);
    assert(gpu_fb != NULL);
    gpu_fb->origin_gpu_id = 0u;

    xstans_surface_t surf;
    xstans_surface_init(&surf, 100u, 1u);
    xstans_surface_set_opaque_rect(&surf, true, (xstans_rect_t){ 0, 0, 2560, 1440 });
    xstans_surface_attach_buffer(&surf, nv_buf);
    (void) xstans_surface_commit(&surf);

    xstans_scene_t scene;
    xstans_scene_init(&scene);
    xstans_scene_node_t *node =
        xstans_scene_add_node(&scene, NULL, XSTANS_SCENE_NODE_SURFACE, 0x7001u);
    xstans_scene_node_attach_surface(node, &surf);
    xstans_scene_node_set_geometry(node, 0, 0, 2560, 1440);
    xstans_scene_node_set_visible(node, true);
    xstans_scene_update_visibility(&scene, &out, 1);

    xstans_scene_node_t *vis[4];
    size_t nvis = xstans_scene_collect_visible_for_output(&scene, 0, vis, 4);
    assert(nvis == 1u);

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
    assert(xstans_plane_alloc_solve(&nv_gpu, &in, 1, NULL, NULL, &plan));
    assert(plan.crtcs[0].direct_scanout_active == true);
    assert(plan.crtcs[0].needs_gpu_composite == false);
    assert(plan.assignments[0].buffer == nv_buf);

    /* 2. Cross-GPU PRIME offload: iGPU (gpu_id=0) receiving NVIDIA dGPU buffer (origin_gpu_id=1) */
    xstans_gpu_t igpu;
    xstans_gpu_init(&igpu, 0, "drm-gpu-0", -1);
    igpu.atomic_capable = true;
    igpu.addfb2_modifiers = true;
    xstans_gpu_add_crtc(&igpu, 51, 0);
    xstans_plane_t *igpu_prim = xstans_gpu_add_plane(&igpu, 61, XSTANS_PLANE_PRIMARY, 1u);
    assert(xstans_plane_add_format(igpu_prim, XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_LINEAR));
    /* Even if a synthetic test plane claims the modifier, tiled cross-GPU PRIME
     * must still route through Glamor GPU composite instead of direct scanout! */
    assert(xstans_plane_add_format(igpu_prim, XSTANS_FORMAT_XRGB8888,
                                   XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK));

    nv_buf->origin_gpu_id = 1u; /* rendered on secondary PRIME NVIDIA dGPU */
    in.crtc_id = 51;
    assert(xstans_plane_alloc_solve(&igpu, &in, 1, NULL, NULL, &plan));
    assert(plan.crtcs[0].direct_scanout_active == false);
    assert(plan.crtcs[0].needs_gpu_composite == true);
    assert(plan.assignments[0].is_gpu_fallback == true);
    assert(plan.assignments[0].buffer == gpu_fb);

    /* 3. Cross-GPU PRIME linear buffer (origin_gpu_id=1, LINEAR) on plane with explicit LINEAR */
    xstans_buffer_t *prime_lin =
        xstans_buffer_create(3, XSTANS_BUFFER_DMABUF, 2560, 1440,
                             XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_LINEAR);
    assert(prime_lin != NULL);
    prime_lin->origin_gpu_id = 1u;
    xstans_surface_attach_buffer(&surf, prime_lin);
    (void) xstans_surface_commit(&surf);
    assert(xstans_plane_alloc_solve(&igpu, &in, 1, NULL, NULL, &plan));
    assert(plan.crtcs[0].direct_scanout_active == true);
    assert(plan.assignments[0].buffer == prime_lin);

    xstans_scene_fini(&scene);
    xstans_surface_fini(&surf);
    xstans_buffer_unref(prime_lin);
    xstans_buffer_unref(nv_buf);
    xstans_buffer_unref(gpu_fb);
}

static void
test_nvidia_explicit_sync_fence_lifecycle(void)
{
    int p1[2], p2[2];
    assert(pipe(p1) == 0 && pipe(p2) == 0);
    close(p1[1]);
    close(p2[1]);

    xstans_buffer_t *buf =
        xstans_buffer_create(99, XSTANS_BUFFER_DMABUF, 1920, 1080,
                             XSTANS_FORMAT_XRGB8888, XSTANS_FORMAT_MOD_NVIDIA_16BX2_BLOCK);
    assert(buf != NULL);
    xstans_buffer_set_sync(buf, -1, 7ULL, -1, 8ULL);
    assert(buf->sync.acquire_point == 7ULL && buf->sync.release_point == 8ULL);

    xstans_buffer_set_acquire_fence(buf, p1[0]);
    assert(buf->acquire_fence_fd == p1[0]);

    g_release_called = false;
    g_release_fence_seen = -2;
    xstans_buffer_set_release_cb(buf, on_buf_release, NULL);
    xstans_buffer_attach_release_fence(buf, p2[0]);
    xstans_buffer_signal_release(buf);
    assert(g_release_called == true);
    assert(g_release_fence_seen == p2[0]);
    assert(buf->release_signaled == true);

    xstans_buffer_unref(buf);
    /* Both acquire & release FDs must be closed cleanly on buffer retirement */
    assert(fcntl(p1[0], F_GETFD) == -1);
    assert(fcntl(p2[0], F_GETFD) == -1);
}

int
main(void)
{
    test_nvidia_modifier_strict_matching();
    test_nvidia_same_gpu_direct_scanout_and_prime_fallback();
    test_nvidia_explicit_sync_fence_lifecycle();
    printf("xstans:nvidia-kms-policy: NVIDIA modifiers, cross-GPU PRIME & explicit-sync passed\n");
    return 0;
}
