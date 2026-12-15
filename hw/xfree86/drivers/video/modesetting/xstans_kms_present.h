/* SPDX-License-Identifier: MIT
 *
 * Live modesetting Atomic KMS Native Presenter (ADR-005 / ADR-006, Wave 7C).
 */
#ifndef XSTANS_KMS_PRESENT_H
#define XSTANS_KMS_PRESENT_H

#include "scrnintstr.h"

struct _modesettingRec;
typedef struct xstans_kms_present xstans_kms_present_t;

void xstans_kms_present_init(ScreenPtr pScreen, struct _modesettingRec *ms);
void xstans_kms_present_fini(struct _modesettingRec *ms);
void xstans_kms_present_sync_crtcs(struct _modesettingRec *ms);
void xstans_kms_present_block_handler(ScreenPtr pScreen,
                                      struct _modesettingRec *ms,
                                      void *timeout);
Bool xstans_kms_present_uses_sw_scene(struct _modesettingRec *ms);

#endif /* XSTANS_KMS_PRESENT_H */
