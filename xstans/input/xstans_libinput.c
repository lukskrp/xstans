/* SPDX-License-Identifier: MIT
 *
 * xstans built-in native Linux libinput backend (libxstans_input).
 * Replaces external xf86-input-libinput .so loading with a direct C17
 * Linux libinput implementation integrated with systemd-logind / libseat
 * server-managed FDs and the dedicated input thread.
 */
#include <xorg-config.h>

#include <errno.h>
#include <fcntl.h>
#include <libinput.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/extensions/XI2.h>
#include <xkb-config.h>

#include "xstans_libinput.h"
#include "Xext/xstans_input/xstans_input_priv.h"

#include "dix/input_priv.h"
#include "exevents.h"
#include "inputstr.h"
#include "os.h"
#include "xf86.h"
#include "xf86Opt.h"
#include "xf86Xinput.h"
#include "xkbsrv.h"
#include "xserver-properties.h"

#define XSTANS_EVDEV_KEYCODE_OFFSET 8u
#define XSTANS_MAX_BUTTONS          12
#define XSTANS_MAX_TOUCH_POINTS     16
#define XSTANS_AXIS_SCROLL_UNIT     15.0

typedef struct xstans_li_device {
    InputInfoPtr           pInfo;
    struct libinput_device *device;
    char                  *path;
    ValuatorMask          *valuators;
    bool                   has_keyboard;
    bool                   has_pointer;
    bool                   has_touch;
    bool                   has_gesture;
    bool                   has_tablet;
    bool                   is_open;
    struct xorg_list       node;
} xstans_li_device_t;

typedef struct xstans_li_context {
    struct libinput *li;
    InputInfoPtr     fd_owner;
    int              refcount;
    struct xorg_list devices;
} xstans_li_context_t;

static xstans_li_context_t g_li_ctx = {
    .li = NULL,
    .fd_owner = NULL,
    .refcount = 0,
};

uint32_t
xstans_libinput_evdev_to_xkb_keycode(uint32_t evdev_key)
{
    return evdev_key + XSTANS_EVDEV_KEYCODE_OFFSET;
}

int
xstans_libinput_btn_to_x11(uint32_t linux_btn)
{
    switch (linux_btn) {
    case BTN_LEFT:    return 1;
    case BTN_MIDDLE:  return 2;
    case BTN_RIGHT:   return 3;
    /* X11 buttons 4-7 are reserved for vertical/horizontal scroll ticks. */
    case BTN_SIDE:    return 8;
    case BTN_EXTRA:   return 9;
    case BTN_FORWARD: return 10;
    case BTN_BACK:    return 11;
    case BTN_TASK:    return 12;
    default:
        if (linux_btn >= BTN_0 && linux_btn <= BTN_9)
            return (int)(linux_btn - BTN_0) + 1;
        return 0;
    }
}

static xstans_li_device_t *
find_device_by_path(const char *path)
{
    xstans_li_device_t *d;
    if (!path || !g_li_ctx.li)
        return NULL;
    xorg_list_for_each_entry(d, &g_li_ctx.devices, node) {
        if (d->path && strcmp(d->path, path) == 0)
            return d;
    }
    return NULL;
}

