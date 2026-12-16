/* SPDX-License-Identifier: MIT
 *
 * Glamor RGBA16F Linear HDR/SDR Scene Renderer for xstans native compositor
 * (ADR-005 / ADR-006, Phase 7 Wave 7C).
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <gbm.h>
#include <xf86drmMode.h>

#include <X11/Xatom.h>

#include "dix.h"
#include "dixstruct.h"
#include "dix/property_priv.h"
#include "propertyst.h"
#include "windowstr.h"
#include "glamor.h"
#include "glamor_egl.h"
#include "glamor_priv.h"
#include "glamor_color.h"
#include "glamor_xstans_scene.h"
#include "xstans/buffer.h"
#include "xstans/server.h"

#define GLAMOR_XSTANS_SHADER_CACHE_SIZE 32u
#define GLAMOR_XSTANS_RING_SLOTS        3u

typedef struct {
    bool                 in_use;
    bool                 is_passthrough;
    bool                 is_gles;
    xstans_primaries_t   src_primaries;
    xstans_transfer_t    src_transfer;
    xstans_primaries_t   dst_primaries;
    xstans_transfer_t    dst_transfer;
    xstans_tonemap_t     tonemap;
    GLuint               program;
    GLint                attr_pos;
    GLint                attr_texcoord;
    GLint                uni_tex;
    GLint                uni_alpha;
    GLint                uni_opaque;
} shader_cache_entry_t;

typedef struct {
    struct gbm_bo *bo;
    EGLImageKHR    egl_image;
    GLuint         tex;
    GLuint         fbo;
    uint32_t       fb_id;
    uint32_t       width;
    uint32_t       height;
    uint32_t       fourcc;
} scanout_slot_t;

typedef struct {
    scanout_slot_t slots[GLAMOR_XSTANS_RING_SLOTS];
    size_t         next_slot;
    uint32_t       active_fb_id;
    uint32_t       pending_fb_id;
    GLuint         linear_fbo;
    GLuint         linear_tex;
    uint32_t       linear_width;
    uint32_t       linear_height;
} crtc_render_target_t;

struct glamor_xstans_scene_ctx {
    ScreenPtr             screen;
    struct gbm_device    *gbm;
    int                   drm_fd;
    bool                  is_gles;
    bool                  has_rgba16f;
    bool                  has_samplers;
    GLuint                vao;
    GLuint                vbo;
    GLuint                sampler_nearest;
    GLuint                sampler_linear;
    shader_cache_entry_t  shaders[GLAMOR_XSTANS_SHADER_CACHE_SIZE];
    crtc_render_target_t  crtcs[XSTANS_MAX_CRTCS];
};

static uint32_t
xstans_fourcc_to_gbm(uint32_t fourcc)
{
    switch (fourcc) {
    case XSTANS_FORMAT_XRGB2101010:
        return GBM_FORMAT_XRGB2101010;
    case XSTANS_FORMAT_ABGR16161616F:
#ifdef GBM_FORMAT_ABGR16161616F
        return GBM_FORMAT_ABGR16161616F;
#else
        return DRM_FORMAT_ABGR16161616F;
#endif
    case XSTANS_FORMAT_XRGB8888:
    default:
        return GBM_FORMAT_XRGB8888;
    }
}

static GLuint
compile_stage(GLenum stage, const char *src)
{
    GLuint sh = glCreateShader(stage);
    if (!sh)
        return 0;
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint
compile_passthrough_program(bool is_gles)
{
    bool legacy_gl = !is_gles && (epoxy_gl_version() < 33);
    const char *vs_src = is_gles
        ? "#version 300 es\n"
          "precision highp float;\n"
          "in vec2 a_pos;\n"
          "in vec2 a_texcoord;\n"
          "out vec2 v_texcoord;\n"
          "void main() {\n"
          "    v_texcoord = a_texcoord;\n"
          "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
          "}\n"
        : legacy_gl
        ? "#version 140\n"
          "in vec2 a_pos;\n"
          "in vec2 a_texcoord;\n"
          "out vec2 v_texcoord;\n"
          "void main() {\n"
          "    v_texcoord = a_texcoord;\n"
          "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
          "}\n"
        : "#version 330 core\n"
          "in vec2 a_pos;\n"
          "in vec2 a_texcoord;\n"
          "out vec2 v_texcoord;\n"
          "void main() {\n"
          "    v_texcoord = a_texcoord;\n"
          "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
          "}\n";

    const char *fs_src = is_gles
        ? "#version 300 es\n"
          "precision highp float;\n"
          "in vec2 v_texcoord;\n"
          "out vec4 frag_color;\n"
          "uniform sampler2D u_tex;\n"
          "uniform float u_alpha;\n"
          "uniform float u_opaque;\n"
          "void main() {\n"
          "    vec4 c = texture(u_tex, v_texcoord);\n"
          "    float a = mix(c.a, 1.0, u_opaque) * u_alpha;\n"
          "    frag_color = vec4(c.rgb * u_alpha, a);\n"
          "}\n"
        : legacy_gl
        ? "#version 140\n"
          "in vec2 v_texcoord;\n"
          "out vec4 frag_color;\n"
          "uniform sampler2D u_tex;\n"
          "uniform float u_alpha;\n"
          "uniform float u_opaque;\n"
          "void main() {\n"
          "    vec4 c = texture(u_tex, v_texcoord);\n"
          "    float a = mix(c.a, 1.0, u_opaque) * u_alpha;\n"
          "    frag_color = vec4(c.rgb * u_alpha, a);\n"
          "}\n"
        : "#version 330 core\n"
          "in vec2 v_texcoord;\n"
          "out vec4 frag_color;\n"
          "uniform sampler2D u_tex;\n"
          "uniform float u_alpha;\n"
          "uniform float u_opaque;\n"
          "void main() {\n"
          "    vec4 c = texture(u_tex, v_texcoord);\n"
          "    float a = mix(c.a, 1.0, u_opaque) * u_alpha;\n"
          "    frag_color = vec4(c.rgb * u_alpha, a);\n"
          "}\n";

    GLuint vs = compile_stage(GL_VERTEX_SHADER, vs_src);
    if (!vs)
        return 0;
    GLuint fs = compile_stage(GL_FRAGMENT_SHADER, fs_src);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static shader_cache_entry_t *
get_cached_shader(glamor_xstans_scene_ctx_t *ctx,
                  bool is_passthrough,
                  const xstans_color_state_t *src,
                  const xstans_color_state_t *dst)
{
    xstans_color_state_t s = src ? *src : xstans_color_state_srgb();
    xstans_color_state_t d = dst ? *dst : xstans_color_state_srgb();

    shader_cache_entry_t *free_slot = NULL;
    for (size_t i = 0; i < GLAMOR_XSTANS_SHADER_CACHE_SIZE; i++) {
        shader_cache_entry_t *e = &ctx->shaders[i];
        if (!e->in_use) {
            if (!free_slot)
                free_slot = e;
            continue;
        }
        if (e->is_passthrough != is_passthrough || e->is_gles != ctx->is_gles)
            continue;
        if (is_passthrough)
            return e;
        if (e->src_primaries == s.primaries &&
            e->src_transfer == s.transfer &&
            e->dst_primaries == d.primaries &&
            e->dst_transfer == d.transfer &&
            e->tonemap == d.tonemap) {
            return e;
        }
    }

    if (!free_slot) {
        /* Evict slot 0 if cache fills up */
        free_slot = &ctx->shaders[0];
        if (free_slot->program)
            glDeleteProgram(free_slot->program);
        memset(free_slot, 0, sizeof(*free_slot));
    }

    GLuint prog = is_passthrough
        ? compile_passthrough_program(ctx->is_gles)
        : glamor_color_compile_program(&s, &d, ctx->is_gles);
    if (!prog)
        return NULL;

    free_slot->in_use = true;
    free_slot->is_passthrough = is_passthrough;
    free_slot->is_gles = ctx->is_gles;
    free_slot->src_primaries = s.primaries;
    free_slot->src_transfer = s.transfer;
    free_slot->dst_primaries = d.primaries;
    free_slot->dst_transfer = d.transfer;
    free_slot->tonemap = d.tonemap;
    free_slot->program = prog;
    free_slot->attr_pos = glGetAttribLocation(prog, "a_pos");
    free_slot->attr_texcoord = glGetAttribLocation(prog, "a_texcoord");
    free_slot->uni_tex = glGetUniformLocation(prog, "u_tex");
    free_slot->uni_alpha = glGetUniformLocation(prog, "u_alpha");
    free_slot->uni_opaque = glGetUniformLocation(prog, "u_opaque");
    return free_slot;
}

