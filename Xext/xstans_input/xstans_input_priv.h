/* SPDX-License-Identifier: MIT
 *
 * Internal hooks for XSTANS-INPUT v1.0 scoped gaming pointer lock & relative motion.
 */
#ifndef XSTANS_INPUT_PRIV_H
#define XSTANS_INPUT_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include "window.h"

/* Invoked by xstans_libinput on pointer relative motion. Returns true when
 * pointer is LOCKED (suppressing cursor movement while emitting a 32-byte
 * XstansInputRelativeMotionEvent directly to the lock owner). */
bool xstans_input_on_relative_motion(double dx, double dy,
                                     double dx_unaccel, double dy_unaccel,
                                     uint64_t time_us);

/* Auto-release pointer lock/confine when focus moves away from locked window. */
void xstans_input_on_focus_change(WindowPtr new_focus);

/* Auto-release pointer lock/confine when the locked window unmaps or destroys. */
void xstans_input_on_window_gone(uint32_t win_id, uint8_t reason);

/* Immediately release any active pointer lock when session lock engages. */
void xstans_input_release_for_session_lock(void);

#endif /* XSTANS_INPUT_PRIV_H */
