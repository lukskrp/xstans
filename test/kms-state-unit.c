/* SPDX-License-Identifier: MIT
 *
 * Unit tests for xstans deterministic atomic pageflip state machine & VRR
 * policy (include/xstans/pageflip.h, Wave 3B).
 * Compiled strictly against xstans_public_inc (include/ only).
 */
#include <assert.h>
#include <stdio.h>

#include "xstans/pageflip.h"

struct release_tracker {
    int      call_count;
    uint64_t last_seq;
    uint64_t last_point;
    bool     last_quarantined;
};

static void
track_release(uint64_t seq, uint64_t release_point, bool quarantined, void *user_data)
{
    struct release_tracker *tr = user_data;
    tr->call_count++;
    tr->last_seq = seq;
    tr->last_point = release_point;
    tr->last_quarantined = quarantined;
}

static void
test_single_crtc_lifecycle(void)
{
    xstans_flip_slot_t slot;
    struct release_tracker tr = { 0 };

    xstans_flip_init(&slot);
    assert(slot.phase == XSTANS_FLIP_IDLE);

    /* Reject invalid zero fb_id or zero crtc_mask */
    assert(xstans_flip_queue(&slot, 1, 0, 0x1, 10, false, true, track_release, &tr) == false);
    assert(xstans_flip_queue(&slot, 1, 55, 0x0, 10, false, true, track_release, &tr) == false);
    assert(slot.phase == XSTANS_FLIP_IDLE);

    /* Normal queue -> submit -> complete -> retire */
    assert(xstans_flip_queue(&slot, 42, 55, 0x1, 777, false, true, track_release, &tr) == true);
    assert(slot.phase == XSTANS_FLIP_QUEUED);
    /* Double-queue while busy must be rejected */
    assert(xstans_flip_queue(&slot, 43, 56, 0x1, 778, false, true, track_release, &tr) == false);

    assert(xstans_flip_mark_submitted(&slot) == true);
    assert(slot.phase == XSTANS_FLIP_PENDING_KMS);
    assert(tr.call_count == 0);

    /* Unrelated CRTC bit does not retire the flip */
    assert(xstans_flip_complete_crtc(&slot, 0x2) == false);
    assert(slot.phase == XSTANS_FLIP_PENDING_KMS);
    assert(tr.call_count == 0);

    /* Matching CRTC completes and fires syncobj release exactly once */
    assert(xstans_flip_complete_crtc(&slot, 0x1) == true);
    assert(slot.phase == XSTANS_FLIP_IDLE);
    assert(tr.call_count == 1);
    assert(tr.last_seq == 42);
    assert(tr.last_point == 777);
    assert(tr.last_quarantined == false);
}

static void
test_multi_crtc_out_of_order(void)
{
    xstans_flip_slot_t slot;
    struct release_tracker tr = { 0 };

    xstans_flip_init(&slot);
    assert(xstans_flip_queue(&slot, 99, 101, 0x3, 500, false, false, track_release, &tr) == true);
    assert(xstans_flip_mark_submitted(&slot) == true);

    /* CRTC 1 finishes first; slot stays pending */
    assert(xstans_flip_complete_crtc(&slot, 0x2) == false);
    assert(slot.phase == XSTANS_FLIP_PENDING_KMS);
    assert(tr.call_count == 0);

    /* Duplicate CRTC 1 completion is idempotent */
    assert(xstans_flip_complete_crtc(&slot, 0x2) == false);
    assert(tr.call_count == 0);

    /* CRTC 0 finishes last -> retires cleanly */
    assert(xstans_flip_complete_crtc(&slot, 0x1) == true);
    assert(slot.phase == XSTANS_FLIP_IDLE);
    assert(tr.call_count == 1);
    assert(tr.last_seq == 99);
    assert(tr.last_point == 500);
    assert(tr.last_quarantined == false);
}

static void
test_quarantine_and_recovery(void)
{
    xstans_flip_slot_t slot;
    struct release_tracker tr = { 0 };

    xstans_flip_init(&slot);
    assert(xstans_flip_queue(&slot, 7, 200, 0x1, 9001, false, true, track_release, &tr) == true);
    assert(xstans_flip_mark_submitted(&slot) == true);

    /* Simulate atomic commit error / VT switch / GPU reset */
    xstans_flip_quarantine(&slot);
    assert(slot.phase == XSTANS_FLIP_QUARANTINED);
    assert(tr.call_count == 1);
    assert(tr.last_seq == 7);
    assert(tr.last_point == 9001);
    assert(tr.last_quarantined == true);

    /* Repeated quarantine must NOT double-fire release callback */
    xstans_flip_quarantine(&slot);
    assert(tr.call_count == 1);

    /* New submissions blocked until explicit recovery */
    assert(xstans_flip_queue(&slot, 8, 201, 0x1, 9002, false, false, track_release, &tr) == false);

    xstans_flip_recover(&slot);
    assert(slot.phase == XSTANS_FLIP_IDLE);
    assert(xstans_flip_queue(&slot, 8, 201, 0x1, 9002, false, false, track_release, &tr) == true);
}

static void
test_vrr_auto_policy(void)
{
    /* Option on + capable panel + fullscreen non-tearing flip => VRR ON */
    assert(xstans_vrr_should_enable(true, true, true, false) == true);

    /* Option off => VRR OFF */
    assert(xstans_vrr_should_enable(false, true, true, false) == false);

    /* Non-VRR panel => VRR OFF */
    assert(xstans_vrr_should_enable(true, false, true, false) == false);

    /* Windowed / non-fullscreen => VRR OFF */
    assert(xstans_vrr_should_enable(true, true, false, false) == false);

    /* Explicit async tearing flip => VRR OFF */
    assert(xstans_vrr_should_enable(true, true, true, true) == false);
}

int
main(void)
{
    test_single_crtc_lifecycle();
    test_multi_crtc_out_of_order();
    test_quarantine_and_recovery();
    test_vrr_auto_policy();
    printf("xstans:kms-state-unit: all assertions passed\n");
    return 0;
}