static void
destroy_scanout_slot(glamor_xstans_scene_ctx_t *ctx, scanout_slot_t *slot)
{
    if (!slot)
        return;
    if (slot->fbo) {
        glDeleteFramebuffers(1, &slot->fbo);
        slot->fbo = 0;
    }
    if (slot->tex) {
        glDeleteTextures(1, &slot->tex);
        slot->tex = 0;
    }
    if (slot->egl_image != EGL_NO_IMAGE_KHR) {
        EGLDisplay dpy = eglGetCurrentDisplay();
        if (dpy != EGL_NO_DISPLAY)
            eglDestroyImageKHR(dpy, slot->egl_image);
        slot->egl_image = EGL_NO_IMAGE_KHR;
    }
    if (slot->fb_id && ctx->drm_fd >= 0) {
        drmModeRmFB(ctx->drm_fd, slot->fb_id);
        slot->fb_id = 0;
    }
    if (slot->bo) {
        gbm_bo_destroy(slot->bo);
        slot->bo = NULL;
    }
    slot->width = 0;
    slot->height = 0;
    slot->fourcc = 0;
}

static EGLImageKHR
import_gbm_bo_to_egl(struct gbm_bo *bo)
{
    EGLDisplay dpy = eglGetCurrentDisplay();
    if (dpy == EGL_NO_DISPLAY || !bo)
        return EGL_NO_IMAGE_KHR;

    EGLImageKHR img = eglCreateImageKHR(dpy, EGL_NO_CONTEXT,
                                        EGL_NATIVE_PIXMAP_KHR, bo, NULL);
    if (img != EGL_NO_IMAGE_KHR)
        return img;

    int fd = gbm_bo_get_fd(bo);
    if (fd < 0)
        return EGL_NO_IMAGE_KHR;

    EGLint attrs[] = {
        EGL_WIDTH, (EGLint) gbm_bo_get_width(bo),
        EGL_HEIGHT, (EGLint) gbm_bo_get_height(bo),
        EGL_LINUX_DRM_FOURCC_EXT, (EGLint) gbm_bo_get_format(bo),
        EGL_DMA_BUF_PLANE0_FD_EXT, fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint) gbm_bo_get_offset(bo, 0),
        EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint) gbm_bo_get_stride(bo),
        EGL_NONE
    };
    img = eglCreateImageKHR(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
                            NULL, attrs);
    close(fd);
    return img;
}