static int
xstans_open_restricted(const char *path, int flags, void *user_data)
{
    xstans_li_device_t *d = (xstans_li_device_t *)user_data;
    if (!d)
        d = find_device_by_path(path);

    if (d && d->pInfo && (d->pInfo->flags & XI86_SERVER_FD) && d->pInfo->fd >= 0)
        return d->pInfo->fd;

    int fd = open(path, flags | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}

static void
xstans_close_restricted(int fd, void *user_data)
{
    xstans_li_device_t *d = (xstans_li_device_t *)user_data;
    if (d && d->pInfo && (d->pInfo->flags & XI86_SERVER_FD) && d->pInfo->fd == fd)
        return; /* Server-managed logind/libseat FD lifecycle owned by xf86Xinput */

    if (fd >= 0)
        close(fd);
}

static const struct libinput_interface xstans_li_iface = {
    .open_restricted  = xstans_open_restricted,
    .close_restricted = xstans_close_restricted,
};

static bool
xstans_li_context_ref(xstans_li_device_t *d)
{
    if (!g_li_ctx.li) {
        xorg_list_init(&g_li_ctx.devices);
        g_li_ctx.li = libinput_path_create_context(&xstans_li_iface, d);
        if (!g_li_ctx.li) {
            LogMessage(X_ERROR, "xstans-input: failed to create libinput context\n");
            return false;
        }
    }
    g_li_ctx.refcount++;
    return true;
}

static void
xstans_li_context_unref(void)
{
    if (g_li_ctx.refcount <= 0)
        return;
    g_li_ctx.refcount--;
    if (g_li_ctx.refcount == 0 && g_li_ctx.li) {
        libinput_unref(g_li_ctx.li);
        g_li_ctx.li = NULL;
        g_li_ctx.fd_owner = NULL;
    }
}

static void
xstans_kbd_ctrl(DeviceIntPtr device, KeybdCtrl *ctrl)
{
    (void)device;
    (void)ctrl;
}

static void
xstans_ptr_ctrl(DeviceIntPtr device, PtrCtrl *ctrl)
{
    (void)device;
    (void)ctrl;
}

static void
apply_device_options(xstans_li_device_t *d)
{
    if (!d->device || !d->pInfo)
        return;

    if (libinput_device_config_tap_get_finger_count(d->device) > 0) {
        Bool tapping = xf86SetBoolOption(d->pInfo->options, "Tapping", TRUE);
        libinput_device_config_tap_set_enabled(
            d->device,
            tapping ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
    }

    if (libinput_device_config_scroll_has_natural_scroll(d->device)) {
        Bool nat = xf86SetBoolOption(d->pInfo->options, "NaturalScrolling", FALSE);
        libinput_device_config_scroll_set_natural_scroll_enabled(d->device, nat ? 1 : 0);
    }

    if (libinput_device_config_accel_is_available(d->device)) {
        double speed = xf86SetRealOption(d->pInfo->options, "AccelSpeed", 0.0);
        if (speed < -1.0) speed = -1.0;
        if (speed > 1.0)  speed = 1.0;
        libinput_device_config_accel_set_speed(d->device, speed);
    }
}

static void
handle_keyboard_event(struct libinput_event *ev, xstans_li_device_t *d)
{
    struct libinput_event_keyboard *kev = libinput_event_get_keyboard_event(ev);
    uint32_t keycode = xstans_libinput_evdev_to_xkb_keycode(
        libinput_event_keyboard_get_key(kev));
    int is_down = (libinput_event_keyboard_get_key_state(kev) == LIBINPUT_KEY_STATE_PRESSED);
    xf86PostKeyboardEvent(d->pInfo->dev, keycode, is_down);
}

static void
handle_pointer_motion(struct libinput_event *ev, xstans_li_device_t *d)
{
    struct libinput_event_pointer *pev = libinput_event_get_pointer_event(ev);
    double dx = libinput_event_pointer_get_dx(pev);
    double dy = libinput_event_pointer_get_dy(pev);
    double dx_unaccel = libinput_event_pointer_get_dx_unaccelerated(pev);
    double dy_unaccel = libinput_event_pointer_get_dy_unaccelerated(pev);
    uint64_t time_us = libinput_event_pointer_get_time_usec(pev);

    /* If XSTANS-INPUT scoped pointer lock is active, deliver raw deltas and
     * suppress cursor warp so gaming cameras stay locked cleanly in place. */
    if (xstans_input_on_relative_motion(dx, dy, dx_unaccel, dy_unaccel, time_us))
        return;

    valuator_mask_zero(d->valuators);
    valuator_mask_set_double(d->valuators, 0, dx);
    valuator_mask_set_double(d->valuators, 1, dy);
    xf86PostMotionEventM(d->pInfo->dev, Relative, d->valuators);
}

static void
handle_pointer_motion_abs(struct libinput_event *ev, xstans_li_device_t *d)
{
    struct libinput_event_pointer *pev = libinput_event_get_pointer_event(ev);
    double x = libinput_event_pointer_get_absolute_x_transformed(pev, 65535);
    double y = libinput_event_pointer_get_absolute_y_transformed(pev, 65535);

    valuator_mask_zero(d->valuators);
    valuator_mask_set_double(d->valuators, 0, x);
    valuator_mask_set_double(d->valuators, 1, y);
    xf86PostMotionEventM(d->pInfo->dev, Absolute, d->valuators);
}

static void
handle_pointer_button(struct libinput_event *ev, xstans_li_device_t *d)
{
    struct libinput_event_pointer *pev = libinput_event_get_pointer_event(ev);
    int btn = xstans_libinput_btn_to_x11(libinput_event_pointer_get_button(pev));
    if (btn <= 0)
        return;
    int pressed = (libinput_event_pointer_get_button_state(pev) == LIBINPUT_BUTTON_STATE_PRESSED);
    xf86PostButtonEvent(d->pInfo->dev, Relative, btn, pressed, 0, 0);
}

static void
handle_pointer_scroll(struct libinput_event *ev, xstans_li_device_t *d,
                      enum libinput_event_type type)
{
    struct libinput_event_pointer *pev = libinput_event_get_pointer_event(ev);
    valuator_mask_zero(d->valuators);
    bool have = false;

    if (libinput_event_pointer_has_axis(pev, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL)) {
        double v = (type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL)
            ? libinput_event_pointer_get_scroll_value_v120(pev, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL)
              * (XSTANS_AXIS_SCROLL_UNIT / 120.0)
            : libinput_event_pointer_get_scroll_value(pev, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL);
        valuator_mask_set_double(d->valuators, 2, v);
        have = true;
    }

    if (libinput_event_pointer_has_axis(pev, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL)) {
        double v = (type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL)
            ? libinput_event_pointer_get_scroll_value_v120(pev, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL)
              * (XSTANS_AXIS_SCROLL_UNIT / 120.0)
            : libinput_event_pointer_get_scroll_value(pev, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL);
        valuator_mask_set_double(d->valuators, 3, v);
        have = true;
    }

    if (have)
        xf86PostMotionEventM(d->pInfo->dev, Relative, d->valuators);
}

static void
handle_touch_event(struct libinput_event *ev, xstans_li_device_t *d,
                   enum libinput_event_type type)
{
    struct libinput_event_touch *tev = libinput_event_get_touch_event(ev);
    int32_t slot = libinput_event_touch_get_slot(tev);
    if (slot < 0)
        slot = 0;

    valuator_mask_zero(d->valuators);
    if (type == LIBINPUT_EVENT_TOUCH_DOWN || type == LIBINPUT_EVENT_TOUCH_MOTION) {
        double x = libinput_event_touch_get_x_transformed(tev, 65535);
        double y = libinput_event_touch_get_y_transformed(tev, 65535);
        valuator_mask_set_double(d->valuators, 0, x);
        valuator_mask_set_double(d->valuators, 1, y);
    }

    int xi_type = XI_TouchUpdate;
    if (type == LIBINPUT_EVENT_TOUCH_DOWN)
        xi_type = XI_TouchBegin;
    else if (type == LIBINPUT_EVENT_TOUCH_UP || type == LIBINPUT_EVENT_TOUCH_CANCEL)
        xi_type = XI_TouchEnd;

    xf86PostTouchEvent(d->pInfo->dev, (uint32_t)slot, xi_type, 0, d->valuators);
}


static void
handle_gesture_swipe(struct libinput_event *ev, xstans_li_device_t *d,
                     enum libinput_event_type type)
{
    struct libinput_event_gesture *gev = libinput_event_get_gesture_event(ev);
    uint16_t fingers = (uint16_t) libinput_event_gesture_get_finger_count(gev);
    uint16_t xi_type = XI_GestureSwipeUpdate;
    uint32_t flags = 0;

    if (type == LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN) {
        xi_type = XI_GestureSwipeBegin;
    } else if (type == LIBINPUT_EVENT_GESTURE_SWIPE_END) {
        xi_type = XI_GestureSwipeEnd;
        if (libinput_event_gesture_get_cancelled(gev))
            flags |= XIGestureSwipeEventCancelled;
    }

    double dx = 0.0, dy = 0.0, dx_u = 0.0, dy_u = 0.0;
    if (type == LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE) {
        dx = libinput_event_gesture_get_dx(gev);
        dy = libinput_event_gesture_get_dy(gev);
        dx_u = libinput_event_gesture_get_dx_unaccelerated(gev);
        dy_u = libinput_event_gesture_get_dy_unaccelerated(gev);
    }

    xf86PostGestureSwipeEvent(d->pInfo->dev, xi_type, fingers, flags,
                              dx, dy, dx_u, dy_u);
}

static void
handle_gesture_pinch(struct libinput_event *ev, xstans_li_device_t *d,
                     enum libinput_event_type type)
{
    struct libinput_event_gesture *gev = libinput_event_get_gesture_event(ev);
    uint16_t fingers = (uint16_t) libinput_event_gesture_get_finger_count(gev);
    uint16_t xi_type = XI_GesturePinchUpdate;
    uint32_t flags = 0;

    if (type == LIBINPUT_EVENT_GESTURE_PINCH_BEGIN) {
        xi_type = XI_GesturePinchBegin;
    } else if (type == LIBINPUT_EVENT_GESTURE_PINCH_END) {
        xi_type = XI_GesturePinchEnd;
        if (libinput_event_gesture_get_cancelled(gev))
            flags |= XIGesturePinchEventCancelled;
    }

    double dx = 0.0, dy = 0.0, dx_u = 0.0, dy_u = 0.0;
    double scale = libinput_event_gesture_get_scale(gev);
    double angle = 0.0;
    if (type == LIBINPUT_EVENT_GESTURE_PINCH_UPDATE) {
        dx = libinput_event_gesture_get_dx(gev);
        dy = libinput_event_gesture_get_dy(gev);
        dx_u = libinput_event_gesture_get_dx_unaccelerated(gev);
        dy_u = libinput_event_gesture_get_dy_unaccelerated(gev);
        angle = libinput_event_gesture_get_angle_delta(gev);
    }

    xf86PostGesturePinchEvent(d->pInfo->dev, xi_type, fingers, flags,
                              dx, dy, dx_u, dy_u, scale, angle);
}

static void
handle_tablet_tool_event(struct libinput_event *ev, xstans_li_device_t *d,
                         enum libinput_event_type type)
{
    struct libinput_event_tablet_tool *tev = libinput_event_get_tablet_tool_event(ev);
    if (!tev)
        return;

    if (type == LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY) {
        if (libinput_event_tablet_tool_get_proximity_state(tev) ==
            LIBINPUT_TABLET_TOOL_PROXIMITY_STATE_OUT)
            return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_AXIS ||
        type == LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY) {
        valuator_mask_zero(d->valuators);
        double x = libinput_event_tablet_tool_get_x_transformed(tev, 65535);
        double y = libinput_event_tablet_tool_get_y_transformed(tev, 65535);
        valuator_mask_set_double(d->valuators, 0, x);
        valuator_mask_set_double(d->valuators, 1, y);

        if (libinput_event_tablet_tool_pressure_has_changed(tev) ||
            type == LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY) {
            double p = libinput_event_tablet_tool_get_pressure(tev);
            valuator_mask_set_double(d->valuators, 2, p * 65535.0);
        }
        if (libinput_event_tablet_tool_tilt_x_has_changed(tev)) {
            valuator_mask_set_double(d->valuators, 3,
                                     libinput_event_tablet_tool_get_tilt_x(tev));
        }
        if (libinput_event_tablet_tool_tilt_y_has_changed(tev)) {
            valuator_mask_set_double(d->valuators, 4,
                                     libinput_event_tablet_tool_get_tilt_y(tev));
        }
        if (libinput_event_tablet_tool_distance_has_changed(tev)) {
            valuator_mask_set_double(d->valuators, 5,
                                     libinput_event_tablet_tool_get_distance(tev) * 65535.0);
        }
        if (libinput_event_tablet_tool_rotation_has_changed(tev)) {
            valuator_mask_set_double(d->valuators, 6,
                                     libinput_event_tablet_tool_get_rotation(tev));
        }
        xf86PostMotionEventM(d->pInfo->dev, Absolute, d->valuators);
    } else if (type == LIBINPUT_EVENT_TABLET_TOOL_TIP) {
        int down = (libinput_event_tablet_tool_get_tip_state(tev) ==
                    LIBINPUT_TABLET_TOOL_TIP_DOWN);
        xf86PostButtonEvent(d->pInfo->dev, Absolute, 1, down, 0, 0);
    } else if (type == LIBINPUT_EVENT_TABLET_TOOL_BUTTON) {
        uint32_t btn_code = libinput_event_tablet_tool_get_button(tev);
        int down = (libinput_event_tablet_tool_get_button_state(tev) ==
                    LIBINPUT_BUTTON_STATE_PRESSED);
        int xbtn = (btn_code == BTN_STYLUS2) ? 3 : 2;
        xf86PostButtonEvent(d->pInfo->dev, Absolute, xbtn, down, 0, 0);
    }
}

static void
xstans_li_read_input(InputInfoPtr pInfo)
{
    (void)pInfo;
    if (!g_li_ctx.li)
        return;

    int rc = libinput_dispatch(g_li_ctx.li);
    if (rc != 0) {
        LogMessageVerb(X_ERROR, 1, "xstans-input: libinput_dispatch failed: %s\n",
                       strerror(-rc));
        return;
    }

    struct libinput_event *ev;
    while ((ev = libinput_get_event(g_li_ctx.li)) != NULL) {
        enum libinput_event_type type = libinput_event_get_type(ev);
        struct libinput_device *ldev = libinput_event_get_device(ev);
        xstans_li_device_t *d = ldev ? libinput_device_get_user_data(ldev) : NULL;

        if (d && d->pInfo && d->pInfo->dev && d->pInfo->dev->public.on) {
            switch (type) {
            case LIBINPUT_EVENT_KEYBOARD_KEY:
                handle_keyboard_event(ev, d);
                break;
            case LIBINPUT_EVENT_POINTER_MOTION:
                handle_pointer_motion(ev, d);
                break;
            case LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE:
                handle_pointer_motion_abs(ev, d);
                break;
            case LIBINPUT_EVENT_POINTER_BUTTON:
                handle_pointer_button(ev, d);
                break;
            case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL:
            case LIBINPUT_EVENT_POINTER_SCROLL_FINGER:
            case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS:
                handle_pointer_scroll(ev, d, type);
                break;
            case LIBINPUT_EVENT_TOUCH_DOWN:
            case LIBINPUT_EVENT_TOUCH_MOTION:
            case LIBINPUT_EVENT_TOUCH_UP:
            case LIBINPUT_EVENT_TOUCH_CANCEL:
                handle_touch_event(ev, d, type);
                break;
            case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
            case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
            case LIBINPUT_EVENT_GESTURE_SWIPE_END:
                handle_gesture_swipe(ev, d, type);
                break;
            case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
            case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
            case LIBINPUT_EVENT_GESTURE_PINCH_END:
                handle_gesture_pinch(ev, d, type);
                break;
            case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
            case LIBINPUT_EVENT_GESTURE_HOLD_END:
                /* Recognized hold gesture (XI2 has no hold event type yet) */
                break;
            case LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY:
            case LIBINPUT_EVENT_TABLET_TOOL_AXIS:
            case LIBINPUT_EVENT_TABLET_TOOL_TIP:
            case LIBINPUT_EVENT_TABLET_TOOL_BUTTON:
                handle_tablet_tool_event(ev, d, type);
                break;
            default:
                break;
            }
        }
        libinput_event_destroy(ev);
    }
}

static void
init_keyboard_class(InputInfoPtr pInfo)
{
    XkbRMLVOSet rmlvo = { 0 };
    XkbRMLVOSet defaults = { 0 };
    XkbGetRulesDflts(&defaults);

    rmlvo.rules   = xf86SetStrOption(pInfo->options, "xkb_rules",   defaults.rules);
    rmlvo.model   = xf86SetStrOption(pInfo->options, "xkb_model",   defaults.model);
    rmlvo.layout  = xf86SetStrOption(pInfo->options, "xkb_layout",  defaults.layout);
    rmlvo.variant = xf86SetStrOption(pInfo->options, "xkb_variant", defaults.variant);
    rmlvo.options = xf86SetStrOption(pInfo->options, "xkb_options", defaults.options);

    InitKeyboardDeviceStruct(pInfo->dev, &rmlvo, NULL, xstans_kbd_ctrl);

    XkbFreeRMLVOSet(&rmlvo, FALSE);
    XkbFreeRMLVOSet(&defaults, FALSE);
}

static void
init_pointer_class(InputInfoPtr pInfo)
{
    unsigned char map[XSTANS_MAX_BUTTONS + 1];
    Atom btn_labels[XSTANS_MAX_BUTTONS] = { 0 };
    Atom axis_labels[4];

    for (int i = 0; i <= XSTANS_MAX_BUTTONS; i++)
        map[i] = (unsigned char)i;

    btn_labels[0] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_LEFT);
    btn_labels[1] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_MIDDLE);
    btn_labels[2] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_RIGHT);
    btn_labels[3] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_WHEEL_UP);
    btn_labels[4] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_WHEEL_DOWN);
    btn_labels[5] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_HWHEEL_LEFT);
    btn_labels[6] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_HWHEEL_RIGHT);
    btn_labels[7] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_SIDE);
    btn_labels[8] = XIGetKnownProperty(BTN_LABEL_PROP_BTN_EXTRA);

    axis_labels[0] = XIGetKnownProperty(AXIS_LABEL_PROP_REL_X);
    axis_labels[1] = XIGetKnownProperty(AXIS_LABEL_PROP_REL_Y);
    axis_labels[2] = XIGetKnownProperty(AXIS_LABEL_PROP_REL_HSCROLL);
    axis_labels[3] = XIGetKnownProperty(AXIS_LABEL_PROP_REL_VSCROLL);

    InitPointerDeviceStruct((DevicePtr)pInfo->dev, map, XSTANS_MAX_BUTTONS,
                            btn_labels, xstans_ptr_ctrl,
                            GetMotionHistorySize(), 4, axis_labels);

    xf86InitValuatorAxisStruct(pInfo->dev, 0, axis_labels[0], -1, -1, 0, 0, 0, Relative);
    xf86InitValuatorAxisStruct(pInfo->dev, 1, axis_labels[1], -1, -1, 0, 0, 0, Relative);
    xf86InitValuatorAxisStruct(pInfo->dev, 2, axis_labels[2], -1, -1, 0, 0, 0, Relative);
    xf86InitValuatorAxisStruct(pInfo->dev, 3, axis_labels[3], -1, -1, 0, 0, 0, Relative);

    SetScrollValuator(pInfo->dev, 2, SCROLL_TYPE_HORIZONTAL, XSTANS_AXIS_SCROLL_UNIT, SCROLL_FLAG_NONE);
    SetScrollValuator(pInfo->dev, 3, SCROLL_TYPE_VERTICAL,   XSTANS_AXIS_SCROLL_UNIT, SCROLL_FLAG_PREFERRED);
}

