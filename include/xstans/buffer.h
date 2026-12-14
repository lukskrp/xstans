/* SPDX-License-Identifier: MIT
 *
 * xstans refcounted pixel buffer object (ADR-006, Phase 6 Wave 6C).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Decouples immutable GPU/SHM pixel storage, DRM FourCC/modifier metadata,
 * explicit-sync timelines, and CRTC scanout retirement from X11 windows and
 * mutable surface state.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XSTANS_BUFFER_MAX_PLANES 4u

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

typedef void (*xstans_buffer_retire_fn)(xstans_buffer_t *buf, void *user_data);

struct xstans_buffer {
    uint64_t                id;
    xstans_buffer_kind_t    kind;
    uint32_t                width;
    uint32_t                height;
    uint32_t                fourcc;
    uint64_t                modifier;
    uint32_t                kms_fb_id;
    uint32_t                num_planes;
    xstans_buffer_plane_t   planes[XSTANS_BUFFER_MAX_PLANES];
    xstans_buffer_sync_t    sync;
    uint32_t                refcount;
    xstans_buffer_retire_fn on_retire;
    void                   *retire_user_data;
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
void             xstans_buffer_set_retire_cb(xstans_buffer_t *buf,
                                             xstans_buffer_retire_fn on_retire,
                                             void *user_data);
xstans_buffer_t *xstans_buffer_ref(xstans_buffer_t *buf);
void             xstans_buffer_unref(xstans_buffer_t *buf);
uint32_t         xstans_buffer_refcount(const xstans_buffer_t *buf);
