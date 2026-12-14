/* SPDX-License-Identifier: MIT
 *
 * xstans deterministic atomic pageflip & explicit-sync retirement state machine.
 * Pure C17 public-internal interface (compiled strictly under xstans_public_inc).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    XSTANS_FLIP_IDLE        = 0,
    XSTANS_FLIP_QUEUED      = 1,
    XSTANS_FLIP_PENDING_KMS = 2,
    XSTANS_FLIP_PRESENTED   = 3,
    XSTANS_FLIP_QUARANTINED = 4,
} xstans_flip_phase_t;

typedef void (*xstans_flip_release_fn)(uint64_t seq,
                                       uint64_t release_point,
                                       bool quarantined,
                                       void *user_data);

typedef struct xstans_flip_slot {
    xstans_flip_phase_t    phase;
    uint64_t               seq;
    uint32_t               fb_id;
    uint32_t               expected_crtc_mask;
    uint32_t               completed_crtc_mask;
    uint64_t               release_syncobj_point;
    bool                   async_flip;
    bool                   vrr_active;
    bool                   release_fired;
    xstans_flip_release_fn on_release;
    void                  *user_data;
} xstans_flip_slot_t;

void xstans_flip_init(xstans_flip_slot_t *slot);

bool xstans_flip_queue(xstans_flip_slot_t *slot,
                       uint64_t seq,
                       uint32_t fb_id,
                       uint32_t crtc_mask,
                       uint64_t release_syncobj_point,
                       bool async_flip,
                       bool vrr_active,
                       xstans_flip_release_fn on_release,
                       void *user_data);

bool xstans_flip_mark_submitted(xstans_flip_slot_t *slot);

/* Returns true once every expected CRTC bit has completed and the slot retires. */
bool xstans_flip_complete_crtc(xstans_flip_slot_t *slot, uint32_t crtc_bit);

/* Immediately fires syncobj release (exactly once) and quarantines the slot on
 * atomic commit failure, VT switch, or GPU reset until xstans_flip_recover(). */
void xstans_flip_quarantine(xstans_flip_slot_t *slot);

/* Clears quarantine and returns the slot to XSTANS_FLIP_IDLE. */
void xstans_flip_recover(xstans_flip_slot_t *slot);

/* VRR auto-activation policy helper. */
bool xstans_vrr_should_enable(bool vrr_option_enabled,
                              bool output_vrr_capable,
                              bool fullscreen_flip,
                              bool async_tearing);