static void
init_touch_class(InputInfoPtr pInfo)
{
    Atom axis_labels[2];
    axis_labels[0] = XIGetKnownProperty(AXIS_LABEL_PROP_ABS_MT_POSITION_X);
    axis_labels[1] = XIGetKnownProperty(AXIS_LABEL_PROP_ABS_MT_POSITION_Y);

    InitValuatorClassDeviceStruct(pInfo->dev, 2, axis_labels,
                                  GetMotionHistorySize(), Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 0, axis_labels[0], 0, 65535, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 1, axis_labels[1], 0, 65535, 0, 0, 0, Absolute);
    InitTouchClassDeviceStruct(pInfo->dev, XSTANS_MAX_TOUCH_POINTS, XIDirectTouch, 2);
}


static void
init_tablet_class(InputInfoPtr pInfo)
{
    unsigned char map[5] = { 0, 1, 2, 3, 4 };
    Atom btn_labels[4] = {
        XIGetKnownProperty(BTN_LABEL_PROP_BTN_LEFT),
        XIGetKnownProperty(BTN_LABEL_PROP_BTN_STYLUS),
        XIGetKnownProperty(BTN_LABEL_PROP_BTN_STYLUS2),
        XIGetKnownProperty(BTN_LABEL_PROP_BTN_RIGHT),
    };
    Atom axis_labels[7] = {
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_X),
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_Y),
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_PRESSURE),
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_TILT_X),
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_TILT_Y),
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_DISTANCE),
        XIGetKnownProperty(AXIS_LABEL_PROP_ABS_MISC),
    };

    InitPointerDeviceStruct((DevicePtr) pInfo->dev, map, 4,
                            btn_labels, xstans_ptr_ctrl,
                            GetMotionHistorySize(), 7, axis_labels);
    xf86InitValuatorAxisStruct(pInfo->dev, 0, axis_labels[0], 0, 65535, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 1, axis_labels[1], 0, 65535, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 2, axis_labels[2], 0, 65535, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 3, axis_labels[3], -90, 90, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 4, axis_labels[4], -90, 90, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 5, axis_labels[5], 0, 65535, 0, 0, 0, Absolute);
    xf86InitValuatorAxisStruct(pInfo->dev, 6, axis_labels[6], 0, 360, 0, 0, 0, Absolute);
}

