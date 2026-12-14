/* SPDX-License-Identifier: MIT
 *
 * xstans core server context handle (C17 public-internal interface).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct xstans_server     xstans_server_t;
typedef struct xstans_output     xstans_output_t;
typedef struct xstans_surface    xstans_surface_t;
typedef struct xstans_client     xstans_client_t;
typedef struct xstans_cap_broker xstans_cap_broker_t;

/* Forward declaration bridging legacy DIX ScreenRec during incremental migration. */
struct _Screen;

/* Global singleton accessor (transitional seam replacing raw screenInfo globals). */
xstans_server_t     *xstans_server_default(void);

/* Output / screen accessors backed by xstans_server_t. */
size_t               xstans_server_num_outputs(const xstans_server_t *srv);
size_t               xstans_server_num_gpu_outputs(const xstans_server_t *srv);
struct _Screen      *xstans_server_get_screen(const xstans_server_t *srv, size_t idx);
struct _Screen      *xstans_server_get_gpu_screen(const xstans_server_t *srv, size_t idx);
struct _Screen      *xstans_server_master_screen(const xstans_server_t *srv);
bool                 xstans_server_screen_exists(const xstans_server_t *srv, size_t idx);

/* Output / screen mutators (DIX screen lifecycle). */
void                 xstans_server_set_screen(xstans_server_t *srv, size_t idx, struct _Screen *screen);
void                 xstans_server_set_gpu_screen(xstans_server_t *srv, size_t idx, struct _Screen *screen);
void                 xstans_server_set_num_outputs(xstans_server_t *srv, size_t count);
void                 xstans_server_set_num_gpu_outputs(xstans_server_t *srv, size_t count);
void                 xstans_server_reset_screens(xstans_server_t *srv);
void                 xstans_server_reset_gpu_screens(xstans_server_t *srv);

/* Virtual desktop bounding box accessors. */
int32_t              xstans_server_desktop_x(const xstans_server_t *srv);
int32_t              xstans_server_desktop_y(const xstans_server_t *srv);
uint32_t             xstans_server_desktop_width(const xstans_server_t *srv);
uint32_t             xstans_server_desktop_height(const xstans_server_t *srv);
void                 xstans_server_set_desktop_geometry(xstans_server_t *srv,
                                                        int32_t x, int32_t y,
                                                        uint32_t width, uint32_t height);

/* Capability broker seam (wired in Wave 2E, configured in Phase 4). */
xstans_cap_broker_t *xstans_server_cap_broker(xstans_server_t *srv);
void                 xstans_server_set_cap_broker(xstans_server_t *srv,
                                                  xstans_cap_broker_t *broker);
const char          *xstans_server_cap_policy_path(const xstans_server_t *srv);
void                 xstans_server_set_cap_policy_path(xstans_server_t *srv,
                                                       const char *path);
const char          *xstans_server_cap_delegate_path(const xstans_server_t *srv);
void                 xstans_server_set_cap_delegate_path(xstans_server_t *srv,
                                                         const char *path);
int                  xstans_server_cap_mode_override(const xstans_server_t *srv);
void                 xstans_server_set_cap_mode_override(xstans_server_t *srv,
                                                         int mode_override);
