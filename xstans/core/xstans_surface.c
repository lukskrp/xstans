/* SPDX-License-Identifier: MIT
 *
 * xstans surface handle implementation.
 */
#include <string.h>

#include "xstans/surface.h"

void
xstans_surface_init(xstans_surface_t *surf, uint64_t id, uint32_t owner_client_id)
{
    if (!surf)
        return;

    memset(surf, 0, sizeof(*surf));
    surf->id = id;
    surf->owner_client_id = owner_client_id;
    surf->scale = 1.0;
}

void
xstans_surface_set_geometry(xstans_surface_t *surf,
                            int32_t x, int32_t y,
                            uint32_t logical_w, uint32_t logical_h,
                            uint32_t buffer_w, uint32_t buffer_h)
{
    if (!surf)
        return;

    surf->x = x;
    surf->y = y;
    surf->logical_width = logical_w;
    surf->logical_height = logical_h;
    surf->buffer_width = buffer_w;
    surf->buffer_height = buffer_h;
}

void
xstans_surface_set_scale(xstans_surface_t *surf, double scale)
{
    if (!surf)
        return;
    surf->scale = (scale > 0.0) ? scale : 1.0;
}

double
xstans_surface_scale(const xstans_surface_t *surf)
{
    return (surf && surf->scale > 0.0) ? surf->scale : 1.0;
}
