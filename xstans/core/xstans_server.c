/* SPDX-License-Identifier: MIT
 *
 * xstans_server_t implementation: transitional owner bridging legacy screenInfo
 * and hosting the capability broker handle for Wave 2E / Phase 4.
 */
#include <dix-config.h>

#include <stdio.h>
#include <string.h>

#include "include/scrnintstr.h"
#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/scene.h"
#include "xstans/server.h"

struct xstans_server {
    ScreenInfo          *legacy_screens;
    xstans_cap_broker_t *cap_broker;
    const char          *cap_policy_path;
    const char          *cap_delegate_path;
    int                  cap_mode_override; /* -1 = unset, else xstans_cap_mode_t */

    /* Physical GPU & logical display output topology (ADR-006, Wave 6B). */
    xstans_gpu_t         gpus[XSTANS_MAX_GPUS];
    size_t               num_gpus;
    xstans_output_t      outputs[XSTANS_MAX_OUTPUTS];
    bool                 output_used[XSTANS_MAX_OUTPUTS];
    uint32_t             next_output_id;
    void                *display_listeners;

    /* Authoritative scene graph (ADR-005 / ADR-006, Wave 6C). */
    xstans_scene_t       scene;
    bool                 scene_initialized;

    /* Compositor ownership state (ADR-005, Wave 7A). */
    uint8_t              compositor_mode; /* 0 = external, 1 = native */
    uint32_t             active_cm_pid;
    void                *surface_feedback_listeners;
    void                *input_lock_state;
    void                *session_lock_state;
    void                *session_lock_listeners;
};

static struct xstans_server g_default_server = {
    .legacy_screens = &screenInfo,
    .cap_broker = NULL,
    .cap_policy_path = NULL,
    .cap_delegate_path = NULL,
    .cap_mode_override = -1,
};

xstans_server_t *
xstans_server_default(void)
{
    return &g_default_server;
}

size_t
xstans_server_num_outputs(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens || srv->legacy_screens->numScreens < 0)
        return 0;
    return (size_t) srv->legacy_screens->numScreens;
}

size_t
xstans_server_num_gpu_outputs(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens || srv->legacy_screens->numGPUScreens < 0)
        return 0;
    return (size_t) srv->legacy_screens->numGPUScreens;
}

struct _Screen *
xstans_server_get_screen(const xstans_server_t *srv, size_t idx)
{
    if (!srv || !srv->legacy_screens)
        return NULL;
    if (idx < (size_t) srv->legacy_screens->numScreens)
        return srv->legacy_screens->screens[idx];
    return NULL;
}

struct _Screen *
xstans_server_get_gpu_screen(const xstans_server_t *srv, size_t idx)
{
    if (!srv || !srv->legacy_screens)
        return NULL;
    if (idx < (size_t) srv->legacy_screens->numGPUScreens)
        return srv->legacy_screens->gpuscreens[idx];
    return NULL;
}

struct _Screen *
xstans_server_master_screen(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return NULL;
    return srv->legacy_screens->screens[0];
}

bool
xstans_server_screen_exists(const xstans_server_t *srv, size_t idx)
{
    return xstans_server_get_screen(srv, idx) != NULL;
}

void
xstans_server_set_screen(xstans_server_t *srv, size_t idx, struct _Screen *screen)
{
    if (!srv || !srv->legacy_screens || idx >= MAXSCREENS)
        return;
    srv->legacy_screens->screens[idx] = screen;
}

void
xstans_server_set_gpu_screen(xstans_server_t *srv, size_t idx, struct _Screen *screen)
{
    if (!srv || !srv->legacy_screens || idx >= MAXGPUSCREENS)
        return;
    srv->legacy_screens->gpuscreens[idx] = screen;
}

void
xstans_server_set_num_outputs(xstans_server_t *srv, size_t count)
{
    if (!srv || !srv->legacy_screens || count > MAXSCREENS)
        return;
    srv->legacy_screens->numScreens = (int) count;
}

void
xstans_server_set_num_gpu_outputs(xstans_server_t *srv, size_t count)
{
    if (!srv || !srv->legacy_screens || count > MAXGPUSCREENS)
        return;
    srv->legacy_screens->numGPUScreens = (int) count;
}

void
xstans_server_reset_screens(xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return;
    memset(&srv->legacy_screens->screens, 0, sizeof(srv->legacy_screens->screens));
    srv->legacy_screens->numScreens = 0;
}