static bool
ensure_scanout_slot(glamor_xstans_scene_ctx_t *ctx,
                    scanout_slot_t *slot,
                    uint32_t width,
                    uint32_t height,
                    uint32_t requested_fourcc)
{
    if (!ctx || !ctx->gbm || ctx->drm_fd < 0 || !slot || width == 0 || height == 0)
        return false;

    uint32_t target_fourcc = requested_fourcc ? requested_fourcc : XSTANS_FORMAT_XRGB8888;
    if (slot->bo && slot->fbo && slot->fb_id &&
        slot->width == width && slot->height == height &&
        slot->fourcc == target_fourcc) {
        return true;
    }

    destroy_scanout_slot(ctx, slot);

    uint32_t gbm_fmt = xstans_fourcc_to_gbm(target_fourcc);
    struct gbm_bo *bo = gbm_bo_create(ctx->gbm, width, height, gbm_fmt,
                                      GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!bo && target_fourcc != XSTANS_FORMAT_XRGB8888) {
        /* Fallback cleanly to 8-bit XRGB8888 if driver rejects 10-bit/FP16 BO */
        target_fourcc = XSTANS_FORMAT_XRGB8888;
        gbm_fmt = GBM_FORMAT_XRGB8888;
        bo = gbm_bo_create(ctx->gbm, width, height, gbm_fmt,
                           GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    }
    if (!bo)
        return false;

    uint32_t handles[4] = { 0, 0, 0, 0 };
    uint32_t pitches[4] = { 0, 0, 0, 0 };
    uint32_t offsets[4] = { 0, 0, 0, 0 };
    uint64_t modifiers[4] = { 0, 0, 0, 0 };
    uint32_t fb_id = 0;
    int add_rc = -1;

#ifdef GBM_BO_WITH_MODIFIERS
    uint64_t mod = gbm_bo_get_modifier(bo);
    int nplanes = gbm_bo_get_plane_count(bo);
    if (nplanes < 1)
        nplanes = 1;
    if (nplanes > 4)
        nplanes = 4;
    for (int p = 0; p < nplanes; p++) {
        handles[p] = gbm_bo_get_handle_for_plane(bo, p).u32;
        pitches[p] = gbm_bo_get_stride_for_plane(bo, p);
        offsets[p] = gbm_bo_get_offset(bo, p);
        modifiers[p] = mod;
    }
    if (mod != DRM_FORMAT_MOD_INVALID) {
        add_rc = drmModeAddFB2WithModifiers(ctx->drm_fd, width, height, gbm_fmt,
                                            handles, pitches, offsets, modifiers,
                                            &fb_id, DRM_MODE_FB_MODIFIERS);
    }
#else
    handles[0] = gbm_bo_get_handle(bo).u32;
    pitches[0] = gbm_bo_get_stride(bo);
    offsets[0] = gbm_bo_get_offset(bo, 0);
    (void) modifiers;
#endif

    if (add_rc != 0) {
        if (handles[0] == 0) {
            handles[0] = gbm_bo_get_handle(bo).u32;
            pitches[0] = gbm_bo_get_stride(bo);
            offsets[0] = gbm_bo_get_offset(bo, 0);
        }
        add_rc = drmModeAddFB2(ctx->drm_fd, width, height, gbm_fmt,
                               handles, pitches, offsets, &fb_id, 0);
    }
    if (add_rc != 0) {
        if (target_fourcc != XSTANS_FORMAT_XRGB8888 ||
            drmModeAddFB(ctx->drm_fd, width, height, 24, 32,
                         pitches[0], handles[0], &fb_id) != 0) {
            LogMessage(X_ERROR,
                       "glamor_xstans_scene: failed to register scanout FB (%ux%u fourcc=0x%x)\n",
                       width, height, gbm_fmt);
            gbm_bo_destroy(bo);
            return false;
        }
    }

    EGLImageKHR img = import_gbm_bo_to_egl(bo);
    if (img == EGL_NO_IMAGE_KHR) {
        LogMessage(X_ERROR,
                   "glamor_xstans_scene: failed to import scanout GBM BO into EGLImage\n");
        drmModeRmFB(ctx->drm_fd, fb_id);
        gbm_bo_destroy(bo);
        return false;
    }

    GLuint tex = 0;
    GLuint fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, img);

    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, tex, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        EGLDisplay dpy = eglGetCurrentDisplay();
        if (dpy != EGL_NO_DISPLAY)
            eglDestroyImageKHR(dpy, img);
        drmModeRmFB(ctx->drm_fd, fb_id);
        gbm_bo_destroy(bo);
        return false;
    }

    slot->bo = bo;
    slot->egl_image = img;
    slot->tex = tex;
    slot->fbo = fbo;
    slot->fb_id = fb_id;
    slot->width = width;
    slot->height = height;
    slot->fourcc = target_fourcc;
    return true;
}

static bool
ensure_linear_fbo(glamor_xstans_scene_ctx_t *ctx,
                  crtc_render_target_t *rt,
                  uint32_t width,
                  uint32_t height)
{
    if (!ctx->has_rgba16f || !rt || width == 0 || height == 0)
        return false;
    if (rt->linear_fbo && rt->linear_tex &&
        rt->linear_width == width && rt->linear_height == height) {
        return true;
    }
    if (rt->linear_fbo || rt->linear_tex) {
        glamor_color_destroy_linear_fbo(rt->linear_fbo, rt->linear_tex);
        rt->linear_fbo = 0;
        rt->linear_tex = 0;
    }
    if (!glamor_color_create_linear_fbo(ctx->screen, (int) width, (int) height,
                                        &rt->linear_fbo, &rt->linear_tex)) {
        return false;
    }
    rt->linear_width = width;
    rt->linear_height = height;
    return true;
}

