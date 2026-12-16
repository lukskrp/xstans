/* SPDX-License-Identifier: MIT
 *
 * xstans pure-C17 HDR & color management engine (compiled strictly against
 * xstans_public_inc, zero legacy Xorg/DIX private header dependencies).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "xstans/color.h"

/* SMPTE ST.2084 (PQ) constants */
static const double PQ_M1 = 2610.0 / 16384.0;
static const double PQ_M2 = (2523.0 / 4096.0) * 128.0;
static const double PQ_C1 = 3424.0 / 4096.0;
static const double PQ_C2 = (2413.0 / 4096.0) * 32.0;
static const double PQ_C3 = (2392.0 / 4096.0) * 32.0;
static const double PQ_PEAK_NITS = 10000.0;

/* ITU-R BT.2100 HLG constants */
static const double HLG_A = 0.17883277;
static const double HLG_B = 0.28466892; /* 1 - 4*a */
static const double HLG_C = 0.55991073; /* 0.5 - a*ln(4*a) */

struct cie_primaries {
    double rx, ry;
    double gx, gy;
    double bx, by;
    double wx, wy;
};

static struct cie_primaries
primaries_cie(xstans_primaries_t p)
{
    switch (p) {
    case XSTANS_PRIMARIES_P3_D65:
        return (struct cie_primaries) {
            .rx = 0.680, .ry = 0.320,
            .gx = 0.265, .gy = 0.690,
            .bx = 0.150, .by = 0.060,
            .wx = 0.3127, .wy = 0.3290,
        };
    case XSTANS_PRIMARIES_BT2020:
        return (struct cie_primaries) {
            .rx = 0.708, .ry = 0.292,
            .gx = 0.170, .gy = 0.797,
            .bx = 0.131, .by = 0.046,
            .wx = 0.3127, .wy = 0.3290,
        };
    case XSTANS_PRIMARIES_SRGB:
    default:
        return (struct cie_primaries) {
            .rx = 0.640, .ry = 0.330,
            .gx = 0.300, .gy = 0.600,
            .bx = 0.150, .by = 0.060,
            .wx = 0.3127, .wy = 0.3290,
        };
    }
}

static bool
mat3_invert(const double m[9], double inv[9])
{
    double c00 = m[4] * m[8] - m[5] * m[7];
    double c01 = -(m[3] * m[8] - m[5] * m[6]);
    double c02 = m[3] * m[7] - m[4] * m[6];

    double c10 = -(m[1] * m[8] - m[2] * m[7]);
    double c11 = m[0] * m[8] - m[2] * m[6];
    double c12 = -(m[0] * m[7] - m[1] * m[6]);

    double c20 = m[1] * m[5] - m[2] * m[4];
    double c21 = -(m[0] * m[5] - m[2] * m[3]);
    double c22 = m[0] * m[4] - m[1] * m[3];

    double det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    if (fabs(det) < 1e-12)
        return false;

    double idet = 1.0 / det;
    inv[0] = c00 * idet; inv[1] = c10 * idet; inv[2] = c20 * idet;
    inv[3] = c01 * idet; inv[4] = c11 * idet; inv[5] = c21 * idet;
    inv[6] = c02 * idet; inv[7] = c12 * idet; inv[8] = c22 * idet;
    return true;
}

static void
mat3_mul(const double a[9], const double b[9], double out[9])
{
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            out[r * 3 + c] =
                a[r * 3 + 0] * b[0 * 3 + c] +
                a[r * 3 + 1] * b[1 * 3 + c] +
                a[r * 3 + 2] * b[2 * 3 + c];
        }
    }
}

static void
rgb_to_xyz_matrix(xstans_primaries_t p, double out[9])
{
    struct cie_primaries c = primaries_cie(p);

    double xr = c.rx / c.ry, yr = 1.0, zr = (1.0 - c.rx - c.ry) / c.ry;
    double xg = c.gx / c.gy, yg = 1.0, zg = (1.0 - c.gx - c.gy) / c.gy;
    double xb = c.bx / c.by, yb = 1.0, zb = (1.0 - c.bx - c.by) / c.by;

    double m[9] = {
        xr, xg, xb,
        yr, yg, yb,
        zr, zg, zb,
    };
    double minv[9];
    mat3_invert(m, minv);

    double wx = c.wx / c.wy;
    double wy = 1.0;
    double wz = (1.0 - c.wx - c.wy) / c.wy;

    double sr = minv[0] * wx + minv[1] * wy + minv[2] * wz;
    double sg = minv[3] * wx + minv[4] * wy + minv[5] * wz;
    double sb = minv[6] * wx + minv[7] * wy + minv[8] * wz;

    out[0] = sr * xr; out[1] = sg * xg; out[2] = sb * xb;
    out[3] = sr * yr; out[4] = sg * yg; out[5] = sb * yb;
    out[6] = sr * zr; out[7] = sg * zg; out[8] = sb * zb;
}

