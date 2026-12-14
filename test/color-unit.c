/* SPDX-License-Identifier: MIT
 *
 * Unit tests for xstans HDR & color management math, CTA-861 InfoFrame
 * packing, and GLSL shader builder (include/xstans/color.h, Wave 3C).
 * Compiled strictly against xstans_public_inc (include/ only).
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "xstans/color.h"

static void
apply_mat3(const float m[9], const float v[3], float out[3])
{
    for (int r = 0; r < 3; r++)
        out[r] = m[r * 3 + 0] * v[0] + m[r * 3 + 1] * v[1] + m[r * 3 + 2] * v[2];
}

static void
test_gamut_matrices(void)
{
    xstans_primaries_t all[3] = {
        XSTANS_PRIMARIES_SRGB,
        XSTANS_PRIMARIES_P3_D65,
        XSTANS_PRIMARIES_BT2020,
    };

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            float m[9];
            xstans_color_gamut_matrix(all[i], all[j], m);

            /* Identity when src == dst */
            if (i == j) {
                for (int k = 0; k < 9; k++) {
                    float expected = ((k % 4) == 0) ? 1.0f : 0.0f;
                    assert(fabsf(m[k] - expected) < 1e-6f);
                }
            }

            /* D65 white point [1,1,1] must be preserved across all gamut conversions */
            float white_in[3] = { 1.0f, 1.0f, 1.0f };
            float white_out[3];
            apply_mat3(m, white_in, white_out);
            assert(fabsf(white_out[0] - 1.0f) < 1e-4f);
            assert(fabsf(white_out[1] - 1.0f) < 1e-4f);
            assert(fabsf(white_out[2] - 1.0f) < 1e-4f);
        }
    }

    /* Round-trip sRGB -> BT.2020 -> sRGB and P3 -> BT.2020 -> P3 */
    float srgb_to_2020[9], m2020_to_srgb[9];
    xstans_color_gamut_matrix(XSTANS_PRIMARIES_SRGB, XSTANS_PRIMARIES_BT2020, srgb_to_2020);
    xstans_color_gamut_matrix(XSTANS_PRIMARIES_BT2020, XSTANS_PRIMARIES_SRGB, m2020_to_srgb);

    float sample[3] = { 0.72f, 0.31f, 0.18f };
    float mid[3], back[3];
    apply_mat3(srgb_to_2020, sample, mid);
    apply_mat3(m2020_to_srgb, mid, back);
    for (int c = 0; c < 3; c++)
        assert(fabsf(back[c] - sample[c]) < 1e-4f);

    float p3_to_2020[9], m2020_to_p3[9];
    xstans_color_gamut_matrix(XSTANS_PRIMARIES_P3_D65, XSTANS_PRIMARIES_BT2020, p3_to_2020);
    xstans_color_gamut_matrix(XSTANS_PRIMARIES_BT2020, XSTANS_PRIMARIES_P3_D65, m2020_to_p3);
    apply_mat3(p3_to_2020, sample, mid);
    apply_mat3(m2020_to_p3, mid, back);
    for (int c = 0; c < 3; c++)
        assert(fabsf(back[c] - sample[c]) < 1e-4f);
}

static void
test_transfer_functions(void)
{
    /* sRGB round-trip */
    const float vals[] = { 0.0f, 0.001f, 0.02f, 0.18f, 0.5f, 0.85f, 1.0f };
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
        float lin = xstans_eotf_srgb(vals[i]);
        float enc = xstans_oetf_srgb(lin);
        assert(fabsf(enc - vals[i]) < 1e-5f);
    }

    /* PQ ST.2084 round-trip across [0.005 .. 10000] nits */
    const float nits_vals[] = { 0.0f, 0.005f, 0.1f, 10.0f, 80.0f, 203.0f, 1000.0f, 4000.0f, 10000.0f };
    for (size_t i = 0; i < sizeof(nits_vals) / sizeof(nits_vals[0]); i++) {
        float pq = xstans_oetf_pq(nits_vals[i]);
        assert(pq >= 0.0f && pq <= 1.0f);
        float back = xstans_eotf_pq(pq);
        float tol = (nits_vals[i] > 1.0f) ? nits_vals[i] * 1e-3f : 1e-3f;
        assert(fabsf(back - nits_vals[i]) <= tol);
    }

    /* HLG round-trip */
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
        float lin = xstans_eotf_hlg(vals[i]);
        float enc = xstans_oetf_hlg(lin);
        assert(fabsf(enc - vals[i]) < 1e-4f);
    }
}