void
xstans_server_reset_gpu_screens(xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return;
    memset(&srv->legacy_screens->gpuscreens, 0, sizeof(srv->legacy_screens->gpuscreens));
    srv->legacy_screens->numGPUScreens = 0;
}

size_t
xstans_server_num_roots(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens || srv->legacy_screens->numRoots < 0)
        return 0;
    return (size_t) srv->legacy_screens->numRoots;
}

void
xstans_server_set_num_roots(xstans_server_t *srv, size_t count)
{
    if (!srv || !srv->legacy_screens)
        return;
    srv->legacy_screens->numRoots = (int) count;
}

int
xstans_server_image_byte_order(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return 0;
    return srv->legacy_screens->imageByteOrder;
}

int
xstans_server_bitmap_bit_order(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return 0;
    return srv->legacy_screens->bitmapBitOrder;
}

int
xstans_server_bitmap_scanline_unit(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return 0;
    return srv->legacy_screens->bitmapScanlineUnit;
}

int
xstans_server_bitmap_scanline_pad(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens)
        return 0;
    return srv->legacy_screens->bitmapScanlinePad;
}

void
xstans_server_set_byte_order(xstans_server_t *srv,
                             int image_byte_order,
                             int bitmap_scanline_unit,
                             int bitmap_scanline_pad,
                             int bitmap_bit_order)
{
    if (!srv || !srv->legacy_screens)
        return;
    srv->legacy_screens->imageByteOrder = image_byte_order;
    srv->legacy_screens->bitmapScanlineUnit = bitmap_scanline_unit;
    srv->legacy_screens->bitmapScanlinePad = bitmap_scanline_pad;
    srv->legacy_screens->bitmapBitOrder = bitmap_bit_order;
}

size_t
xstans_server_num_pixmap_formats(const xstans_server_t *srv)
{
    if (!srv || !srv->legacy_screens || srv->legacy_screens->numPixmapFormats < 0)
        return 0;
    return (size_t) srv->legacy_screens->numPixmapFormats;
}

bool
xstans_server_get_pixmap_format(const xstans_server_t *srv,
                                size_t idx,
                                uint8_t *depth,
                                uint8_t *bpp,
                                uint8_t *scanline_pad)
{
    if (!srv || !srv->legacy_screens)
        return false;
    if (idx >= (size_t) srv->legacy_screens->numPixmapFormats || idx >= MAXFORMATS)
        return false;
    const PixmapFormatRec *fmt = &srv->legacy_screens->formats[idx];
    if (depth)
        *depth = fmt->depth;
    if (bpp)
        *bpp = fmt->bitsPerPixel;
    if (scanline_pad)
        *scanline_pad = fmt->scanlinePad;
    return true;
}

void
xstans_server_set_pixmap_format(xstans_server_t *srv,
                                size_t idx,
                                uint8_t depth,
                                uint8_t bpp,
                                uint8_t scanline_pad)
{
    if (!srv || !srv->legacy_screens || idx >= MAXFORMATS)
        return;
    srv->legacy_screens->formats[idx].depth = depth;
    srv->legacy_screens->formats[idx].bitsPerPixel = bpp;
    srv->legacy_screens->formats[idx].scanlinePad = scanline_pad;
}

void
xstans_server_set_num_pixmap_formats(xstans_server_t *srv, size_t count)
{
    if (!srv || !srv->legacy_screens)
        return;
    if (count > MAXFORMATS)
        count = MAXFORMATS;
    srv->legacy_screens->numPixmapFormats = (int) count;
}

uint8_t
xstans_server_bpp_for_depth(const xstans_server_t *srv, uint8_t depth)
{
    if (!srv || !srv->legacy_screens)
        return 0;
    for (int i = 0; i < srv->legacy_screens->numPixmapFormats; i++) {
        if (srv->legacy_screens->formats[i].depth == depth)
            return srv->legacy_screens->formats[i].bitsPerPixel;
    }
    return 0;
}

int32_t
xstans_server_desktop_x(const xstans_server_t *srv)
{
    return (srv && srv->legacy_screens) ? (int32_t) srv->legacy_screens->x : 0;
}

int32_t
xstans_server_desktop_y(const xstans_server_t *srv)
{
    return (srv && srv->legacy_screens) ? (int32_t) srv->legacy_screens->y : 0;
}

uint32_t
xstans_server_desktop_width(const xstans_server_t *srv)
{
    return (srv && srv->legacy_screens) ? (uint32_t) srv->legacy_screens->width : 0;
}

uint32_t
xstans_server_desktop_height(const xstans_server_t *srv)
{
    return (srv && srv->legacy_screens) ? (uint32_t) srv->legacy_screens->height : 0;
}

