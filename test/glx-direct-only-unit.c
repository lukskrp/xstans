/* SPDX-License-Identifier: MIT
 *
 * Live protocol verification for Phase 10 Wave 10A:
 *   - Direct-only GLX / GLXVND control queries succeed (GLXQueryVersion,
 *     GLXQueryServerString, GLXGetFBConfigs).
 *   - Legacy Indirect GLX (GLXCreateContext isDirect=0, GLXRender) fails closed
 *     (BadValue / BadRequest) without crashing the server.
 *   - Superseded extensions DOUBLE-BUFFER (DBE) and NAMESPACE are absent.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void
write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        assert(n > 0);
        p += (size_t) n;
        len -= (size_t) n;
    }
}

static void
read_all(int fd, void *buf, size_t len)
{
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = read(fd, p, len);
        assert(n > 0);
        p += (size_t) n;
        len -= (size_t) n;
    }
}

static int
connect_display(void)
{
    const char *disp = getenv("DISPLAY");
    assert(disp != NULL && disp[0] == ':');
    int dnum = atoi(disp + 1);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/.X11-unix/X%d", dnum);
    assert(connect(fd, (struct sockaddr *) &addr, sizeof(addr)) == 0);
    return fd;
}

static void
x11_handshake(int fd, uint32_t *out_rid_base, uint32_t *out_root_visual)
{
    uint16_t endian_test = 1;
    uint8_t byte_order = (*(uint8_t *) &endian_test) ? 'l' : 'B';
    struct {
        uint8_t  byteOrder;
        uint8_t  pad0;
        uint16_t majorVersion;
        uint16_t minorVersion;
        uint16_t nbytesAuthProto;
        uint16_t nbytesAuthString;
        uint16_t pad1;
    } prefix = { byte_order, 0, 11, 0, 0, 0, 0 };
    write_all(fd, &prefix, sizeof(prefix));

    uint8_t hdr[8];
    read_all(fd, hdr, sizeof(hdr));
    assert(hdr[0] == 1);

    uint16_t extra_words = 0;
    memcpy(&extra_words, hdr + 6, 2);
    size_t extra_bytes = (size_t) extra_words * 4u;
    uint8_t *body = malloc(extra_bytes);
    assert(body != NULL);
    read_all(fd, body, extra_bytes);

    uint32_t rid_base = 0;
    uint16_t vendor_len = 0;
    uint8_t num_formats = 0;
    memcpy(&rid_base, body + 4, 4);
    memcpy(&vendor_len, body + 16, 2);
    num_formats = body[21];

    size_t vendor_padded = ((size_t) vendor_len + 3u) & ~3u;
    size_t screen_off = 32u + vendor_padded + (size_t) num_formats * 8u;
    assert(screen_off + 36u <= extra_bytes);

    uint32_t root_visual = 0;
    memcpy(&root_visual, body + screen_off + 32u, 4);
    free(body);

    *out_rid_base = rid_base;
    *out_root_visual = root_visual;
}

static bool
query_extension(int fd, const char *name, uint8_t *out_opcode)
{
    uint16_t nlen = (uint16_t) strlen(name);
    uint16_t pad = (uint16_t) ((4u - (nlen % 4u)) % 4u);
    uint16_t words = (uint16_t) (2u + (nlen + pad) / 4u);

    uint8_t req[64];
    memset(req, 0, sizeof(req));
    req[0] = 98; /* X_QueryExtension */
    memcpy(req + 2, &words, 2);
    memcpy(req + 4, &nlen, 2);
    memcpy(req + 8, name, nlen);
    write_all(fd, req, (size_t) words * 4u);

    uint8_t rep[32];
    read_all(fd, rep, 32);
    assert(rep[0] == 1);
    if (!rep[8])
        return false;
    if (out_opcode)
        *out_opcode = rep[9];
    return true;
}

static void
drain_extra(int fd, uint32_t extra_words)
{
    uint8_t buf[256];
    size_t rem = (size_t) extra_words * 4u;
    while (rem > 0) {
        size_t chunk = rem > sizeof(buf) ? sizeof(buf) : rem;
        read_all(fd, buf, chunk);
        rem -= chunk;
    }
}

