/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 authoritative scene graph implementation (ADR-005 / ADR-006, Wave 6C).
 * Compiled strictly against xstans_public_inc.
 */
#include <stdlib.h>
#include <string.h>

#include "xstans/scene.h"

static bool
rects_intersect(int32_t ax, int32_t ay, uint32_t aw, uint32_t ah,
                int32_t bx, int32_t by, uint32_t bw, uint32_t bh)
{
    if (aw == 0 || ah == 0 || bw == 0 || bh == 0)
        return false;
    int64_t ax2 = (int64_t) ax + (int64_t) aw;
    int64_t ay2 = (int64_t) ay + (int64_t) ah;
    int64_t bx2 = (int64_t) bx + (int64_t) bw;
    int64_t by2 = (int64_t) by + (int64_t) bh;
    return ax < bx2 && bx < ax2 && ay < by2 && by < ay2;
}

static bool
rect_covers(int32_t ax, int32_t ay, uint32_t aw, uint32_t ah,
            int32_t bx, int32_t by, uint32_t bw, uint32_t bh)
{
    if (aw == 0 || ah == 0 || bw == 0 || bh == 0)
        return false;
    return ax <= bx && ay <= by &&
           (int64_t) ax + (int64_t) aw >= (int64_t) bx + (int64_t) bw &&
           (int64_t) ay + (int64_t) ah >= (int64_t) by + (int64_t) bh;
}

static xstans_rect_t
scene_rect_union(xstans_rect_t a, xstans_rect_t b)
{
    int64_t ax2 = (int64_t) a.x + (int64_t) a.width;
    int64_t ay2 = (int64_t) a.y + (int64_t) a.height;
    int64_t bx2 = (int64_t) b.x + (int64_t) b.width;
    int64_t by2 = (int64_t) b.y + (int64_t) b.height;

    int32_t x1 = a.x < b.x ? a.x : b.x;
    int32_t y1 = a.y < b.y ? a.y : b.y;
    int64_t x2 = ax2 > bx2 ? ax2 : bx2;
    int64_t y2 = ay2 > by2 ? ay2 : by2;

    xstans_rect_t out = {
        .x = x1,
        .y = y1,
        .width = (x2 > x1) ? (uint32_t) (x2 - x1) : 0u,
        .height = (y2 > y1) ? (uint32_t) (y2 - y1) : 0u,
    };
    return out;
}

static bool
node_is_opaque_covering_output(const xstans_scene_node_t *node,
                               const xstans_output_t *out)
{
    if (!node || !out || !node->visible)
        return false;
    if (node->kind != XSTANS_SCENE_NODE_SURFACE &&
        node->kind != XSTANS_SCENE_NODE_SOLID_RECT)
        return false;
    if (node->has_clip &&
        !rect_covers(node->clip_rect.x, node->clip_rect.y,
                     node->clip_rect.width, node->clip_rect.height,
                     out->logical_x, out->logical_y,
                     out->logical_width, out->logical_height))
        return false;
    if (!rect_covers(node->logical_x, node->logical_y,
                     node->logical_width, node->logical_height,
                     out->logical_x, out->logical_y,
                     out->logical_width, out->logical_height))
        return false;

    if (node->kind == XSTANS_SCENE_NODE_SOLID_RECT)
        return true;

    return node->surface != NULL &&
           xstans_surface_is_opaque_full(node->surface,
                                         node->logical_width,
                                         node->logical_height);
}

void
xstans_scene_init(xstans_scene_t *scene)
{
    if (!scene)
        return;

    memset(scene, 0, sizeof(*scene));
    scene->next_node_id = 1u;
    scene->root = xstans_scene_add_node(scene, NULL, XSTANS_SCENE_NODE_ROOT, 0);
    if (scene->root)
        scene->root->visible = true;
}

