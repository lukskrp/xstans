#ifndef _MICMAP_H_
#define _MICMAP_H_

#include <X11/X.h>
#include <X11/Xdefs.h>
#include <X11/Xfuncproto.h>

#include "colormap.h"
#include "privates.h"
#include "screenint.h"

extern DevPrivateKeyRec micmapScrPrivateKeyRec;

#define micmapScrPrivateKey (&micmapScrPrivateKeyRec)

extern int miListInstalledColormaps(ScreenPtr pScreen,
                                              Colormap * pmaps);
extern void miInstallColormap(ColormapPtr pmap);
extern void miUninstallColormap(ColormapPtr pmap);

extern void miResolveColor(unsigned short *, unsigned short *,
                                     unsigned short *, VisualPtr);
extern Bool miInitializeColormap(ColormapPtr);
extern Bool miCreateDefColormap(ScreenPtr);
extern void miClearVisualTypes(void);
extern Bool miSetVisualTypes(int, int, int, int);
extern Bool miSetPixmapDepths(void);
extern Bool miSetVisualTypesAndMasks(int depth, int visuals,
                                               int bitsPerRGB, int preferredCVC,
                                               Pixel redMask, Pixel greenMask,
                                               Pixel blueMask);
extern int miGetDefaultVisualMask(int);
extern Bool miInitVisuals(VisualPtr *, DepthPtr *, int *, int *,
                                    int *, VisualID *, unsigned long, int, int);

#define MAX_PSEUDO_DEPTH	10

#define StaticColorMask	(1 << StaticColor)
#define PseudoColorMask	(1 << PseudoColor)
#define TrueColorMask	(1 << TrueColor)
#define DirectColorMask	(1 << DirectColor)

#endif                          /* _MICMAP_H_ */