static void
build_quad_vertices(float out[16],
                    int32_t dst_x, int32_t dst_y,
                    uint32_t dst_w, uint32_t dst_h,
                    uint32_t fb_w, uint32_t fb_h,
                    float u0, float v0, float u1, float v1,
                    xstans_transform_t transform)
{
    /* Map X11 top-left pixel coordinates into top-down FBO NDC [-1, 1].
     * A GBM scanout BO imported as an EGLImage FBO has row 0 (top of the
     * physical display) at OpenGL FBO y = 0 (NDC y = -1) and row fb_h - 1
     * (bottom of display) at NDC y = +1, matching Glamor pixmap textures
     * where v = 0 is the top scanline of the X11 drawable. */
    float x0 = (2.0f * (float) dst_x / (float) fb_w) - 1.0f;
    float x1 = (2.0f * (float) (dst_x + (int32_t) dst_w) / (float) fb_w) - 1.0f;
    float y0 = (2.0f * (float) dst_y / (float) fb_h) - 1.0f;
    float y1 = (2.0f * (float) (dst_y + (int32_t) dst_h) / (float) fb_h) - 1.0f;

    /* Corner UV order: TL, TR, BL, BR */
    float uv[4][2] = {
        { u0, v0 },
        { u1, v0 },
        { u0, v1 },
        { u1, v1 },
    };

    if (transform == XSTANS_TRANSFORM_FLIPPED ||
        transform == XSTANS_TRANSFORM_FLIPPED_90 ||
        transform == XSTANS_TRANSFORM_FLIPPED_180 ||
        transform == XSTANS_TRANSFORM_FLIPPED_270) {
        float tmp0 = uv[0][0], tmp1 = uv[2][0];
        uv[0][0] = uv[1][0]; uv[1][0] = tmp0;
        uv[2][0] = uv[3][0]; uv[3][0] = tmp1;
    }

    int rot = (int) transform % 4;
    for (int r = 0; r < rot; r++) {
        float t0 = uv[0][0], t1 = uv[0][1];
        uv[0][0] = uv[2][0]; uv[0][1] = uv[2][1];
        uv[2][0] = uv[3][0]; uv[2][1] = uv[3][1];
        uv[3][0] = uv[1][0]; uv[3][1] = uv[1][1];
        uv[1][0] = t0;       uv[1][1] = t1;
    }

    /* Triangle strip: TL, TR, BL, BR */
    out[0]  = x0; out[1]  = y0; out[2]  = uv[0][0]; out[3]  = uv[0][1];
    out[4]  = x1; out[5]  = y0; out[6]  = uv[1][0]; out[7]  = uv[1][1];
    out[8]  = x0; out[9]  = y1; out[10] = uv[2][0]; out[11] = uv[2][1];
    out[12] = x1; out[13] = y1; out[14] = uv[3][0]; out[15] = uv[3][1];
}

static void
draw_textured_quad(glamor_xstans_scene_ctx_t *ctx,
                   shader_cache_entry_t *sh,
                   GLuint tex,
                   bool linear_filter,
                   bool alpha_blend,
                   bool opaque_source,
                   float alpha,
                   const xstans_color_state_t *src_color,
                   const xstans_color_state_t *dst_color,
                   const float verts[16])
{
    if (!sh || !sh->program || !tex)
        return;

    glUseProgram(sh->program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);

    GLint saved_min = GL_NEAREST, saved_mag = GL_NEAREST;
    GLint saved_wrap_s = GL_CLAMP_TO_EDGE, saved_wrap_t = GL_CLAMP_TO_EDGE;
    if (ctx->has_samplers) {
        glBindSampler(0, linear_filter ? ctx->sampler_linear : ctx->sampler_nearest);
    } else {
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &saved_min);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &saved_mag);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &saved_wrap_s);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &saved_wrap_t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                        linear_filter ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER,
                        linear_filter ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    if (sh->uni_tex >= 0)
        glUniform1i(sh->uni_tex, 0);
    if (sh->uni_alpha >= 0)
        glUniform1f(sh->uni_alpha, alpha);
    if (sh->uni_opaque >= 0)
        glUniform1f(sh->uni_opaque, opaque_source ? 1.0f : 0.0f);
    if (!sh->is_passthrough)
        glamor_color_apply_uniforms(sh->program, src_color, dst_color);

    if (alpha_blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }

    glBindVertexArray(ctx->vao);
    glBindBuffer(GL_ARRAY_BUFFER, ctx->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * 16u, verts);

    if (sh->attr_pos >= 0) {
        glEnableVertexAttribArray((GLuint) sh->attr_pos);
        glVertexAttribPointer((GLuint) sh->attr_pos, 2, GL_FLOAT, GL_FALSE,
                              4 * (GLsizei) sizeof(float), (const void *) 0);
    }
    if (sh->attr_texcoord >= 0) {
        glEnableVertexAttribArray((GLuint) sh->attr_texcoord);
        glVertexAttribPointer((GLuint) sh->attr_texcoord, 2, GL_FLOAT, GL_FALSE,
                              4 * (GLsizei) sizeof(float),
                              (const void *) (2 * sizeof(float)));
    }

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (sh->attr_pos >= 0)
        glDisableVertexAttribArray((GLuint) sh->attr_pos);
    if (sh->attr_texcoord >= 0)
        glDisableVertexAttribArray((GLuint) sh->attr_texcoord);

    if (!ctx->has_samplers) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, saved_min);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, saved_mag);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, saved_wrap_s);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, saved_wrap_t);
    }
}