xstans_color_state_t
xstans_color_state_srgb(void)
{
    return (xstans_color_state_t) {
        .primaries = XSTANS_PRIMARIES_SRGB,
        .transfer = XSTANS_TRANSFER_SRGB,
        .tonemap = XSTANS_TONEMAP_CLIP,
        .min_luminance_nits = 0.2f,
        .max_luminance_nits = 80.0f,
        .reference_white_nits = 80.0f,
        .hdr_enabled = false,
    };
}

xstans_color_state_t
xstans_color_state_p3_d65(void)
{
    return (xstans_color_state_t) {
        .primaries = XSTANS_PRIMARIES_P3_D65,
        .transfer = XSTANS_TRANSFER_SRGB,
        .tonemap = XSTANS_TONEMAP_CLIP,
        .min_luminance_nits = 0.2f,
        .max_luminance_nits = 80.0f,
        .reference_white_nits = 80.0f,
        .hdr_enabled = false,
    };
}

bool
xstans_color_state_equal(const xstans_color_state_t *a,
                         const xstans_color_state_t *b)
{
    if (a == b)
        return true;
    if (!a || !b)
        return false;
    return a->primaries == b->primaries &&
           a->transfer == b->transfer &&
           a->tonemap == b->tonemap &&
           a->hdr_enabled == b->hdr_enabled &&
           fabsf(a->min_luminance_nits - b->min_luminance_nits) < 1e-4f &&
           fabsf(a->max_luminance_nits - b->max_luminance_nits) < 0.5f &&
           fabsf(a->reference_white_nits - b->reference_white_nits) < 0.5f;
}

xstans_color_state_t
xstans_color_state_hdr10(float max_nits, float min_nits)
{
    float peak = (max_nits >= 100.0f && max_nits <= 10000.0f) ? max_nits : 1000.0f;
    float floor_nits = (min_nits >= 0.0f && min_nits < peak) ? min_nits : 0.005f;
    return (xstans_color_state_t) {
        .primaries = XSTANS_PRIMARIES_BT2020,
        .transfer = XSTANS_TRANSFER_PQ,
        .tonemap = XSTANS_TONEMAP_BT2390,
        .min_luminance_nits = floor_nits,
        .max_luminance_nits = peak,
        .reference_white_nits = 203.0f,
        .hdr_enabled = true,
    };
}

void
xstans_color_gamut_matrix(xstans_primaries_t src,
                          xstans_primaries_t dst,
                          float out_mat3[9])
{
    if (!out_mat3)
        return;

    if (src == dst) {
        static const float k_ident[9] = {
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 1.0f,
        };
        memcpy(out_mat3, k_ident, sizeof(k_ident));
        return;
    }

    double src_to_xyz[9], dst_to_xyz[9], xyz_to_dst[9], res[9];
    rgb_to_xyz_matrix(src, src_to_xyz);
    rgb_to_xyz_matrix(dst, dst_to_xyz);
    mat3_invert(dst_to_xyz, xyz_to_dst);
    mat3_mul(xyz_to_dst, src_to_xyz, res);

    for (int i = 0; i < 9; i++)
        out_mat3[i] = (float) res[i];
}

float
xstans_eotf_srgb(float v)
{
    if (v <= 0.0f)
        return 0.0f;
    if (v <= 0.04045f)
        return v / 12.92f;
    return (float) pow(((double) v + 0.055) / 1.055, 2.4);
}

float
xstans_oetf_srgb(float v)
{
    if (v <= 0.0f)
        return 0.0f;
    if (v <= 0.0031308f)
        return v * 12.92f;
    return (float) (1.055 * pow((double) v, 1.0 / 2.4) - 0.055);
}

float
xstans_eotf_pq(float v)
{
    if (v <= 0.0f)
        return 0.0f;
    if (v >= 1.0f)
        return (float) PQ_PEAK_NITS;

    double vp = pow((double) v, 1.0 / PQ_M2);
    double num = fmax(vp - PQ_C1, 0.0);
    double den = PQ_C2 - PQ_C3 * vp;
    if (den <= 0.0)
        return (float) PQ_PEAK_NITS;
    return (float) (PQ_PEAK_NITS * pow(num / den, 1.0 / PQ_M1));
}

