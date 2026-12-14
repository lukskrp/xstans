/*
 * Copyright © 2013 Keith Packard
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that copyright
 * notice and this permission notice appear in supporting documentation, and
 * that the name of the copyright holders not be used in advertising or
 * publicity pertaining to distribution of the software without specific,
 * written prior permission.  The copyright holders make no representations
 * about the suitability of this software for any purpose.  It is provided "as
 * is" without express or implied warranty.
 *
 * THE COPYRIGHT HOLDERS DISCLAIM ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL THE COPYRIGHT HOLDERS BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
 * DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
 * TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
 * OF THIS SOFTWARE.
 */
#include <dix-config.h>

#include <unistd.h>

#include "Xext/present/present_priv.h"
#include "Xext/xstans_surface/xstans_surface_priv.h"
#include "xstans/buffer.h"
#include "xstans/server.h"
#include "xstans/surface_proto.h"

#ifdef DRI3
#include <sys/eventfd.h>
#endif /* DRI3 */

/*
 * Called when the wait fence is triggered; just gets the current msc/ust and
 * calls the proper execute again. That will re-check the fence and pend the
 * request again if it's still not actually ready
 */
static void
present_wait_fence_triggered(void *param)
{
    present_vblank_ptr      vblank = param;
    ScreenPtr               screen = vblank->screen;
    present_screen_priv_ptr screen_priv = present_screen_priv(screen);

    screen_priv->re_execute(vblank);
}

#ifdef DRI3
static void present_syncobj_triggered(int fd, int xevents, void *data)
{
    present_vblank_ptr vblank = data;
    ScreenPtr screen = vblank->screen;
    present_screen_priv_ptr screen_priv = present_screen_priv(screen);

    SetNotifyFd(fd, NULL, 0, NULL);
    close(fd);
    vblank->efd = -1;

    screen_priv->re_execute(vblank);
}
#endif /* DRI3 */

Bool
present_execute_wait(present_vblank_ptr vblank, uint64_t crtc_msc)
{
    WindowPtr                   window = vblank->window;
    ScreenPtr                   screen = window->drawable.pScreen;
    present_screen_priv_ptr screen_priv = present_screen_priv(screen);

    /* We may have to requeue for the next MSC if check_flip_window prevented
     * using a flip.
     */
    if (vblank->exec_msc == crtc_msc + 1 &&
        screen_priv->queue_vblank(screen, window, vblank->crtc, vblank->event_id,
                                  vblank->exec_msc) == Success)
        return TRUE;

    if (vblank->wait_fence) {
        if (!present_fence_check_triggered(vblank->wait_fence)) {
            present_fence_set_callback(vblank->wait_fence, present_wait_fence_triggered, vblank);
            return TRUE;
        }
    }

#ifdef DRI3
    /* In -compositor native zero-copy mode, wait only until the acquire
     * syncobj fence is submitted (GPU-side eglWaitSyncKHR / KMS IN_FENCE_FD
     * handles completion with zero CPU stall). Otherwise wait until signaled.
     */
    if (vblank->acquire_syncobj) {
        bool native_gpu_sync =
            (xstans_server_compositor_mode(xstans_server_default()) == XSTANS_COMPOSITOR_MODE_NATIVE) &&
            vblank->acquire_syncobj->has_fence != NULL &&
            vblank->acquire_syncobj->submitted_eventfd != NULL &&
            xstans_surface_can_zero_copy_present(window, vblank->pixmap,
                                                 vblank->update == NULL,
                                                 vblank->x_off, vblank->y_off);

        Bool ready = native_gpu_sync
            ? vblank->acquire_syncobj->has_fence(vblank->acquire_syncobj,
                                                 vblank->acquire_point)
            : vblank->acquire_syncobj->is_signaled(vblank->acquire_syncobj,
                                                   vblank->acquire_point);
        if (!ready) {
            vblank->efd = eventfd(0, EFD_CLOEXEC);
            if (vblank->efd < 0) {
                /* Check the acquire point again at the next MSC */
                if (screen_priv->queue_vblank(screen, window, vblank->crtc,
                                              vblank->event_id, crtc_msc + 1) == Success)
                    return TRUE;
                return FALSE;
            }
            SetNotifyFd(vblank->efd, present_syncobj_triggered, X_NOTIFY_READ, vblank);
            if (native_gpu_sync) {
                vblank->acquire_syncobj->submitted_eventfd(vblank->acquire_syncobj,
                                                           vblank->acquire_point,
                                                           vblank->efd);
            } else {
                vblank->acquire_syncobj->signaled_eventfd(vblank->acquire_syncobj,
                                                          vblank->acquire_point,
                                                          vblank->efd);
            }
            return TRUE;
        }
    }
#endif /* DRI3 */

    return FALSE;
}