static void
assert_glx_query_version(int fd, uint8_t glx_op)
{
    struct {
        uint8_t  reqType;
        uint8_t  glxCode;
        uint16_t length;
        uint32_t major;
        uint32_t minor;
    } req = { glx_op, 7 /* X_GLXQueryVersion */, 3, 1, 4 };
    write_all(fd, &req, sizeof(req));

    uint8_t rep[32];
    read_all(fd, rep, 32);
    assert(rep[0] == 1);
    uint32_t maj = 0, min = 0;
    memcpy(&maj, rep + 8, 4);
    memcpy(&min, rep + 12, 4);
    assert(maj == 1 && min >= 4);
}

int
main(void)
{
    int fd = connect_display();
    uint32_t rid_base = 0, root_visual = 0;
    x11_handshake(fd, &rid_base, &root_visual);

    /* 1. Superseded extensions DBE and NAMESPACE must be gone. */
    assert(!query_extension(fd, "DOUBLE-BUFFER", NULL));
    assert(!query_extension(fd, "NAMESPACE", NULL));

    /* 2. If a GL provider (e.g., glamor_egl) is active, verify live GLX wire behavior. */
    uint8_t glx_op = 0;
    if (!query_extension(fd, "GLX", &glx_op)) {
        close(fd);
        fprintf(stderr, "glx-direct-only-unit: DBE + NAMESPACE absent (no headless GL provider) PASS\n");
        return 0;
    }
    assert_glx_query_version(fd, glx_op);

    /* 3. GLXQueryServerString(screen=0, GLX_VENDOR=1) succeeds. */
    {
        struct {
            uint8_t  reqType;
            uint8_t  glxCode;
            uint16_t length;
            uint32_t screen;
            uint32_t name;
        } req = { glx_op, 19 /* X_GLXQueryServerString */, 3, 0, 1 };
        write_all(fd, &req, sizeof(req));

        uint8_t rep[32];
        read_all(fd, rep, 32);
        assert(rep[0] == 1);
        uint32_t extra = 0;
        memcpy(&extra, rep + 4, 4);
        drain_extra(fd, extra);
    }

    /* 4. GLXGetFBConfigs(screen=0) succeeds with >0 configs. */
    {
        struct {
            uint8_t  reqType;
            uint8_t  glxCode;
            uint16_t length;
            uint32_t screen;
        } req = { glx_op, 21 /* X_GLXGetFBConfigs */, 2, 0 };
        write_all(fd, &req, sizeof(req));

        uint8_t rep[32];
        read_all(fd, rep, 32);
        assert(rep[0] == 1);
        uint32_t extra = 0, ncfg = 0;
        memcpy(&extra, rep + 4, 4);
        memcpy(&ncfg, rep + 8, 4);
        assert(ncfg > 0);
        drain_extra(fd, extra);
    }

    /* 5. Legacy Indirect GLXCreateContext(isDirect=0) must fail closed (BadValue=2). */
    {
        struct {
            uint8_t  reqType;
            uint8_t  glxCode;
            uint16_t length;
            uint32_t context;
            uint32_t visual;
            uint32_t screen;
            uint32_t shareList;
            uint8_t  isDirect;
            uint8_t  pad[3];
        } req = { glx_op, 3 /* X_GLXCreateContext */, 6, rid_base + 1u, root_visual, 0, 0, 0, {0, 0, 0} };
        write_all(fd, &req, sizeof(req));

        uint8_t err[32];
        read_all(fd, err, 32);
        assert(err[0] == 0); /* X_Error */
        assert(err[1] == 2); /* BadValue */
    }

    /* 6. Legacy Indirect GLXRender(opcode=1) must fail closed (BadRequest=1). */
    {
        struct {
            uint8_t  reqType;
            uint8_t  glxCode;
            uint16_t length;
            uint32_t contextTag;
        } req = { glx_op, 1 /* X_GLXRender */, 2, 0 };
        write_all(fd, &req, sizeof(req));

        uint8_t err[32];
        read_all(fd, err, 32);
        assert(err[0] == 0); /* X_Error */
        assert(err[1] == 1); /* BadRequest */
    }

    /* 7. Server remains healthy after rejected indirect GLX calls. */
    assert_glx_query_version(fd, glx_op);

    close(fd);
    fprintf(stderr, "glx-direct-only-unit: direct GLX OK, indirect GLX + DBE + NAMESPACE rejected PASS\n");
    return 0;
}
