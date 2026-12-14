/* SPDX-License-Identifier: MIT
 *
 * xstans output handle implementation.
 */
#include <stdio.h>
#include <string.h>

#include "xstans/output.h"

void
xstans_output_init(xstans_output_t *out, uint32_t id, const char *name)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));
    out->id = id;
    out->scale = 1.0;
    if (name) {
        snprintf(out->name, sizeof(out->name), "%s", name);
    }
}

void
xstans_output_set_geometry(xstans_output_t *out,
                           int32_t logical_x, int32_t logical_y,
                           uint32_t logical_w, uint32_t logical_h,
                           uint32_t physical_w, uint32_t physical_h)
{
    if (!out)
        return;

    out->logical_x = logical_x;
    out->logical_y = logical_y;
    out->logical_width = logical_w;
    out->logical_height = logical_h;
    out->physical_width = physical_w;
    out->physical_height = physical_h;
}

void
xstans_output_set_scale(xstans_output_t *out, double scale)
{
    if (!out)
        return;
    out->scale = (scale > 0.0) ? scale : 1.0;
}

double
xstans_output_scale(const xstans_output_t *out)
{
    return (out && out->scale > 0.0) ? out->scale : 1.0;
}