void
present_execute_copy(present_vblank_ptr vblank, uint64_t crtc_msc)
{
    WindowPtr                   window = vblank->window;
    ScreenPtr                   screen = window->drawable.pScreen;
    present_screen_priv_ptr screen_priv = present_screen_priv(screen);

    /* If present_flip failed, we may have to requeue for the next MSC */
    if (vblank->exec_msc == crtc_msc + 1 &&
        Success == screen_priv->queue_vblank(screen,
                                             window,
                                             vblank->crtc,
                                             vblank->event_id,
                                             vblank->exec_msc)) {
        vblank->queued = TRUE;
        return;
    }

    if (xstans_server_compositor_mode(xstans_server_default()) == XSTANS_COMPOSITOR_MODE_NATIVE) {
        bool zero_copy = false;
        xstans_buffer_t *attached_buf = NULL;
        struct dri3_syncobj *acq_sync = NULL;
        struct dri3_syncobj *rel_sync = NULL;
        uint64_t acq_pt = 0;
        uint64_t rel_pt = 0;
#ifdef DRI3
        acq_sync = vblank->acquire_syncobj;
        acq_pt = vblank->acquire_point;
        rel_sync = vblank->release_syncobj;
        rel_pt = vblank->release_point;
#endif
        if (xstans_surface_attach_present_pixmap(window,
                                                 vblank->pixmap,
                                                 vblank->update == NULL,
                                                 vblank->x_off,
                                                 vblank->y_off,
                                                 vblank->serial,
                                                 &vblank->idle_fence,
                                                 acq_sync,
                                                 acq_pt,
                                                 rel_sync,
                                                 rel_pt,
                                                 &zero_copy,
                                                 &attached_buf)) {
            if (zero_copy) {
                /* Native Glamor compositor samples buf->x11_pixmap_id directly
                 * and signals release_syncobj / idle_fence after GPU/KMS pass. */
                xstans_buffer_unref(attached_buf);
                return;
            }

            /* Software fb / headless / partial update fallback: copy into window
             * backing pixmap and signal buffer release immediately after flush. */
            present_copy_region(&window->drawable, vblank->pixmap, vblank->update,
                                vblank->x_off, vblank->y_off);
            vblank->update = NULL;
#ifdef DRI3
            if (vblank->release_syncobj) {
                int fence_fd = screen_priv->flush_fenced(window);
                if (fence_fd >= 0)
                    xstans_buffer_attach_release_fence(attached_buf, fence_fd);
                xstans_buffer_signal_release(attached_buf);
            } else
#endif /* DRI3 */
            {
                screen_priv->flush(window);
                xstans_buffer_signal_release(attached_buf);
                present_pixmap_idle(vblank->pixmap, vblank->window,
                                    vblank->serial, vblank->idle_fence);
            }
            xstans_buffer_unref(attached_buf);
            return;
        }
    }

    present_copy_region(&window->drawable, vblank->pixmap, vblank->update, vblank->x_off, vblank->y_off);

    /* present_copy_region sticks the region into a scratch GC,
     * which is then freed, freeing the region
     */
    vblank->update = NULL;
#ifdef DRI3
    if (vblank->release_syncobj) {
        int fence_fd = screen_priv->flush_fenced(window);

        /* -1 means the copy has already completed */
        if (fence_fd >= 0)
            vblank->release_syncobj->import_fence(vblank->release_syncobj,
                                                  vblank->release_point, fence_fd);
        else
            vblank->release_syncobj->signal(vblank->release_syncobj,
                                            vblank->release_point);
    } else
#endif /* DRI3 */
    {
        screen_priv->flush(window);
        present_pixmap_idle(vblank->pixmap, vblank->window, vblank->serial, vblank->idle_fence);
    }
}

void
present_execute_post(present_vblank_ptr vblank, uint64_t ust, uint64_t crtc_msc)
{
    uint8_t mode;

    /* Compute correct CompleteMode
     */
    if (vblank->kind == PresentCompleteKindPixmap) {
        if (vblank->pixmap && vblank->window) {
            if (vblank->has_suboptimal && vblank->reason == PRESENT_FLIP_REASON_BUFFER_FORMAT)
                mode = PresentCompleteModeSuboptimalCopy;
            else
                mode = PresentCompleteModeCopy;
        } else {
            mode = PresentCompleteModeSkip;
        }
    }
    else
        mode = PresentCompleteModeCopy;

    present_vblank_notify(vblank, vblank->kind, mode, ust, crtc_msc);
    present_vblank_destroy(vblank);
}
