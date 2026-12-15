/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 refcounted xstans_buffer_t implementation (ADR-006, Wave 6C / Wave 9A).
 * Compiled strictly against xstans_public_inc.
 */
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/sync_file.h>

#include "xstans/buffer.h"

xstans_buffer_t *
xstans_buffer_create(uint64_t id,
                     xstans_buffer_kind_t kind,
                     uint32_t width,
                     uint32_t height,
                     uint32_t fourcc,
                     uint64_t modifier)
{
    if (width == 0 || height == 0)
        return NULL;

    xstans_buffer_t *buf = calloc(1, sizeof(*buf));
    if (!buf)
        return NULL;

    buf->id = id;
    buf->kind = kind;
    buf->width = width;
    buf->height = height;
    buf->fourcc = fourcc;
    buf->modifier = modifier;
    buf->origin_gpu_id = XSTANS_GPU_ID_ANY;
    buf->drm_fd = -1;
    buf->owns_kms_fb = false;
    buf->acquire_fence_fd = -1;
    buf->release_fence_fd = -1;
    buf->release_signaled = false;
    buf->x11_pixmap_id = 0u;
    buf->refcount = 1u;
    for (uint32_t i = 0; i < XSTANS_BUFFER_MAX_PLANES; i++)
        buf->planes[i].fd = -1;
    buf->sync.acquire_syncobj_fd = -1;
    buf->sync.release_syncobj_fd = -1;
    return buf;
}

bool
xstans_buffer_set_plane(xstans_buffer_t *buf,
                        uint32_t plane_idx,
                        int fd,
                        uint32_t stride,
                        uint32_t offset)
{
    if (!buf || plane_idx >= XSTANS_BUFFER_MAX_PLANES || stride == 0)
        return false;

    buf->planes[plane_idx].fd = fd;
    buf->planes[plane_idx].stride = stride;
    buf->planes[plane_idx].offset = offset;
    if (plane_idx + 1u > buf->num_planes)
        buf->num_planes = plane_idx + 1u;
    return true;
}

void
xstans_buffer_set_sync(xstans_buffer_t *buf,
                       int acquire_syncobj_fd,
                       uint64_t acquire_point,
                       int release_syncobj_fd,
                       uint64_t release_point)
{
    if (!buf)
        return;

    buf->sync.acquire_syncobj_fd = acquire_syncobj_fd;
    buf->sync.acquire_point = acquire_point;
    buf->sync.release_syncobj_fd = release_syncobj_fd;
    buf->sync.release_point = release_point;
}

void
xstans_buffer_set_release_cb(xstans_buffer_t *buf,
                             xstans_buffer_release_fn on_release,
                             void *user_data)
{
    if (!buf)
        return;

    buf->on_release = on_release;
    buf->release_user_data = user_data;
}

void
xstans_buffer_set_retire_cb(xstans_buffer_t *buf,
                            xstans_buffer_retire_fn on_retire,
                            void *user_data)
{
    if (!buf)
        return;

    buf->on_retire = on_retire;
    buf->retire_user_data = user_data;
}

void
xstans_buffer_set_acquire_fence(xstans_buffer_t *buf, int fence_fd)
{
    if (!buf) {
        if (fence_fd >= 0)
            close(fence_fd);
        return;
    }

    if (buf->acquire_fence_fd >= 0 && buf->acquire_fence_fd != fence_fd)
        close(buf->acquire_fence_fd);
    buf->acquire_fence_fd = fence_fd;
}

int
xstans_buffer_take_acquire_fence(xstans_buffer_t *buf)
{
    if (!buf || buf->acquire_fence_fd < 0)
        return -1;

    int fd = buf->acquire_fence_fd;
    buf->acquire_fence_fd = -1;
    return fd;
}

void
xstans_buffer_attach_release_fence(xstans_buffer_t *buf, int fence_fd)
{
    if (fence_fd < 0)
        return;

    if (!buf || buf->release_signaled) {
        close(fence_fd);
        return;
    }

    if (buf->release_fence_fd < 0) {
        buf->release_fence_fd = fence_fd;
        return;
    }

    if (buf->release_fence_fd == fence_fd)
        return;

    /* Merge multiple GPU/CRTC completion fences via Linux SYNC_IOC_MERGE. */
    struct sync_merge_data merge;
    memset(&merge, 0, sizeof(merge));
    memcpy(merge.name, "xstans-rel", sizeof("xstans-rel"));
    merge.fd2 = fence_fd;
    merge.fence = -1;

    if (ioctl(buf->release_fence_fd, SYNC_IOC_MERGE, &merge) == 0 &&
        merge.fence >= 0) {
        close(buf->release_fence_fd);
        close(fence_fd);
        buf->release_fence_fd = merge.fence;
    } else {
        /* Fallback (e.g. non-sync_file FD in tests): keep latest fence without leaking. */
        close(buf->release_fence_fd);
        buf->release_fence_fd = fence_fd;
    }
}

void
xstans_buffer_signal_release(xstans_buffer_t *buf)
{
    if (!buf || buf->release_signaled)
        return;

    buf->release_signaled = true;
    if (buf->on_release)
        buf->on_release(buf, buf->release_fence_fd, buf->release_user_data);
}

xstans_buffer_t *
xstans_buffer_ref(xstans_buffer_t *buf)
{
    if (!buf)
        return NULL;

    buf->refcount++;
    return buf;
}

void
xstans_buffer_unref(xstans_buffer_t *buf)
{
    if (!buf || buf->refcount == 0)
        return;

    buf->refcount--;
    if (buf->refcount == 0) {
        /* Guarantee client release signaling even on dropped/superseded frames. */
        xstans_buffer_signal_release(buf);
        if (buf->on_retire)
            buf->on_retire(buf, buf->retire_user_data);
        if (buf->acquire_fence_fd >= 0) {
            close(buf->acquire_fence_fd);
            buf->acquire_fence_fd = -1;
        }
        if (buf->release_fence_fd >= 0) {
            close(buf->release_fence_fd);
            buf->release_fence_fd = -1;
        }
        free(buf);
    }
}

uint32_t
xstans_buffer_refcount(const xstans_buffer_t *buf)
{
    return buf ? buf->refcount : 0u;
}