void
xstans_server_set_desktop_geometry(xstans_server_t *srv,
                                   int32_t x, int32_t y,
                                   uint32_t width, uint32_t height)
{
    if (!srv || !srv->legacy_screens)
        return;
    srv->legacy_screens->x = (int) x;
    srv->legacy_screens->y = (int) y;
    srv->legacy_screens->width = (int) width;
    srv->legacy_screens->height = (int) height;
}

xstans_cap_broker_t *
xstans_server_cap_broker(xstans_server_t *srv)
{
    return srv ? srv->cap_broker : NULL;
}

void
xstans_server_set_cap_broker(xstans_server_t *srv, xstans_cap_broker_t *broker)
{
    if (!srv)
        return;
    srv->cap_broker = broker;
}

const char *
xstans_server_cap_policy_path(const xstans_server_t *srv)
{
    return srv ? srv->cap_policy_path : NULL;
}

void
xstans_server_set_cap_policy_path(xstans_server_t *srv, const char *path)
{
    if (!srv)
        return;
    srv->cap_policy_path = path;
}

const char *
xstans_server_cap_delegate_path(const xstans_server_t *srv)
{
    return srv ? srv->cap_delegate_path : NULL;
}

void
xstans_server_set_cap_delegate_path(xstans_server_t *srv, const char *path)
{
    if (!srv)
        return;
    srv->cap_delegate_path = path;
}

int
xstans_server_cap_mode_override(const xstans_server_t *srv)
{
    return srv ? srv->cap_mode_override : -1;
}

void
xstans_server_set_cap_mode_override(xstans_server_t *srv, int mode_override)
{
    if (!srv)
        return;
    srv->cap_mode_override = mode_override;
}

xstans_gpu_t *
xstans_server_find_gpu(xstans_server_t *srv, uint32_t gpu_id)
{
    if (!srv)
        return NULL;
    for (size_t i = 0; i < srv->num_gpus; i++) {
        if (srv->gpus[i].gpu_id == gpu_id)
            return &srv->gpus[i];
    }
    return NULL;
}

xstans_gpu_t *
xstans_server_register_gpu(xstans_server_t *srv,
                           uint32_t gpu_id,
                           const char *name,
                           int drm_fd)
{
    if (!srv)
        return NULL;

    xstans_gpu_t *existing = xstans_server_find_gpu(srv, gpu_id);
    if (existing) {
        existing->drm_fd = drm_fd;
        if (name && name[0] != '\0')
            snprintf(existing->name, sizeof(existing->name), "%s", name);
        return existing;
    }

    if (srv->num_gpus >= XSTANS_MAX_GPUS)
        return NULL;

    xstans_gpu_t *gpu = &srv->gpus[srv->num_gpus++];
    xstans_gpu_init(gpu, gpu_id, name, drm_fd);
    return gpu;
}

xstans_gpu_t *
xstans_server_gpu_at(xstans_server_t *srv, size_t idx)
{
    if (!srv || idx >= srv->num_gpus)
        return NULL;
    return &srv->gpus[idx];
}

size_t
xstans_server_gpu_count(const xstans_server_t *srv)
{
    return srv ? srv->num_gpus : 0;
}

void
xstans_server_clear_gpus(xstans_server_t *srv)
{
    if (!srv)
        return;
    memset(srv->gpus, 0, sizeof(srv->gpus));
    srv->num_gpus = 0;
}

xstans_output_t *
xstans_server_upsert_output(xstans_server_t *srv,
                            uint32_t gpu_id,
                            uint32_t connector_id,
                            const char *name)
{
    if (!srv)
        return NULL;

    /* Match existing output by (gpu_id, connector_id) when connector_id != 0,
     * or by connector name otherwise so user scale/color state persists across
     * hotplug/modeset refreshes. */
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (!srv->output_used[i])
            continue;
        xstans_output_t *out = &srv->outputs[i];
        bool match = false;
        if (connector_id != 0 && out->gpu_id == gpu_id &&
            out->connector_id == connector_id)
            match = true;
        else if (connector_id == 0 && name && strcmp(out->name, name) == 0)
            match = true;

        if (match) {
            if (name && name[0] != '\0')
                snprintf(out->name, sizeof(out->name), "%s", name);
            out->color_state = &out->color;
            return out;
        }
    }

    /* Allocate first free slot with a stable monotonic output_id (0, 1, ...) */
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (!srv->output_used[i]) {
            uint32_t id = srv->next_output_id++;
            xstans_output_init(&srv->outputs[i], id, name ? name : "VIRTUAL-0");
            srv->outputs[i].gpu_id = gpu_id;
            srv->outputs[i].connector_id = connector_id;
            srv->output_used[i] = true;
            return &srv->outputs[i];
        }
    }
    return NULL;
}

