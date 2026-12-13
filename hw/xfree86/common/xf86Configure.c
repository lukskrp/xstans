/* SPDX-License-Identifier: MIT
 *
 * xstans uses statically linked Linux DRM/KMS (modesetting) and built-in
 * libinput with zero external DDX .so modules.
 */
#include <xorg-config.h>

#include <stdio.h>
#include <stdlib.h>

#include "os/ddx_priv.h"
#include "os/log_priv.h"
#include "os/serverlock.h"
#include "xf86.h"
#include "xf86_priv.h"
#include "xf86Priv.h"
#include "xstans_builtins.h"

void
DoConfigure(void)
{
    ErrorF("xstans uses built-in DRM/KMS (modesetting) and native libinput; "
           "-configure xorg.conf generation is not required.\n");
    UnlockServer();
    ddxGiveUp(EXIT_NO_ERROR);
    exit(0);
}

void
DoShowOptions(void)
{
    xstans_register_builtins();
    for (int i = 0; i < xf86NumDrivers; i++) {
        if (!xf86DriverList[i] || !xf86DriverList[i]->AvailableOptions)
            continue;
        const OptionInfoRec *pOption = xf86DriverList[i]->AvailableOptions(0, 0);
        if (!pOption)
            continue;
        ErrorF("Driver[%d]:%s {\n", i, xf86DriverList[i]->driverName);
        for (const OptionInfoRec *p = pOption; p->name != NULL; p++)
            ErrorF("\t%s\n", p->name);
        ErrorF("}\n");
    }
    UnlockServer();
    ddxGiveUp(EXIT_NO_ERROR);
    exit(0);
}

Bool xf86DoConfigurePass1 = FALSE;

GDevPtr
xf86AddBusDeviceToConfigure(const char *driver, BusType bus, void *busData, int chipset)
{
    (void)driver;
    (void)bus;
    (void)busData;
    (void)chipset;
    return NULL;
}
