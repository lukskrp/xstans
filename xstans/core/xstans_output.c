/* SPDX-License-Identifier: MIT
 *
 * xstans output handle implementation (ADR-006, Phase 6 Wave 6B).
 * Compiled strictly against xstans_public_inc.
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
    out->scale_120 = XSTANS_SCALE_DENOM;
    out->color.primaries = XSTANS_PRIMARIES_SRGB;
    out->color.transfer = XSTANS_TRANSFER_SRGB;
    out->color.tonemap = XSTANS_TONEMAP_CLIP;
    out->color.min_luminance_nits = 0.2f;
    out->color.max_luminance_nits = 80.0f;
    out->color.reference_white_nits = 80.0f;
    out->color.hdr_enabled = false;
    out->color_state = &out->color;
    if (name && name[0] != '\0')
        snprintf(out->name, sizeof(out->name), "%s", name);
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
    uint32_t s120 = (uint32_t) (out->scale * (double) XSTANS_SCALE_DENOM + 0.5);
    if (xstans_scale_120_valid(s120))
        out->scale_120 = s120;
}

bool
xstans_output_set_scale_120(xstans_output_t *out, uint32_t scale_120)
{
    if (!out || !xstans_scale_120_valid(scale_120))
        return false;

    out->scale_120 = scale_120;
    out->scale = (double) scale_120 / (double) XSTANS_SCALE_DENOM;
    if (out->physical_width > 0)
        out->logical_width = xstans_scale_physical_to_logical(out->physical_width, scale_120);
    if (out->physical_height > 0)
        out->logical_height = xstans_scale_physical_to_logical(out->physical_height, scale_120);
    return true;
}

double
xstans_output_scale(const xstans_output_t *out)
{
    return (out && out->scale > 0.0) ? out->scale : 1.0;
}

void
xstans_output_set_color(xstans_output_t *out, const xstans_color_state_t *color)
{
    if (!out || !color)
        return;

    out->color = *color;
    out->color_state = &out->color;
    if (out->color.hdr_enabled)
        out->flags |= XSTANS_OUTPUT_FLAG_HDR_ENABLED;
    else
        out->flags &= ~XSTANS_OUTPUT_FLAG_HDR_ENABLED;
}

void
xstans_output_bind_hardware(xstans_output_t *out,
                            uint32_t gpu_id,
                            uint32_t connector_id,
                            uint32_t crtc_id,
                            uint32_t rr_output_id)
{
    if (!out)
        return;

    out->gpu_id = gpu_id;
    out->connector_id = connector_id;
    out->crtc_id = crtc_id;
    out->rr_output_id = rr_output_id;
}

void
xstans_output_set_driver_callbacks(xstans_output_t *out,
                                   xstans_output_commit_color_fn commit_color_fn,
                                   xstans_output_commit_vrr_fn commit_vrr_fn,
                                   void *driver_priv)
{
    if (!out)
        return;

    out->commit_color_fn = commit_color_fn;
    out->commit_vrr_fn = commit_vrr_fn;
    out->driver_priv = driver_priv;
}

bool
xstans_output_commit_color(xstans_output_t *out, const xstans_color_state_t *color)
{
    if (!out || !color)
        return false;

    xstans_output_set_color(out, color);
    if (out->commit_color_fn)
        return out->commit_color_fn(out, &out->color, out->driver_priv);
    return true;
}

bool
xstans_output_commit_vrr(xstans_output_t *out, bool enabled)
{
    if (!out)
        return false;

    if (enabled && !out->vrr_capable)
        return false;

    if (out->commit_vrr_fn && !out->commit_vrr_fn(out, enabled, out->driver_priv))
        return false;

    out->vrr_enabled = enabled;
    if (enabled)
        out->flags |= XSTANS_OUTPUT_FLAG_VRR_ENABLED;
    else
        out->flags &= ~XSTANS_OUTPUT_FLAG_VRR_ENABLED;
    return true;
}
