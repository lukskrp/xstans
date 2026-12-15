#ifndef _glxext_h_
#define _glxext_h_

/*
 * SGI FREE SOFTWARE LICENSE B (Version 2.0, Sept. 18, 2008)
 * Copyright (C) 1991-2000 Silicon Graphics, Inc. All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice including the dates of first publication and
 * either this permission notice or a reference to
 * http://oss.sgi.com/projects/FreeB/
 * shall be included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * SILICON GRAPHICS, INC. BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
 * OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Except as contained in this notice, the name of Silicon Graphics, Inc.
 * shall not be used in advertising or otherwise to promote the sale, use or
 * other dealings in this Software without prior written authorization from
 * Silicon Graphics, Inc.
 */
#include <GL/gl.h>
#include <X11/Xdefs.h>

/* doing #include <GL/glx.h> & #include <GL/glxext.h> could cause problems
 * with overlapping definitions, so let's use the easy way
 */
#ifndef GLX_RGBA_FLOAT_BIT_ARB
#define GLX_RGBA_FLOAT_BIT_ARB             0x00000004
#endif
#ifndef GLX_RGBA_FLOAT_TYPE_ARB
#define GLX_RGBA_FLOAT_TYPE_ARB            0x20B9
#endif
#ifndef GLX_RGBA_UNSIGNED_FLOAT_BIT_EXT
#define GLX_RGBA_UNSIGNED_FLOAT_BIT_EXT    0x00000008
#endif
#ifndef GLX_RGBA_UNSIGNED_FLOAT_TYPE_EXT
#define GLX_RGBA_UNSIGNED_FLOAT_TYPE_EXT   0x20B1
#endif
#ifndef GLX_CONTEXT_RELEASE_BEHAVIOR_ARB
#define GLX_CONTEXT_RELEASE_BEHAVIOR_ARB   0x2097
#define GLX_CONTEXT_RELEASE_BEHAVIOR_NONE_ARB 0
#define GLX_CONTEXT_RELEASE_BEHAVIOR_FLUSH_ARB 0x2098
#endif

extern void __glXFlushContextCache(void);

extern Bool __glXAddContext(__GLXcontext * cx);
extern void __glXErrorCallBack(GLenum code);
extern void __glXClearErrorOccured(void);
extern GLboolean __glXErrorOccured(void);

extern const char GLServerVersion[];

typedef int (*__GLXdispatchDirectProcPtr)(__GLXclientState * cl, GLbyte * pc);

/* Direct-only GLX control dispatch entry points (Phase 10 Wave 10A). */
extern int __glXDisp_CreateContext(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_DestroyContext(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_MakeCurrent(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_IsDirect(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_QueryVersion(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_WaitGL(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_WaitX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_SwapBuffers(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateGLXPixmap(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_GetVisualConfigs(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_DestroyGLXPixmap(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_VendorPrivate(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_VendorPrivateWithReply(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_QueryExtensionsString(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_QueryServerString(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_ClientInfo(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_GetFBConfigs(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreatePixmap(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_DestroyPixmap(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateNewContext(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_QueryContext(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_MakeContextCurrent(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreatePbuffer(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_DestroyPbuffer(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_GetDrawableAttributes(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_ChangeDrawableAttributes(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateWindow(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_DestroyWindow(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_SetClientInfoARB(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateContextAttribsARB(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_SetClientInfo2ARB(__GLXclientState * cl, GLbyte * pc);

/* Direct-only GLX VendorPrivate control entry points */
extern int __glXDisp_QueryContextInfoEXT(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_BindTexImageEXT(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_ReleaseTexImageEXT(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CopySubBufferMESA(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_MakeCurrentReadSGI(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_GetFBConfigsSGIX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateContextWithConfigSGIX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateGLXPixmapWithConfigSGIX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_CreateGLXPbufferSGIX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_DestroyGLXPbufferSGIX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_ChangeDrawableAttributesSGIX(__GLXclientState * cl, GLbyte * pc);
extern int __glXDisp_GetDrawableAttributesSGIX(__GLXclientState * cl, GLbyte * pc);

#ifndef X_GLXvop_CopySubBufferMESA
#define X_GLXvop_CopySubBufferMESA 5154
#endif

extern __GLXdispatchDirectProcPtr __glXLookupDirectOpcode(CARD8 opcode);
extern __GLXdispatchDirectProcPtr __glXLookupDirectVendorPriv(CARD32 vendorCode);

extern int
xorgGlxMakeCurrent(ClientPtr client, GLXContextTag tag, XID drawId, XID readId,
                   XID contextId, GLXContextTag newContextTag);

#endif                          /* _glxext_h_ */
