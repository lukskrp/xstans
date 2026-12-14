/* SPDX-License-Identifier: MIT
 *
 * Internal enforcement hooks for XSTANS-LOCK v1.0 fail-closed session locking.
 */
#ifndef XSTANS_LOCK_PRIV_H
#define XSTANS_LOCK_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include "dix.h"

/* Returns true while session is LOCKED or DEAD_LOCKED. */
bool xstans_lock_is_active(void);

/* Returns true if `client` is permitted to receive input / access locked screen:
 *   - always true when UNLOCKED
 *   - true ONLY for the active lock-owning client when LOCKED
 *   - always false when DEAD_LOCKED (fail-closed after locker crash) */
bool xstans_lock_client_allowed(ClientPtr client);

#endif /* XSTANS_LOCK_PRIV_H */
