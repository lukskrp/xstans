/* SPDX-License-Identifier: MIT
 *
 * xstans core server context handle (C17 public-internal interface).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct xstans_server     xstans_server_t;
typedef struct xstans_gpu        xstans_gpu_t;
typedef struct xstans_output     xstans_output_t;
typedef struct xstans_surface    xstans_surface_t;
typedef struct xstans_scene      xstans_scene_t;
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

/* Display-wide root count, byte order, and pixmap format accessors (Wave 10D). */
size_t               xstans_server_num_roots(const xstans_server_t *srv);
void                 xstans_server_set_num_roots(xstans_server_t *srv, size_t count);
int                  xstans_server_image_byte_order(const xstans_server_t *srv);
int                  xstans_server_bitmap_bit_order(const xstans_server_t *srv);
int                  xstans_server_bitmap_scanline_unit(const xstans_server_t *srv);
int                  xstans_server_bitmap_scanline_pad(const xstans_server_t *srv);
void                 xstans_server_set_byte_order(xstans_server_t *srv,
                                                  int image_byte_order,
                                                  int bitmap_scanline_unit,
                                                  int bitmap_scanline_pad,
                                                  int bitmap_bit_order);
size_t               xstans_server_num_pixmap_formats(const xstans_server_t *srv);
bool                 xstans_server_get_pixmap_format(const xstans_server_t *srv,
                                                     size_t idx,
                                                     uint8_t *depth,
                                                     uint8_t *bpp,
                                                     uint8_t *scanline_pad);
void                 xstans_server_set_pixmap_format(xstans_server_t *srv,
                                                     size_t idx,
                                                     uint8_t depth,
                                                     uint8_t bpp,
                                                     uint8_t scanline_pad);
void                 xstans_server_set_num_pixmap_formats(xstans_server_t *srv, size_t count);
uint8_t              xstans_server_bpp_for_depth(const xstans_server_t *srv, uint8_t depth);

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

/* Physical GPU topology registry (ADR-006, Wave 6B). */
xstans_gpu_t        *xstans_server_register_gpu(xstans_server_t *srv,
                                                uint32_t gpu_id,
                                                const char *name,
                                                int drm_fd);
xstans_gpu_t        *xstans_server_find_gpu(xstans_server_t *srv, uint32_t gpu_id);
xstans_gpu_t        *xstans_server_gpu_at(xstans_server_t *srv, size_t idx);
size_t               xstans_server_gpu_count(const xstans_server_t *srv);
void                 xstans_server_clear_gpus(xstans_server_t *srv);

/* Physical / logical display output registry (distinct from legacy ScreenRec). */
xstans_output_t     *xstans_server_upsert_output(xstans_server_t *srv,
                                                 uint32_t gpu_id,
                                                 uint32_t connector_id,
                                                 const char *name);
bool                 xstans_server_remove_output(xstans_server_t *srv,
                                                 uint32_t output_id);
void                 xstans_server_clear_outputs(xstans_server_t *srv);
size_t               xstans_server_output_count(const xstans_server_t *srv);
xstans_output_t     *xstans_server_output_at(xstans_server_t *srv, size_t idx);
xstans_output_t     *xstans_server_output_by_id(xstans_server_t *srv,
                                                uint32_t output_id);
void                 xstans_server_recompute_clones(xstans_server_t *srv);

/* Server-owned XSTANS-DISPLAY listener list slot (replaces file-static global). */
void               **xstans_server_display_listeners_slot(xstans_server_t *srv);

/* Server-owned authoritative scene graph (ADR-005 / ADR-006, Wave 6C). */
xstans_scene_t      *xstans_server_scene(xstans_server_t *srv);
void                 xstans_server_reset_scene(xstans_server_t *srv);

/* Compositor ownership mode (ADR-005, Wave 7A: 0 = external, 1 = native). */
uint8_t              xstans_server_compositor_mode(const xstans_server_t *srv);
void                 xstans_server_set_compositor_mode(xstans_server_t *srv,
                                                       uint8_t mode);
uint32_t             xstans_server_active_cm_pid(const xstans_server_t *srv);
void                 xstans_server_set_active_cm_pid(xstans_server_t *srv,
                                                     uint32_t pid);
void               **xstans_server_surface_feedback_slot(xstans_server_t *srv);

/* Server-owned XSTANS-INPUT scoped pointer lock slot (Wave 8A). */
void               **xstans_server_input_lock_slot(xstans_server_t *srv);

/* Server-owned XSTANS-LOCK fail-closed session lock slots (Wave 8B). */
void               **xstans_server_lock_state_slot(xstans_server_t *srv);
void               **xstans_server_lock_listeners_slot(xstans_server_t *srv);
