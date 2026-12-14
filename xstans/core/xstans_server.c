/* SPDX-License-Identifier: MIT
 *
 * xstans_server_t implementation: transitional owner bridging legacy screenInfo
 * and hosting the capability broker handle for Wave 2E / Phase 4.
 */
#include <dix-config.h>

#include <string.h>

#include "include/scrnintstr.h"
#include "xstans/server.h"

struct xstans_server {
    ScreenInfo          *legacy_screens;
    xstans_cap_broker_t *cap_broker;
    const char          *cap_policy_path;
    const char          *cap_delegate_path;
    int                  cap_mode_override; /* -1 = unset, else xstans_cap_mode_t */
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
