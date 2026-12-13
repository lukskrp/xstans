/* xstans: PanoramiX/Xinerama removed in Phase 1 Wave 1C.
 * Compile-time-constant stubs remain temporarily so GCC/Clang dead-code-eliminate
 * legacy DIX branches until Phase 2 cleans dix/ and Xext/.
 */
#ifndef _XSERVER_PANORAMIX_PRIV_H_
#define _XSERVER_PANORAMIX_PRIV_H_

#include <stdbool.h>

static inline bool PanoramiXIsEnabled(void) { return false; }
static inline bool PanoramiXIsDisabled(void) { return true; }

#endif /* _XSERVER_PANORAMIX_PRIV_H_ */