void
xstans_scene_fini(xstans_scene_t *scene)
{
    if (!scene)
        return;

    xstans_scene_node_t *cur = scene->all_nodes;
    while (cur) {
        xstans_scene_node_t *next = cur->all_next;
        free(cur);
        cur = next;
    }
    memset(scene, 0, sizeof(*scene));
}

xstans_scene_node_t *
xstans_scene_add_node(xstans_scene_t *scene,
                      xstans_scene_node_t *parent,
                      xstans_scene_node_kind_t kind,
                      uint32_t x11_window_id)
{
    if (!scene)
        return NULL;

    xstans_scene_node_t *node = calloc(1, sizeof(*node));
    if (!node)
        return NULL;

    node->node_id = scene->next_node_id++;
    node->kind = kind;
    node->x11_window_id = x11_window_id;
    node->parent = parent ? parent : scene->root;
    if (node->parent == node)
        node->parent = NULL;

    if (node->parent) {
        node->next_sibling = node->parent->first_child;
        node->parent->first_child = node;
    }

    node->all_next = scene->all_nodes;
    scene->all_nodes = node;
    scene->node_count++;
    return node;
}

static void
detach_from_parent(xstans_scene_node_t *node)
{
    if (!node || !node->parent)
        return;
    xstans_scene_node_t **pp = &node->parent->first_child;
    while (*pp) {
        if (*pp == node) {
            *pp = node->next_sibling;
            break;
        }
        pp = &(*pp)->next_sibling;
    }
    node->parent = NULL;
    node->next_sibling = NULL;
}

bool
xstans_scene_remove_node(xstans_scene_t *scene, xstans_scene_node_t *node)
{
    if (!scene || !node || node == scene->root)
        return false;

    /* Recursively remove children first */
    while (node->first_child)
        xstans_scene_remove_node(scene, node->first_child);

    detach_from_parent(node);

    /* Clear any dangling direct-scanout references */
    for (size_t i = 0; i < XSTANS_MAX_OUTPUTS; i++) {
        if (scene->output_state[i].direct_scanout_node == node)
            scene->output_state[i].direct_scanout_node = NULL;
    }

    /* Unlink from flat registry */
    xstans_scene_node_t **pp = &scene->all_nodes;
    bool found = false;
    while (*pp) {
        if (*pp == node) {
            *pp = node->all_next;
            found = true;
            break;
        }
        pp = &(*pp)->all_next;
    }

    if (found) {
        if (scene->node_count > 0)
            scene->node_count--;
        free(node);
    }
    return found;
}

bool
xstans_scene_remove_by_window(xstans_scene_t *scene, uint32_t x11_window_id)
{
    if (!scene || x11_window_id == 0)
        return false;
    xstans_scene_node_t *node = xstans_scene_find_by_window(scene, x11_window_id);
    if (!node)
        return false;
    return xstans_scene_remove_node(scene, node);
}

bool
xstans_scene_reparent_node(xstans_scene_t *scene,
                           xstans_scene_node_t *node,
                           xstans_scene_node_t *new_parent)
{
    if (!scene || !node || node == scene->root)
        return false;

    xstans_scene_node_t *target = new_parent ? new_parent : scene->root;
    if (target == node)
        return false;

    /* Reject cycles where target is a descendant of node */
    for (xstans_scene_node_t *anc = target; anc != NULL; anc = anc->parent) {
        if (anc == node)
            return false;
    }

    if (node->parent == target)
        return true;

    detach_from_parent(node);
    node->parent = target;
    if (target) {
        node->next_sibling = target->first_child;
        target->first_child = node;
    }
    return true;
}

xstans_scene_node_t *
xstans_scene_find_by_id(xstans_scene_t *scene, uint64_t node_id)
{
    if (!scene || node_id == 0)
        return NULL;
    for (xstans_scene_node_t *n = scene->all_nodes; n != NULL; n = n->all_next) {
        if (n->node_id == node_id)
            return n;
    }
    return NULL;
}