static void
ensure_fd_registered(InputInfoPtr pInfo)
{
    if (!g_li_ctx.li || g_li_ctx.fd_owner)
        return;
    int li_fd = libinput_get_fd(g_li_ctx.li);
    if (li_fd < 0)
        return;

    /* Create a tiny carrier fd registration on the first active device */
    g_li_ctx.fd_owner = pInfo;
    int saved_fd = pInfo->fd;
    pInfo->fd = li_fd;
    xf86AddEnabledDevice(pInfo);
    pInfo->fd = saved_fd;
}

static void
maybe_unregister_fd(InputInfoPtr pInfo)
{
    if (g_li_ctx.fd_owner != pInfo || !g_li_ctx.li)
        return;

    int li_fd = libinput_get_fd(g_li_ctx.li);
    int saved_fd = pInfo->fd;
    pInfo->fd = li_fd;
    xf86RemoveEnabledDevice(pInfo);
    pInfo->fd = saved_fd;
    g_li_ctx.fd_owner = NULL;

    /* Hand off monitoring to any other still-active device */
    xstans_li_device_t *other;
    xorg_list_for_each_entry(other, &g_li_ctx.devices, node) {
        if (other->pInfo != pInfo && other->is_open) {
            ensure_fd_registered(other->pInfo);
            break;
        }
    }
}

