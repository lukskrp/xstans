/* SPDX-License-Identifier: MIT
 *
 * xstans refcounted pixel buffer object (ADR-006, Phase 6 Wave 6C / Phase 9 Wave 9A).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Decouples immutable GPU/SHM pixel storage, DRM FourCC/modifier metadata,
 * explicit-sync timelines & sync_file fences, and CRTC scanout retirement
 * from X11 windows and mutable surface state.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XSTANS_BUFFER_MAX_PLANES 4u
#define XSTANS_GPU_ID_ANY        UINT32_MAX

typedef struct xstans_buffer xstans_buffer_t;

typedef enum {
    XSTANS_BUFFER_DMABUF = 0,
    XSTANS_BUFFER_SHM    = 1,
    XSTANS_BUFFER_PIXMAP = 2,
} xstans_buffer_kind_t;

typedef struct {
    int      fd;
    uint32_t stride;
    uint32_t offset;
} xstans_buffer_plane_t;

typedef struct {
    int      acquire_syncobj_fd;
    uint64_t acquire_point;
    int      release_syncobj_fd;
    uint64_t release_point;
} xstans_buffer_sync_t;

/* Called once when client release synchronization should be signaled.
 * `release_fence_fd` is borrowed (-1 if already complete); callbacks taking
 * ownership of a fence FD must dup() it. */
typedef void (*xstans_buffer_release_fn)(xstans_buffer_t *buf,
                                         int release_fence_fd,
                                         void *user_data);

/* Called once when refcount reaches 0 (after release signaling has run) to
 * tear down server/KMS resources (e.g. drmModeRmFB, pixmap unref). */
typedef void (*xstans_buffer_retire_fn)(xstans_buffer_t *buf, void *user_data);

struct xstans_buffer {
    uint64_t                 id;
    xstans_buffer_kind_t     kind;
    uint32_t                 width;
    uint32_t                 height;
    uint32_t                 fourcc;
    uint64_t                 modifier;
    uint32_t                 kms_fb_id;
    uint32_t                 origin_gpu_id; /* XSTANS_GPU_ID_ANY if unknown/same-GPU */
    int                      drm_fd;
    bool                     owns_kms_fb;
    uint32_t                 num_planes;
    xstans_buffer_plane_t    planes[XSTANS_BUFFER_MAX_PLANES];
    xstans_buffer_sync_t     sync;

    /* Explicit sync_file FDs & client pixmap source (Wave 9A) */
    int                      acquire_fence_fd;
    int                      release_fence_fd;
    bool                     release_signaled;
    uint32_t                 x11_pixmap_id;

    uint32_t                 refcount;
    xstans_buffer_release_fn on_release;
    void                    *release_user_data;
    xstans_buffer_retire_fn  on_retire;
    void                    *retire_user_data;
};

xstans_buffer_t *xstans_buffer_create(uint64_t id,
                                      xstans_buffer_kind_t kind,
                                      uint32_t width,
                                      uint32_t height,
                                      uint32_t fourcc,
                                      uint64_t modifier);
bool             xstans_buffer_set_plane(xstans_buffer_t *buf,
                                         uint32_t plane_idx,
                                         int fd,
                                         uint32_t stride,
                                         uint32_t offset);
void             xstans_buffer_set_sync(xstans_buffer_t *buf,
                                        int acquire_syncobj_fd,
                                        uint64_t acquire_point,
                                        int release_syncobj_fd,
                                        uint64_t release_point);
void             xstans_buffer_set_release_cb(xstans_buffer_t *buf,
                                              xstans_buffer_release_fn on_release,
                                              void *user_data);
void             xstans_buffer_set_retire_cb(xstans_buffer_t *buf,
                                             xstans_buffer_retire_fn on_retire,
                                             void *user_data);

/* Explicit sync_file acquire/release fence lifecycle (Wave 9A) */
void             xstans_buffer_set_acquire_fence(xstans_buffer_t *buf, int fence_fd);
int              xstans_buffer_take_acquire_fence(xstans_buffer_t *buf);
void             xstans_buffer_attach_release_fence(xstans_buffer_t *buf, int fence_fd);
void             xstans_buffer_signal_release(xstans_buffer_t *buf);

xstans_buffer_t *xstans_buffer_ref(xstans_buffer_t *buf);
void             xstans_buffer_unref(xstans_buffer_t *buf);
uint32_t         xstans_buffer_refcount(const xstans_buffer_t *buf);