xstans_scene_node_t *
xstans_scene_find_by_window(xstans_scene_t *scene, uint32_t x11_window_id)
{
    if (!scene || x11_window_id == 0)
        return NULL;
    for (xstans_scene_node_t *n = scene->all_nodes; n != NULL; n = n->all_next) {
        if (n->x11_window_id == x11_window_id)
            return n;
    }
    return NULL;
}

void
xstans_scene_node_set_geometry(xstans_scene_node_t *node,
                               int32_t x, int32_t y,
                               uint32_t w, uint32_t h)
{
    if (!node)
        return;
    node->logical_x = x;
    node->logical_y = y;
    node->logical_width = w;
    node->logical_height = h;
}

void
xstans_scene_node_set_z_order(xstans_scene_node_t *node, int32_t z_order)
{
    if (!node)
        return;
    node->z_order = z_order;
}

void
xstans_scene_node_set_visible(xstans_scene_node_t *node, bool visible)
{
    if (!node)
        return;
    node->visible = visible;
}

void
xstans_scene_node_set_clip(xstans_scene_node_t *node,
                           bool has_clip,
                           xstans_rect_t clip)
{
    if (!node)
        return;
    node->has_clip = has_clip;
    if (has_clip)
        node->clip_rect = clip;
    else
        memset(&node->clip_rect, 0, sizeof(node->clip_rect));
}

void
xstans_scene_node_attach_surface(xstans_scene_node_t *node,
                                 xstans_surface_t *surface)
{
    if (!node)
        return;
    node->surface = surface;
}

void
xstans_scene_add_damage(xstans_scene_t *scene,
                        const xstans_output_t *outputs,
                        size_t num_outputs,
                        xstans_rect_t rect)
{
    if (!scene || !outputs || rect.width == 0 || rect.height == 0)
        return;
    if (num_outputs > XSTANS_MAX_OUTPUTS)
        num_outputs = XSTANS_MAX_OUTPUTS;
    if (num_outputs > scene->num_output_states)
        scene->num_output_states = num_outputs;

    for (size_t i = 0; i < num_outputs; i++) {
        if (!outputs[i].connected)
            continue;
        if (!rects_intersect(rect.x, rect.y, rect.width, rect.height,
                             outputs[i].logical_x, outputs[i].logical_y,
                             outputs[i].logical_width, outputs[i].logical_height))
            continue;
        xstans_scene_output_state_t *st = &scene->output_state[i];
        st->output_id = outputs[i].id;
        if (!st->has_damage) {
            st->damage_rect = rect;
            st->has_damage = true;
        } else {
            st->damage_rect = scene_rect_union(st->damage_rect, rect);
        }
    }
}

void
xstans_scene_clear_output_damage(xstans_scene_t *scene, size_t output_idx)
{
    if (!scene || output_idx >= XSTANS_MAX_OUTPUTS)
        return;
    scene->output_state[output_idx].has_damage = false;
    memset(&scene->output_state[output_idx].damage_rect, 0,
           sizeof(scene->output_state[output_idx].damage_rect));
}

void
xstans_scene_node_set_owner_client(xstans_scene_node_t *node,
                                   uint32_t owner_client_id)
{
    if (!node)
        return;
    node->owner_client_id = owner_client_id;
}

