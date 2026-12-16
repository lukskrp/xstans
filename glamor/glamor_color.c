/* SPDX-License-Identifier: MIT
 *
 * Glamor RGBA16F linear working-space FBO & color-transform shader pipeline.
 */
#include <dix-config.h>

#include <stdio.h>
#include <string.h>

#include "glamor_priv.h"
#include "glamor_color.h"

static const char *
color_vertex_shader_src(bool is_gles)
{
    if (is_gles) {
        return
            "#version 300 es\n"
            "precision highp float;\n"
            "in vec2 a_pos;\n"
            "in vec2 a_texcoord;\n"
            "out vec2 v_texcoord;\n"
            "void main() {\n"
            "    v_texcoord = a_texcoord;\n"
            "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
            "}\n";
    }
    if (epoxy_gl_version() < 33) {
        return
            "#version 140\n"
            "in vec2 a_pos;\n"
            "in vec2 a_texcoord;\n"
            "out vec2 v_texcoord;\n"
            "void main() {\n"
            "    v_texcoord = a_texcoord;\n"
            "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
            "}\n";
    }
    return
        "#version 330 core\n"
        "in vec2 a_pos;\n"
        "in vec2 a_texcoord;\n"
        "out vec2 v_texcoord;\n"
        "void main() {\n"
        "    v_texcoord = a_texcoord;\n"
        "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
        "}\n";
}

bool
glamor_color_rgba16f_supported(ScreenPtr screen)
{
    (void) screen;
    if (epoxy_is_desktop_gl())
        return epoxy_gl_version() >= 30 || epoxy_has_gl_extension("GL_ARB_texture_float");
    return epoxy_gl_version() >= 30 &&
           (epoxy_has_gl_extension("GL_EXT_color_buffer_float") ||
            epoxy_has_gl_extension("GL_EXT_color_buffer_half_float"));
}

bool
glamor_color_create_linear_fbo(ScreenPtr screen, int width, int height,
                               GLuint *out_fbo, GLuint *out_tex)
{
    if (!screen || width <= 0 || height <= 0 || !out_fbo || !out_tex)
        return false;
    if (!glamor_color_rgba16f_supported(screen))
        return false;

    GLuint tex = 0, fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
                 GL_RGBA, GL_HALF_FLOAT, NULL);

    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, tex, 0);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        glamor_color_destroy_linear_fbo(fbo, tex);
        return false;
    }

    *out_fbo = fbo;
    *out_tex = tex;
    return true;
}

void
glamor_color_destroy_linear_fbo(GLuint fbo, GLuint tex)
{
    if (fbo)
        glDeleteFramebuffers(1, &fbo);
    if (tex)
        glDeleteTextures(1, &tex);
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

GLuint
glamor_color_compile_program(const xstans_color_state_t *src,
                             const xstans_color_state_t *dst,
                             bool is_gles)
{
    char frag_buf[4096];
    if (xstans_color_build_glsl_fragment(src, dst, is_gles,
                                         frag_buf, sizeof(frag_buf)) == 0)
        return 0;

    GLuint vs = compile_stage(GL_VERTEX_SHADER, color_vertex_shader_src(is_gles));
    if (!vs)
        return 0;
    GLuint fs = compile_stage(GL_FRAGMENT_SHADER, frag_buf);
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

void
glamor_color_apply_uniforms(GLuint prog,
                            const xstans_color_state_t *src,
                            const xstans_color_state_t *dst)
{
    if (!prog)
        return;

    xstans_color_state_t s = src ? *src : xstans_color_state_srgb();
    xstans_color_state_t d = dst ? *dst : xstans_color_state_srgb();

    float mat[9];
    xstans_color_gamut_matrix(s.primaries, d.primaries, mat);

    GLint loc_mat = glGetUniformLocation(prog, "u_gamut_matrix");
    if (loc_mat >= 0)
        glUniformMatrix3fv(loc_mat, 1, GL_TRUE, mat);

    GLint loc_smax = glGetUniformLocation(prog, "u_src_max_nits");
    if (loc_smax >= 0)
        glUniform1f(loc_smax, s.max_luminance_nits);

    GLint loc_dmax = glGetUniformLocation(prog, "u_dst_max_nits");
    if (loc_dmax >= 0)
        glUniform1f(loc_dmax, d.max_luminance_nits);

    GLint loc_ref = glGetUniformLocation(prog, "u_ref_white_nits");
    if (loc_ref >= 0)
        glUniform1f(loc_ref, d.reference_white_nits > 0.0f ? d.reference_white_nits : 80.0f);
}