static GLuint
lookup_root_wallpaper_texture(ScreenPtr screen)
{
    if (!screen || !screen->root || !serverClient)
        return 0;

    WindowPtr root = screen->root;
    PixmapPtr pix = NULL;

    /* 1. Check standard _XROOTPMAP_ID root property (csd-background, feh, etc.) */
    Atom xrootpmap = MakeAtom("_XROOTPMAP_ID", 13, FALSE);
    PropertyPtr prop = NULL;
    if (xrootpmap != BAD_RESOURCE &&
        dixLookupProperty(&prop, root, xrootpmap, serverClient, DixReadAccess) == Success &&
        prop != NULL &&
        prop->type == XA_PIXMAP &&
        prop->format == 32 &&
        prop->size >= 1 &&
        prop->data != NULL) {
        uint32_t pmap_id = *(const uint32_t *) prop->data;
        PixmapPtr p = NULL;
        if (pmap_id != None &&
            dixLookupResourceByType((void **) &p, (XID) pmap_id,
                                    X11_RESTYPE_PIXMAP, serverClient,
                                    DixReadAccess) == Success &&
            p != NULL) {
            pix = p;
        }
    }

    /* 2. Fall back to root->background.pixmap */
    if (!pix && root->backgroundState == BackgroundPixmap && root->background.pixmap)
        pix = root->background.pixmap;

    /* 3. Fall back to root window pixmap */
    if (!pix)
        pix = (*screen->GetWindowPixmap)(root);

    if (!pix)
        return 0;

    glamor_pixmap_private *priv = glamor_get_pixmap_private(pix);
    if (!priv || !priv->fbo || priv->gl_fbo == GLAMOR_FBO_UNATTACHED)
        return 0;

    return priv->fbo->tex;
}

static GLuint
lookup_pixmap_texture(uint32_t x11_pixmap_id)
{
    if (x11_pixmap_id == 0 || !serverClient)
        return 0;

    PixmapPtr pix = NULL;
    if (dixLookupResourceByType((void **) &pix, (XID) x11_pixmap_id,
                                X11_RESTYPE_PIXMAP, serverClient,
                                DixReadAccess) != Success ||
        !pix) {
        return 0;
    }

    glamor_pixmap_private *priv = glamor_get_pixmap_private(pix);
    if (!priv || !priv->fbo || priv->gl_fbo == GLAMOR_FBO_UNATTACHED)
        return 0;

    return priv->fbo->tex;
}

static GLuint
lookup_window_texture(ScreenPtr screen, uint32_t x11_win_id)
{
    if (!screen || x11_win_id == 0 || !serverClient)
        return 0;

    WindowPtr pWin = NULL;
    if (dixLookupWindow(&pWin, (XID) x11_win_id, serverClient, DixReadAccess) != Success ||
        !pWin || pWin->drawable.class == InputOnly ||
        pWin->parent != screen->root ||
        pWin->redirectDraw == RedirectDrawNone) {
        return 0;
    }

    PixmapPtr screen_pix = (*screen->GetScreenPixmap)(screen);
    PixmapPtr pix = (*screen->GetWindowPixmap)(pWin);
    if (!pix || pix == screen_pix)
        return 0;

    glamor_pixmap_private *priv = glamor_get_pixmap_private(pix);
    if (!priv || !priv->fbo || priv->gl_fbo == GLAMOR_FBO_UNATTACHED ||
        glamor_pixmap_priv_is_large(priv))
        return 0;

    return priv->fbo->tex;
}

