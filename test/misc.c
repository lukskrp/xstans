/**
 * Copyright © 2011 Red Hat, Inc.
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a
 *  copy of this software and associated documentation files (the "Software"),
 *  to deal in the Software without restriction, including without limitation
 *  the rights to use, copy, modify, merge, publish, distribute, sublicense,
 *  and/or sell copies of the Software, and to permit persons to whom the
 *  Software is furnished to do so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice (including the next
 *  paragraph) shall be included in all copies or substantial portions of the
 *  Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 *  THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 *  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *  DEALINGS IN THE SOFTWARE.
 */

/* Test relies on assert() */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stdint.h>

#include "dix/input_priv.h"
#include "dix/screenint_priv.h"
#include "include/misc.h"
#include "os/fmt.h"

#include "scrnintstr.h"
#include "dix.h"
#include "dixstruct.h"
#include "tests-common.h"

static void
dix_version_compare(void)
{
    int rc;

    rc = version_compare(0, 0, 1, 0);
    assert(rc < 0);
    rc = version_compare(1, 0, 0, 0);
    assert(rc > 0);
    rc = version_compare(0, 0, 0, 0);
    assert(rc == 0);
    rc = version_compare(1, 0, 1, 0);
    assert(rc == 0);
    rc = version_compare(1, 0, 0, 9);
    assert(rc > 0);
    rc = version_compare(0, 9, 1, 0);
    assert(rc < 0);
    rc = version_compare(1, 0, 1, 9);
    assert(rc < 0);
    rc = version_compare(1, 9, 1, 0);
    assert(rc > 0);
    rc = version_compare(2, 0, 1, 9);
    assert(rc > 0);
    rc = version_compare(1, 9, 2, 0);
    assert(rc < 0);
}

static inline void set_screen(unsigned int idx, short x, short y, short w, short h)
{
    ScreenPtr pScreen = dixGetScreenPtr(idx);
    pScreen->x = x;
    pScreen->y = y;
    pScreen->width = w;
    pScreen->height = h;
}

static void
dix_update_desktop_dimensions(void)
{
    int i;
    ScreenRec screens[MAXSCREENS];

    for (i = 0; i < MAXSCREENS; i++)
        screenInfo.screens[i] = &screens[i];

    short x = 0;
    short y = 0;
    short w = 10;
    short h = 5;
    short w2 = 35;
    short h2 = 25;

#define assert_dimensions(_x, _y, _w, _h) \
    update_desktop_dimensions();          \
    assert(screenInfo.x == (_x));         \
    assert(screenInfo.y == (_y));         \
    assert(screenInfo.width == (_w));     \
    assert(screenInfo.height == (_h));

    /* single screen */
    screenInfo.numScreens = 1;
    set_screen(0, x, y, w, h);
    assert_dimensions(x, y, w, h);

    /* dualhead rightof */
    screenInfo.numScreens = 2;
    set_screen(1, w, 0, w2, h2);
    assert_dimensions(x, y, w + w2, h2);

    /* dualhead belowof */
    screenInfo.numScreens = 2;
    set_screen(1, 0, h, w2, h2);
    assert_dimensions(x, y, w2, h + h2);

    /* triplehead L shape */
    screenInfo.numScreens = 3;
    set_screen(1, 0, h, w2, h2);
    set_screen(2, w2, h2, w, h);
    assert_dimensions(x, y, w + w2, h + h2);

    /* quadhead 2x2 */
    screenInfo.numScreens = 4;
    set_screen(1, 0, h, w, h);
    set_screen(2, w, h, w, h2);
    set_screen(3, w, 0, w2, h);
    assert_dimensions(x, y, w + w2, h + h2);

    /* quadhead horiz line */
    screenInfo.numScreens = 4;
    set_screen(1, w, 0, w, h);
    set_screen(2, 2 * w, 0, w, h);
    set_screen(3, 3 * w, 0, w, h);
    assert_dimensions(x, y, 4 * w, h);

    /* quadhead vert line */
    screenInfo.numScreens = 4;
    set_screen(1, 0, h, w, h);
    set_screen(2, 0, 2 * h, w, h);
    set_screen(3, 0, 3 * h, w, h);
    assert_dimensions(x, y, w, 4 * h);

    /* x overlap */
    screenInfo.numScreens = 2;
    set_screen(0, 0, 0, w2, h2);
    set_screen(1, w, 0, w2, h2);
    assert_dimensions(x, y, w2 + w, h2);

    /* y overlap */
    screenInfo.numScreens = 2;
    set_screen(0, 0, 0, w2, h2);
    set_screen(1, 0, h, w2, h2);
    assert_dimensions(x, y, w2, h2 + h);

    /* negative origin */
    screenInfo.numScreens = 1;
    set_screen(0, -w2, -h2, w, h);
    assert_dimensions(-w2, -h2, w, h);

    /* dualhead negative origin, overlap */
    screenInfo.numScreens = 2;
    set_screen(0, -w2, -h2, w2, h2);
    set_screen(1, -w, -h, w, h);
    assert_dimensions(-w2, -h2, w2, h2);
}

static int
dix_request_fixed_size_overflow(ClientRec *client)
{
    xReq req = { 0 };

    client->req_len = req.length = 1;
    REQUEST_FIXED_SIZE(req, 4096);
    return Success;
}

static int
dix_request_fixed_size_match(ClientRec *client)
{
    xReq req = { 0 };

    client->req_len = req.length = 9;
    REQUEST_FIXED_SIZE(req, 30);
    return Success;
}

