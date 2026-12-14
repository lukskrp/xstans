/* SPDX-License-Identifier: MIT
 *
 * Internal server interface for xstans-cap DIX/XACE enforcement & protocol.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "include/dixstruct.h"
#include "include/windowstr.h"


bool xstans_cap_enforcement_active(void);
bool xstans_cap_same_principal(ClientPtr subject, ClientPtr owner);
bool xstans_cap_client_has_cap(ClientPtr client,
                               const char *capability,
                               uint64_t target_object_id);
int  xstans_cap_enforce_client(ClientPtr client,
                               const char *capability,
                               uint64_t target_object_id);
bool xstans_cap_client_can_see_window(ClientPtr client, WindowPtr pWin);
bool xstans_cap_is_wm_client(ClientPtr client);
