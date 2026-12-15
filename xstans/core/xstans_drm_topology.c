/* SPDX-License-Identifier: MIT
 *
 * Pure-C17 DRM/KMS GPU, CRTC, connector, and hardware plane topology helpers
 * (ADR-006, Phase 6 Wave 6B). Compiled strictly against xstans_public_inc.
 */
#include <stdio.h>
#include <string.h>

#include "xstans/drm_topology.h"

void
xstans_gpu_init(xstans_gpu_t *gpu, uint32_t gpu_id, const char *name, int drm_fd)
{
    if (!gpu)
        return;

    memset(gpu, 0, sizeof(*gpu));
    gpu->gpu_id = gpu_id;
    gpu->drm_fd = drm_fd;
    if (name)
        snprintf(gpu->name, sizeof(gpu->name), "%s", name);
}

xstans_crtc_t *
xstans_gpu_find_crtc(xstans_gpu_t *gpu, uint32_t crtc_id)
{
    if (!gpu || crtc_id == 0)
        return NULL;
    for (size_t i = 0; i < gpu->num_crtcs; i++) {
        if (gpu->crtcs[i].crtc_id == crtc_id)
            return &gpu->crtcs[i];
    }
    return NULL;
}

xstans_connector_t *
xstans_gpu_find_connector(xstans_gpu_t *gpu, uint32_t connector_id)
{
    if (!gpu || connector_id == 0)
        return NULL;
    for (size_t i = 0; i < gpu->num_connectors; i++) {
        if (gpu->connectors[i].connector_id == connector_id)
            return &gpu->connectors[i];
    }
    return NULL;
}

xstans_plane_t *
xstans_gpu_find_plane(xstans_gpu_t *gpu, uint32_t plane_id)
{
    if (!gpu || plane_id == 0)
        return NULL;
    for (size_t i = 0; i < gpu->num_planes; i++) {
        if (gpu->planes[i].plane_id == plane_id)
            return &gpu->planes[i];
    }
    return NULL;
}

xstans_crtc_t *
xstans_gpu_add_crtc(xstans_gpu_t *gpu, uint32_t crtc_id, uint32_t pipe_index)
{
    if (!gpu || crtc_id == 0)
        return NULL;

    xstans_crtc_t *existing = xstans_gpu_find_crtc(gpu, crtc_id);
    if (existing) {
        existing->pipe_index = pipe_index;
        return existing;
    }

    if (gpu->num_crtcs >= XSTANS_MAX_CRTCS)
        return NULL;

    xstans_crtc_t *crtc = &gpu->crtcs[gpu->num_crtcs++];
    memset(crtc, 0, sizeof(*crtc));
    crtc->crtc_id = crtc_id;
    crtc->pipe_index = pipe_index;
    return crtc;
}

xstans_connector_t *
xstans_gpu_add_connector(xstans_gpu_t *gpu, uint32_t connector_id, const char *name)
{
    if (!gpu || connector_id == 0)
        return NULL;

    xstans_connector_t *existing = xstans_gpu_find_connector(gpu, connector_id);
    if (existing) {
        if (name && name[0] != '\0')
            snprintf(existing->name, sizeof(existing->name), "%s", name);
        return existing;
    }

    if (gpu->num_connectors >= XSTANS_MAX_CONNECTORS)
        return NULL;

    xstans_connector_t *conn = &gpu->connectors[gpu->num_connectors++];
    memset(conn, 0, sizeof(*conn));
    conn->connector_id = connector_id;
    if (name && name[0] != '\0')
        snprintf(conn->name, sizeof(conn->name), "%s", name);
    return conn;
}

xstans_plane_t *
xstans_gpu_add_plane(xstans_gpu_t *gpu, uint32_t plane_id,
                     xstans_plane_type_t type, uint32_t possible_crtcs)
{
    if (!gpu || plane_id == 0)
        return NULL;

    xstans_plane_t *existing = xstans_gpu_find_plane(gpu, plane_id);
    if (existing) {
        existing->type = type;
        existing->possible_crtcs = possible_crtcs;
        return existing;
    }

    if (gpu->num_planes >= XSTANS_MAX_PLANES)
        return NULL;

    xstans_plane_t *plane = &gpu->planes[gpu->num_planes++];
    memset(plane, 0, sizeof(*plane));
    plane->plane_id = plane_id;
    plane->type = type;
    plane->possible_crtcs = possible_crtcs;
    return plane;
}

bool
xstans_plane_add_format(xstans_plane_t *plane, uint32_t fourcc, uint64_t modifier)
{
    if (!plane || fourcc == 0)
        return false;

    for (size_t i = 0; i < plane->num_formats; i++) {
        if (plane->formats[i].fourcc == fourcc &&
            plane->formats[i].modifier == modifier)
            return true;
    }

    if (plane->num_formats >= XSTANS_MAX_PLANE_FORMATS)
        return false;

    plane->formats[plane->num_formats].fourcc = fourcc;
    plane->formats[plane->num_formats].modifier = modifier;
    plane->num_formats++;
    return true;
}

bool
xstans_plane_supports_format(const xstans_plane_t *plane,
                             uint32_t fourcc, uint64_t modifier)
{
    if (!plane || fourcc == 0)
        return false;

    /* Non-linear vendor-tiled modifiers (e.g. DRM_FORMAT_MOD_NVIDIA_16BX2_BLOCK)
     * MUST match an explicit IN_FORMATS entry — never match a wildcard INVALID
     * entry from a plane lacking modifier advertisement. */
    bool vendor_tiled = xstans_modifier_is_vendor_tiled(modifier);

    for (size_t i = 0; i < plane->num_formats; i++) {
        if (plane->formats[i].fourcc != fourcc)
            continue;
        if (plane->formats[i].modifier == modifier)
            return true;
        if (!vendor_tiled &&
            (modifier == XSTANS_FORMAT_MOD_INVALID ||
             plane->formats[i].modifier == XSTANS_FORMAT_MOD_INVALID)) {
            return true;
        }
    }
    return false;
}

size_t
xstans_gpu_count_cloned_connectors(const xstans_gpu_t *gpu, uint32_t crtc_id)
{
    if (!gpu || crtc_id == 0)
        return 0;

    size_t n = 0;
    for (size_t i = 0; i < gpu->num_connectors; i++) {
        if (gpu->connectors[i].connected &&
            gpu->connectors[i].bound_crtc_id == crtc_id)
            n++;
    }
    return n;
}
