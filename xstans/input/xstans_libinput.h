/* SPDX-License-Identifier: MIT
 *
 * xstans built-in native Linux libinput backend.
 */
#pragma once

#include <stdint.h>

/* Register the built-in "libinput" InputDriverRec with xstans. */
void xstans_libinput_register(void);

/* Pure translation helpers (directly unit-tested). */
uint32_t xstans_libinput_evdev_to_xkb_keycode(uint32_t evdev_key);
int      xstans_libinput_btn_to_x11(uint32_t linux_btn);
