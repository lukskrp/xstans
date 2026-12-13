#include <xorg-config.h>

#include <X11/X.h>

#include "os.h"
#include "xf86_priv.h"
#include "xf86Priv.h"
#include "xf86_os_support.h"
#include "xf86_OSproc.h"

#ifdef HAVE_ACPI
extern PMClose lnxACPIOpen(void);
#endif

PMClose
xf86OSPMOpen(void)
{
#ifdef HAVE_ACPI
    if (!xf86acpiDisableFlag) {
        return lnxACPIOpen();
    }
#endif
    return NULL;
}