static void
dix_request_size_checks(void)
{
    ClientRec client = { 0 };
    int rc;

    rc = dix_request_fixed_size_overflow(&client);
    assert(rc == BadLength);

    rc = dix_request_fixed_size_match(&client);
    assert(rc == Success);
}

static void
bswap_test(void)
{
    const uint16_t test_16 = 0xaabb;
    const uint16_t expect_16 = 0xbbaa;
    const uint32_t test_32 = 0xaabbccdd;
    const uint32_t expect_32 = 0xddccbbaa;
    const uint64_t test_64 = 0x11223344aabbccddull;
    const uint64_t expect_64 = 0xddccbbaa44332211ull;
    uint16_t result_16;
    uint32_t result_32;
    uint64_t result_64;

    assert(bswap_16(test_16) == expect_16);
    assert(bswap_32(test_32) == expect_32);
    assert(bswap_64(test_64) == expect_64);

    result_16 = test_16;
    swaps(&result_16);
    assert(result_16 == expect_16);

    result_32 = test_32;
    swapl(&result_32);
    assert(result_32 == expect_32);

    result_64 = test_64;
    swapll(&result_64);
    assert(result_64 == expect_64);
}

static void
xstans_dispatch_table_test(void)
{
    xstans_request_proc_t copy[256];
    ClientRec client = { 0 };
    xReq noop_req = {
        .reqType = X_NoOperation,
        .length = 1,
    };

    /* CoreProcVector covers opcodes 0..127 and is read-only (.data.rel.ro) */
    assert(CoreProcVector[0] == ProcBadRequest);
    assert(dixGetRequestProc(0) == ProcBadRequest);
    assert(dixGetRequestProc(X_NoOperation) == CoreProcVector[X_NoOperation]);
    assert(dixGetRequestProc(X_NoOperation) != ProcBadRequest);

    /* Unregistered extension opcode falls back to ProcBadRequest */
    assert(dixGetRequestProc(255) == ProcBadRequest);

    /* dixCopyRequestVector mirrors CoreProcVector and fills empty extensions */
    dixCopyRequestVector(copy);
    for (unsigned int i = 0; i < 128; i++)
        assert(copy[i] == CoreProcVector[i]);
    assert(copy[255] == ProcBadRequest);

    /* dixDispatchRequest dispatches via CoreProcVector when requestVector == NULL */
    client.requestVector = NULL;
    client.requestBuffer = &noop_req;
    client.req_len = 1;
    client.majorOp = X_NoOperation;
    assert(dixDispatchRequest(&client) == Success);

    client.majorOp = 0;
    assert(dixDispatchRequest(&client) == BadRequest);

    client.majorOp = 255;
    assert(dixDispatchRequest(&client) == BadRequest);
}

#ifdef GLXEXT
/* Extern declarations avoid pulling private GLX headers into dix unit tests. */
extern void *__glXLookupDirectOpcode(CARD8 opcode);
extern void *__glXLookupDirectVendorPriv(CARD32 vendorCode);
#endif

static void
xstans_glx_direct_only_dispatch_test(void)
{
#ifdef GLXEXT
    /* Legacy Indirect GLX opcodes must resolve to NULL (BadRequest). */
    assert(__glXLookupDirectOpcode(0) == NULL);
    assert(__glXLookupDirectOpcode(1) == NULL);   /* X_GLXRender */
    assert(__glXLookupDirectOpcode(2) == NULL);   /* X_GLXRenderLarge */
    assert(__glXLookupDirectOpcode(10) == NULL);  /* X_GLXCopyContext */
    assert(__glXLookupDirectOpcode(12) == NULL);  /* X_GLXUseXFont */
    for (unsigned op = 36; op <= 255; op++)
        assert(__glXLookupDirectOpcode((CARD8) op) == NULL);

    /* Direct GLX / GLXVND control opcodes must resolve non-NULL. */
    static const CARD8 direct_ops[] = {
        3, 4, 5, 6, 7, 8, 9, 11, 13, 14, 15, 16, 17, 18, 19, 20,
        21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
    };
    for (size_t i = 0; i < sizeof(direct_ops); i++)
        assert(__glXLookupDirectOpcode(direct_ops[i]) != NULL);

    /* Direct VendorPrivate control codes resolve non-NULL; indirect codes NULL. */
    static const CARD32 direct_vops[] = {
        1024, 1330, 1331, 5154, 65537, 65540, 65541, 65542, 65543, 65544, 65545, 65546,
    };
    for (size_t i = 0; i < sizeof(direct_vops) / sizeof(direct_vops[0]); i++)
        assert(__glXLookupDirectVendorPriv(direct_vops[i]) != NULL);

    assert(__glXLookupDirectVendorPriv(4117) == NULL);   /* BindTexture indirect */
    assert(__glXLookupDirectVendorPriv(65536) == NULL);  /* SwapIntervalSGI indirect */
    assert(__glXLookupDirectVendorPriv(99999) == NULL);
#endif
}

const testfunc_t*
misc_test(void)
{
    static const testfunc_t testfuncs[] = {
        dix_version_compare,
        dix_update_desktop_dimensions,
        dix_request_size_checks,
        bswap_test,
        xstans_dispatch_table_test,
        xstans_glx_direct_only_dispatch_test,
        NULL,
    };
    return testfuncs;
}
