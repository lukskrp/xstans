/* SPDX-License-Identifier: MIT
 *
 * Unit tests for xstans built-in native libinput backend (Wave 2B).
 */
#include <xorg-config.h>

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#include "xf86.h"
#include "xf86Xinput.h"
#include "xf86Xinput_priv.h"
#include "xstans_builtins.h"
#include "xstans_libinput.h"

int
main(void)
{
    /* Verify pure evdev -> XKB keycode offset (+8) */
    assert(xstans_libinput_evdev_to_xkb_keycode(KEY_ESC) == KEY_ESC + 8);
    assert(xstans_libinput_evdev_to_xkb_keycode(KEY_A) == KEY_A + 8);

    /* Verify Linux button -> X11 button mapping (skipping scroll buttons 4..7) */
    assert(xstans_libinput_btn_to_x11(BTN_LEFT) == 1);
    assert(xstans_libinput_btn_to_x11(BTN_MIDDLE) == 2);
    assert(xstans_libinput_btn_to_x11(BTN_RIGHT) == 3);
    assert(xstans_libinput_btn_to_x11(BTN_SIDE) == 8);
    assert(xstans_libinput_btn_to_x11(BTN_EXTRA) == 9);
    assert(xstans_libinput_btn_to_x11(BTN_FORWARD) == 10);
    assert(xstans_libinput_btn_to_x11(BTN_BACK) == 11);
    assert(xstans_libinput_btn_to_x11(0xffff) == 0);

    /* Verify static built-in registration works with zero dlopen loader */
    xstans_libinput_register();
    xstans_libinput_register(); /* idempotent */

    InputDriverPtr drv = xf86LookupInputDriver("libinput");
    assert(drv != NULL);
    assert(strcmp(drv->driverName, "libinput") == 0);
    assert(drv->PreInit != NULL);
    assert(drv->UnInit != NULL);
    assert((drv->capabilities & XI86_DRV_CAP_SERVER_FD) != 0);

    printf("xstans:input-unit PASS\n");
    return 0;
}