float
xstans_oetf_pq(float nits)
{
    if (nits <= 0.0f)
        return 0.0f;
    double y = (double) nits / PQ_PEAK_NITS;
    if (y >= 1.0)
        return 1.0f;

    double ym = pow(y, PQ_M1);
    double num = PQ_C1 + PQ_C2 * ym;
    double den = 1.0 + PQ_C3 * ym;
    return (float) pow(num / den, PQ_M2);
}

float
xstans_eotf_hlg(float v)
{
    if (v <= 0.0f)
        return 0.0f;
    if (v >= 1.0f)
        return 1.0f;
    double e = (double) v;
    if (e <= 0.5)
        return (float) ((e * e) / 3.0);
    return (float) ((exp((e - HLG_C) / HLG_A) + HLG_B) / 12.0);
}

float
xstans_oetf_hlg(float v)
{
    if (v <= 0.0f)
        return 0.0f;
    if (v >= 1.0f)
        return 1.0f;
    double l = (double) v;
    if (l <= (1.0 / 12.0))
        return (float) sqrt(3.0 * l);
    return (float) (HLG_A * log(12.0 * l - HLG_B) + HLG_C);
}

float
xstans_tonemap_reinhard(float nits, float dst_max_nits)
{
    if (nits <= 0.0f || dst_max_nits <= 0.0f)
        return 0.0f;
    double x = (double) nits / (double) dst_max_nits;
    return (float) ((x / (1.0 + x)) * (double) dst_max_nits);
}

float
xstans_tonemap_bt2390(float nits, float src_max_nits, float dst_max_nits)
{
    if (nits <= 0.0f || dst_max_nits <= 0.0f)
        return 0.0f;
    if (src_max_nits <= dst_max_nits || src_max_nits <= 0.0f)
        return (nits > dst_max_nits) ? dst_max_nits : nits;

    /* Work in normalized PQ space [0, 1] per ITU-R BT.2390-11 Annex 5.4.1 */
    double lw_src = (double) xstans_oetf_pq(src_max_nits);
    double lw_dst = (double) xstans_oetf_pq(dst_max_nits);
    double e1 = (double) xstans_oetf_pq(nits) / lw_src;
    if (e1 <= 0.0)
        return 0.0f;
    if (e1 >= 1.0)
        return dst_max_nits;

    double max_lum = lw_dst / lw_src;
    double ks = 1.5 * max_lum - 0.5;
    if (ks < 0.0)
        ks = 0.0;

    double e2;
    if (e1 < ks) {
        e2 = e1;
    } else {
        double denom = 1.0 - ks;
        double t = (denom > 1e-6) ? ((e1 - ks) / denom) : 1.0;
        double t2 = t * t;
        double t3 = t2 * t;
        e2 = (2.0 * t3 - 3.0 * t2 + 1.0) * ks +
             (t3 - 2.0 * t2 + t) * denom +
             (-2.0 * t3 + 3.0 * t2) * max_lum;
    }

    float out_nits = xstans_eotf_pq((float) (e2 * lw_src));
    if (out_nits > dst_max_nits)
        out_nits = dst_max_nits;
    return out_nits;
}

static uint16_t
encode_cie_00002(double v)
{
    if (v <= 0.0)
        return 0;
    long enc = lround(v / 0.00002);
    if (enc < 0)
        return 0;
    if (enc > 50000)
        return 50000;
    return (uint16_t) enc;
}

