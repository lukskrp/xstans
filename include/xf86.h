/*
 * Copyright (c) 1997-2003 by The XFree86 Project, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * Except as contained in this notice, the name of the copyright holder(s)
 * and author(s) shall not be used in advertising or otherwise to promote
 * the sale, use or other dealings in this Software without prior written
 * authorization from the copyright holder(s) and author(s).
 */

/*
 * This file contains declarations for public XFree86 functions and variables,
 * and definitions of public macros.
 *
 * "public" means available to video drivers.
 */

#ifndef _XF86_H
#define _XF86_H

#include "xlibre_ptrtypes.h"
#include "xf86str.h"
#include "xf86Opt.h"
#include <X11/Xfuncproto.h>
#include <stdarg.h>
#include <X11/extensions/randr.h>

/* General parameters */
extern Bool xorgHWAccess;

extern DevPrivateKeyRec xf86ScreenKeyRec;

#define xf86ScreenKey (&xf86ScreenKeyRec)

extern ScrnInfoPtr *xf86Screens;      /* List of pointers to ScrnInfoRecs */
extern const unsigned char byte_reversed[256];

#define XF86SCRNINFO(p) xf86ScreenToScrn((p))

/* Compatibility functions for pre-input-thread drivers */
static inline _X_DEPRECATED int xf86BlockSIGIO(void) { input_lock(); return 0; }
static inline _X_DEPRECATED void xf86UnblockSIGIO(_X_UNUSED int wasset) { input_unlock(); }

/* PCI related */
#ifdef XSERVER_LIBPCIACCESS
#include <pciaccess.h>
extern Bool xf86CheckPciSlot(const struct pci_device *);
extern int xf86ClaimPciSlot(struct pci_device *, DriverPtr drvp,
                                      int chipset, GDevPtr dev, Bool active);
extern void xf86UnclaimPciSlot(struct pci_device *, GDevPtr dev);
extern Bool xf86ParsePciBusString(const char *busID, int *bus,
                                            int *device, int *func);
extern Bool xf86IsPrimaryPci(struct pci_device *pPci);
extern Bool xf86CheckPciMemBase(struct pci_device *pPci,
                                          memType base);
extern struct pci_device *xf86GetPciInfoForEntity(int entityIndex);
extern int xf86MatchPciInstances(const char *driverName,
                                           int vendorID, SymTabPtr chipsets,
                                           PciChipsets * PCIchipsets,
                                           GDevPtr * devList, int numDevs,
                                           DriverPtr drvp, int **foundEntities);
extern ScrnInfoPtr xf86ConfigPciEntity(ScrnInfoPtr pScrn,
                                                 int scrnFlag, int entityIndex,
                                                 PciChipsets * p_chip,
                                                 void *dummy, EntityProc init,
                                                 EntityProc enter,
                                                 EntityProc leave,
                                                 void *private);
#endif

/* xf86Bus.c */

extern int xf86ClaimFbSlot(DriverPtr drvp, int chipset, GDevPtr dev,
                                     Bool active);
extern int xf86ClaimNoSlot(DriverPtr drvp, int chipset, GDevPtr dev,
                                     Bool active);
extern void xf86AddEntityToScreen(ScrnInfoPtr pScrn, int entityIndex);
extern void xf86SetEntityInstanceForScreen(ScrnInfoPtr pScrn,
                                                     int entityIndex,
                                                     int instance);
extern int xf86GetNumEntityInstances(int entityIndex);
extern GDevPtr xf86GetDevFromEntity(int entityIndex, int instance);
extern EntityInfoPtr xf86GetEntityInfo(int entityIndex);

#define xf86SetLastScrnFlag(e, s) do { } while (0)

extern Bool xf86IsEntityShared(int entityIndex);
extern void xf86SetEntityShared(int entityIndex);
extern Bool xf86IsEntitySharable(int entityIndex);
extern void xf86SetEntitySharable(int entityIndex);
extern Bool xf86IsPrimInitDone(int entityIndex);
extern void xf86SetPrimInitDone(int entityIndex);
extern void xf86ClearPrimInitDone(int entityIndex);
extern int xf86AllocateEntityPrivateIndex(void);
extern DevUnion *xf86GetEntityPrivate(int entityIndex, int privIndex);

/* xf86Configure.c */
extern GDevPtr xf86AddBusDeviceToConfigure(const char *driver,
                                                     BusType bus, void *busData,
                                                     int chipset);

/* xf86Cursor.c */

extern void xf86SetViewport(ScreenPtr pScreen, int x, int y);
extern Bool xf86SwitchMode(ScreenPtr pScreen, DisplayModePtr mode);
extern void *xf86GetPointerScreenFuncs(void);
extern void xf86ReconfigureLayout(void);

/* xf86DPMS.c */

extern Bool xf86DPMSInit(ScreenPtr pScreen, DPMSSetProcPtr set,
                                   int flags);

/* xf86DGA.c */

#ifdef XFreeXDGA
extern Bool DGAInit(ScreenPtr pScreen, DGAFunctionPtr funcs,
                              DGAModePtr modes, int num);
extern Bool DGAReInitModes(ScreenPtr pScreen, DGAModePtr modes,
                                     int num);
extern xf86SetDGAModeProc xf86SetDGAMode;
#endif

/* xf86Events.c */

typedef struct _InputInfoRec *InputInfoPtr;

extern void SetTimeSinceLastInputEvent(void);
extern void *xf86AddGeneralHandler(int fd, InputHandlerProc proc,
                                               void *data);
extern int xf86RemoveGeneralHandler(void *handler);

/* xf86Helper.c */