static void
test_tonemapping(void)
{
    /* Pass-through when src_max <= dst_max */
    assert(fabsf(xstans_tonemap_bt2390(120.0f, 400.0f, 1000.0f) - 120.0f) < 1e-4f);

    /* HDR10 1000 nits -> SDR 100 nits: monotonic & bounded <= 100 nits */
    float prev = -1.0f;
    for (int i = 0; i <= 100; i++) {
        float in_nits = (float) i * 10.0f;
        float out_nits = xstans_tonemap_bt2390(in_nits, 1000.0f, 100.0f);
        assert(out_nits >= prev - 1e-4f);
        assert(out_nits <= 100.0f + 1e-4f);
        prev = out_nits;
    }
    assert(prev > 90.0f);

    /* Reinhard bounded strictly below dst_max_nits */
    float r_hi = xstans_tonemap_reinhard(4000.0f, 250.0f);
    assert(r_hi > 200.0f && r_hi < 250.0f);
}

static void
test_cta_hdr_infoframe(void)
{
    xstans_color_state_t hdr = xstans_color_state_hdr10(1000.0f, 0.005f);
    xstans_cta_hdr_infoframe_t frame;
    xstans_color_build_hdr_infoframe(&hdr, &frame);

    assert(frame.eotf == 2); /* SMPTE ST 2084 */
    assert(frame.metadata_type == 0);
    /* BT.2020 red (0.708, 0.292) / 0.00002 = (35400, 14600) */
    assert(frame.display_primaries_x[0] == 35400);
    assert(frame.display_primaries_y[0] == 14600);
    /* D65 white (0.3127, 0.3290) / 0.00002 = (15635, 16450) */
    assert(frame.white_point_x == 15635);
    assert(frame.white_point_y == 16450);
    assert(frame.max_display_mastering_luminance == 1000);
    assert(frame.min_display_mastering_luminance == 50); /* 0.005 * 10000 */
    assert(frame.max_cll == 1000);
    assert(frame.max_fall == 203);

    /* Verify HLG EOTF == 3 & xstans_color_state_equal() */
    xstans_color_state_t hlg = hdr;
    hlg.transfer = XSTANS_TRANSFER_HLG;
    xstans_cta_hdr_infoframe_t hlg_frame;
    xstans_color_build_hdr_infoframe(&hlg, &hlg_frame);
    assert(hlg_frame.eotf == 3);

    xstans_color_state_t hdr_copy = xstans_color_state_hdr10(1000.0f, 0.005f);
    xstans_color_state_t sdr = xstans_color_state_srgb();
    assert(xstans_color_state_equal(&hdr, &hdr_copy));
    assert(!xstans_color_state_equal(&hdr, &hlg));
    assert(!xstans_color_state_equal(&hdr, &sdr));
}

static void
test_glsl_shader_builder(void)
{
    xstans_color_state_t hdr = xstans_color_state_hdr10(1000.0f, 0.005f);
    xstans_color_state_t sdr = xstans_color_state_srgb();
    char buf[4096];

    size_t n_gl = xstans_color_build_glsl_fragment(&hdr, &sdr, false, buf, sizeof(buf));
    assert(n_gl > 100 && n_gl < sizeof(buf));
    assert(strstr(buf, "#version 330 core") != NULL);
    assert(strstr(buf, "u_gamut_matrix") != NULL);
    assert(strstr(buf, "decode_pq(rgb)") != NULL);
    assert(strstr(buf, "tonemap_bt2390") != NULL);
    assert(strstr(buf, "encode_srgb") != NULL);

    size_t n_es = xstans_color_build_glsl_fragment(&sdr, &hdr, true, buf, sizeof(buf));
    assert(n_es > 100 && n_es < sizeof(buf));
    assert(strstr(buf, "#version 300 es") != NULL);
    assert(strstr(buf, "precision highp float;") != NULL);
    assert(strstr(buf, "encode_pq(rgb)") != NULL);
}

int
main(void)
{
    test_gamut_matrices();
    test_transfer_functions();
    test_tonemapping();
    test_cta_hdr_infoframe();
    test_glsl_shader_builder();
    printf("xstans:color-unit: all assertions passed\n");
    return 0;
}