void
xstans_color_build_hdr_infoframe(const xstans_color_state_t *state,
                                 xstans_cta_hdr_infoframe_t *out_frame)
{
    if (!out_frame)
        return;

    memset(out_frame, 0, sizeof(*out_frame));
    xstans_color_state_t st = state ? *state : xstans_color_state_srgb();

    switch (st.transfer) {
    case XSTANS_TRANSFER_PQ:
        out_frame->eotf = 2; /* SMPTE ST 2084 */
        break;
    case XSTANS_TRANSFER_HLG:
        out_frame->eotf = 3; /* ITU-R BT.2100 HLG */
        break;
    default:
        out_frame->eotf = 0; /* Traditional gamma - SDR */
        break;
    }
    out_frame->metadata_type = 0; /* Static Metadata Type 1 */

    struct cie_primaries c = primaries_cie(st.primaries);
    out_frame->display_primaries_x[0] = encode_cie_00002(c.rx);
    out_frame->display_primaries_y[0] = encode_cie_00002(c.ry);
    out_frame->display_primaries_x[1] = encode_cie_00002(c.gx);
    out_frame->display_primaries_y[1] = encode_cie_00002(c.gy);
    out_frame->display_primaries_x[2] = encode_cie_00002(c.bx);
    out_frame->display_primaries_y[2] = encode_cie_00002(c.by);
    out_frame->white_point_x = encode_cie_00002(c.wx);
    out_frame->white_point_y = encode_cie_00002(c.wy);

    long max_l = lround((double) st.max_luminance_nits);
    if (max_l < 0) max_l = 0;
    if (max_l > 65535) max_l = 65535;
    out_frame->max_display_mastering_luminance = (uint16_t) max_l;
    out_frame->max_cll = (uint16_t) max_l;

    long min_l = lround((double) st.min_luminance_nits * 10000.0);
    if (min_l < 0) min_l = 0;
    if (min_l > 65535) min_l = 65535;
    out_frame->min_display_mastering_luminance = (uint16_t) min_l;

    long fall = lround((double) st.reference_white_nits);
    if (fall < 0) fall = 0;
    if (fall > max_l) fall = max_l;
    out_frame->max_fall = (uint16_t) fall;
}

