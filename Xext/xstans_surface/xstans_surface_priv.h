/* SPDX-License-Identifier: MIT
 *
 * Internal server interface for the XSTANS-SURFACE v2.0 extension (Phase 7 Wave 7A).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Deliver a 32-byte XstansSurfacePresentationFeedbackEvent to any subscribed
 * client that committed window `win_id` with feedback requested. */
void xstans_surface_emit_feedback(uint32_t win_id,
                                  uint32_t output_id,
                                  uint64_t presented_ns,
                                  uint32_t refresh_ns,
                                  uint32_t seq_lo,
                                  uint32_t flags);

/* Returns true if a client has committed `win_id` requesting presentation feedback. */
bool xstans_surface_has_pending_feedback(uint32_t win_id);
