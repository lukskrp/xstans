/* SPDX-License-Identifier: MIT
 *
 * xstans authoritative scene graph (ADR-005 / ADR-006, Phase 6 Wave 6C).
 *
 * Pure C17 public-internal header (zero legacy Xorg/DIX private includes).
 * Separates placement, stacking, clipping, visibility, multi-output
 * intersection, per-output damage accumulation, and fullscreen occlusion /
 * direct-scanout candidate detection from X11 windows and pixel buffers.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xstans/drm_topology.h"
#include "xstans/output.h"
#include "xstans/surface.h"

typedef enum {
    XSTANS_SCENE_NODE_ROOT         = 0,
    XSTANS_SCENE_NODE_OUTPUT_LAYER = 1,
    XSTANS_SCENE_NODE_SURFACE      = 2,
    XSTANS_SCENE_NODE_SOLID_RECT   = 3,
    XSTANS_SCENE_NODE_CURSOR       = 4,
    XSTANS_SCENE_NODE_LOCK         = 5,
} xstans_scene_node_kind_t;

typedef struct xstans_scene_node xstans_scene_node_t;

struct xstans_scene_node {
    uint64_t                 node_id;
    xstans_scene_node_kind_t kind;
    uint32_t                 x11_window_id;  /* 0 if non-X11 */
    uint32_t                 owner_client_id;/* owning X11 client index (0 if unset) */
    xstans_surface_t        *surface;        /* non-owning; cleared on detach */
    int32_t                  logical_x;
    int32_t                  logical_y;
    uint32_t                 logical_width;
    uint32_t                 logical_height;
    int32_t                  z_order;        /* higher z_order renders on top */
    bool                     has_clip;
    xstans_rect_t            clip_rect;
    bool                     visible;
    bool                     occluded;       /* true if fully covered on all intersecting outputs */
    uint32_t                 output_mask;    /* bit i set if node intersects outputs[i] */
    xstans_scene_node_t     *parent;
    xstans_scene_node_t     *first_child;
    xstans_scene_node_t     *next_sibling;
    xstans_scene_node_t     *all_next;       /* flat registry list for O(N) lookup & cleanup */
};

typedef struct {
    uint32_t             output_id;
    bool                 has_damage;
    xstans_rect_t        damage_rect;
    xstans_scene_node_t *direct_scanout_node;
    size_t               visible_count;
} xstans_scene_output_state_t;

typedef struct xstans_scene {
    xstans_scene_node_t         *root;
    xstans_scene_node_t         *all_nodes;
    size_t                       node_count;
    uint64_t                     next_node_id;
    xstans_scene_output_state_t  output_state[XSTANS_MAX_OUTPUTS];
    size_t                       num_output_states;
    bool                         session_locked;
    uint32_t                     lock_window_id;
    uint32_t                     lock_owner_client_id;
} xstans_scene_t;

void                 xstans_scene_init(xstans_scene_t *scene);
void                 xstans_scene_fini(xstans_scene_t *scene);

xstans_scene_node_t *xstans_scene_add_node(xstans_scene_t *scene,
                                           xstans_scene_node_t *parent,
                                           xstans_scene_node_kind_t kind,
                                           uint32_t x11_window_id);
bool                 xstans_scene_remove_node(xstans_scene_t *scene,
                                              xstans_scene_node_t *node);
bool                 xstans_scene_remove_by_window(xstans_scene_t *scene,
                                                   uint32_t x11_window_id);
bool                 xstans_scene_reparent_node(xstans_scene_t *scene,
                                                xstans_scene_node_t *node,
                                                xstans_scene_node_t *new_parent);

xstans_scene_node_t *xstans_scene_find_by_id(xstans_scene_t *scene, uint64_t node_id);
xstans_scene_node_t *xstans_scene_find_by_window(xstans_scene_t *scene,
                                                 uint32_t x11_window_id);

void                 xstans_scene_node_set_geometry(xstans_scene_node_t *node,
                                                    int32_t x, int32_t y,
                                                    uint32_t w, uint32_t h);
void                 xstans_scene_node_set_z_order(xstans_scene_node_t *node,
                                                   int32_t z_order);
void                 xstans_scene_node_set_visible(xstans_scene_node_t *node,
                                                   bool visible);
void                 xstans_scene_node_set_clip(xstans_scene_node_t *node,
                                                bool has_clip,
                                                xstans_rect_t clip);
void                 xstans_scene_node_attach_surface(xstans_scene_node_t *node,
                                                      xstans_surface_t *surface);
void                 xstans_scene_node_set_owner_client(xstans_scene_node_t *node,
                                                        uint32_t owner_client_id);

void                 xstans_scene_add_damage(xstans_scene_t *scene,
                                             const xstans_output_t *outputs,
                                             size_t num_outputs,
                                             xstans_rect_t rect);
void                 xstans_scene_clear_output_damage(xstans_scene_t *scene,
                                                      size_t output_idx);

void                 xstans_scene_update_visibility(xstans_scene_t *scene,
                                                    const xstans_output_t *outputs,
                                                    size_t num_outputs);

/* Collect visible, non-occluded nodes intersecting outputs[output_idx], sorted
 * bottom-to-top by ascending z_order (tie-broken by node_id). */
size_t               xstans_scene_collect_visible_for_output(const xstans_scene_t *scene,
                                                             size_t output_idx,
                                                             xstans_scene_node_t **out_nodes,
                                                             size_t max_nodes);

void                 xstans_scene_set_session_lock(xstans_scene_t *scene,
                                                   bool locked,
                                                   uint32_t lock_window_id);
void                 xstans_scene_set_session_lock_owner(xstans_scene_t *scene,
                                                         bool locked,
                                                         uint32_t lock_window_id,
                                                         uint32_t lock_owner_client_id);