glamor_xstans_scene_ctx_t *
glamor_xstans_scene_create(ScreenPtr screen, struct gbm_device *gbm, int drm_fd)
{
    if (!screen || !gbm || drm_fd < 0)
        return NULL;

    glamor_screen_private *glamor_priv = glamor_get_screen_private(screen);
    if (!glamor_priv)
        return NULL;

    glamor_xstans_scene_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx)
        return NULL;

    ctx->screen = screen;
    ctx->gbm = gbm;
    ctx->drm_fd = drm_fd;

    glamor_make_current(glamor_priv);
    ctx->is_gles = !epoxy_is_desktop_gl();
    ctx->has_rgba16f = glamor_color_rgba16f_supported(screen);

    for (size_t c = 0; c < XSTANS_MAX_CRTCS; c++) {
        for (size_t s = 0; s < GLAMOR_XSTANS_RING_SLOTS; s++)
            ctx->crtcs[c].slots[s].egl_image = EGL_NO_IMAGE_KHR;
    }

    GLint prev_vao = 0, prev_vbo = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);

    glGenVertexArrays(1, &ctx->vao);
    glGenBuffers(1, &ctx->vbo);
    glBindVertexArray(ctx->vao);
    glBindBuffer(GL_ARRAY_BUFFER, ctx->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 16u, NULL, GL_STREAM_DRAW);

    glBindBuffer(GL_ARRAY_BUFFER, (GLuint) prev_vbo);
    glBindVertexArray((GLuint) prev_vao);

    ctx->has_samplers = (!ctx->is_gles &&
                         (epoxy_gl_version() >= 33 ||
                          epoxy_has_gl_extension("GL_ARB_sampler_objects"))) ||
                        (ctx->is_gles && epoxy_gl_version() >= 30);
    if (ctx->has_samplers) {
        GLuint samplers[2] = { 0, 0 };
        glGenSamplers(2, samplers);
        ctx->sampler_nearest = samplers[0];
        ctx->sampler_linear = samplers[1];
        if (ctx->sampler_nearest) {
            glSamplerParameteri(ctx->sampler_nearest, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glSamplerParameteri(ctx->sampler_nearest, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glSamplerParameteri(ctx->sampler_nearest, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glSamplerParameteri(ctx->sampler_nearest, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        if (ctx->sampler_linear) {
            glSamplerParameteri(ctx->sampler_linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glSamplerParameteri(ctx->sampler_linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glSamplerParameteri(ctx->sampler_linear, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glSamplerParameteri(ctx->sampler_linear, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        if (!ctx->sampler_nearest || !ctx->sampler_linear)
            ctx->has_samplers = false;
    }

    return ctx;
}

void
glamor_xstans_scene_destroy(glamor_xstans_scene_ctx_t *ctx)
{
    if (!ctx)
        return;

    glamor_screen_private *glamor_priv =
        ctx->screen ? glamor_get_screen_private(ctx->screen) : NULL;
    if (glamor_priv)
        glamor_make_current(glamor_priv);

    for (size_t c = 0; c < XSTANS_MAX_CRTCS; c++) {
        for (size_t s = 0; s < GLAMOR_XSTANS_RING_SLOTS; s++)
            destroy_scanout_slot(ctx, &ctx->crtcs[c].slots[s]);
        if (ctx->crtcs[c].linear_fbo || ctx->crtcs[c].linear_tex) {
            glamor_color_destroy_linear_fbo(ctx->crtcs[c].linear_fbo,
                                            ctx->crtcs[c].linear_tex);
        }
    }

    for (size_t i = 0; i < GLAMOR_XSTANS_SHADER_CACHE_SIZE; i++) {
        if (ctx->shaders[i].in_use && ctx->shaders[i].program)
            glDeleteProgram(ctx->shaders[i].program);
    }

    if (ctx->sampler_nearest)
        glDeleteSamplers(1, &ctx->sampler_nearest);
    if (ctx->sampler_linear)
        glDeleteSamplers(1, &ctx->sampler_linear);
    if (ctx->vbo)
        glDeleteBuffers(1, &ctx->vbo);
    if (ctx->vao)
        glDeleteVertexArrays(1, &ctx->vao);

    free(ctx);
}

bool
glamor_xstans_scene_render_pass(glamor_xstans_scene_ctx_t *ctx,
                                size_t crtc_idx,
                                const xstans_compositor_pass_t *pass,
                                uint32_t *out_fb_id,
                                struct gbm_bo **out_bo)
{
    if (!ctx || !pass || crtc_idx >= XSTANS_MAX_CRTCS ||
        pass->physical_width == 0 || pass->physical_height == 0) {
        return false;
    }

    glamor_screen_private *glamor_priv = glamor_get_screen_private(ctx->screen);
    if (!glamor_priv)
        return false;

    glamor_make_current(glamor_priv);

    /* Abort cleanly on GPU graphics reset so modesetting quarantines the CRTC.
     * Uses glamor_egl_check_reset_status() so GL < 4.5 / GL_ARB_robustness
     * drivers (e.g. AMD r600g OpenGL 4.3, Intel crocus OpenGL 3.3/4.2) never
     * call an unresolved core-4.5 glGetGraphicsResetStatus() entrypoint. */
    if (glamor_egl_check_reset_status(ctx->screen) != GL_NO_ERROR)
        return false;

    crtc_render_target_t *rt = &ctx->crtcs[crtc_idx];
    /* Pick a scanout slot that is neither currently scanning out nor queued
     * for a pending KMS pageflip so we never draw into a live display buffer. */
    size_t chosen_idx = rt->next_slot % GLAMOR_XSTANS_RING_SLOTS;
    for (size_t attempt = 0; attempt < GLAMOR_XSTANS_RING_SLOTS; attempt++) {
        size_t idx = (rt->next_slot + attempt) % GLAMOR_XSTANS_RING_SLOTS;
        uint32_t candidate_fb = rt->slots[idx].fb_id;
        if (candidate_fb == 0 ||
            (candidate_fb != rt->active_fb_id && candidate_fb != rt->pending_fb_id)) {
            chosen_idx = idx;
            break;
        }
    }
    scanout_slot_t *slot = &rt->slots[chosen_idx];

    if (!ensure_scanout_slot(ctx, slot, pass->physical_width,
                             pass->physical_height, pass->scanout_fourcc)) {
        return false;
    }

    bool use_linear = pass->needs_linear_working_fbo &&
                      ensure_linear_fbo(ctx, rt, pass->physical_width,
                                        pass->physical_height);

    /* Save ALL Glamor GL state before rendering scene pass */
    GLint prev_fbo = 0, prev_prog = 0, prev_vao = 0, prev_vbo = 0;
    GLint prev_active_tex = GL_TEXTURE0, prev_tex0 = 0, prev_sampler0 = 0;
    GLint prev_viewport[4] = { 0, 0, 0, 0 };
    GLint prev_scissor_box[4] = { 0, 0, 0, 0 };
    GLint prev_blend_src_rgb = GL_ONE, prev_blend_dst_rgb = GL_ZERO;
    GLint prev_blend_src_a = GL_ONE, prev_blend_dst_a = GL_ZERO;
    GLboolean prev_color_mask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
    GLboolean prev_blend = glIsEnabled(GL_BLEND);
    GLboolean prev_scissor = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean prev_cull = glIsEnabled(GL_CULL_FACE);
    GLboolean prev_depth = glIsEnabled(GL_DEPTH_TEST);
    GLboolean prev_stencil = glIsEnabled(GL_STENCIL_TEST);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_vbo);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active_tex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex0);
    if (ctx->has_samplers)
        glGetIntegerv(GL_SAMPLER_BINDING, &prev_sampler0);
    glGetIntegerv(GL_VIEWPORT, prev_viewport);
    glGetIntegerv(GL_SCISSOR_BOX, prev_scissor_box);
    glGetIntegerv(GL_BLEND_SRC_RGB, &prev_blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &prev_blend_dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &prev_blend_src_a);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &prev_blend_dst_a);
    glGetBooleanv(GL_COLOR_WRITEMASK, prev_color_mask);

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, (GLsizei) pass->physical_width, (GLsizei) pass->physical_height);

    GLuint target_fbo = use_linear ? rt->linear_fbo : slot->fbo;
    glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    xstans_color_state_t linear_space = pass->output_color;
    linear_space.transfer = XSTANS_TRANSFER_LINEAR;

    /* Draw root background texture first if available (suppressed during session lock) */
    xstans_scene_t *xscene = xstans_server_scene(xstans_server_default());
    if (ctx->screen->root && (!xscene || !xscene->session_locked)) {
        GLuint root_tex = lookup_root_wallpaper_texture(ctx->screen);
        if (root_tex) {
            xstans_color_state_t srgb = xstans_color_state_srgb();
            shader_cache_entry_t *root_sh =
                get_cached_shader(ctx, !use_linear, &srgb,
                                  use_linear ? &linear_space : &pass->output_color);
            float root_verts[16];
            build_quad_vertices(root_verts, 0, 0,
                                pass->physical_width, pass->physical_height,
                                pass->physical_width, pass->physical_height,
                                0.0f, 0.0f, 1.0f, 1.0f,
                                XSTANS_TRANSFORM_NORMAL);
            draw_textured_quad(ctx, root_sh, root_tex, true, false, true, 1.0f,
                               &srgb, use_linear ? &linear_space : &pass->output_color,
                               root_verts);
        }
    }

    xstans_buffer_t *sampled_bufs[XSTANS_COMPOSITOR_MAX_QUADS];
    size_t num_sampled = 0;

    /* Draw all non-offloaded visible scene quads bottom-to-top */
    for (size_t i = 0; i < pass->num_quads; i++) {
        const xstans_compositor_quad_t *q = &pass->quads[i];
        if (!q->node || q->dst_width == 0 || q->dst_height == 0)
            continue;

        xstans_buffer_t *buf =
            (q->node->surface && q->node->surface->committed.buffer)
                ? q->node->surface->committed.buffer
                : NULL;

        GLuint tex = 0;
        if (buf && buf->x11_pixmap_id != 0)
            tex = lookup_pixmap_texture(buf->x11_pixmap_id);
        if (!tex)
            tex = lookup_window_texture(ctx->screen, q->node->x11_window_id);
        if (!tex)
            continue;

        if (buf) {
            int acq_fd = xstans_buffer_take_acquire_fence(buf);
            if (acq_fd >= 0) {
                (void) glamor_egl_wait_fence_fd(ctx->screen, acq_fd);
                close(acq_fd);
            }
            bool already = false;
            for (size_t s = 0; s < num_sampled; s++) {
                if (sampled_bufs[s] == buf) {
                    already = true;
                    break;
                }
            }
            if (!already && num_sampled < XSTANS_COMPOSITOR_MAX_QUADS)
                sampled_bufs[num_sampled++] = xstans_buffer_ref(buf);
        }

        const xstans_color_state_t *dst_cs = use_linear ? &linear_space : &q->dst_color;
        bool passthrough = !use_linear && !q->needs_color_transform;
        shader_cache_entry_t *sh =
            get_cached_shader(ctx, passthrough, &q->src_color, dst_cs);
        if (!sh)
            continue;

        float verts[16];
        build_quad_vertices(verts,
                            q->dst_x, q->dst_y,
                            q->dst_width, q->dst_height,
                            pass->physical_width, pass->physical_height,
                            q->u0, q->v0, q->u1, q->v1,
                            q->transform);

        float alpha = (float) q->alpha_u16 / 65535.0f;
        WindowPtr pWin = NULL;
        bool has_win = (q->node->x11_window_id != 0 &&
                        dixLookupWindow(&pWin, (XID) q->node->x11_window_id,
                                        serverClient, DixReadAccess) == Success &&
                        pWin != NULL);
        if (has_win && (pWin->drawable.class == InputOnly ||
                        pWin->parent != ctx->screen->root)) {
            continue;
        }
        bool has_src_alpha = has_win ? (pWin->drawable.depth == 32) : q->has_alpha_blend;
        bool opaque_source = !has_src_alpha;
        bool use_blend = (q->alpha_u16 < 0xFFFFu) || has_src_alpha;
        if (has_win && pWin->optional && pWin->optional->boundingShape) {
            RegionPtr shape = pWin->optional->boundingShape;
            int nboxes = RegionNumRects(shape);
            BoxPtr boxes = RegionRects(shape);
            if (nboxes <= 0)
                continue;
            int win_bw = (int) wBorderWidth(pWin);
            float sx_scale = (q->node->logical_width > 0)
                ? ((float) q->dst_width / (float) q->node->logical_width) : 1.0f;
            float sy_scale = (q->node->logical_height > 0)
                ? ((float) q->dst_height / (float) q->node->logical_height) : 1.0f;
            glEnable(GL_SCISSOR_TEST);
            for (int bi = 0; bi < nboxes; bi++) {
                int bx1 = q->dst_x + (int) ((float) (win_bw + boxes[bi].x1) * sx_scale);
                int by1 = q->dst_y + (int) ((float) (win_bw + boxes[bi].y1) * sy_scale);
                int bx2 = q->dst_x + (int) ((float) (win_bw + boxes[bi].x2) * sx_scale + 0.5f);
                int by2 = q->dst_y + (int) ((float) (win_bw + boxes[bi].y2) * sy_scale + 0.5f);
                if (bx1 < 0) bx1 = 0;
                if (by1 < 0) by1 = 0;
                if (bx2 > (int) pass->physical_width) bx2 = (int) pass->physical_width;
                if (by2 > (int) pass->physical_height) by2 = (int) pass->physical_height;
                int bw = bx2 - bx1;
                int bh = by2 - by1;
                if (bw <= 0 || bh <= 0)
                    continue;
                /* Top-down FBO coordinates: row 0 is OpenGL y = 0. */
                glScissor(bx1, by1, bw, bh);
                draw_textured_quad(ctx, sh, tex,
                                   q->needs_linear_filter,
                                   use_blend,
                                   opaque_source,
                                   alpha,
                                   &q->src_color, dst_cs,
                                   verts);
            }
            glDisable(GL_SCISSOR_TEST);
        } else {
            draw_textured_quad(ctx, sh, tex,
                               q->needs_linear_filter,
                               use_blend,
                               opaque_source,
                               alpha,
                               &q->src_color, dst_cs,
                               verts);
        }
    }

    /* Resolve RGBA16F linear FBO into the 8-bit/10-bit/FP16 scanout BO */
    if (use_linear) {
        glBindFramebuffer(GL_FRAMEBUFFER, slot->fbo);
        glViewport(0, 0, (GLsizei) pass->physical_width, (GLsizei) pass->physical_height);
        shader_cache_entry_t *resolve_sh =
            get_cached_shader(ctx, false, &linear_space, &pass->output_color);
        if (resolve_sh) {
            float full_verts[16];
            build_quad_vertices(full_verts, 0, 0,
                                pass->physical_width, pass->physical_height,
                                pass->physical_width, pass->physical_height,
                                0.0f, 0.0f, 1.0f, 1.0f,
                                XSTANS_TRANSFORM_NORMAL);
            draw_textured_quad(ctx, resolve_sh, rt->linear_tex,
                               false, false, true, 1.0f,
                               &linear_space, &pass->output_color,
                               full_verts);
        }
    }

    if (num_sampled > 0) {
        int rel_fd = glamor_egl_flush_fence_fd_direct(ctx->screen);
        /* Wait for scanout BO rendering to complete before handing to KMS
         * drmModePageFlip (which has no IN_FENCE_FD on non-atomic drivers
         * such as radeon or software-glamor virtio-gpu). */
        glFinish();
        for (size_t s = 0; s < num_sampled; s++) {
            if (rel_fd >= 0) {
                int dup_fd = dup(rel_fd);
                if (dup_fd >= 0)
                    xstans_buffer_attach_release_fence(sampled_bufs[s], dup_fd);
            }
            xstans_buffer_signal_release(sampled_bufs[s]);
            xstans_buffer_unref(sampled_bufs[s]);
        }
        if (rel_fd >= 0)
            close(rel_fd);
    } else {
        /* Guarantee all scanout BO tiles are rasterized and visible to KMS
         * before drmModePageFlip scans out slot->bo. */
        glFinish();
    }

    /* Restore ALL Glamor GL state */
    glActiveTexture(GL_TEXTURE0);
    if (ctx->has_samplers)
        glBindSampler(0, (GLuint) prev_sampler0);
    glBindTexture(GL_TEXTURE_2D, (GLuint) prev_tex0);
    glActiveTexture((GLenum) prev_active_tex);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) prev_fbo);
    glUseProgram((GLuint) prev_prog);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint) prev_vbo);
    glBindVertexArray((GLuint) prev_vao);
    glViewport(prev_viewport[0], prev_viewport[1],
               prev_viewport[2], prev_viewport[3]);
    glScissor(prev_scissor_box[0], prev_scissor_box[1],
              prev_scissor_box[2], prev_scissor_box[3]);
    glBlendFuncSeparate((GLenum) prev_blend_src_rgb, (GLenum) prev_blend_dst_rgb,
                        (GLenum) prev_blend_src_a, (GLenum) prev_blend_dst_a);
    glColorMask(prev_color_mask[0], prev_color_mask[1],
                prev_color_mask[2], prev_color_mask[3]);
    if (prev_blend)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    if (prev_scissor)
        glEnable(GL_SCISSOR_TEST);
    else
        glDisable(GL_SCISSOR_TEST);
    if (prev_cull)
        glEnable(GL_CULL_FACE);
    if (prev_depth)
        glEnable(GL_DEPTH_TEST);
    if (prev_stencil)
        glEnable(GL_STENCIL_TEST);

    rt->next_slot = (chosen_idx + 1u) % GLAMOR_XSTANS_RING_SLOTS;

    if (out_fb_id)
        *out_fb_id = slot->fb_id;
    if (out_bo)
        *out_bo = slot->bo;
    return true;
}

void
glamor_xstans_scene_note_flip_submitted(glamor_xstans_scene_ctx_t *ctx,
                                        size_t crtc_idx,
                                        uint32_t fb_id)
{
    if (!ctx || crtc_idx >= XSTANS_MAX_CRTCS || fb_id == 0)
        return;
    ctx->crtcs[crtc_idx].pending_fb_id = fb_id;
}

void
glamor_xstans_scene_note_flip_completed(glamor_xstans_scene_ctx_t *ctx,
                                        size_t crtc_idx,
                                        uint32_t fb_id)
{
    if (!ctx || crtc_idx >= XSTANS_MAX_CRTCS || fb_id == 0)
        return;
    crtc_render_target_t *rt = &ctx->crtcs[crtc_idx];
    rt->active_fb_id = fb_id;
    if (rt->pending_fb_id == fb_id)
        rt->pending_fb_id = 0;
}

void
glamor_xstans_scene_note_flip_aborted(glamor_xstans_scene_ctx_t *ctx,
                                      size_t crtc_idx,
                                      uint32_t fb_id)
{
    if (!ctx || crtc_idx >= XSTANS_MAX_CRTCS || fb_id == 0)
        return;
    crtc_render_target_t *rt = &ctx->crtcs[crtc_idx];
    if (rt->pending_fb_id == fb_id)
        rt->pending_fb_id = 0;
}
