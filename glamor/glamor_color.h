/* SPDX-License-Identifier: MIT
 *
 * Glamor RGBA16F linear HDR & color-management shader helpers (Wave 3C).
 */
#ifndef GLAMOR_COLOR_H
#define GLAMOR_COLOR_H

#include <stdbool.h>
#include <epoxy/gl.h>
#include "scrnintstr.h"
#include "xstans/color.h"

bool   glamor_color_rgba16f_supported(ScreenPtr screen);
bool   glamor_color_create_linear_fbo(ScreenPtr screen, int width, int height,
                                      GLuint *out_fbo, GLuint *out_tex);
void   glamor_color_destroy_linear_fbo(GLuint fbo, GLuint tex);
GLuint glamor_color_compile_program(const xstans_color_state_t *src,
                                    const xstans_color_state_t *dst,
                                    bool is_gles);
void   glamor_color_apply_uniforms(GLuint prog,
                                   const xstans_color_state_t *src,
                                   const xstans_color_state_t *dst);

#endif /* GLAMOR_COLOR_H */