static bool
node_is_renderable(const xstans_scene_t *scene, const xstans_scene_node_t *n)
{
    if (!n || !n->visible)
        return false;
    if (scene && scene->session_locked) {
        if (n->kind == XSTANS_SCENE_NODE_CURSOR)
            return true;
        /* DEAD_LOCKED: both lock_window_id and lock_owner_client_id are 0 -> blank all outputs */
        if (scene->lock_window_id == 0u && scene->lock_owner_client_id == 0u)
            return false;
        if (n->kind == XSTANS_SCENE_NODE_LOCK)
            return true;
        if (scene->lock_window_id != 0u && n->x11_window_id == scene->lock_window_id)
            return true;
        /* Multi-monitor lock owners (e.g. kscreenlocker_greet per-output views) */
        if (scene->lock_owner_client_id != 0u &&
            (n->kind == XSTANS_SCENE_NODE_SURFACE ||
             n->kind == XSTANS_SCENE_NODE_SOLID_RECT)) {
            if (n->owner_client_id == scene->lock_owner_client_id)
                return true;
            if (n->surface && n->surface->owner_client_id == scene->lock_owner_client_id)
                return true;
        }
        return false;
    }
    return (n->kind == XSTANS_SCENE_NODE_SURFACE ||
            n->kind == XSTANS_SCENE_NODE_SOLID_RECT ||
            n->kind == XSTANS_SCENE_NODE_CURSOR ||
            n->kind == XSTANS_SCENE_NODE_LOCK);
}

void
xstans_scene_set_session_lock_owner(xstans_scene_t *scene,
                                    bool locked,
                                    uint32_t lock_window_id,
                                    uint32_t lock_owner_client_id)
{
    if (!scene)
        return;
    scene->session_locked = locked;
    scene->lock_window_id = locked ? lock_window_id : 0u;
    scene->lock_owner_client_id = locked ? lock_owner_client_id : 0u;

    /* On unlock or DEAD_LOCKED, demote any lingering LOCK nodes back to SURFACE */
    if (!locked || (lock_window_id == 0u && lock_owner_client_id == 0u)) {
        for (xstans_scene_node_t *n = scene->all_nodes; n != NULL; n = n->all_next) {
            if (n->kind == XSTANS_SCENE_NODE_LOCK)
                n->kind = XSTANS_SCENE_NODE_SURFACE;
        }
    }
}

void
xstans_scene_set_session_lock(xstans_scene_t *scene, bool locked, uint32_t lock_window_id)
{
    xstans_scene_set_session_lock_owner(scene, locked, lock_window_id, 0u);
}

