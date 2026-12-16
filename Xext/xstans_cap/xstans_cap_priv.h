/* SPDX-License-Identifier: MIT
 *
 * Internal server interface for xstans-cap DIX/XACE enforcement,
 * XSTANS-CAP v1.0 wire protocol, and non-blocking ASK delegation.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "include/dixstruct.h"
#include "include/windowstr.h"

/* Enforcement helpers (xstans_cap_enforce.c) */
bool xstans_cap_enforcement_active(void);
bool xstans_cap_same_principal(ClientPtr subject, ClientPtr owner);
bool xstans_cap_client_has_cap(ClientPtr client,
                               const char *capability,
                               uint64_t target_object_id);
int  xstans_cap_enforce_client(ClientPtr client,
                               const char *capability,
                               uint64_t target_object_id);
bool xstans_cap_client_can_see_window(ClientPtr client, WindowPtr pWin);
bool xstans_cap_is_own_reparented_frame(ClientPtr client, WindowPtr pWin);
bool xstans_cap_is_wm_client(ClientPtr client);

/* Wire protocol extension helpers (xstans_cap_ext.c) */
void xstans_cap_ext_init(void);
void xstans_cap_notify_client(ClientPtr client,
                              uint32_t request_id,
                              uint32_t cap_id,
                              uint8_t status,
                              uint64_t target_object_id);
void xstans_cap_notify_pid(uint32_t client_pid,
                           uint32_t request_id,
                           uint32_t cap_id,
                           uint8_t status,
                           uint64_t target_object_id);

/* Non-blocking ASK delegation engine (xstans_cap_delegate.c) */
bool xstans_cap_delegate_start(ClientPtr client,
                               uint32_t cap_id,
                               uint32_t flags,
                               uint64_t target_object_id,
                               const char *reason,
                               uint32_t *out_request_id);
void xstans_cap_delegate_cancel_client(ClientPtr client);
void xstans_cap_delegate_reset(void);