static int
xstans_li_device_control(DeviceIntPtr dev, int mode)
{
    InputInfoPtr pInfo = dev->public.devicePrivate;
    xstans_li_device_t *d = pInfo->private;

    switch (mode) {
    case DEVICE_INIT:
        dev->public.on = FALSE;
        if (d->has_keyboard)
            init_keyboard_class(pInfo);
        if (d->has_tablet)
            init_tablet_class(pInfo);
        else if (d->has_pointer)
            init_pointer_class(pInfo);
        else if (d->has_touch)
            init_touch_class(pInfo);
        if (d->has_gesture)
            InitGestureClassDeviceStruct(pInfo->dev, XSTANS_MAX_TOUCH_POINTS);
        break;

    case DEVICE_ON:
        if (!d->device && g_li_ctx.li && d->path) {
            d->device = libinput_path_add_device(g_li_ctx.li, d->path);
            if (!d->device) {
                LogMessage(X_ERROR, "xstans-input: failed to re-open %s\n", d->path);
                return BadMatch;
            }
            libinput_device_ref(d->device);
            libinput_device_set_user_data(d->device, d);
            apply_device_options(d);
        }
        d->is_open = true;
        dev->public.on = TRUE;
        ensure_fd_registered(pInfo);
        break;

    case DEVICE_OFF:
    case DEVICE_CLOSE:
        dev->public.on = FALSE;
        d->is_open = false;
        maybe_unregister_fd(pInfo);
        if (d->device) {
            libinput_path_remove_device(d->device);
            libinput_device_unref(d->device);
            d->device = NULL;
        }
        break;
    }

    return Success;
}

