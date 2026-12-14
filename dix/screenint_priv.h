/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_DIX_SCREENINT_PRIV_H
#define _XSERVER_DIX_SCREENINT_PRIV_H

#include <stdbool.h>
#include <X11/Xdefs.h>

#include "include/callback.h"
#include "include/screenint.h"
#include "include/scrnintstr.h"
#include "xstans/server.h"


typedef bool (*ScreenInitProcPtr)(ScreenPtr pScreen, int argc, char **argv, void *closure);

int AddScreen(ScreenInitProcPtr pfnInit, int argc, char **argv, void *closure);
int AddGPUScreen(ScreenInitProcPtr pfnInit, int argc, char **argv, void *closure);

void RemoveGPUScreen(ScreenPtr pScreen);

void AttachUnboundGPU(ScreenPtr pScreen, ScreenPtr newScreen);
void DetachUnboundGPU(ScreenPtr unbound);

void AttachOffloadGPU(ScreenPtr pScreen, ScreenPtr newScreen);
void DetachOffloadGPU(ScreenPtr slave);

void InitOutput(int argc, char **argv);

static inline ScreenPtr dixGetMasterScreen(void) {
    return xstans_server_master_screen(xstans_server_default());
}

/*
 * retrieve pointer to screen by its index. If index is above the total
 * number of screens, returns NULL
 *
 * @param idx screen index
 * @return pointer to idx'th screen or NULL
 */
static inline ScreenPtr dixGetScreenPtr(unsigned int idx) {
    return xstans_server_get_screen(xstans_server_default(), idx);
}

/*
 * check whether screen with given index exists
 *
 * @param idx screen index
 * @return TRUE if the screen at this index exists
 */
static inline bool dixScreenExists(unsigned int idx) {
    return xstans_server_screen_exists(xstans_server_default(), idx);
}

/*
 * macro for looping over all outputs/screens registered on xstans_server_t.
 */
#define DIX_FOR_EACH_SCREEN(__LAMBDA__) \
    do { \
        const xstans_server_t *__xstans_srv = xstans_server_default(); \
        int __xstans_n = (int)xstans_server_num_outputs(__xstans_srv); \
        for (int walkScreenIdx = 0; walkScreenIdx < __xstans_n; walkScreenIdx++) { \
            ScreenPtr walkScreen = xstans_server_get_screen(__xstans_srv, (size_t)walkScreenIdx); \
            (void)walkScreen; \
            __LAMBDA__; \
        } \
    } while (0);

/*
 * macro for looping over a bounded range of outputs/screens on xstans_server_t.
 */
#define DIX_FOR_N_SCREENS(start, num, __LAMBDA__) \
    do { \
        const xstans_server_t *__xstans_srv = xstans_server_default(); \
        unsigned __xstans_n = (unsigned)xstans_server_num_outputs(__xstans_srv); \
        unsigned walkStop = (unsigned)((start) + (num)); \
        if (walkStop > __xstans_n) \
            walkStop = __xstans_n; \
        for (unsigned walkScreenIdx = (start); walkScreenIdx < walkStop; walkScreenIdx++) { \
            ScreenPtr walkScreen = xstans_server_get_screen(__xstans_srv, (size_t)walkScreenIdx); \
            (void)walkScreen; \
            __LAMBDA__; \
        } \
    } while (0);

/*
 * macro for looping over all GPU screens registered on xstans_server_t.
 */
#define DIX_FOR_EACH_GPU_SCREEN(__LAMBDA__) \
    do { \
        const xstans_server_t *__xstans_srv = xstans_server_default(); \
        int __xstans_n = (int)xstans_server_num_gpu_outputs(__xstans_srv); \
        for (int walkScreenIdx = 0; walkScreenIdx < __xstans_n; walkScreenIdx++) { \
            ScreenPtr walkScreen = xstans_server_get_gpu_screen(__xstans_srv, (size_t)walkScreenIdx); \
            (void)walkScreen; \
            __LAMBDA__; \
        } \
    } while (0);

extern CallbackListPtr ScreenAccessCallback;

typedef struct {
    ClientPtr client;
    ScreenPtr screen;
    Mask access_mode;
    int status;
} ScreenAccessCallbackParam;

static inline int dixCallScreenAccessCallback(ClientPtr client, ScreenPtr screen, Mask access_mode)
{
    ScreenAccessCallbackParam rec = { client, screen, access_mode, Success };
    CallCallbacks(&ScreenAccessCallback, &rec);
    return rec.status;
}

#endif /* _XSERVER_DIX_SCREENINT_PRIV_H */