void
xstans_scene_update_visibility(xstans_scene_t *scene,
                               const xstans_output_t *outputs,
                               size_t num_outputs)
{
    if (!scene)
        return;
    if (num_outputs > XSTANS_MAX_OUTPUTS)
        num_outputs = XSTANS_MAX_OUTPUTS;
    scene->num_output_states = num_outputs;

    /* Reset node output masks and occlusion state */
    for (xstans_scene_node_t *n = scene->all_nodes; n != NULL; n = n->all_next) {
        n->output_mask = 0;
        n->occluded = false;
    }

    for (size_t i = 0; i < num_outputs; i++) {
        scene->output_state[i].output_id = outputs[i].id;
        scene->output_state[i].direct_scanout_node = NULL;
        scene->output_state[i].visible_count = 0;
    }

    if (!outputs || num_outputs == 0)
        return;

    /* Compute output intersection bitmasks */
    for (xstans_scene_node_t *n = scene->all_nodes; n != NULL; n = n->all_next) {
        if (!node_is_renderable(scene, n))
            continue;
        for (size_t i = 0; i < num_outputs; i++) {
            if (!outputs[i].connected)
                continue;
            if (rects_intersect(n->logical_x, n->logical_y,
                                n->logical_width, n->logical_height,
                                outputs[i].logical_x, outputs[i].logical_y,
                                outputs[i].logical_width, outputs[i].logical_height)) {
                n->output_mask |= (1u << (unsigned) i);
            }
        }
    }

    /* Per-output fullscreen opaque occlusion & direct-scanout detection:
     * Find the highest-Z opaque fullscreen node covering output[i]; any non-cursor
     * node strictly below it on that output is occluded on output[i]. */
    uint32_t unoccluded_mask_cache[256];
    xstans_scene_node_t *cached_nodes[256];
    size_t cached_count = 0;

    for (xstans_scene_node_t *n = scene->all_nodes;
         n != NULL && cached_count < 256;
         n = n->all_next) {
        if (n->output_mask != 0) {
            cached_nodes[cached_count] = n;
            unoccluded_mask_cache[cached_count] = n->output_mask;
            cached_count++;
        }
    }

    for (size_t i = 0; i < num_outputs; i++) {
        if (!outputs[i].connected)
            continue;
        uint32_t bit = 1u << (unsigned) i;

        xstans_scene_node_t *top_opaque = NULL;
        xstans_scene_node_t *top_non_cursor = NULL;
        for (size_t k = 0; k < cached_count; k++) {
            xstans_scene_node_t *n = cached_nodes[k];
            if ((n->output_mask & bit) == 0 || n->kind == XSTANS_SCENE_NODE_CURSOR)
                continue;
            if (!top_non_cursor ||
                n->z_order > top_non_cursor->z_order ||
                (n->z_order == top_non_cursor->z_order &&
                 n->node_id > top_non_cursor->node_id)) {
                top_non_cursor = n;
            }
            if (node_is_opaque_covering_output(n, &outputs[i])) {
                if (!top_opaque ||
                    n->z_order > top_opaque->z_order ||
                    (n->z_order == top_opaque->z_order &&
                     n->node_id > top_opaque->node_id)) {
                    top_opaque = n;
                }
            }
        }

        /* Only eligible for primary-plane direct scanout if the opaque
         * fullscreen surface is ALSO the topmost non-cursor node on this output */
        if (top_opaque && top_opaque == top_non_cursor &&
            top_opaque->kind == XSTANS_SCENE_NODE_SURFACE) {
            scene->output_state[i].direct_scanout_node = top_opaque;
        }

        for (size_t k = 0; k < cached_count; k++) {
            xstans_scene_node_t *n = cached_nodes[k];
            if ((n->output_mask & bit) == 0)
                continue;
            if (top_opaque && n != top_opaque && n->kind != XSTANS_SCENE_NODE_CURSOR) {
                bool below = (n->z_order < top_opaque->z_order) ||
                             (n->z_order == top_opaque->z_order &&
                              n->node_id < top_opaque->node_id);
                if (below) {
                    unoccluded_mask_cache[k] &= ~bit;
                    continue;
                }
            }
            scene->output_state[i].visible_count++;
        }
    }

    for (size_t k = 0; k < cached_count; k++) {
        cached_nodes[k]->output_mask = unoccluded_mask_cache[k];
        if (cached_nodes[k]->output_mask == 0)
            cached_nodes[k]->occluded = true;
    }
}

size_t
xstans_scene_collect_visible_for_output(const xstans_scene_t *scene,
                                        size_t output_idx,
                                        xstans_scene_node_t **out_nodes,
                                        size_t max_nodes)
{
    if (!scene || !out_nodes || max_nodes == 0 || output_idx >= XSTANS_MAX_OUTPUTS)
        return 0;

    uint32_t bit = 1u << (unsigned) output_idx;
    size_t count = 0;

    for (xstans_scene_node_t *n = scene->all_nodes;
         n != NULL && count < max_nodes;
         n = n->all_next) {
        if (!n->occluded && (n->output_mask & bit) != 0)
            out_nodes[count++] = n;
    }

    /* Stable insertion sort: ascending z_order (bottom-to-top), tie-break by node_id */
    for (size_t i = 1; i < count; i++) {
        xstans_scene_node_t *key = out_nodes[i];
        size_t j = i;
        while (j > 0) {
            const xstans_scene_node_t *prev = out_nodes[j - 1];
            bool after = (prev->z_order > key->z_order) ||
                         (prev->z_order == key->z_order && prev->node_id > key->node_id);
            if (!after)
                break;
            out_nodes[j] = out_nodes[j - 1];
            j--;
        }
        out_nodes[j] = key;
    }

    return count;
}