extern void xf86AddDriver(DriverPtr driver, void *module,
                                    int flags);
extern ScrnInfoPtr xf86AllocateScreen(DriverPtr drv, int flags);
extern int xf86AllocateScrnInfoPrivateIndex(void);
extern Bool xf86SetDepthBpp(ScrnInfoPtr scrp, int depth, int bpp,
                                      int fbbpp, int depth24flags);
extern void xf86PrintDepthBpp(ScrnInfoPtr scrp);
extern Bool xf86SetWeight(ScrnInfoPtr scrp, rgb weight, rgb mask);
extern Bool xf86SetDefaultVisual(ScrnInfoPtr scrp, int visual);
extern Bool xf86SetGamma(ScrnInfoPtr scrp, Gamma newGamma);
extern void xf86SetDpi(ScrnInfoPtr pScrn, int x, int y);
extern void xf86SetBlackWhitePixels(ScreenPtr pScreen);
extern void xf86EnableDisableFBAccess(ScrnInfoPtr pScrn, Bool enable);
extern void
xf86VDrvMsgVerb(int scrnIndex, MessageType type, int verb,
                const char *format, va_list args)
_X_ATTRIBUTE_PRINTF(4, 0);
extern void
xf86DrvMsgVerb(int scrnIndex, MessageType type, int verb,
               const char *format, ...)
_X_ATTRIBUTE_PRINTF(4, 5);
extern void
xf86DrvMsg(int scrnIndex, MessageType type, const char *format, ...)
_X_ATTRIBUTE_PRINTF(3, 4);
extern void
xf86ErrorFVerb(int verb, const char *format, ...)
_X_ATTRIBUTE_PRINTF(2, 3);
extern void
xf86ErrorF(const char *format, ...)
_X_ATTRIBUTE_PRINTF(1, 2);
extern const char *
xf86TokenToString(SymTabPtr table, int token);
extern int
xf86StringToToken(SymTabPtr table, const char *string);
extern void
xf86ShowClocks(ScrnInfoPtr scrp, MessageType from);
extern void
xf86PrintChipsets(const char *drvname, const char *drvmsg, SymTabPtr chips);
extern int
xf86MatchDevice(const char *drivername, GDevPtr ** driversectlist);
extern const char *
xf86GetVisualName(int visual);
extern int
xf86GetVerbosity(void);
extern Gamma
xf86GetGamma(void);
extern Bool
xf86ServerIsExiting(void);
extern Bool
xf86ServerIsOnlyDetecting(void);
extern Bool
xf86GetAllowMouseOpenFail(void);
extern CARD32
xorgGetVersion(void);
extern CARD32
xf86GetModuleVersion(void *module);
extern void *
xf86LoadDrvSubModule(DriverPtr drv, const char *name);
extern void *
xf86LoadSubModule(ScrnInfoPtr pScrn, const char *name);
extern void *
xf86LoadOneModule(const char *name, void *optlist);
extern void
xf86UnloadSubModule(void *mod);
extern Bool
xf86LoaderCheckSymbol(const char *name);
extern void
xf86SetBackingStore(ScreenPtr pScreen);
extern void
xf86SetSilkenMouse(ScreenPtr pScreen);
extern ScrnInfoPtr
xf86ConfigFbEntity(ScrnInfoPtr pScrn, int scrnFlag,
                   int entityIndex, EntityProc init,
                   EntityProc enter, EntityProc leave, void *private);

extern Bool
xf86IsUnblank(int mode);

/* xf86Init.c */

extern PixmapFormatPtr
xf86GetPixFormat(ScrnInfoPtr pScrn, int depth);
extern int
xf86GetBppFromDepth(ScrnInfoPtr pScrn, int depth);

/* xf86Mode.c */

extern ModeStatus
xf86CheckModeForMonitor(DisplayModePtr mode, MonPtr monitor);
extern int
xf86ValidateModes(ScrnInfoPtr scrp, DisplayModePtr availModes,
                  const char **modeNames, ClockRangePtr clockRanges,
                  int *linePitches, int minPitch, int maxPitch,
                  int minHeight, int maxHeight, int pitchInc,
                  int virtualX, int virtualY, int apertureSize,
                  LookupModeFlags strategy);
extern void
xf86DeleteMode(DisplayModePtr * modeList, DisplayModePtr mode);
extern void
xf86PruneDriverModes(ScrnInfoPtr scrp);
extern void
xf86SetCrtcForModes(ScrnInfoPtr scrp, int adjustFlags);
extern void
xf86PrintModes(ScrnInfoPtr scrp);

/* xf86Option.c */

extern void
xf86CollectOptions(ScrnInfoPtr pScrn, XF86OptionPtr extraOpts);

/* convert ScreenPtr to ScrnInfoPtr */
extern ScrnInfoPtr xf86ScreenToScrn(ScreenPtr pScreen);
/* convert ScrnInfoPtr to ScreenPtr */
extern ScreenPtr xf86ScrnToScreen(ScrnInfoPtr pScrn);

#define XF86_HAS_SCRN_CONV 1 /* define for drivers to use in api compat */

#define XF86_SCRN_INTERFACE 1 /* define for drivers to use in api compat */

/* flags passed to xf86 allocate screen */
#define XF86_ALLOCATE_GPU_SCREEN 1

/* only for backwards (source) compatibility */
#define xf86MsgVerb LogMessageVerb
#define xf86Msg(type, ...) LogMessageVerb((type), 1, __VA_ARGS__)

/*
 * retrieve file descriptor to opened console device.
 * only for some legacy keyboard drivers (xf86-input-keyboard)
 */
int xf86GetConsoleFd(void);

#endif                          /* _XF86_H */