static int
xstans_li_preinit(InputDriverPtr drv, InputInfoPtr pInfo, int flags)
{
    (void)drv;
    (void)flags;

    char *path = xf86CheckStrOption(pInfo->options, "Device", NULL);
    if (!path) {
        LogMessage(X_ERROR, "xstans-input: %s: no Device path specified\n", pInfo->name);
        return BadValue;
    }

    xstans_li_device_t *d = calloc(1, sizeof(*d));
    if (!d) {
        free(path);
        return BadAlloc;
    }

    d->pInfo = pInfo;
    d->path = path;
    d->valuators = valuator_mask_new(7);
    xorg_list_init(&d->node);

    if (!d->valuators || !xstans_li_context_ref(d)) {
        valuator_mask_free(&d->valuators);
        free(d->path);
        free(d);
        return BadAlloc;
    }

    xorg_list_append(&d->node, &g_li_ctx.devices);

    d->device = libinput_path_add_device(g_li_ctx.li, d->path);
    if (!d->device) {
        LogMessage(X_ERROR, "xstans-input: failed to add libinput device %s\n", d->path);
        xorg_list_del(&d->node);
        xstans_li_context_unref();
        valuator_mask_free(&d->valuators);
        free(d->path);
        free(d);
        return BadMatch;
    }

    libinput_device_ref(d->device);
    libinput_device_set_user_data(d->device, d);

    d->has_keyboard = libinput_device_has_capability(d->device, LIBINPUT_DEVICE_CAP_KEYBOARD);
    d->has_pointer  = libinput_device_has_capability(d->device, LIBINPUT_DEVICE_CAP_POINTER);
    d->has_touch    = libinput_device_has_capability(d->device, LIBINPUT_DEVICE_CAP_TOUCH);
    d->has_gesture  = libinput_device_has_capability(d->device, LIBINPUT_DEVICE_CAP_GESTURE);
    d->has_tablet   = libinput_device_has_capability(d->device, LIBINPUT_DEVICE_CAP_TABLET_TOOL);

    apply_device_options(d);

    /* Remove until DEVICE_ON re-attaches cleanly */
    libinput_path_remove_device(d->device);
    libinput_device_unref(d->device);
    d->device = NULL;

    if (d->has_tablet)
        pInfo->type_name = XI_TABLET;
    else if (d->has_pointer)
        pInfo->type_name = XI_MOUSE;
    else if (d->has_touch)
        pInfo->type_name = XI_TOUCHSCREEN;
    else
        pInfo->type_name = XI_KEYBOARD;

    pInfo->device_control = xstans_li_device_control;
    pInfo->read_input = xstans_li_read_input;
    pInfo->private = d;

    return Success;
}

static void
xstans_li_uninit(InputDriverPtr drv, InputInfoPtr pInfo, int flags)
{
    (void)drv;
    xstans_li_device_t *d = pInfo->private;
    if (d) {
        maybe_unregister_fd(pInfo);
        if (d->device) {
            libinput_path_remove_device(d->device);
            libinput_device_unref(d->device);
            d->device = NULL;
        }
        xorg_list_del(&d->node);
        xstans_li_context_unref();
        valuator_mask_free(&d->valuators);
        free(d->path);
        free(d);
        pInfo->private = NULL;
    }
    xf86DeleteInput(pInfo, flags);
}

static InputDriverRec xstans_libinput_driver = {
    .driverVersion   = 1,
    .driverName      = "libinput",
    .Identify        = NULL,
    .PreInit         = xstans_li_preinit,
    .UnInit          = xstans_li_uninit,
    .module          = NULL,
    .default_options = NULL,
    .capabilities    = XI86_DRV_CAP_SERVER_FD,
};

void
xstans_libinput_register(void)
{
    static Bool registered = FALSE;
    if (!registered) {
        registered = TRUE;
        xf86AddInputDriver(&xstans_libinput_driver, NULL, 0);
    }
}