size_t
xstans_color_build_glsl_fragment(const xstans_color_state_t *src,
                                 const xstans_color_state_t *dst,
                                 bool is_gles,
                                 char *buf,
                                 size_t buf_len)
{
    if (!buf || buf_len == 0)
        return 0;

    xstans_color_state_t s = src ? *src : xstans_color_state_srgb();
    xstans_color_state_t d = dst ? *dst : xstans_color_state_srgb();

    const char *decode_expr = "decode_srgb(rgb) * u_ref_white_nits";
    if (s.transfer == XSTANS_TRANSFER_PQ)
        decode_expr = "decode_pq(rgb)";
    else if (s.transfer == XSTANS_TRANSFER_LINEAR)
        decode_expr = "max(rgb, vec3(0.0)) * u_ref_white_nits";
    else if (s.transfer == XSTANS_TRANSFER_HLG)
        decode_expr = "decode_hlg(rgb) * u_src_max_nits";

    const char *tonemap_expr = "rgb = clamp(rgb, vec3(0.0), vec3(u_dst_max_nits));";
    if (d.tonemap == XSTANS_TONEMAP_BT2390 || s.tonemap == XSTANS_TONEMAP_BT2390)
        tonemap_expr = "rgb = tonemap_bt2390(rgb, u_src_max_nits, u_dst_max_nits);";
    else if (d.tonemap == XSTANS_TONEMAP_REINHARD || s.tonemap == XSTANS_TONEMAP_REINHARD)
        tonemap_expr = "rgb = (rgb / (vec3(u_dst_max_nits) + rgb)) * u_dst_max_nits;";

    const char *encode_expr = "encode_srgb(rgb / max(u_dst_max_nits, 1.0))";
    if (d.transfer == XSTANS_TRANSFER_PQ)
        encode_expr = "encode_pq(rgb)";
    else if (d.transfer == XSTANS_TRANSFER_LINEAR)
        encode_expr = "rgb / max(u_ref_white_nits, 1.0)";
    else if (d.transfer == XSTANS_TRANSFER_HLG)
        encode_expr = "encode_hlg(rgb / max(u_dst_max_nits, 1.0))";

    int n = snprintf(
        buf, buf_len,
        "%s\n"
        "%s\n"
        "in vec2 v_texcoord;\n"
        "out vec4 frag_color;\n"
        "uniform sampler2D u_tex;\n"
        "uniform mat3 u_gamut_matrix;\n"
        "uniform float u_src_max_nits;\n"
        "uniform float u_dst_max_nits;\n"
        "uniform float u_ref_white_nits;\n"
        "uniform float u_alpha;\n"
        "uniform float u_opaque;\n"
        "\n"
        "vec3 decode_srgb(vec3 c) {\n"
        "    vec3 lo = c / 12.92;\n"
        "    vec3 hi = pow((max(c, 0.0) + 0.055) / 1.055, vec3(2.4));\n"
        "    return mix(lo, hi, greaterThan(c, vec3(0.04045)));\n"
        "}\n"
        "vec3 encode_srgb(vec3 c) {\n"
        "    c = clamp(c, 0.0, 1.0);\n"
        "    vec3 lo = c * 12.92;\n"
        "    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;\n"
        "    return mix(lo, hi, greaterThan(c, vec3(0.0031308)));\n"
        "}\n"
        "vec3 decode_pq(vec3 c) {\n"
        "    const float m1 = 0.1593017578125;\n"
        "    const float m2 = 78.84375;\n"
        "    const float c1 = 0.8359375;\n"
        "    const float c2 = 18.8515625;\n"
        "    const float c3 = 18.6875;\n"
        "    vec3 vp = pow(clamp(c, 0.0, 1.0), vec3(1.0 / m2));\n"
        "    vec3 num = max(vp - c1, 0.0);\n"
        "    vec3 den = max(c2 - c3 * vp, 1e-6);\n"
        "    return 10000.0 * pow(num / den, vec3(1.0 / m1));\n"
        "}\n"
        "vec3 encode_pq(vec3 nits) {\n"
        "    const float m1 = 0.1593017578125;\n"
        "    const float m2 = 78.84375;\n"
        "    const float c1 = 0.8359375;\n"
        "    const float c2 = 18.8515625;\n"
        "    const float c3 = 18.6875;\n"
        "    vec3 ym = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(m1));\n"
        "    return pow((c1 + c2 * ym) / (1.0 + c3 * ym), vec3(m2));\n"
        "}\n"
        "vec3 decode_hlg(vec3 c) {\n"
        "    c = clamp(c, 0.0, 1.0);\n"
        "    vec3 lo = (c * c) / 3.0;\n"
        "    vec3 hi = (exp((c - 0.55991073) / 0.17883277) + 0.28466892) / 12.0;\n"
        "    return mix(lo, hi, greaterThan(c, vec3(0.5)));\n"
        "}\n"
        "vec3 encode_hlg(vec3 c) {\n"
        "    c = clamp(c, 0.0, 1.0);\n"
        "    vec3 lo = sqrt(3.0 * c);\n"
        "    vec3 hi = 0.17883277 * log(max(12.0 * c - 0.28466892, 1e-6)) + 0.55991073;\n"
        "    return mix(lo, hi, greaterThan(c, vec3(1.0 / 12.0)));\n"
        "}\n"
        "vec3 tonemap_bt2390(vec3 nits, float src_max, float dst_max) {\n"
        "    if (src_max <= dst_max) return min(nits, vec3(dst_max));\n"
        "    float l = max(max(nits.r, nits.g), nits.b);\n"
        "    if (l <= 1e-5) return vec3(0.0);\n"
        "    float lw_s = encode_pq(vec3(src_max)).r;\n"
        "    float lw_d = encode_pq(vec3(dst_max)).r;\n"
        "    float e1 = clamp(encode_pq(vec3(l)).r / max(lw_s, 1e-6), 0.0, 1.0);\n"
        "    float max_lum = lw_d / max(lw_s, 1e-6);\n"
        "    float ks = max(1.5 * max_lum - 0.5, 0.0);\n"
        "    float e2 = e1;\n"
        "    if (e1 >= ks) {\n"
        "        float den = max(1.0 - ks, 1e-6);\n"
        "        float t = (e1 - ks) / den;\n"
        "        float t2 = t * t; float t3 = t2 * t;\n"
        "        e2 = (2.0*t3 - 3.0*t2 + 1.0)*ks + (t3 - 2.0*t2 + t)*den + (-2.0*t3 + 3.0*t2)*max_lum;\n"
        "    }\n"
        "    float out_l = min(decode_pq(vec3(e2 * lw_s)).r, dst_max);\n"
        "    return nits * (out_l / l);\n"
        "}\n"
        "void main() {\n"
        "    vec4 texel = texture(u_tex, v_texcoord);\n"
        "    vec3 rgb = texel.rgb;\n"
        "    rgb = %s;\n"
        "    rgb = max(u_gamut_matrix * rgb, vec3(0.0));\n"
        "    %s\n"
        "    float out_a = mix(texel.a, 1.0, u_opaque) * u_alpha;\n"
        "    frag_color = vec4((%s) * u_alpha, out_a);\n"
        "}\n",
        is_gles ? "#version 300 es" : "#version 330 core",
        is_gles ? "precision highp float;" : "",
        decode_expr,
        tonemap_expr,
        encode_expr);

    return (n > 0) ? (size_t) n : 0;
}