bool
xstans_server_remove_output(xstans_server_t *srv, uint32_t output_id)
{
    if (!srv)
        return false;
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (srv->output_used[i] && srv->outputs[i].id == output_id) {
            memset(&srv->outputs[i], 0, sizeof(srv->outputs[i]));
            srv->output_used[i] = false;
            return true;
        }
    }
    return false;
}

void
xstans_server_clear_outputs(xstans_server_t *srv)
{
    if (!srv)
        return;
    memset(srv->outputs, 0, sizeof(srv->outputs));
    memset(srv->output_used, 0, sizeof(srv->output_used));
    srv->next_output_id = 0;
}

size_t
xstans_server_output_count(const xstans_server_t *srv)
{
    if (!srv)
        return 0;
    size_t count = 0;
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (srv->output_used[i])
            count++;
    }
    return count;
}

xstans_output_t *
xstans_server_output_at(xstans_server_t *srv, size_t idx)
{
    if (!srv)
        return NULL;
    size_t seen = 0;
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (srv->output_used[i]) {
            if (seen == idx) {
                srv->outputs[i].color_state = &srv->outputs[i].color;
                return &srv->outputs[i];
            }
            seen++;
        }
    }
    return NULL;
}

xstans_output_t *
xstans_server_output_by_id(xstans_server_t *srv, uint32_t output_id)
{
    if (!srv)
        return NULL;
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (srv->output_used[i] && srv->outputs[i].id == output_id) {
            srv->outputs[i].color_state = &srv->outputs[i].color;
            return &srv->outputs[i];
        }
    }
    return NULL;
}

void
xstans_server_recompute_clones(xstans_server_t *srv)
{
    if (!srv)
        return;

    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (!srv->output_used[i])
            continue;
        xstans_output_t *a = &srv->outputs[i];
        a->cloned_group_id = 0;
        if (!a->connected || a->crtc_id == 0)
            continue;

        for (size_t j = 0; j < XSTANS_MAX_OUTPUTS; j++) {
            if (i == j || !srv->output_used[j])
                continue;
            const xstans_output_t *b = &srv->outputs[j];
            if (b->connected && b->gpu_id == a->gpu_id && b->crtc_id == a->crtc_id) {
                a->cloned_group_id = a->crtc_id;
                break;
            }
        }
    }
}

void **
xstans_server_display_listeners_slot(xstans_server_t *srv)
{
    return srv ? &srv->display_listeners : NULL;
}

xstans_scene_t *
xstans_server_scene(xstans_server_t *srv)
{
    if (!srv)
        return NULL;
    if (!srv->scene_initialized) {
        xstans_scene_init(&srv->scene);
        srv->scene_initialized = true;
    }
    return &srv->scene;
}

void
xstans_server_reset_scene(xstans_server_t *srv)
{
    if (!srv || !srv->scene_initialized)
        return;
    xstans_scene_fini(&srv->scene);
    srv->scene_initialized = false;
}

uint8_t
xstans_server_compositor_mode(const xstans_server_t *srv)
{
    return srv ? srv->compositor_mode : 0u;
}

void
xstans_server_set_compositor_mode(xstans_server_t *srv, uint8_t mode)
{
    if (!srv)
        return;
    srv->compositor_mode = (mode != 0u) ? 1u : 0u;
    if (srv->compositor_mode != 0u)
        srv->active_cm_pid = 0u;
}

uint32_t
xstans_server_active_cm_pid(const xstans_server_t *srv)
{
    return srv ? srv->active_cm_pid : 0u;
}

void
xstans_server_set_active_cm_pid(xstans_server_t *srv, uint32_t pid)
{
    if (!srv)
        return;
    srv->active_cm_pid = pid;
}

void **
xstans_server_surface_feedback_slot(xstans_server_t *srv)
{
    return srv ? &srv->surface_feedback_listeners : NULL;
}

void **
xstans_server_input_lock_slot(xstans_server_t *srv)
{
    return srv ? &srv->input_lock_state : NULL;
}

void **
xstans_server_lock_state_slot(xstans_server_t *srv)
{
    return srv ? &srv->session_lock_state : NULL;
}

void **
xstans_server_lock_listeners_slot(xstans_server_t *srv)
{
    return srv ? &srv->session_lock_listeners : NULL;
}
