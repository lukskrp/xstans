/* SPDX-License-Identifier: MIT
 *
 * xstans deterministic pageflip & explicit-sync retirement state machine.
 * Compiled strictly against xstans_public_inc (include/ only).
 */
#include <string.h>

#include "xstans/pageflip.h"

static void
fire_release_once(xstans_flip_slot_t *slot, bool quarantined)
{
    if (!slot || slot->release_fired)
        return;
    slot->release_fired = true;
    if (slot->on_release) {
        slot->on_release(slot->seq, slot->release_syncobj_point,
                         quarantined, slot->user_data);
    }
}

void
xstans_flip_init(xstans_flip_slot_t *slot)
{
    if (!slot)
        return;
    memset(slot, 0, sizeof(*slot));
    slot->phase = XSTANS_FLIP_IDLE;
}

bool
xstans_flip_queue(xstans_flip_slot_t *slot,
                  uint64_t seq,
                  uint32_t fb_id,
                  uint32_t crtc_mask,
                  uint64_t release_syncobj_point,
                  bool async_flip,
                  bool vrr_active,
                  xstans_flip_release_fn on_release,
                  void *user_data)
{
    if (!slot || slot->phase != XSTANS_FLIP_IDLE || fb_id == 0 || crtc_mask == 0)
        return false;

    slot->phase = XSTANS_FLIP_QUEUED;
    slot->seq = seq;
    slot->fb_id = fb_id;
    slot->expected_crtc_mask = crtc_mask;
    slot->completed_crtc_mask = 0;
    slot->release_syncobj_point = release_syncobj_point;
    slot->async_flip = async_flip;
    slot->vrr_active = vrr_active;
    slot->release_fired = false;
    slot->on_release = on_release;
    slot->user_data = user_data;
    return true;
}

bool
xstans_flip_mark_submitted(xstans_flip_slot_t *slot)
{
    if (!slot || slot->phase != XSTANS_FLIP_QUEUED)
        return false;
    slot->phase = XSTANS_FLIP_PENDING_KMS;
    return true;
}

bool
xstans_flip_complete_crtc(xstans_flip_slot_t *slot, uint32_t crtc_bit)
{
    if (!slot || slot->phase != XSTANS_FLIP_PENDING_KMS)
        return false;
    if ((slot->expected_crtc_mask & crtc_bit) == 0)
        return false;

    slot->completed_crtc_mask |= crtc_bit;
    if ((slot->completed_crtc_mask & slot->expected_crtc_mask) ==
        slot->expected_crtc_mask) {
        slot->phase = XSTANS_FLIP_PRESENTED;
        fire_release_once(slot, false);
        slot->phase = XSTANS_FLIP_IDLE;
        return true;
    }
    return false;
}

void
xstans_flip_quarantine(xstans_flip_slot_t *slot)
{
    if (!slot)
        return;
    bool had_inflight = (slot->phase == XSTANS_FLIP_QUEUED ||
                         slot->phase == XSTANS_FLIP_PENDING_KMS);
    slot->phase = XSTANS_FLIP_QUARANTINED;
    if (had_inflight) {
        fire_release_once(slot, true);
    }
}

void
xstans_flip_recover(xstans_flip_slot_t *slot)
{
    if (!slot)
        return;
    if (slot->phase == XSTANS_FLIP_QUARANTINED) {
        xstans_flip_init(slot);
    }
}

bool
xstans_vrr_should_enable(bool vrr_option_enabled,
                         bool output_vrr_capable,
                         bool fullscreen_flip,
                         bool async_tearing)
{
    if (!vrr_option_enabled || !output_vrr_capable)
        return false;
    if (!fullscreen_flip || async_tearing)
        return false;
    return true;
}
