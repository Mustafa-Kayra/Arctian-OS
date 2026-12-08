#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <EGL/egl.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <arctian/gfx.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* =========================================================================
 * Constants & Internal Limits
 * ========================================================================= */
#define AGL_MAX_MV_STACK        32
#define AGL_MAX_PROJ_STACK      32
#define AGL_MAX_TEX_STACK       16
#define AGL_MAX_TEXTURES        256
#define AGL_MAX_LIGHTS          8
#define AGL_MAX_TEXTURE_SIZE    2048
#define AGL_MAX_CLIP_VERTS      16

typedef struct {
    float x, y, z, w;
    float r, g, b, a;
    float u, v;
} agl_clip_vert_t;

typedef struct {
    float sx, sy, sz;
    float inv_w;
    float rw, gw, bw, aw;
    float uw, vw;
} agl_screen_vert_t;

typedef struct {
    float pos[4];
    float norm[3];
    float col[4];
    float tex[2];
} agl_input_vert_t;

typedef struct {
    GLuint    id;
    int       used;
    int       w;
    int       h;
    uint32_t *argb;
    GLint     min_filter;
    GLint     mag_filter;
    GLint     wrap_s;
    GLint     wrap_t;
} agl_texture_t;

typedef struct {
    int   enabled;
    float ambient[4];
    float diffuse[4];
    float specular[4];
    float position[4]; /* stored in eye space */
} agl_light_t;

typedef struct {
    float ambient[4];
    float diffuse[4];
    float specular[4];
    float emission[4];
    float shininess;
} agl_material_t;

/* =========================================================================
 * EGL Structures
 * ========================================================================= */
struct agl_display {
    int                  initialized;
    EGLNativeDisplayType native_display;
};

struct agl_config {
    EGLint config_id;
    EGLint red_size;
    EGLint green_size;
    EGLint blue_size;
    EGLint alpha_size;
    EGLint depth_size;
    EGLint stencil_size;
    EGLint surface_type;
    EGLint renderable_type;
};

struct agl_surface {
    int               magic;
    int               width;
    int               height;
    int               fd;
    int               owns_fd;
    int               is_pbuffer;
    int               should_close;
    uint32_t         *mmap_fb;
    uint32_t         *color;
    float            *depth;
    ArctianEGLWindow *native_desc;
};

struct agl_context {
    int               magic;
    int               viewport_inited;

    struct agl_surface *draw_surf;
    struct agl_surface *read_surf;

    /* Error */
    GLenum            last_error;

    /* Clear state */
    float             clear_r, clear_g, clear_b, clear_a;
    uint32_t          clear_argb;
    float             clear_depth;

    /* Depth / Blend / Alpha / Cull / Scissor */
    int               depth_test;
    int               depth_mask;
    GLenum            depth_func;
    float             depth_near;
    float             depth_far;

    int               blend_enabled;
    GLenum            blend_src;
    GLenum            blend_dst;

    int               alpha_test;
    GLenum            alpha_func;
    float             alpha_ref;

    int               cull_face;
    GLenum            cull_mode;
    GLenum            front_face;
    GLenum            polygon_mode;
    GLenum            shade_model;

    int               scissor_test;
    GLint             sc_x, sc_y, sc_w, sc_h;

    GLint             vp_x, vp_y, vp_w, vp_h;
    GLboolean         color_mask[4];
    GLint             unpack_align;
    GLint             pack_align;
    GLfloat           line_width;
    GLfloat           point_size;

    /* Matrix stacks */
    GLenum            matrix_mode;
    float             mv_stack[AGL_MAX_MV_STACK][16];
    int               mv_top;
    float             proj_stack[AGL_MAX_PROJ_STACK][16];
    int               proj_top;
    float             tex_stack[AGL_MAX_TEX_STACK][16];
    int               tex_top;

    /* Current attributes */
    float             cur_col[4];
    float             cur_tex[2];
    float             cur_norm[3];

    /* Immediate mode vertex buffer */
    int               in_begin;
    GLenum            begin_mode;
    agl_input_vert_t *imm_verts;
    size_t            imm_count;
    size_t            imm_cap;

    /* Lighting */
    int               lighting;
    int               color_material;
    int               normalize;
    GLenum            color_mat_mode;
    float             light_model_ambient[4];
    agl_light_t       lights[AGL_MAX_LIGHTS];
    agl_material_t    material;

    /* Texturing */
    int               tex2d_enabled;
    GLuint            bound_tex;
    GLenum            tex_env_mode;
    agl_texture_t     textures[AGL_MAX_TEXTURES];

    /* Client state / Vertex arrays */
    int               va_pos_en;
    GLint             va_pos_size;
    GLenum            va_pos_type;
    GLsizei           va_pos_stride;
    const void       *va_pos_ptr;

    int               va_col_en;
    GLint             va_col_size;
    GLenum            va_col_type;
    GLsizei           va_col_stride;
    const void       *va_col_ptr;

    int               va_tex_en;
    GLint             va_tex_size;
    GLenum            va_tex_type;
    GLsizei           va_tex_stride;
    const void       *va_tex_ptr;

    int               va_norm_en;
    GLenum            va_norm_type;
    GLsizei           va_norm_stride;
    const void       *va_norm_ptr;
};

#define AGL_SURF_MAGIC 0x53555246
#define AGL_CTX_MAGIC  0x43545831

static struct agl_display s_egl_dpy = { 0, 0 };
static const struct agl_config s_egl_configs[2] = {
    {
        1, 8, 8, 8, 8, 32, 0,
        EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_OPENGL_BIT | EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT
    },
    {
        2, 8, 8, 8, 0, 32, 0,
        EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_OPENGL_BIT | EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT
    }
};

static EGLint              s_egl_error = EGL_SUCCESS;
static EGLenum             s_egl_api = EGL_OPENGL_API;
static struct agl_display *s_cur_dpy = NULL;
static struct agl_context *s_cur_ctx = NULL;

/* =========================================================================
 * Small Utility Helpers
 * ========================================================================= */
static inline float clampf01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static inline int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint32_t pack_argb_f(float r, float g, float b, float a) {
    uint32_t ir = (uint32_t)(clampf01(r) * 255.0f + 0.5f);
    uint32_t ig = (uint32_t)(clampf01(g) * 255.0f + 0.5f);
    uint32_t ib = (uint32_t)(clampf01(b) * 255.0f + 0.5f);
    uint32_t ia = (uint32_t)(clampf01(a) * 255.0f + 0.5f);
    return (ia << 24) | (ir << 16) | (ig << 8) | ib;
}

static void gl_set_error(GLenum err) {
    if (s_cur_ctx && s_cur_ctx->last_error == GL_NO_ERROR) {
        s_cur_ctx->last_error = err;
    }
}

/* =========================================================================
 * 4x4 Column-Major Matrix Helpers
 * ========================================================================= */
static void mat4_identity(float *m) {
    memset(m, 0, sizeof(float) * 16u);
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

static void mat4_mul(float *out, const float *a, const float *b) {
    float r[16];
    for (int c = 0; c < 4; c++) {
        for (int row = 0; row < 4; row++) {
            r[c * 4 + row] =
                a[0 * 4 + row] * b[c * 4 + 0] +
                a[1 * 4 + row] * b[c * 4 + 1] +
                a[2 * 4 + row] * b[c * 4 + 2] +
                a[3 * 4 + row] * b[c * 4 + 3];
        }
    }
    memcpy(out, r, sizeof(r));
}

static void mat4_mul_vec4(const float *m, const float *v, float *out) {
    float x = v[0], y = v[1], z = v[2], w = v[3];
    out[0] = m[0] * x + m[4] * y + m[8]  * z + m[12] * w;
    out[1] = m[1] * x + m[5] * y + m[9]  * z + m[13] * w;
    out[2] = m[2] * x + m[6] * y + m[10] * z + m[14] * w;
    out[3] = m[3] * x + m[7] * y + m[11] * z + m[15] * w;
}

/* Normal matrix: inverse-transpose of upper-left 3x3 of M */
static void mat4_normal_mat3(const float *m, float n3[9]) {
    float a00 = m[0], a01 = m[4], a02 = m[8];
    float a10 = m[1], a11 = m[5], a12 = m[9];
    float a20 = m[2], a21 = m[6], a22 = m[10];

    float c00 = a11 * a22 - a12 * a21;
    float c01 = -(a10 * a22 - a12 * a20);
    float c02 = a10 * a21 - a11 * a20;

    float c10 = -(a01 * a22 - a02 * a21);
    float c11 = a00 * a22 - a02 * a20;
    float c12 = -(a00 * a21 - a01 * a20);

    float c20 = a01 * a12 - a02 * a11;
    float c21 = -(a00 * a12 - a02 * a10);
    float c22 = a00 * a11 - a01 * a10;

    float det = a00 * c00 + a01 * c01 + a02 * c02;
    if (fabsf(det) < 1e-12f) {
        n3[0] = 1.0f; n3[1] = 0.0f; n3[2] = 0.0f;
        n3[3] = 0.0f; n3[4] = 1.0f; n3[5] = 0.0f;
        n3[6] = 0.0f; n3[7] = 0.0f; n3[8] = 1.0f;
        return;
    }
    float inv = 1.0f / det;
    /* Row-major cofactor matrix divided by det is inverse-transpose */
    n3[0] = c00 * inv; n3[1] = c01 * inv; n3[2] = c02 * inv;
    n3[3] = c10 * inv; n3[4] = c11 * inv; n3[5] = c12 * inv;
    n3[6] = c20 * inv; n3[7] = c21 * inv; n3[8] = c22 * inv;
}

static float *ctx_cur_matrix(struct agl_context *ctx) {
    switch (ctx->matrix_mode) {
        case GL_PROJECTION: return ctx->proj_stack[ctx->proj_top];
        case GL_TEXTURE:    return ctx->tex_stack[ctx->tex_top];
        case GL_MODELVIEW:
        default:            return ctx->mv_stack[ctx->mv_top];
    }
}

/* =========================================================================
 * Lighting Evaluation (Eye Space)
 * ========================================================================= */
static void compute_lighting(const struct agl_context *ctx,
                             const float eye[4],
                             const float n_eye[3],
                             const float vcol[4],
                             float out_col[4]) {
    float nx = n_eye[0], ny = n_eye[1], nz = n_eye[2];
    float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
    if (nlen > 1e-8f) {
        float inv = 1.0f / nlen;
        nx *= inv;
        ny *= inv;
        nz *= inv;
    }

    const float *mat_amb = ctx->color_material ? vcol : ctx->material.ambient;
    const float *mat_dif = ctx->color_material ? vcol : ctx->material.diffuse;

    float r = ctx->material.emission[0] + ctx->light_model_ambient[0] * mat_amb[0];
    float g = ctx->material.emission[1] + ctx->light_model_ambient[1] * mat_amb[1];
    float b = ctx->material.emission[2] + ctx->light_model_ambient[2] * mat_amb[2];

    float vx = -eye[0], vy = -eye[1], vz = -eye[2];
    float vlen = sqrtf(vx * vx + vy * vy + vz * vz);
    if (vlen > 1e-8f) {
        float inv = 1.0f / vlen;
        vx *= inv;
        vy *= inv;
        vz *= inv;
    }

    for (int i = 0; i < AGL_MAX_LIGHTS; i++) {
        const agl_light_t *lt = &ctx->lights[i];
        if (!lt->enabled) continue;

        float lx, ly, lz;
        if (lt->position[3] == 0.0f) {
            lx = lt->position[0];
            ly = lt->position[1];
            lz = lt->position[2];
        } else {
            lx = lt->position[0] - eye[0];
            ly = lt->position[1] - eye[1];
            lz = lt->position[2] - eye[2];
        }
        float llen = sqrtf(lx * lx + ly * ly + lz * lz);
        if (llen > 1e-8f) {
            float inv = 1.0f / llen;
            lx *= inv;
            ly *= inv;
            lz *= inv;
        }

        r += lt->ambient[0] * mat_amb[0];
        g += lt->ambient[1] * mat_amb[1];
        b += lt->ambient[2] * mat_amb[2];

        float ndotl = nx * lx + ny * ly + nz * lz;
        if (ndotl > 0.0f) {
            r += ndotl * lt->diffuse[0] * mat_dif[0];
            g += ndotl * lt->diffuse[1] * mat_dif[1];
            b += ndotl * lt->diffuse[2] * mat_dif[2];

            if (ctx->material.shininess > 0.0f) {
                float hx = lx + vx, hy = ly + vy, hz = lz + vz;
                float hlen = sqrtf(hx * hx + hy * hy + hz * hz);
                if (hlen > 1e-8f) {
                    float inv = 1.0f / hlen;
                    hx *= inv;
                    hy *= inv;
                    hz *= inv;
                    float ndoth = nx * hx + ny * hy + nz * hz;
                    if (ndoth > 0.0f) {
                        float spec = powf(ndoth, ctx->material.shininess);
                        r += spec * lt->specular[0] * ctx->material.specular[0];
                        g += spec * lt->specular[1] * ctx->material.specular[1];
                        b += spec * lt->specular[2] * ctx->material.specular[2];
                    }
                }
            }
        }
    }

    out_col[0] = clampf01(r);
    out_col[1] = clampf01(g);
    out_col[2] = clampf01(b);
    out_col[3] = clampf01(mat_dif[3]);
}

/* =========================================================================
 * Depth, Alpha & Blend Helpers
 * ========================================================================= */
static inline int test_compare(GLenum func, float incoming, float stored) {
    switch (func) {
        case GL_NEVER:    return 0;
        case GL_LESS:     return incoming < stored;
        case GL_EQUAL:    return incoming == stored;
        case GL_LEQUAL:   return incoming <= stored;
        case GL_GREATER:  return incoming > stored;
        case GL_NOTEQUAL: return incoming != stored;
        case GL_GEQUAL:   return incoming >= stored;
        case GL_ALWAYS:
        default:          return 1;
    }
}

static inline uint32_t blend_pixel(uint32_t dst, uint32_t src,
                                   GLenum sfactor, GLenum dfactor) {
    uint32_t sr = (src >> 16) & 0xFFu;
    uint32_t sg = (src >> 8) & 0xFFu;
    uint32_t sb = src & 0xFFu;
    uint32_t sa = (src >> 24) & 0xFFu;

    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = dst & 0xFFu;
    uint32_t da = (dst >> 24) & 0xFFu;

    /* Fast common path: GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA */
    if (sfactor == GL_SRC_ALPHA && dfactor == GL_ONE_MINUS_SRC_ALPHA) {
        if (sa == 0u) return dst;
        if (sa == 255u) return src;
        uint32_t inv = 255u - sa;
        uint32_t rr = (sr * sa + dr * inv + 127u) / 255u;
        uint32_t gg = (sg * sa + dg * inv + 127u) / 255u;
        uint32_t bb = (sb * sa + db * inv + 127u) / 255u;
        uint32_t aa = (sa * sa + da * inv + 127u) / 255u;
        return (aa << 24) | (rr << 16) | (gg << 8) | bb;
    }

    uint32_t sfr = 255, sfg = 255, sfb = 255, sfa = 255;
    switch (sfactor) {
        case GL_ZERO:                sfr = sfg = sfb = sfa = 0; break;
        case GL_ONE:                 sfr = sfg = sfb = sfa = 255; break;
        case GL_SRC_COLOR:           sfr = sr; sfg = sg; sfb = sb; sfa = sa; break;
        case GL_ONE_MINUS_SRC_COLOR: sfr = 255 - sr; sfg = 255 - sg; sfb = 255 - sb; sfa = 255 - sa; break;
        case GL_DST_COLOR:           sfr = dr; sfg = dg; sfb = db; sfa = da; break;
        case GL_ONE_MINUS_DST_COLOR: sfr = 255 - dr; sfg = 255 - dg; sfb = 255 - db; sfa = 255 - da; break;
        case GL_SRC_ALPHA:           sfr = sfg = sfb = sfa = sa; break;
        case GL_ONE_MINUS_SRC_ALPHA: sfr = sfg = sfb = sfa = 255 - sa; break;
        case GL_DST_ALPHA:           sfr = sfg = sfb = sfa = da; break;
        case GL_ONE_MINUS_DST_ALPHA: sfr = sfg = sfb = sfa = 255 - da; break;
        case GL_SRC_ALPHA_SATURATE: {
            uint32_t m = (sa < (255u - da)) ? sa : (255u - da);
            sfr = sfg = sfb = m;
            sfa = 255u;
            break;
        }
        default: break;
    }

    uint32_t dfr = 0, dfg = 0, dfb = 0, dfa = 0;
    switch (dfactor) {
        case GL_ZERO:                dfr = dfg = dfb = dfa = 0; break;
        case GL_ONE:                 dfr = dfg = dfb = dfa = 255; break;
        case GL_SRC_COLOR:           dfr = sr; dfg = sg; dfb = sb; dfa = sa; break;
        case GL_ONE_MINUS_SRC_COLOR: dfr = 255 - sr; dfg = 255 - sg; dfb = 255 - sb; dfa = 255 - sa; break;
        case GL_DST_COLOR:           dfr = dr; dfg = dg; dfb = db; dfa = da; break;
        case GL_ONE_MINUS_DST_COLOR: dfr = 255 - dr; dfg = 255 - dg; dfb = 255 - db; dfa = 255 - da; break;
        case GL_SRC_ALPHA:           dfr = dfg = dfb = dfa = sa; break;
        case GL_ONE_MINUS_SRC_ALPHA: dfr = dfg = dfb = dfa = 255 - sa; break;
        case GL_DST_ALPHA:           dfr = dfg = dfb = dfa = da; break;
        case GL_ONE_MINUS_DST_ALPHA: dfr = dfg = dfb = dfa = 255 - da; break;
        default: break;
    }

    uint32_t rr = (sr * sfr + dr * dfr + 127u) / 255u;
    uint32_t gg = (sg * sfg + dg * dfg + 127u) / 255u;
    uint32_t bb = (sb * sfb + db * dfb + 127u) / 255u;
    uint32_t aa = (sa * sfa + da * dfa + 127u) / 255u;
    if (rr > 255u) rr = 255u;
    if (gg > 255u) gg = 255u;
    if (bb > 255u) bb = 255u;
    if (aa > 255u) aa = 255u;
    return (aa << 24) | (rr << 16) | (gg << 8) | bb;
}

/* =========================================================================
 * Texture Lookup
 * ========================================================================= */
static const agl_texture_t *get_active_texture(const struct agl_context *ctx) {
    if (!ctx->tex2d_enabled) return NULL;
    if (ctx->bound_tex >= AGL_MAX_TEXTURES) return NULL;
    const agl_texture_t *t = &ctx->textures[ctx->bound_tex];
    if (!t->used || !t->argb || t->w <= 0 || t->h <= 0) return NULL;
    return t;
}

static inline float apply_wrap(float coord, GLint wrap) {
    if (wrap == GL_REPEAT) {
        coord = coord - floorf(coord);
        if (coord < 0.0f) coord += 1.0f;
        return coord;
    }
    if (coord < 0.0f) return 0.0f;
    if (coord > 1.0f) return 1.0f;
    return coord;
}

static inline uint32_t sample_texture(const agl_texture_t *t, float u, float v) {
    u = apply_wrap(u, t->wrap_s);
    v = apply_wrap(v, t->wrap_t);

    if (t->mag_filter == GL_LINEAR || t->min_filter == GL_LINEAR) {
        float fx = u * (float)t->w - 0.5f;
        float fy = v * (float)t->h - 0.5f;
        int x0 = (int)floorf(fx);
        int y0 = (int)floorf(fy);
        float tx = fx - (float)x0;
        float ty = fy - (float)y0;
        int x1 = x0 + 1;
        int y1 = y0 + 1;

        if (t->wrap_s == GL_REPEAT) {
            x0 = ((x0 % t->w) + t->w) % t->w;
            x1 = ((x1 % t->w) + t->w) % t->w;
        } else {
            x0 = clampi(x0, 0, t->w - 1);
            x1 = clampi(x1, 0, t->w - 1);
        }
        if (t->wrap_t == GL_REPEAT) {
            y0 = ((y0 % t->h) + t->h) % t->h;
            y1 = ((y1 % t->h) + t->h) % t->h;
        } else {
            y0 = clampi(y0, 0, t->h - 1);
            y1 = clampi(y1, 0, t->h - 1);
        }

        uint32_t c00 = t->argb[y0 * t->w + x0];
        uint32_t c10 = t->argb[y0 * t->w + x1];
        uint32_t c01 = t->argb[y1 * t->w + x0];
        uint32_t c11 = t->argb[y1 * t->w + x1];

        uint32_t wx = (uint32_t)(tx * 256.0f);
        uint32_t wy = (uint32_t)(ty * 256.0f);
        uint32_t iwx = 256u - wx;
        uint32_t iwy = 256u - wy;

        uint32_t w00 = iwx * iwy;
        uint32_t w10 = wx  * iwy;
        uint32_t w01 = iwx * wy;
        uint32_t w11 = wx  * wy;

        uint32_t a = ((((c00 >> 24) & 0xFFu) * w00 + ((c10 >> 24) & 0xFFu) * w10 +
                       ((c01 >> 24) & 0xFFu) * w01 + ((c11 >> 24) & 0xFFu) * w11) >> 16) & 0xFFu;
        uint32_t r = ((((c00 >> 16) & 0xFFu) * w00 + ((c10 >> 16) & 0xFFu) * w10 +
                       ((c01 >> 16) & 0xFFu) * w01 + ((c11 >> 16) & 0xFFu) * w11) >> 16) & 0xFFu;
        uint32_t g = ((((c00 >>  8) & 0xFFu) * w00 + ((c10 >>  8) & 0xFFu) * w10 +
                       ((c01 >>  8) & 0xFFu) * w01 + ((c11 >>  8) & 0xFFu) * w11) >> 16) & 0xFFu;
        uint32_t b = ((( c00        & 0xFFu) * w00 + ( c10        & 0xFFu) * w10 +
                       ( c01        & 0xFFu) * w01 + ( c11        & 0xFFu) * w11) >> 16) & 0xFFu;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }

    int ix = (int)(u * (float)t->w);
    int iy = (int)(v * (float)t->h);
    if (ix >= t->w) ix = t->w - 1;
    if (iy >= t->h) iy = t->h - 1;
    if (ix < 0) ix = 0;
    if (iy < 0) iy = 0;
    return t->argb[iy * t->w + ix];
}

static inline uint32_t combine_tex_env(GLenum mode, uint32_t texel,
                                       uint32_t vr, uint32_t vg, uint32_t vb, uint32_t va) {
    uint32_t ta = (texel >> 24) & 0xFFu;
    uint32_t tr = (texel >> 16) & 0xFFu;
    uint32_t tg = (texel >> 8) & 0xFFu;
    uint32_t tb = texel & 0xFFu;

    switch (mode) {
        case GL_REPLACE:
            return texel;
        case GL_DECAL: {
            uint32_t inv = 255u - ta;
            uint32_t rr = (vr * inv + tr * ta + 127u) / 255u;
            uint32_t gg = (vg * inv + tg * ta + 127u) / 255u;
            uint32_t bb = (vb * inv + tb * ta + 127u) / 255u;
            return (va << 24) | (rr << 16) | (gg << 8) | bb;
        }
        case GL_ADD: {
            uint32_t rr = vr + tr; if (rr > 255u) rr = 255u;
            uint32_t gg = vg + tg; if (gg > 255u) gg = 255u;
            uint32_t bb = vb + tb; if (bb > 255u) bb = 255u;
            uint32_t aa = (va * ta + 127u) / 255u;
            return (aa << 24) | (rr << 16) | (gg << 8) | bb;
        }
        case GL_MODULATE:
        default: {
            uint32_t rr = (vr * tr + 127u) / 255u;
            uint32_t gg = (vg * tg + 127u) / 255u;
            uint32_t bb = (vb * tb + 127u) / 255u;
            uint32_t aa = (va * ta + 127u) / 255u;
            return (aa << 24) | (rr << 16) | (gg << 8) | bb;
        }
    }
}

/* =========================================================================
 * Clipping & Rasterization
 * ========================================================================= */
static void get_clip_bounds(const struct agl_context *ctx, int *x0, int *y0, int *x1, int *y1) {
    struct agl_surface *s = ctx->draw_surf;
    int bx0 = 0, by0 = 0, bx1 = s->width, by1 = s->height;
    if (ctx->scissor_test) {
        int sx0 = ctx->sc_x;
        int sy0 = s->height - (ctx->sc_y + ctx->sc_h);
        int sx1 = sx0 + ctx->sc_w;
        int sy1 = s->height - ctx->sc_y;
        if (sx0 > bx0) bx0 = sx0;
        if (sy0 > by0) by0 = sy0;
        if (sx1 < bx1) bx1 = sx1;
        if (sy1 < by1) by1 = sy1;
    }
    if (bx1 < bx0) bx1 = bx0;
    if (by1 < by0) by1 = by0;
    *x0 = bx0;
    *y0 = by0;
    *x1 = bx1;
    *y1 = by1;
}

static inline void write_fragment(struct agl_context *ctx, int idx, float z, uint32_t col) {
    struct agl_surface *s = ctx->draw_surf;
    if (ctx->alpha_test) {
        float a = (float)((col >> 24) & 0xFFu) / 255.0f;
        if (!test_compare(ctx->alpha_func, a, ctx->alpha_ref)) return;
    }
    if (ctx->depth_test) {
        if (!test_compare(ctx->depth_func, z, s->depth[idx])) return;
        if (ctx->depth_mask) s->depth[idx] = z;
    }

    uint32_t out = col;
    if (ctx->blend_enabled) {
        out = blend_pixel(s->color[idx], col, ctx->blend_src, ctx->blend_dst);
    }

    if (ctx->color_mask[0] && ctx->color_mask[1] && ctx->color_mask[2] && ctx->color_mask[3]) {
        s->color[idx] = out;
    } else {
        uint32_t dst = s->color[idx];
        uint32_t mask = 0u;
        if (ctx->color_mask[3]) mask |= 0xFF000000u;
        if (ctx->color_mask[0]) mask |= 0x00FF0000u;
        if (ctx->color_mask[1]) mask |= 0x0000FF00u;
        if (ctx->color_mask[2]) mask |= 0x000000FFu;
        s->color[idx] = (dst & ~mask) | (out & mask);
    }
}

static void rasterize_point(struct agl_context *ctx, const agl_screen_vert_t *v) {
    int bx0, by0, bx1, by1;
    get_clip_bounds(ctx, &bx0, &by0, &bx1, &by1);
    struct agl_surface *s = ctx->draw_surf;

    int half = (int)(ctx->point_size * 0.5f);
    if (half < 0) half = 0;
    int cx = (int)floorf(v->sx);
    int cy = (int)floorf(v->sy);

    float w = (v->inv_w != 0.0f) ? (1.0f / v->inv_w) : 1.0f;
    uint32_t vr = (uint32_t)(clampf01(v->rw * w) * 255.0f + 0.5f);
    uint32_t vg = (uint32_t)(clampf01(v->gw * w) * 255.0f + 0.5f);
    uint32_t vb = (uint32_t)(clampf01(v->bw * w) * 255.0f + 0.5f);
    uint32_t va = (uint32_t)(clampf01(v->aw * w) * 255.0f + 0.5f);
    uint32_t col = (va << 24) | (vr << 16) | (vg << 8) | vb;

    const agl_texture_t *tex = get_active_texture(ctx);
    if (tex) {
        uint32_t texel = sample_texture(tex, v->uw * w, v->vw * w);
        col = combine_tex_env(ctx->tex_env_mode, texel, vr, vg, vb, va);
    }

    for (int y = cy - half; y <= cy + half; y++) {
        if (y < by0 || y >= by1) continue;
        for (int x = cx - half; x <= cx + half; x++) {
            if (x < bx0 || x >= bx1) continue;
            write_fragment(ctx, y * s->width + x, v->sz, col);
        }
    }
}

static void rasterize_line(struct agl_context *ctx,
                           const agl_screen_vert_t *a,
                           const agl_screen_vert_t *b) {
    int bx0, by0, bx1, by1;
    get_clip_bounds(ctx, &bx0, &by0, &bx1, &by1);
    struct agl_surface *s = ctx->draw_surf;

    float dx = b->sx - a->sx;
    float dy = b->sy - a->sy;
    int steps = (int)ceilf(fmaxf(fabsf(dx), fabsf(dy)));
    if (steps <= 0) {
        rasterize_point(ctx, a);
        return;
    }

    const agl_texture_t *tex = get_active_texture(ctx);
    float inv_steps = 1.0f / (float)steps;

    for (int i = 0; i <= steps; i++) {
        float t = (float)i * inv_steps;
        int x = (int)floorf(a->sx + dx * t);
        int y = (int)floorf(a->sy + dy * t);
        if (x < bx0 || x >= bx1 || y < by0 || y >= by1) continue;

        float z = a->sz + (b->sz - a->sz) * t;
        float iw = a->inv_w + (b->inv_w - a->inv_w) * t;
        float w = (iw != 0.0f) ? (1.0f / iw) : 1.0f;

        uint32_t vr = (uint32_t)(clampf01((a->rw + (b->rw - a->rw) * t) * w) * 255.0f + 0.5f);
        uint32_t vg = (uint32_t)(clampf01((a->gw + (b->gw - a->gw) * t) * w) * 255.0f + 0.5f);
        uint32_t vb = (uint32_t)(clampf01((a->bw + (b->bw - a->bw) * t) * w) * 255.0f + 0.5f);
        uint32_t va = (uint32_t)(clampf01((a->aw + (b->aw - a->aw) * t) * w) * 255.0f + 0.5f);
        uint32_t col = (va << 24) | (vr << 16) | (vg << 8) | vb;

        if (tex) {
            float u = (a->uw + (b->uw - a->uw) * t) * w;
            float v = (a->vw + (b->vw - a->vw) * t) * w;
            uint32_t texel = sample_texture(tex, u, v);
            col = combine_tex_env(ctx->tex_env_mode, texel, vr, vg, vb, va);
        }

        write_fragment(ctx, y * s->width + x, z, col);
    }
}

static inline int is_top_left_fp(int64_t ax, int64_t ay, int64_t bx, int64_t by) {
    int64_t dx = bx - ax;
    int64_t dy = by - ay;
    return (dy < 0) || (dy == 0 && dx > 0);
}

static void rasterize_screen_tri(struct agl_context *ctx,
                                 agl_screen_vert_t v0,
                                 agl_screen_vert_t v1,
                                 agl_screen_vert_t v2) {
    if (ctx->polygon_mode == GL_LINE) {
        rasterize_line(ctx, &v0, &v1);
        rasterize_line(ctx, &v1, &v2);
        rasterize_line(ctx, &v2, &v0);
        return;
    }
    if (ctx->polygon_mode == GL_POINT) {
        rasterize_point(ctx, &v0);
        rasterize_point(ctx, &v1);
        rasterize_point(ctx, &v2);
        return;
    }

    int bx0, by0, bx1, by1;
    get_clip_bounds(ctx, &bx0, &by0, &bx1, &by1);
    if (bx0 >= bx1 || by0 >= by1) return;

    /* 28.4 subpixel fixed-point coordinates for exact edge tests */
    int64_t x0 = (int64_t)llroundf(v0.sx * 16.0f);
    int64_t y0 = (int64_t)llroundf(v0.sy * 16.0f);
    int64_t x1 = (int64_t)llroundf(v1.sx * 16.0f);
    int64_t y1 = (int64_t)llroundf(v1.sy * 16.0f);
    int64_t x2 = (int64_t)llroundf(v2.sx * 16.0f);
    int64_t y2 = (int64_t)llroundf(v2.sy * 16.0f);

    int64_t area2 = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area2 == 0) return;
    if (area2 < 0) {
        agl_screen_vert_t tmp = v1; v1 = v2; v2 = tmp;
        int64_t tx = x1; x1 = x2; x2 = tx;
        int64_t ty = y1; y1 = y2; y2 = ty;
        area2 = -area2;
    }

    int64_t minx_fp = x0; if (x1 < minx_fp) minx_fp = x1; if (x2 < minx_fp) minx_fp = x2;
    int64_t maxx_fp = x0; if (x1 > maxx_fp) maxx_fp = x1; if (x2 > maxx_fp) maxx_fp = x2;
    int64_t miny_fp = y0; if (y1 < miny_fp) miny_fp = y1; if (y2 < miny_fp) miny_fp = y2;
    int64_t maxy_fp = y0; if (y1 > maxy_fp) maxy_fp = y1; if (y2 > maxy_fp) maxy_fp = y2;

    int minx = (int)((minx_fp + 7) >> 4);
    int maxx = (int)((maxx_fp + 15) >> 4);
    int miny = (int)((miny_fp + 7) >> 4);
    int maxy = (int)((maxy_fp + 15) >> 4);

    if (minx < bx0) minx = bx0;
    if (miny < by0) miny = by0;
    if (maxx >= bx1) maxx = bx1 - 1;
    if (maxy >= by1) maxy = by1 - 1;
    if (minx > maxx || miny > maxy) return;

    /* Edge increments for pixel step (+16 in 28.4) */
    int64_t a0 = (y2 - y1) * 16, b0 = (x1 - x2) * 16;
    int64_t a1 = (y0 - y2) * 16, b1 = (x2 - x0) * 16;
    int64_t a2 = (y1 - y0) * 16, b2 = (x0 - x1) * 16;

    /* Top-left fill rule bias: -1 if not top-left so test is >= 0 */
    int64_t bias0 = is_top_left_fp(x1, y1, x2, y2) ? 0 : -1;
    int64_t bias1 = is_top_left_fp(x2, y2, x0, y0) ? 0 : -1;
    int64_t bias2 = is_top_left_fp(x0, y0, x1, y1) ? 0 : -1;

    int64_t px0 = ((int64_t)minx << 4) + 8;
    int64_t py0 = ((int64_t)miny << 4) + 8;

    int64_t e0_row = (x2 - x1) * (py0 - y1) - (y2 - y1) * (px0 - x1) + bias0;
    int64_t e1_row = (x0 - x2) * (py0 - y2) - (y0 - y2) * (px0 - x2) + bias1;
    int64_t e2_row = (x1 - x0) * (py0 - y0) - (y1 - y0) * (px0 - x0) + bias2;

    float inv_area = 1.0f / (float)area2;
    struct agl_surface *s = ctx->draw_surf;
    const agl_texture_t *tex = get_active_texture(ctx);
    int stride = s->width;

    for (int y = miny; y <= maxy; y++) {
        int64_t e0 = e0_row;
        int64_t e1 = e1_row;
        int64_t e2 = e2_row;
        int row_off = y * stride;

        for (int x = minx; x <= maxx; x++) {
            if ((e0 | e1 | e2) >= 0) {
                float w0 = (float)(e0 - bias0) * inv_area;
                float w1 = (float)(e1 - bias1) * inv_area;
                float w2 = (float)(e2 - bias2) * inv_area;

                float z = w0 * v0.sz + w1 * v1.sz + w2 * v2.sz;
                int idx = row_off + x;

                if (!ctx->depth_test || test_compare(ctx->depth_func, z, s->depth[idx])) {
                    float iw = w0 * v0.inv_w + w1 * v1.inv_w + w2 * v2.inv_w;
                    float w = (iw > 1e-12f || iw < -1e-12f) ? (1.0f / iw) : 1.0f;

                    float rf = (w0 * v0.rw + w1 * v1.rw + w2 * v2.rw) * w;
                    float gf = (w0 * v0.gw + w1 * v1.gw + w2 * v2.gw) * w;
                    float bf = (w0 * v0.bw + w1 * v1.bw + w2 * v2.bw) * w;
                    float af = (w0 * v0.aw + w1 * v1.aw + w2 * v2.aw) * w;

                    uint32_t vr = (uint32_t)(clampf01(rf) * 255.0f + 0.5f);
                    uint32_t vg = (uint32_t)(clampf01(gf) * 255.0f + 0.5f);
                    uint32_t vb = (uint32_t)(clampf01(bf) * 255.0f + 0.5f);
                    uint32_t va = (uint32_t)(clampf01(af) * 255.0f + 0.5f);
                    uint32_t col = (va << 24) | (vr << 16) | (vg << 8) | vb;

                    if (tex) {
                        float u = (w0 * v0.uw + w1 * v1.uw + w2 * v2.uw) * w;
                        float v = (w0 * v0.vw + w1 * v1.vw + w2 * v2.vw) * w;
                        uint32_t texel = sample_texture(tex, u, v);
                        col = combine_tex_env(ctx->tex_env_mode, texel, vr, vg, vb, va);
                    }

                    int pass = 1;
                    if (ctx->alpha_test) {
                        float fa = (float)((col >> 24) & 0xFFu) / 255.0f;
                        pass = test_compare(ctx->alpha_func, fa, ctx->alpha_ref);
                    }

                    if (pass) {
                        if (ctx->depth_test && ctx->depth_mask) {
                            s->depth[idx] = z;
                        }
                        uint32_t out = col;
                        if (ctx->blend_enabled) {
                            out = blend_pixel(s->color[idx], col, ctx->blend_src, ctx->blend_dst);
                        }
                        if (ctx->color_mask[0] && ctx->color_mask[1] &&
                            ctx->color_mask[2] && ctx->color_mask[3]) {
                            s->color[idx] = out;
                        } else {
                            uint32_t dst = s->color[idx];
                            uint32_t mask = 0u;
                            if (ctx->color_mask[3]) mask |= 0xFF000000u;
                            if (ctx->color_mask[0]) mask |= 0x00FF0000u;
                            if (ctx->color_mask[1]) mask |= 0x0000FF00u;
                            if (ctx->color_mask[2]) mask |= 0x000000FFu;
                            s->color[idx] = (dst & ~mask) | (out & mask);
                        }
                    }
                }
            }
            e0 -= a0;
            e1 -= a1;
            e2 -= a2;
        }
        e0_row -= b0;
        e1_row -= b1;
        e2_row -= b2;
    }
}

static void clip_to_screen(const struct agl_context *ctx,
                           const agl_clip_vert_t *cv,
                           agl_screen_vert_t *sv,
                           float *ndc_x, float *ndc_y) {
    float inv_w = (fabsf(cv->w) > 1e-8f) ? (1.0f / cv->w) : 1.0f;
    float nx = cv->x * inv_w;
    float ny = cv->y * inv_w;
    float nz = cv->z * inv_w;

    if (ndc_x) *ndc_x = nx;
    if (ndc_y) *ndc_y = ny;

    sv->sx = (float)ctx->vp_x + (nx * 0.5f + 0.5f) * (float)ctx->vp_w;
    sv->sy = (float)ctx->vp_y + (0.5f - ny * 0.5f) * (float)ctx->vp_h;
    sv->sz = ctx->depth_near + (nz * 0.5f + 0.5f) * (ctx->depth_far - ctx->depth_near);
    sv->inv_w = inv_w;
    sv->rw = cv->r * inv_w;
    sv->gw = cv->g * inv_w;
    sv->bw = cv->b * inv_w;
    sv->aw = cv->a * inv_w;
    sv->uw = cv->u * inv_w;
    sv->vw = cv->v * inv_w;
}

static unsigned clip_outcode(const agl_clip_vert_t *v) {
    unsigned c = 0u;
    if (v->x < -v->w) c |= 1u;
    if (v->x >  v->w) c |= 2u;
    if (v->y < -v->w) c |= 4u;
    if (v->y >  v->w) c |= 8u;
    if (v->z < -v->w) c |= 16u;
    if (v->z >  v->w) c |= 32u;
    return c;
}

static float plane_eval(const agl_clip_vert_t *v, int plane) {
    switch (plane) {
        case 0:  return v->w + v->x; /* x >= -w */
        case 1:  return v->w - v->x; /* x <=  w */
        case 2:  return v->w + v->y; /* y >= -w */
        case 3:  return v->w - v->y; /* y <=  w */
        case 4:  return v->w + v->z; /* z >= -w */
        case 5:
        default: return v->w - v->z; /* z <=  w */
    }
}

static agl_clip_vert_t lerp_clip_vert(const agl_clip_vert_t *a,
                                      const agl_clip_vert_t *b, float t) {
    agl_clip_vert_t r;
    r.x = a->x + (b->x - a->x) * t;
    r.y = a->y + (b->y - a->y) * t;
    r.z = a->z + (b->z - a->z) * t;
    r.w = a->w + (b->w - a->w) * t;
    r.r = a->r + (b->r - a->r) * t;
    r.g = a->g + (b->g - a->g) * t;
    r.b = a->b + (b->b - a->b) * t;
    r.a = a->a + (b->a - a->a) * t;
    r.u = a->u + (b->u - a->u) * t;
    r.v = a->v + (b->v - a->v) * t;
    return r;
}

static int clip_polygon_plane(const agl_clip_vert_t *in, int in_n,
                              agl_clip_vert_t *out, int plane) {
    if (in_n <= 0) return 0;
    int out_n = 0;
    const agl_clip_vert_t *prev = &in[in_n - 1];
    float prev_d = plane_eval(prev, plane);

    for (int i = 0; i < in_n; i++) {
        const agl_clip_vert_t *cur = &in[i];
        float cur_d = plane_eval(cur, plane);
        int prev_in = (prev_d >= 0.0f);
        int cur_in  = (cur_d >= 0.0f);

        if (cur_in != prev_in) {
            float denom = prev_d - cur_d;
            float t = (fabsf(denom) > 1e-12f) ? (prev_d / denom) : 0.0f;
            t = clampf01(t);
            if (out_n < AGL_MAX_CLIP_VERTS) {
                out[out_n++] = lerp_clip_vert(prev, cur, t);
            }
        }
        if (cur_in && out_n < AGL_MAX_CLIP_VERTS) {
            out[out_n++] = *cur;
        }
        prev = cur;
        prev_d = cur_d;
    }
    return out_n;
}

static void submit_clip_triangle(struct agl_context *ctx,
                                 const agl_clip_vert_t *c0,
                                 const agl_clip_vert_t *c1,
                                 const agl_clip_vert_t *c2) {
    if (!ctx->draw_surf || !ctx->draw_surf->color) return;

    unsigned o0 = clip_outcode(c0);
    unsigned o1 = clip_outcode(c1);
    unsigned o2 = clip_outcode(c2);
    if (o0 & o1 & o2) return; /* Trivially outside */

    agl_clip_vert_t buf_a[AGL_MAX_CLIP_VERTS];
    agl_clip_vert_t buf_b[AGL_MAX_CLIP_VERTS];
    buf_a[0] = *c0;
    buf_a[1] = *c1;
    buf_a[2] = *c2;
    int n = 3;

    unsigned any_out = o0 | o1 | o2;
    if (any_out != 0u) {
        agl_clip_vert_t *src = buf_a;
        agl_clip_vert_t *dst = buf_b;
        for (int p = 0; p < 6; p++) {
            if (!(any_out & (1u << p))) continue;
            n = clip_polygon_plane(src, n, dst, p);
            if (n < 3) return;
            agl_clip_vert_t *tmp = src; src = dst; dst = tmp;
        }
        if (src != buf_a) {
            memcpy(buf_a, src, (size_t)n * sizeof(agl_clip_vert_t));
        }
    }

    for (int i = 1; i + 1 < n; i++) {
        agl_screen_vert_t s0, s1, s2;
        float nx0, ny0, nx1, ny1, nx2, ny2;
        clip_to_screen(ctx, &buf_a[0],     &s0, &nx0, &ny0);
        clip_to_screen(ctx, &buf_a[i],     &s1, &nx1, &ny1);
        clip_to_screen(ctx, &buf_a[i + 1], &s2, &nx2, &ny2);

        if (ctx->cull_face) {
            if (ctx->cull_mode == GL_FRONT_AND_BACK) continue;
            float ndc_area2 = (nx1 - nx0) * (ny2 - ny0) - (ny1 - ny0) * (nx2 - nx0);
            int is_front = (ctx->front_face == GL_CCW) ? (ndc_area2 > 0.0f) : (ndc_area2 < 0.0f);
            if ((ctx->cull_mode == GL_BACK && !is_front) ||
                (ctx->cull_mode == GL_FRONT && is_front)) {
                continue;
            }
        }
        rasterize_screen_tri(ctx, s0, s1, s2);
    }
}

static void submit_clip_line(struct agl_context *ctx,
                           agl_clip_vert_t a,
                           agl_clip_vert_t b) {
    if (!ctx->draw_surf || !ctx->draw_surf->color) return;
    unsigned oa = clip_outcode(&a);
    unsigned ob = clip_outcode(&b);
    if (oa & ob) return;

    unsigned any_out = oa | ob;
    if (any_out != 0u) {
        for (int p = 0; p < 6; p++) {
            if (!(any_out & (1u << p))) continue;
            float da = plane_eval(&a, p);
            float db = plane_eval(&b, p);
            if (da < 0.0f && db < 0.0f) return;
            if (da < 0.0f) {
                float t = da / (da - db);
                a = lerp_clip_vert(&a, &b, clampf01(t));
            } else if (db < 0.0f) {
                float t = da / (da - db);
                b = lerp_clip_vert(&a, &b, clampf01(t));
            }
        }
    }
    agl_screen_vert_t sa, sb;
    clip_to_screen(ctx, &a, &sa, NULL, NULL);
    clip_to_screen(ctx, &b, &sb, NULL, NULL);
    rasterize_line(ctx, &sa, &sb);
}

static void transform_input_vertex(const struct agl_context *ctx,
                                   const agl_input_vert_t *in,
                                   const float norm_mat[9],
                                   agl_clip_vert_t *out) {
    const float *mv   = ctx->mv_stack[ctx->mv_top];
    const float *proj = ctx->proj_stack[ctx->proj_top];
    const float *tmat = ctx->tex_stack[ctx->tex_top];

    float eye[4];
    mat4_mul_vec4(mv, in->pos, eye);

    float clip[4];
    mat4_mul_vec4(proj, eye, clip);

    float tc_in[4] = { in->tex[0], in->tex[1], 0.0f, 1.0f };
    float tc_out[4];
    mat4_mul_vec4(tmat, tc_in, tc_out);

    float col[4] = { in->col[0], in->col[1], in->col[2], in->col[3] };
    if (ctx->lighting) {
        float ne[3];
        ne[0] = norm_mat[0] * in->norm[0] + norm_mat[1] * in->norm[1] + norm_mat[2] * in->norm[2];
        ne[1] = norm_mat[3] * in->norm[0] + norm_mat[4] * in->norm[1] + norm_mat[5] * in->norm[2];
        ne[2] = norm_mat[6] * in->norm[0] + norm_mat[7] * in->norm[1] + norm_mat[8] * in->norm[2];
        compute_lighting(ctx, eye, ne, in->col, col);
    }

    out->x = clip[0];
    out->y = clip[1];
    out->z = clip[2];
    out->w = clip[3];
    out->r = col[0];
    out->g = col[1];
    out->b = col[2];
    out->a = col[3];
    out->u = tc_out[0];
    out->v = tc_out[1];
}

static void dispatch_primitive_batch(struct agl_context *ctx, GLenum mode,
                                     const agl_input_vert_t *verts, size_t count) {
    if (!ctx->draw_surf || count == 0) return;

    float norm_mat[9];
    if (ctx->lighting) {
        mat4_normal_mat3(ctx->mv_stack[ctx->mv_top], norm_mat);
    } else {
        memset(norm_mat, 0, sizeof(norm_mat));
    }

    agl_clip_vert_t *cv = (agl_clip_vert_t *)malloc(count * sizeof(agl_clip_vert_t));
    if (!cv) {
        gl_set_error(GL_OUT_OF_MEMORY);
        return;
    }
    for (size_t i = 0; i < count; i++) {
        transform_input_vertex(ctx, &verts[i], norm_mat, &cv[i]);
    }

    switch (mode) {
        case GL_POINTS:
            for (size_t i = 0; i < count; i++) {
                if (clip_outcode(&cv[i]) == 0u) {
                    agl_screen_vert_t sv;
                    clip_to_screen(ctx, &cv[i], &sv, NULL, NULL);
                    rasterize_point(ctx, &sv);
                }
            }
            break;

        case GL_LINES:
            for (size_t i = 0; i + 1 < count; i += 2) {
                submit_clip_line(ctx, cv[i], cv[i + 1]);
            }
            break;

        case GL_LINE_STRIP:
            for (size_t i = 0; i + 1 < count; i++) {
                submit_clip_line(ctx, cv[i], cv[i + 1]);
            }
            break;

        case GL_LINE_LOOP:
            for (size_t i = 0; i + 1 < count; i++) {
                submit_clip_line(ctx, cv[i], cv[i + 1]);
            }
            if (count >= 2) {
                submit_clip_line(ctx, cv[count - 1], cv[0]);
            }
            break;

        case GL_TRIANGLES:
            for (size_t i = 0; i + 2 < count; i += 3) {
                submit_clip_triangle(ctx, &cv[i], &cv[i + 1], &cv[i + 2]);
            }
            break;

        case GL_TRIANGLE_STRIP:
            for (size_t i = 0; i + 2 < count; i++) {
                if (i & 1u) {
                    submit_clip_triangle(ctx, &cv[i + 1], &cv[i], &cv[i + 2]);
                } else {
                    submit_clip_triangle(ctx, &cv[i], &cv[i + 1], &cv[i + 2]);
                }
            }
            break;

        case GL_TRIANGLE_FAN:
        case GL_POLYGON:
            for (size_t i = 1; i + 1 < count; i++) {
                submit_clip_triangle(ctx, &cv[0], &cv[i], &cv[i + 1]);
            }
            break;

        case GL_QUADS:
            for (size_t i = 0; i + 3 < count; i += 4) {
                submit_clip_triangle(ctx, &cv[i], &cv[i + 1], &cv[i + 2]);
                submit_clip_triangle(ctx, &cv[i], &cv[i + 2], &cv[i + 3]);
            }
            break;

        case GL_QUAD_STRIP:
            for (size_t i = 0; i + 3 < count; i += 2) {
                submit_clip_triangle(ctx, &cv[i], &cv[i + 1], &cv[i + 3]);
                submit_clip_triangle(ctx, &cv[i], &cv[i + 3], &cv[i + 2]);
            }
            break;

        default:
            gl_set_error(GL_INVALID_ENUM);
            break;
    }

    free(cv);
}

/* =========================================================================
 * EGL 1.4 Implementation
 * ========================================================================= */
EGLint eglGetError(void) {
    EGLint e = s_egl_error;
    s_egl_error = EGL_SUCCESS;
    return e;
}

EGLDisplay eglGetDisplay(EGLNativeDisplayType display_id) {
    s_egl_dpy.native_display = display_id;
    s_egl_error = EGL_SUCCESS;
    return (EGLDisplay)&s_egl_dpy;
}

EGLBoolean eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor) {
    if (dpy != (EGLDisplay)&s_egl_dpy) {
        s_egl_error = EGL_BAD_DISPLAY;
        return EGL_FALSE;
    }
    s_egl_dpy.initialized = 1;
    if (major) *major = 1;
    if (minor) *minor = 4;
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglTerminate(EGLDisplay dpy) {
    if (dpy != (EGLDisplay)&s_egl_dpy) {
        s_egl_error = EGL_BAD_DISPLAY;
        return EGL_FALSE;
    }
    s_egl_dpy.initialized = 0;
    s_cur_dpy = NULL;
    s_cur_ctx = NULL;
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

const char *eglQueryString(EGLDisplay dpy, EGLint name) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return NULL;
    }
    s_egl_error = EGL_SUCCESS;
    switch (name) {
        case EGL_VENDOR:      return "Arctian OS";
        case EGL_VERSION:     return "1.4 Arctian Software EGL";
        case EGL_CLIENT_APIS: return "OpenGL OpenGL_ES";
        case EGL_EXTENSIONS:  return "";
        default:
            s_egl_error = EGL_BAD_PARAMETER;
            return NULL;
    }
}

EGLBoolean eglGetConfigs(EGLDisplay dpy, EGLConfig *configs,
                         EGLint config_size, EGLint *num_config) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    if (!num_config) {
        s_egl_error = EGL_BAD_PARAMETER;
        return EGL_FALSE;
    }
    if (!configs) {
        *num_config = 2;
    } else {
        EGLint n = (config_size < 2) ? config_size : 2;
        for (EGLint i = 0; i < n; i++) configs[i] = (EGLConfig)&s_egl_configs[i];
        *num_config = n;
    }
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list,
                           EGLConfig *configs, EGLint config_size,
                           EGLint *num_config) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    if (!num_config) {
        s_egl_error = EGL_BAD_PARAMETER;
        return EGL_FALSE;
    }

    EGLint matched = 0;
    for (int ci = 0; ci < 2; ci++) {
        const struct agl_config *cfg = &s_egl_configs[ci];
        int ok = 1;
        if (attrib_list) {
            for (int i = 0; attrib_list[i] != EGL_NONE; i += 2) {
                EGLint k = attrib_list[i];
                EGLint v = attrib_list[i + 1];
                if (v == EGL_DONT_CARE) continue;
                switch (k) {
                    case EGL_RED_SIZE:        if (cfg->red_size < v) ok = 0; break;
                    case EGL_GREEN_SIZE:      if (cfg->green_size < v) ok = 0; break;
                    case EGL_BLUE_SIZE:       if (cfg->blue_size < v) ok = 0; break;
                    case EGL_ALPHA_SIZE:      if (cfg->alpha_size < v) ok = 0; break;
                    case EGL_DEPTH_SIZE:      if (cfg->depth_size < v) ok = 0; break;
                    case EGL_STENCIL_SIZE:    if (cfg->stencil_size < v) ok = 0; break;
                    case EGL_BUFFER_SIZE:     if ((cfg->red_size + cfg->green_size + cfg->blue_size + cfg->alpha_size) < v) ok = 0; break;
                    case EGL_SURFACE_TYPE:    if ((cfg->surface_type & v) != v) ok = 0; break;
                    case EGL_RENDERABLE_TYPE: if ((cfg->renderable_type & v) != v) ok = 0; break;
                    case EGL_CONFIG_ID:       if (cfg->config_id != v) ok = 0; break;
                    default: break;
                }
                if (!ok) break;
            }
        }
        if (ok) {
            if (configs && matched < config_size) {
                configs[matched] = (EGLConfig)cfg;
            }
            matched++;
        }
    }
    if (configs && matched > config_size) matched = config_size;
    *num_config = matched;
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglGetConfigAttrib(EGLDisplay dpy, EGLConfig config,
                              EGLint attribute, EGLint *value) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    if (!config || !value) {
        s_egl_error = EGL_BAD_CONFIG;
        return EGL_FALSE;
    }
    const struct agl_config *cfg = (const struct agl_config *)config;
    s_egl_error = EGL_SUCCESS;
    switch (attribute) {
        case EGL_CONFIG_ID:       *value = cfg->config_id; break;
        case EGL_RED_SIZE:        *value = cfg->red_size; break;
        case EGL_GREEN_SIZE:      *value = cfg->green_size; break;
        case EGL_BLUE_SIZE:       *value = cfg->blue_size; break;
        case EGL_ALPHA_SIZE:      *value = cfg->alpha_size; break;
        case EGL_DEPTH_SIZE:      *value = cfg->depth_size; break;
        case EGL_STENCIL_SIZE:    *value = cfg->stencil_size; break;
        case EGL_BUFFER_SIZE:     *value = cfg->red_size + cfg->green_size + cfg->blue_size + cfg->alpha_size; break;
        case EGL_SURFACE_TYPE:    *value = cfg->surface_type; break;
        case EGL_RENDERABLE_TYPE: *value = cfg->renderable_type; break;
        case EGL_CONFIG_CAVEAT:   *value = EGL_NONE; break;
        case EGL_MAX_PBUFFER_WIDTH:  *value = 2560; break;
        case EGL_MAX_PBUFFER_HEIGHT: *value = 1440; break;
        case EGL_MAX_PBUFFER_PIXELS: *value = 2560 * 1440; break;
        default:
            s_egl_error = EGL_BAD_ATTRIBUTE;
            return EGL_FALSE;
    }
    return EGL_TRUE;
}

static int agl_alloc_surface_buffers(struct agl_surface *s, int w, int h) {
    size_t px = (size_t)w * (size_t)h;
    uint32_t *c = (uint32_t *)calloc(px, sizeof(uint32_t));
    float *d = (float *)malloc(px * sizeof(float));
    if (!c || !d) {
        free(c);
        free(d);
        return -1;
    }
    for (size_t i = 0; i < px; i++) {
        c[i] = 0xFF000000u;
        d[i] = 1.0f;
    }
    s->color = c;
    s->depth = d;
    s->width = w;
    s->height = h;
    return 0;
}

static void parse_wh_attribs(const EGLint *attrib_list, int *w, int *h) {
    if (!attrib_list) return;
    for (int i = 0; attrib_list[i] != EGL_NONE; i += 2) {
        if (attrib_list[i] == EGL_WIDTH && attrib_list[i + 1] > 0)  *w = attrib_list[i + 1];
        if (attrib_list[i] == EGL_HEIGHT && attrib_list[i + 1] > 0) *h = attrib_list[i + 1];
    }
}

EGLSurface eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config,
                                  EGLNativeWindowType win,
                                  const EGLint *attrib_list) {
    (void)config;
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_NO_SURFACE;
    }

    int w = 640, h = 480;
    parse_wh_attribs(attrib_list, &w, &h);

    struct agl_surface *s = (struct agl_surface *)calloc(1, sizeof(*s));
    if (!s) {
        s_egl_error = EGL_BAD_ALLOC;
        return EGL_NO_SURFACE;
    }
    s->magic = AGL_SURF_MAGIC;
    s->fd = -1;

    uintptr_t uwin = (uintptr_t)win;
    if (uwin == 0u) {
        /* Headless offscreen buffer when EGL_DEFAULT_DISPLAY is used without a window */
        s->is_pbuffer = 1;
    } else if (uwin == 1u || uwin == 2u) {
        w = clampi(w, 160, 2560);
        h = clampi(h, 120, 1440);
        int fd = arctian_gfx_create("Arctian OpenGL", (uint32_t)w, (uint32_t)h, 0u);
        if (fd < 0) {
            free(s);
            s_egl_error = EGL_BAD_NATIVE_WINDOW;
            return EGL_NO_SURFACE;
        }
        uint32_t *fb = arctian_gfx_mmap(fd, (uint32_t)w, (uint32_t)h);
        if (!fb) {
            arctian_gfx_destroy(fd);
            free(s);
            s_egl_error = EGL_BAD_ALLOC;
            return EGL_NO_SURFACE;
        }
        s->fd = fd;
        s->owns_fd = 1;
        s->mmap_fb = fb;
    } else if (uwin >= 3u && uwin <= 65535u) {
        w = clampi(w, 160, 2560);
        h = clampi(h, 120, 1440);
        int fd = (int)uwin;
        uint32_t *fb = arctian_gfx_mmap(fd, (uint32_t)w, (uint32_t)h);
        if (!fb) {
            free(s);
            s_egl_error = EGL_BAD_NATIVE_WINDOW;
            return EGL_NO_SURFACE;
        }
        s->fd = fd;
        s->owns_fd = 0;
        s->mmap_fb = fb;
    } else {
        ArctianEGLWindow *nw = (ArctianEGLWindow *)(uintptr_t)uwin;
        if (nw->magic != EGL_ARCTIAN_WINDOW_MAGIC) {
            free(s);
            s_egl_error = EGL_BAD_NATIVE_WINDOW;
            return EGL_NO_SURFACE;
        }
        if (nw->width > 0) w = nw->width;
        if (nw->height > 0) h = nw->height;
        w = clampi(w, 160, 2560);
        h = clampi(h, 120, 1440);
        int fd = nw->fd;
        int owns = 0;
        if (fd < 0) {
            const char *title = (nw->title && nw->title[0]) ? nw->title : "Arctian OpenGL";
            fd = arctian_gfx_create(title, (uint32_t)w, (uint32_t)h, nw->flags);
            if (fd < 0) {
                free(s);
                s_egl_error = EGL_BAD_NATIVE_WINDOW;
                return EGL_NO_SURFACE;
            }
            nw->fd = fd;
            owns = 1;
        }
        uint32_t *fb = arctian_gfx_mmap(fd, (uint32_t)w, (uint32_t)h);
        if (!fb) {
            if (owns) {
                arctian_gfx_destroy(fd);
                nw->fd = -1;
            }
            free(s);
            s_egl_error = EGL_BAD_ALLOC;
            return EGL_NO_SURFACE;
        }
        s->fd = fd;
        s->owns_fd = owns;
        s->mmap_fb = fb;
        s->native_desc = nw;
        nw->width = w;
        nw->height = h;
    }

    if (agl_alloc_surface_buffers(s, w, h) != 0) {
        if (s->mmap_fb) munmap(s->mmap_fb, (size_t)w * (size_t)h * 4u);
        if (s->owns_fd && s->fd >= 0) arctian_gfx_destroy(s->fd);
        free(s);
        s_egl_error = EGL_BAD_ALLOC;
        return EGL_NO_SURFACE;
    }

    if (s->fd >= 0 && s->mmap_fb) {
        memcpy(s->mmap_fb, s->color, (size_t)w * (size_t)h * 4u);
        arctian_gfx_present(s->fd, 0, 0, (int32_t)w, (int32_t)h);
    }

    s_egl_error = EGL_SUCCESS;
    return (EGLSurface)s;
}

EGLSurface eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config,
                                   const EGLint *attrib_list) {
    (void)config;
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_NO_SURFACE;
    }
    int w = 640, h = 480;
    parse_wh_attribs(attrib_list, &w, &h);
    w = clampi(w, 1, 2560);
    h = clampi(h, 1, 1440);

    struct agl_surface *s = (struct agl_surface *)calloc(1, sizeof(*s));
    if (!s) {
        s_egl_error = EGL_BAD_ALLOC;
        return EGL_NO_SURFACE;
    }
    s->magic = AGL_SURF_MAGIC;
    s->fd = -1;
    s->is_pbuffer = 1;

    if (agl_alloc_surface_buffers(s, w, h) != 0) {
        free(s);
        s_egl_error = EGL_BAD_ALLOC;
        return EGL_NO_SURFACE;
    }
    s_egl_error = EGL_SUCCESS;
    return (EGLSurface)s;
}

EGLBoolean eglDestroySurface(EGLDisplay dpy, EGLSurface surface) {
    if (dpy != (EGLDisplay)&s_egl_dpy) {
        s_egl_error = EGL_BAD_DISPLAY;
        return EGL_FALSE;
    }
    struct agl_surface *s = (struct agl_surface *)surface;
    if (!s || s->magic != AGL_SURF_MAGIC) {
        s_egl_error = EGL_BAD_SURFACE;
        return EGL_FALSE;
    }
    if (s_cur_ctx && s_cur_ctx->draw_surf == s) s_cur_ctx->draw_surf = NULL;
    if (s_cur_ctx && s_cur_ctx->read_surf == s) s_cur_ctx->read_surf = NULL;

    if (s->mmap_fb && s->width > 0 && s->height > 0) {
        munmap(s->mmap_fb, (size_t)s->width * (size_t)s->height * 4u);
    }
    if (s->owns_fd && s->fd >= 0) {
        arctian_gfx_destroy(s->fd);
        if (s->native_desc) s->native_desc->fd = -1;
    }
    free(s->color);
    free(s->depth);
    s->magic = 0;
    free(s);
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface,
                           EGLint attribute, EGLint *value) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    struct agl_surface *s = (struct agl_surface *)surface;
    if (!s || s->magic != AGL_SURF_MAGIC || !value) {
        s_egl_error = EGL_BAD_SURFACE;
        return EGL_FALSE;
    }
    s_egl_error = EGL_SUCCESS;
    switch (attribute) {
        case EGL_WIDTH:                *value = s->width; break;
        case EGL_HEIGHT:               *value = s->height; break;
        case EGL_CONFIG_ID:            *value = 1; break;
        case EGL_RENDER_BUFFER:        *value = EGL_BACK_BUFFER; break;
        case EGL_SWAP_BEHAVIOR:        *value = EGL_BUFFER_PRESERVED; break;
        case EGL_ARCTIAN_NATIVE_FD:    *value = s->fd; break;
        case EGL_ARCTIAN_SHOULD_CLOSE: *value = s->should_close; break;
        default:
            s_egl_error = EGL_BAD_ATTRIBUTE;
            return EGL_FALSE;
    }
    return EGL_TRUE;
}

EGLBoolean eglBindAPI(EGLenum api) {
    if (api != EGL_OPENGL_API && api != EGL_OPENGL_ES_API) {
        s_egl_error = EGL_BAD_PARAMETER;
        return EGL_FALSE;
    }
    s_egl_api = api;
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLenum eglQueryAPI(void) {
    return s_egl_api;
}

EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config,
                            EGLContext share_context,
                            const EGLint *attrib_list) {
    (void)config;
    (void)share_context;
    (void)attrib_list;
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_NO_CONTEXT;
    }

    struct agl_context *ctx = (struct agl_context *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        s_egl_error = EGL_BAD_ALLOC;
        return EGL_NO_CONTEXT;
    }

    ctx->magic = AGL_CTX_MAGIC;
    ctx->clear_a = 1.0f;
    ctx->clear_argb = 0xFF000000u;
    ctx->clear_depth = 1.0f;

    ctx->depth_mask = 1;
    ctx->depth_func = GL_LESS;
    ctx->depth_near = 0.0f;
    ctx->depth_far = 1.0f;

    ctx->blend_src = GL_ONE;
    ctx->blend_dst = GL_ZERO;
    ctx->alpha_func = GL_ALWAYS;
    ctx->cull_mode = GL_BACK;
    ctx->front_face = GL_CCW;
    ctx->polygon_mode = GL_FILL;
    ctx->shade_model = GL_SMOOTH;

    ctx->color_mask[0] = GL_TRUE;
    ctx->color_mask[1] = GL_TRUE;
    ctx->color_mask[2] = GL_TRUE;
    ctx->color_mask[3] = GL_TRUE;
    ctx->unpack_align = 4;
    ctx->pack_align = 4;
    ctx->line_width = 1.0f;
    ctx->point_size = 1.0f;

    ctx->matrix_mode = GL_MODELVIEW;
    mat4_identity(ctx->mv_stack[0]);
    mat4_identity(ctx->proj_stack[0]);
    mat4_identity(ctx->tex_stack[0]);

    ctx->cur_col[0] = 1.0f;
    ctx->cur_col[1] = 1.0f;
    ctx->cur_col[2] = 1.0f;
    ctx->cur_col[3] = 1.0f;
    ctx->cur_norm[2] = 1.0f;

    ctx->tex_env_mode = GL_MODULATE;
    ctx->color_mat_mode = GL_AMBIENT_AND_DIFFUSE;
    ctx->light_model_ambient[0] = 0.2f;
    ctx->light_model_ambient[1] = 0.2f;
    ctx->light_model_ambient[2] = 0.2f;
    ctx->light_model_ambient[3] = 1.0f;

    for (int i = 0; i < AGL_MAX_LIGHTS; i++) {
        ctx->lights[i].ambient[3] = 1.0f;
        ctx->lights[i].position[2] = 1.0f; /* (0,0,1,0) */
        if (i == 0) {
            ctx->lights[i].diffuse[0] = 1.0f;
            ctx->lights[i].diffuse[1] = 1.0f;
            ctx->lights[i].diffuse[2] = 1.0f;
            ctx->lights[i].diffuse[3] = 1.0f;
            ctx->lights[i].specular[0] = 1.0f;
            ctx->lights[i].specular[1] = 1.0f;
            ctx->lights[i].specular[2] = 1.0f;
            ctx->lights[i].specular[3] = 1.0f;
        }
    }

    ctx->material.ambient[0] = 0.2f;
    ctx->material.ambient[1] = 0.2f;
    ctx->material.ambient[2] = 0.2f;
    ctx->material.ambient[3] = 1.0f;
    ctx->material.diffuse[0] = 0.8f;
    ctx->material.diffuse[1] = 0.8f;
    ctx->material.diffuse[2] = 0.8f;
    ctx->material.diffuse[3] = 1.0f;
    ctx->material.specular[3] = 1.0f;
    ctx->material.emission[3] = 1.0f;

    ctx->va_pos_size = 4; ctx->va_pos_type = GL_FLOAT;
    ctx->va_col_size = 4; ctx->va_col_type = GL_FLOAT;
    ctx->va_tex_size = 4; ctx->va_tex_type = GL_FLOAT;
    ctx->va_norm_type = GL_FLOAT;

    s_egl_error = EGL_SUCCESS;
    return (EGLContext)ctx;
}

EGLBoolean eglDestroyContext(EGLDisplay dpy, EGLContext ctx_h) {
    if (dpy != (EGLDisplay)&s_egl_dpy) {
        s_egl_error = EGL_BAD_DISPLAY;
        return EGL_FALSE;
    }
    struct agl_context *ctx = (struct agl_context *)ctx_h;
    if (!ctx || ctx->magic != AGL_CTX_MAGIC) {
        s_egl_error = EGL_BAD_CONTEXT;
        return EGL_FALSE;
    }
    if (s_cur_ctx == ctx) {
        s_cur_ctx = NULL;
        s_cur_dpy = NULL;
    }
    for (int i = 0; i < AGL_MAX_TEXTURES; i++) {
        free(ctx->textures[i].argb);
        ctx->textures[i].argb = NULL;
    }
    free(ctx->imm_verts);
    ctx->magic = 0;
    free(ctx);
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw,
                          EGLSurface read, EGLContext ctx_h) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_BAD_DISPLAY;
        return EGL_FALSE;
    }
    if (ctx_h == EGL_NO_CONTEXT) {
        s_cur_ctx = NULL;
        s_cur_dpy = NULL;
        s_egl_error = EGL_SUCCESS;
        return EGL_TRUE;
    }
    struct agl_context *ctx = (struct agl_context *)ctx_h;
    struct agl_surface *ds  = (struct agl_surface *)draw;
    struct agl_surface *rs  = (struct agl_surface *)read;
    if (ctx->magic != AGL_CTX_MAGIC) {
        s_egl_error = EGL_BAD_CONTEXT;
        return EGL_FALSE;
    }
    if ((ds && ds->magic != AGL_SURF_MAGIC) || (rs && rs->magic != AGL_SURF_MAGIC)) {
        s_egl_error = EGL_BAD_SURFACE;
        return EGL_FALSE;
    }

    ctx->draw_surf = ds;
    ctx->read_surf = rs ? rs : ds;
    if (ds && !ctx->viewport_inited) {
        ctx->vp_x = 0;
        ctx->vp_y = 0;
        ctx->vp_w = ds->width;
        ctx->vp_h = ds->height;
        ctx->sc_x = 0;
        ctx->sc_y = 0;
        ctx->sc_w = ds->width;
        ctx->sc_h = ds->height;
        ctx->viewport_inited = 1;
    }
    s_cur_ctx = ctx;
    s_cur_dpy = &s_egl_dpy;
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLContext eglGetCurrentContext(void) {
    return (EGLContext)s_cur_ctx;
}

EGLSurface eglGetCurrentSurface(EGLint readdraw) {
    if (!s_cur_ctx) return EGL_NO_SURFACE;
    if (readdraw == EGL_READ) return (EGLSurface)s_cur_ctx->read_surf;
    if (readdraw == EGL_DRAW) return (EGLSurface)s_cur_ctx->draw_surf;
    s_egl_error = EGL_BAD_PARAMETER;
    return EGL_NO_SURFACE;
}

EGLDisplay eglGetCurrentDisplay(void) {
    return (EGLDisplay)s_cur_dpy;
}

EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    struct agl_surface *s = (struct agl_surface *)surface;
    if (!s || s->magic != AGL_SURF_MAGIC) {
        s_egl_error = EGL_BAD_SURFACE;
        return EGL_FALSE;
    }
    if (s->fd >= 0 && s->mmap_fb && s->color) {
        memcpy(s->mmap_fb, s->color, (size_t)s->width * (size_t)s->height * 4u);
        arctian_gfx_present(s->fd, 0, 0, (int32_t)s->width, (int32_t)s->height);
    }
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

EGLBoolean eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    (void)interval;
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) {
        s_egl_error = EGL_NOT_INITIALIZED;
        return EGL_FALSE;
    }
    s_egl_error = EGL_SUCCESS;
    return EGL_TRUE;
}

void (*eglGetProcAddress(const char *procname))(void) {
    (void)procname;
    return NULL;
}

int eglArctianPollEvent(EGLDisplay dpy, EGLSurface surface,
                        ArctianEGLEvent *ev, int timeout_ms) {
    if (dpy != (EGLDisplay)&s_egl_dpy || !s_egl_dpy.initialized) return -1;
    struct agl_surface *s = (struct agl_surface *)surface;
    if (!s || s->magic != AGL_SURF_MAGIC || s->fd < 0 || !ev) return -1;

    arctian_gfx_event_t gev;
    memset(&gev, 0, sizeof(gev));
    int rc = arctian_gfx_poll(s->fd, &gev, timeout_ms);
    if (rc > 0) {
        if (gev.type == ARCTIAN_EV_CLOSE) {
            s->should_close = 1;
        } else if (gev.type == ARCTIAN_EV_RESIZE && gev.x > 0 && gev.y > 0) {
            int nw = clampi(gev.x, 160, 2560);
            int nh = clampi(gev.y, 120, 1440);
            if (nw != s->width || nh != s->height) {
                if (s->mmap_fb) {
                    munmap(s->mmap_fb, (size_t)s->width * (size_t)s->height * 4u);
                    s->mmap_fb = NULL;
                }
                if (arctian_gfx_resize(s->fd, (uint32_t)nw, (uint32_t)nh) == 0) {
                    uint32_t *nfb = arctian_gfx_mmap(s->fd, (uint32_t)nw, (uint32_t)nh);
                    if (nfb) {
                        uint32_t *nc = NULL;
                        float *nd = NULL;
                        size_t px = (size_t)nw * (size_t)nh;
                        nc = (uint32_t *)calloc(px, sizeof(uint32_t));
                        nd = (float *)malloc(px * sizeof(float));
                        if (nc && nd) {
                            for (size_t i = 0; i < px; i++) {
                                nc[i] = 0xFF000000u;
                                nd[i] = 1.0f;
                            }
                            free(s->color);
                            free(s->depth);
                            s->color = nc;
                            s->depth = nd;
                            s->mmap_fb = nfb;
                            s->width = nw;
                            s->height = nh;
                            if (s->native_desc) {
                                s->native_desc->width = nw;
                                s->native_desc->height = nh;
                            }
                        } else {
                            free(nc);
                            free(nd);
                            s->mmap_fb = nfb;
                        }
                    }
                }
            }
            gev.x = s->width;
            gev.y = s->height;
        }
        ev->type  = gev.type;
        ev->x     = gev.x;
        ev->y     = gev.y;
        ev->delta = gev.delta;
        ev->key   = gev.key;
        ev->mods  = gev.mods;
    }
    return rc;
}

/* =========================================================================
 * OpenGL 1.x State & Clearing
 * ========================================================================= */
void glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
    if (!s_cur_ctx) return;
    s_cur_ctx->clear_r = clampf01(red);
    s_cur_ctx->clear_g = clampf01(green);
    s_cur_ctx->clear_b = clampf01(blue);
    s_cur_ctx->clear_a = clampf01(alpha);
    s_cur_ctx->clear_argb = pack_argb_f(red, green, blue, alpha);
}

void glClearDepth(GLclampd depth) {
    if (!s_cur_ctx) return;
    s_cur_ctx->clear_depth = clampf01((float)depth);
}

void glClear(GLbitfield mask) {
    if (!s_cur_ctx || !s_cur_ctx->draw_surf) return;
    struct agl_context *ctx = s_cur_ctx;
    struct agl_surface *s = ctx->draw_surf;

    int x0, y0, x1, y1;
    get_clip_bounds(ctx, &x0, &y0, &x1, &y1);
    if (x0 >= x1 || y0 >= y1) return;

    int clear_col = (mask & GL_COLOR_BUFFER_BIT) != 0;
    int clear_dep = (mask & GL_DEPTH_BUFFER_BIT) != 0;
    uint32_t cargb = ctx->clear_argb;
    float cdep = ctx->clear_depth;

    if (x0 == 0 && y0 == 0 && x1 == s->width && y1 == s->height) {
        size_t n = (size_t)s->width * (size_t)s->height;
        if (clear_col && s->color) {
            for (size_t i = 0; i < n; i++) s->color[i] = cargb;
        }
        if (clear_dep && ctx->depth_mask && s->depth) {
            for (size_t i = 0; i < n; i++) s->depth[i] = cdep;
        }
    } else {
        for (int y = y0; y < y1; y++) {
            int row = y * s->width;
            if (clear_col && s->color) {
                for (int x = x0; x < x1; x++) s->color[row + x] = cargb;
            }
            if (clear_dep && ctx->depth_mask && s->depth) {
                for (int x = x0; x < x1; x++) s->depth[row + x] = cdep;
            }
        }
    }
}

static void set_cap(GLenum cap, int val) {
    if (!s_cur_ctx) return;
    struct agl_context *ctx = s_cur_ctx;
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + AGL_MAX_LIGHTS) {
        ctx->lights[cap - GL_LIGHT0].enabled = val;
        return;
    }
    switch (cap) {
        case GL_DEPTH_TEST:     ctx->depth_test = val; break;
        case GL_CULL_FACE:      ctx->cull_face = val; break;
        case GL_TEXTURE_2D:     ctx->tex2d_enabled = val; break;
        case GL_BLEND:          ctx->blend_enabled = val; break;
        case GL_ALPHA_TEST:     ctx->alpha_test = val; break;
        case GL_SCISSOR_TEST:   ctx->scissor_test = val; break;
        case GL_LIGHTING:       ctx->lighting = val; break;
        case GL_COLOR_MATERIAL: ctx->color_material = val; break;
        case GL_NORMALIZE:      ctx->normalize = val; break;
        case GL_DITHER:
        case GL_FOG:
        case GL_LINE_SMOOTH:    break;
        default:                gl_set_error(GL_INVALID_ENUM); break;
    }
}

void glEnable(GLenum cap)  { set_cap(cap, 1); }
void glDisable(GLenum cap) { set_cap(cap, 0); }

GLboolean glIsEnabled(GLenum cap) {
    if (!s_cur_ctx) return GL_FALSE;
    struct agl_context *ctx = s_cur_ctx;
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + AGL_MAX_LIGHTS) {
        return ctx->lights[cap - GL_LIGHT0].enabled ? GL_TRUE : GL_FALSE;
    }
    switch (cap) {
        case GL_DEPTH_TEST:     return ctx->depth_test ? GL_TRUE : GL_FALSE;
        case GL_CULL_FACE:      return ctx->cull_face ? GL_TRUE : GL_FALSE;
        case GL_TEXTURE_2D:     return ctx->tex2d_enabled ? GL_TRUE : GL_FALSE;
        case GL_BLEND:          return ctx->blend_enabled ? GL_TRUE : GL_FALSE;
        case GL_ALPHA_TEST:     return ctx->alpha_test ? GL_TRUE : GL_FALSE;
        case GL_SCISSOR_TEST:   return ctx->scissor_test ? GL_TRUE : GL_FALSE;
        case GL_LIGHTING:       return ctx->lighting ? GL_TRUE : GL_FALSE;
        case GL_COLOR_MATERIAL: return ctx->color_material ? GL_TRUE : GL_FALSE;
        case GL_NORMALIZE:      return ctx->normalize ? GL_TRUE : GL_FALSE;
        default:                return GL_FALSE;
    }
}

void glDepthFunc(GLenum func) {
    if (s_cur_ctx) s_cur_ctx->depth_func = func;
}

void glDepthMask(GLboolean flag) {
    if (s_cur_ctx) s_cur_ctx->depth_mask = flag ? 1 : 0;
}

void glDepthRange(GLclampd near_val, GLclampd far_val) {
    if (!s_cur_ctx) return;
    s_cur_ctx->depth_near = clampf01((float)near_val);
    s_cur_ctx->depth_far  = clampf01((float)far_val);
}

void glBlendFunc(GLenum sfactor, GLenum dfactor) {
    if (!s_cur_ctx) return;
    s_cur_ctx->blend_src = sfactor;
    s_cur_ctx->blend_dst = dfactor;
}

void glAlphaFunc(GLenum func, GLclampf ref) {
    if (!s_cur_ctx) return;
    s_cur_ctx->alpha_func = func;
    s_cur_ctx->alpha_ref = clampf01(ref);
}

void glCullFace(GLenum mode) {
    if (s_cur_ctx) s_cur_ctx->cull_mode = mode;
}

void glFrontFace(GLenum mode) {
    if (s_cur_ctx) s_cur_ctx->front_face = mode;
}

void glPolygonMode(GLenum face, GLenum mode) {
    (void)face;
    if (s_cur_ctx) s_cur_ctx->polygon_mode = mode;
}

void glShadeModel(GLenum mode) {
    if (s_cur_ctx) s_cur_ctx->shade_model = mode;
}

void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!s_cur_ctx) return;
    if (width < 0 || height < 0) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    struct agl_surface *s = s_cur_ctx->draw_surf;
    int surf_h = s ? s->height : height;
    s_cur_ctx->vp_x = x;
    /* Store top-left screen-space Y corresponding to GL bottom-left (x, y) */
    s_cur_ctx->vp_y = surf_h - (y + height);
    s_cur_ctx->vp_w = width;
    s_cur_ctx->vp_h = height;
}

void glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    if (!s_cur_ctx) return;
    if (width < 0 || height < 0) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    s_cur_ctx->sc_x = x;
    s_cur_ctx->sc_y = y;
    s_cur_ctx->sc_w = width;
    s_cur_ctx->sc_h = height;
}

void glColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha) {
    if (!s_cur_ctx) return;
    s_cur_ctx->color_mask[0] = red ? GL_TRUE : GL_FALSE;
    s_cur_ctx->color_mask[1] = green ? GL_TRUE : GL_FALSE;
    s_cur_ctx->color_mask[2] = blue ? GL_TRUE : GL_FALSE;
    s_cur_ctx->color_mask[3] = alpha ? GL_TRUE : GL_FALSE;
}

void glLineWidth(GLfloat width) {
    if (s_cur_ctx && width > 0.0f) s_cur_ctx->line_width = width;
}

void glPointSize(GLfloat size) {
    if (s_cur_ctx && size > 0.0f) s_cur_ctx->point_size = size;
}

void glHint(GLenum target, GLenum mode) {
    (void)target;
    (void)mode;
}

void glPixelStorei(GLenum pname, GLint param) {
    if (!s_cur_ctx) return;
    if (pname == GL_UNPACK_ALIGNMENT) s_cur_ctx->unpack_align = param;
    else if (pname == GL_PACK_ALIGNMENT) s_cur_ctx->pack_align = param;
}

void glFinish(void) {}
void glFlush(void) {}

GLenum glGetError(void) {
    if (!s_cur_ctx) return GL_NO_ERROR;
    GLenum e = s_cur_ctx->last_error;
    s_cur_ctx->last_error = GL_NO_ERROR;
    return e;
}

const GLubyte *glGetString(GLenum name) {
    switch (name) {
        case GL_VENDOR:     return (const GLubyte *)"Arctian OS";
        case GL_RENDERER:   return (const GLubyte *)"Arctian Software 3D Rasterizer";
        case GL_VERSION:    return (const GLubyte *)"1.5 ArctianGL 1.0";
        case GL_EXTENSIONS: return (const GLubyte *)"GL_ARB_texture_non_power_of_two GL_EXT_bgra";
        default:
            gl_set_error(GL_INVALID_ENUM);
            return NULL;
    }
}

void glGetIntegerv(GLenum pname, GLint *params) {
    if (!s_cur_ctx || !params) return;
    struct agl_context *ctx = s_cur_ctx;
    int surf_h = ctx->draw_surf ? ctx->draw_surf->height : ctx->vp_h;
    switch (pname) {
        case GL_VIEWPORT:
            params[0] = ctx->vp_x;
            params[1] = surf_h - (ctx->vp_y + ctx->vp_h);
            params[2] = ctx->vp_w;
            params[3] = ctx->vp_h;
            break;
        case GL_MAX_TEXTURE_SIZE:
            params[0] = AGL_MAX_TEXTURE_SIZE;
            break;
        case GL_DEPTH_WRITEMASK:
            params[0] = ctx->depth_mask;
            break;
        case GL_SHADE_MODEL:
            params[0] = (GLint)ctx->shade_model;
            break;
        default:
            gl_set_error(GL_INVALID_ENUM);
            break;
    }
}

void glGetFloatv(GLenum pname, GLfloat *params) {
    if (!s_cur_ctx || !params) return;
    struct agl_context *ctx = s_cur_ctx;
    switch (pname) {
        case GL_MODELVIEW_MATRIX:
            memcpy(params, ctx->mv_stack[ctx->mv_top], sizeof(float) * 16u);
            break;
        case GL_PROJECTION_MATRIX:
            memcpy(params, ctx->proj_stack[ctx->proj_top], sizeof(float) * 16u);
            break;
        case GL_TEXTURE_MATRIX:
            memcpy(params, ctx->tex_stack[ctx->tex_top], sizeof(float) * 16u);
            break;
        default:
            gl_set_error(GL_INVALID_ENUM);
            break;
    }
}

void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height,
                  GLenum format, GLenum type, GLvoid *pixels) {
    if (!s_cur_ctx || !s_cur_ctx->read_surf || !pixels || width <= 0 || height <= 0) return;
    if (type != GL_UNSIGNED_BYTE) {
        gl_set_error(GL_INVALID_ENUM);
        return;
    }
    struct agl_surface *s = s_cur_ctx->read_surf;
    uint8_t *dst = (uint8_t *)pixels;
    int bpp = (format == GL_RGB || format == GL_BGR) ? 3 : 4;

    for (GLsizei row = 0; row < height; row++) {
        int gl_y = y + row;
        int fb_y = s->height - 1 - gl_y;
        uint8_t *drow = dst + (size_t)row * (size_t)width * (size_t)bpp;
        for (GLsizei col = 0; col < width; col++) {
            int fb_x = x + col;
            uint32_t px = 0u;
            if (fb_x >= 0 && fb_x < s->width && fb_y >= 0 && fb_y < s->height) {
                px = s->color[fb_y * s->width + fb_x];
            }
            uint8_t a = (uint8_t)(px >> 24);
            uint8_t r = (uint8_t)(px >> 16);
            uint8_t g = (uint8_t)(px >> 8);
            uint8_t b = (uint8_t)(px);
            uint8_t *p = drow + (size_t)col * (size_t)bpp;
            if (format == GL_RGBA) {
                p[0] = r; p[1] = g; p[2] = b; p[3] = a;
            } else if (format == GL_BGRA) {
                p[0] = b; p[1] = g; p[2] = r; p[3] = a;
            } else if (format == GL_RGB) {
                p[0] = r; p[1] = g; p[2] = b;
            } else if (format == GL_BGR) {
                p[0] = b; p[1] = g; p[2] = r;
            }
        }
    }
}

/* =========================================================================
 * OpenGL 1.x Matrix Stack
 * ========================================================================= */
void glMatrixMode(GLenum mode) {
    if (!s_cur_ctx) return;
    if (mode != GL_MODELVIEW && mode != GL_PROJECTION && mode != GL_TEXTURE) {
        gl_set_error(GL_INVALID_ENUM);
        return;
    }
    s_cur_ctx->matrix_mode = mode;
}

void glLoadIdentity(void) {
    if (!s_cur_ctx) return;
    mat4_identity(ctx_cur_matrix(s_cur_ctx));
}

void glLoadMatrixf(const GLfloat *m) {
    if (!s_cur_ctx || !m) return;
    memcpy(ctx_cur_matrix(s_cur_ctx), m, sizeof(float) * 16u);
}

void glLoadMatrixd(const GLdouble *m) {
    if (!s_cur_ctx || !m) return;
    float *dst = ctx_cur_matrix(s_cur_ctx);
    for (int i = 0; i < 16; i++) dst[i] = (float)m[i];
}

void glMultMatrixf(const GLfloat *m) {
    if (!s_cur_ctx || !m) return;
    float *cur = ctx_cur_matrix(s_cur_ctx);
    mat4_mul(cur, cur, m);
}

void glMultMatrixd(const GLdouble *m) {
    if (!s_cur_ctx || !m) return;
    float tmp[16];
    for (int i = 0; i < 16; i++) tmp[i] = (float)m[i];
    glMultMatrixf(tmp);
}

void glPushMatrix(void) {
    if (!s_cur_ctx) return;
    struct agl_context *ctx = s_cur_ctx;
    switch (ctx->matrix_mode) {
        case GL_MODELVIEW:
            if (ctx->mv_top + 1 >= AGL_MAX_MV_STACK) { gl_set_error(GL_STACK_OVERFLOW); return; }
            memcpy(ctx->mv_stack[ctx->mv_top + 1], ctx->mv_stack[ctx->mv_top], sizeof(float) * 16u);
            ctx->mv_top++;
            break;
        case GL_PROJECTION:
            if (ctx->proj_top + 1 >= AGL_MAX_PROJ_STACK) { gl_set_error(GL_STACK_OVERFLOW); return; }
            memcpy(ctx->proj_stack[ctx->proj_top + 1], ctx->proj_stack[ctx->proj_top], sizeof(float) * 16u);
            ctx->proj_top++;
            break;
        case GL_TEXTURE:
            if (ctx->tex_top + 1 >= AGL_MAX_TEX_STACK) { gl_set_error(GL_STACK_OVERFLOW); return; }
            memcpy(ctx->tex_stack[ctx->tex_top + 1], ctx->tex_stack[ctx->tex_top], sizeof(float) * 16u);
            ctx->tex_top++;
            break;
        default: break;
    }
}

void glPopMatrix(void) {
    if (!s_cur_ctx) return;
    struct agl_context *ctx = s_cur_ctx;
    switch (ctx->matrix_mode) {
        case GL_MODELVIEW:
            if (ctx->mv_top <= 0) { gl_set_error(GL_STACK_UNDERFLOW); return; }
            ctx->mv_top--;
            break;
        case GL_PROJECTION:
            if (ctx->proj_top <= 0) { gl_set_error(GL_STACK_UNDERFLOW); return; }
            ctx->proj_top--;
            break;
        case GL_TEXTURE:
            if (ctx->tex_top <= 0) { gl_set_error(GL_STACK_UNDERFLOW); return; }
            ctx->tex_top--;
            break;
        default: break;
    }
}

void glTranslatef(GLfloat x, GLfloat y, GLfloat z) {
    float t[16];
    mat4_identity(t);
    t[12] = x;
    t[13] = y;
    t[14] = z;
    glMultMatrixf(t);
}

void glTranslated(GLdouble x, GLdouble y, GLdouble z) {
    glTranslatef((GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z) {
    float len = sqrtf(x * x + y * y + z * z);
    if (len < 1e-8f) return;
    float inv = 1.0f / len;
    x *= inv; y *= inv; z *= inv;

    float rad = angle * (float)(M_PI / 180.0);
    float c = cosf(rad);
    float s = sinf(rad);
    float ic = 1.0f - c;

    float r[16];
    mat4_identity(r);
    r[0]  = x * x * ic + c;
    r[1]  = y * x * ic + z * s;
    r[2]  = x * z * ic - y * s;
    r[4]  = x * y * ic - z * s;
    r[5]  = y * y * ic + c;
    r[6]  = y * z * ic + x * s;
    r[8]  = x * z * ic + y * s;
    r[9]  = y * z * ic - x * s;
    r[10] = z * z * ic + c;
    glMultMatrixf(r);
}

void glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z) {
    glRotatef((GLfloat)angle, (GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void glScalef(GLfloat x, GLfloat y, GLfloat z) {
    float s[16];
    mat4_identity(s);
    s[0] = x; s[5] = y; s[10] = z;
    glMultMatrixf(s);
}

void glScaled(GLdouble x, GLdouble y, GLdouble z) {
    glScalef((GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
             GLdouble near_val, GLdouble far_val) {
    if (left == right || bottom == top || near_val == far_val) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    float rl = (float)(right - left);
    float tb = (float)(top - bottom);
    float fn = (float)(far_val - near_val);
    float m[16];
    memset(m, 0, sizeof(m));
    m[0]  =  2.0f / rl;
    m[5]  =  2.0f / tb;
    m[10] = -2.0f / fn;
    m[12] = -(float)(right + left) / rl;
    m[13] = -(float)(top + bottom) / tb;
    m[14] = -(float)(far_val + near_val) / fn;
    m[15] =  1.0f;
    glMultMatrixf(m);
}

void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
               GLdouble near_val, GLdouble far_val) {
    if (near_val <= 0.0 || far_val <= 0.0 || left == right || bottom == top || near_val == far_val) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    float rl = (float)(right - left);
    float tb = (float)(top - bottom);
    float fn = (float)(far_val - near_val);
    float n2 = (float)(2.0 * near_val);

    float m[16];
    memset(m, 0, sizeof(m));
    m[0]  = n2 / rl;
    m[5]  = n2 / tb;
    m[8]  = (float)(right + left) / rl;
    m[9]  = (float)(top + bottom) / tb;
    m[10] = -(float)(far_val + near_val) / fn;
    m[11] = -1.0f;
    m[14] = -(float)(2.0 * far_val * near_val) / fn;
    glMultMatrixf(m);
}

/* =========================================================================
 * GLU Helpers
 * ========================================================================= */
void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble zNear, GLdouble zFar) {
    if (zNear <= 0.0 || zFar <= 0.0 || fovy <= 0.0 || aspect == 0.0) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    double fH = tan(fovy * 0.5 * M_PI / 180.0) * zNear;
    double fW = fH * aspect;
    glFrustum(-fW, fW, -fH, fH, zNear, zFar);
}

void gluLookAt(GLdouble eyeX, GLdouble eyeY, GLdouble eyeZ,
               GLdouble centerX, GLdouble centerY, GLdouble centerZ,
               GLdouble upX, GLdouble upY, GLdouble upZ) {
    double fx = centerX - eyeX;
    double fy = centerY - eyeY;
    double fz = centerZ - eyeZ;
    double flen = sqrt(fx * fx + fy * fy + fz * fz);
    if (flen > 1e-12) { fx /= flen; fy /= flen; fz /= flen; }

    /* s = f x up */
    double sx = fy * upZ - fz * upY;
    double sy = fz * upX - fx * upZ;
    double sz = fx * upY - fy * upX;
    double slen = sqrt(sx * sx + sy * sy + sz * sz);
    if (slen > 1e-12) { sx /= slen; sy /= slen; sz /= slen; }

    /* u = s x f */
    double ux = sy * fz - sz * fy;
    double uy = sz * fx - sx * fz;
    double uz = sx * fy - sy * fx;

    float m[16] = {
        (float)sx, (float)ux, (float)(-fx), 0.0f,
        (float)sy, (float)uy, (float)(-fy), 0.0f,
        (float)sz, (float)uz, (float)(-fz), 0.0f,
        0.0f,      0.0f,      0.0f,         1.0f
    };
    glMultMatrixf(m);
    glTranslatef((GLfloat)(-eyeX), (GLfloat)(-eyeY), (GLfloat)(-eyeZ));
}

void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top) {
    glOrtho(left, right, bottom, top, -1.0, 1.0);
}

const GLubyte *gluErrorString(GLenum error) {
    switch (error) {
        case GL_NO_ERROR:          return (const GLubyte *)"no error";
        case GL_INVALID_ENUM:      return (const GLubyte *)"invalid enumerant";
        case GL_INVALID_VALUE:     return (const GLubyte *)"invalid value";
        case GL_INVALID_OPERATION: return (const GLubyte *)"invalid operation";
        case GL_STACK_OVERFLOW:    return (const GLubyte *)"stack overflow";
        case GL_STACK_UNDERFLOW:   return (const GLubyte *)"stack underflow";
        case GL_OUT_OF_MEMORY:     return (const GLubyte *)"out of memory";
        default:                   return (const GLubyte *)"unknown error";
    }
}

/* =========================================================================
 * OpenGL 1.x Immediate Mode
 * ========================================================================= */
void glBegin(GLenum mode) {
    if (!s_cur_ctx) return;
    if (s_cur_ctx->in_begin) {
        gl_set_error(GL_INVALID_OPERATION);
        return;
    }
    s_cur_ctx->in_begin = 1;
    s_cur_ctx->begin_mode = mode;
    s_cur_ctx->imm_count = 0;
}

void glEnd(void) {
    if (!s_cur_ctx) return;
    struct agl_context *ctx = s_cur_ctx;
    if (!ctx->in_begin) {
        gl_set_error(GL_INVALID_OPERATION);
        return;
    }
    ctx->in_begin = 0;
    dispatch_primitive_batch(ctx, ctx->begin_mode, ctx->imm_verts, ctx->imm_count);
    ctx->imm_count = 0;
}

void glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    if (!s_cur_ctx || !s_cur_ctx->in_begin) return;
    struct agl_context *ctx = s_cur_ctx;
    if (ctx->imm_count >= ctx->imm_cap) {
        size_t ncap = ctx->imm_cap ? (ctx->imm_cap * 2u) : 256u;
        agl_input_vert_t *nv = (agl_input_vert_t *)realloc(ctx->imm_verts, ncap * sizeof(*nv));
        if (!nv) { gl_set_error(GL_OUT_OF_MEMORY); return; }
        ctx->imm_verts = nv;
        ctx->imm_cap = ncap;
    }
    agl_input_vert_t *v = &ctx->imm_verts[ctx->imm_count++];
    v->pos[0]  = x; v->pos[1] = y; v->pos[2] = z; v->pos[3] = w;
    v->norm[0] = ctx->cur_norm[0]; v->norm[1] = ctx->cur_norm[1]; v->norm[2] = ctx->cur_norm[2];
    v->col[0]  = ctx->cur_col[0];  v->col[1]  = ctx->cur_col[1];
    v->col[2]  = ctx->cur_col[2];  v->col[3]  = ctx->cur_col[3];
    v->tex[0]  = ctx->cur_tex[0];  v->tex[1]  = ctx->cur_tex[1];
}

void glVertex3f(GLfloat x, GLfloat y, GLfloat z) { glVertex4f(x, y, z, 1.0f); }
void glVertex3d(GLdouble x, GLdouble y, GLdouble z) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, 1.0f); }
void glVertex3fv(const GLfloat *v) { if (v) glVertex4f(v[0], v[1], v[2], 1.0f); }
void glVertex2f(GLfloat x, GLfloat y) { glVertex4f(x, y, 0.0f, 1.0f); }
void glVertex2i(GLint x, GLint y) { glVertex4f((GLfloat)x, (GLfloat)y, 0.0f, 1.0f); }
void glVertex2d(GLdouble x, GLdouble y) { glVertex4f((GLfloat)x, (GLfloat)y, 0.0f, 1.0f); }

void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    if (!s_cur_ctx) return;
    s_cur_ctx->cur_col[0] = r;
    s_cur_ctx->cur_col[1] = g;
    s_cur_ctx->cur_col[2] = b;
    s_cur_ctx->cur_col[3] = a;
}

void glColor3f(GLfloat r, GLfloat g, GLfloat b) { glColor4f(r, g, b, 1.0f); }
void glColor3ub(GLubyte r, GLubyte g, GLubyte b) {
    glColor4f((float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f, 1.0f);
}
void glColor3fv(const GLfloat *v) { if (v) glColor4f(v[0], v[1], v[2], 1.0f); }
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) {
    glColor4f((float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f, (float)a / 255.0f);
}
void glColor4fv(const GLfloat *v) { if (v) glColor4f(v[0], v[1], v[2], v[3]); }
void glColor4ubv(const GLubyte *v) { if (v) glColor4ub(v[0], v[1], v[2], v[3]); }

void glTexCoord2f(GLfloat s, GLfloat t) {
    if (!s_cur_ctx) return;
    s_cur_ctx->cur_tex[0] = s;
    s_cur_ctx->cur_tex[1] = t;
}
void glTexCoord2d(GLdouble s, GLdouble t) { glTexCoord2f((GLfloat)s, (GLfloat)t); }
void glTexCoord2fv(const GLfloat *v) { if (v) glTexCoord2f(v[0], v[1]); }

void glNormal3f(GLfloat nx, GLfloat ny, GLfloat nz) {
    if (!s_cur_ctx) return;
    s_cur_ctx->cur_norm[0] = nx;
    s_cur_ctx->cur_norm[1] = ny;
    s_cur_ctx->cur_norm[2] = nz;
}
void glNormal3fv(const GLfloat *v) { if (v) glNormal3f(v[0], v[1], v[2]); }

/* =========================================================================
 * Lighting & Materials
 * ========================================================================= */
void glLightfv(GLenum light, GLenum pname, const GLfloat *params) {
    if (!s_cur_ctx || !params) return;
    if (light < GL_LIGHT0 || light >= GL_LIGHT0 + AGL_MAX_LIGHTS) {
        gl_set_error(GL_INVALID_ENUM);
        return;
    }
    agl_light_t *lt = &s_cur_ctx->lights[light - GL_LIGHT0];
    switch (pname) {
        case GL_AMBIENT:  memcpy(lt->ambient,  params, sizeof(float) * 4u); break;
        case GL_DIFFUSE:  memcpy(lt->diffuse,  params, sizeof(float) * 4u); break;
        case GL_SPECULAR: memcpy(lt->specular, params, sizeof(float) * 4u); break;
        case GL_POSITION:
            mat4_mul_vec4(s_cur_ctx->mv_stack[s_cur_ctx->mv_top], params, lt->position);
            break;
        default:
            gl_set_error(GL_INVALID_ENUM);
            break;
    }
}

void glLightf(GLenum light, GLenum pname, GLfloat param) {
    (void)light; (void)pname; (void)param;
}

void glLightModelfv(GLenum pname, const GLfloat *params) {
    if (!s_cur_ctx || !params) return;
    if (pname == GL_LIGHT_MODEL_AMBIENT) {
        memcpy(s_cur_ctx->light_model_ambient, params, sizeof(float) * 4u);
    }
}

void glMaterialfv(GLenum face, GLenum pname, const GLfloat *params) {
    (void)face;
    if (!s_cur_ctx || !params) return;
    agl_material_t *m = &s_cur_ctx->material;
    switch (pname) {
        case GL_AMBIENT:  memcpy(m->ambient,  params, sizeof(float) * 4u); break;
        case GL_DIFFUSE:  memcpy(m->diffuse,  params, sizeof(float) * 4u); break;
        case GL_SPECULAR: memcpy(m->specular, params, sizeof(float) * 4u); break;
        case GL_EMISSION: memcpy(m->emission, params, sizeof(float) * 4u); break;
        case GL_AMBIENT_AND_DIFFUSE:
            memcpy(m->ambient, params, sizeof(float) * 4u);
            memcpy(m->diffuse, params, sizeof(float) * 4u);
            break;
        case GL_SHININESS:
            m->shininess = params[0];
            break;
        default:
            gl_set_error(GL_INVALID_ENUM);
            break;
    }
}

void glMaterialf(GLenum face, GLenum pname, GLfloat param) {
    (void)face;
    if (!s_cur_ctx) return;
    if (pname == GL_SHININESS) s_cur_ctx->material.shininess = param;
}

void glColorMaterial(GLenum face, GLenum mode) {
    (void)face;
    if (s_cur_ctx) s_cur_ctx->color_mat_mode = mode;
}

/* =========================================================================
 * Textures
 * ========================================================================= */
void glGenTextures(GLsizei n, GLuint *textures) {
    if (!s_cur_ctx || n <= 0 || !textures) return;
    struct agl_context *ctx = s_cur_ctx;
    GLsizei found = 0;
    for (GLuint id = 1; id < AGL_MAX_TEXTURES && found < n; id++) {
        if (!ctx->textures[id].used) {
            ctx->textures[id].used = 1;
            ctx->textures[id].id = id;
            ctx->textures[id].w = 0;
            ctx->textures[id].h = 0;
            ctx->textures[id].argb = NULL;
            ctx->textures[id].min_filter = GL_NEAREST;
            ctx->textures[id].mag_filter = GL_LINEAR;
            ctx->textures[id].wrap_s = GL_REPEAT;
            ctx->textures[id].wrap_t = GL_REPEAT;
            textures[found++] = id;
        }
    }
    while (found < n) textures[found++] = 0;
}

void glDeleteTextures(GLsizei n, const GLuint *textures) {
    if (!s_cur_ctx || n <= 0 || !textures) return;
    struct agl_context *ctx = s_cur_ctx;
    for (GLsizei i = 0; i < n; i++) {
        GLuint id = textures[i];
        if (id > 0 && id < AGL_MAX_TEXTURES && ctx->textures[id].used) {
            free(ctx->textures[id].argb);
            memset(&ctx->textures[id], 0, sizeof(ctx->textures[id]));
            if (ctx->bound_tex == id) ctx->bound_tex = 0;
        }
    }
}

void glBindTexture(GLenum target, GLuint texture) {
    if (!s_cur_ctx || target != GL_TEXTURE_2D) return;
    if (texture >= AGL_MAX_TEXTURES) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    if (texture != 0 && !s_cur_ctx->textures[texture].used) {
        s_cur_ctx->textures[texture].used = 1;
        s_cur_ctx->textures[texture].id = texture;
        s_cur_ctx->textures[texture].min_filter = GL_NEAREST;
        s_cur_ctx->textures[texture].mag_filter = GL_LINEAR;
        s_cur_ctx->textures[texture].wrap_s = GL_REPEAT;
        s_cur_ctx->textures[texture].wrap_t = GL_REPEAT;
    }
    s_cur_ctx->bound_tex = texture;
}

GLboolean glIsTexture(GLuint texture) {
    if (!s_cur_ctx || texture == 0 || texture >= AGL_MAX_TEXTURES) return GL_FALSE;
    return s_cur_ctx->textures[texture].used ? GL_TRUE : GL_FALSE;
}

static uint32_t unpack_texel(GLenum format, GLenum type, const uint8_t *p) {
    if (type == GL_UNSIGNED_SHORT_5_6_5) {
        uint16_t v = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
        uint32_t r = ((v >> 11) & 0x1Fu); r = (r << 3) | (r >> 2);
        uint32_t g = ((v >> 5)  & 0x3Fu); g = (g << 2) | (g >> 4);
        uint32_t b = (v & 0x1Fu);         b = (b << 3) | (b >> 2);
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    switch (format) {
        case GL_RGBA:
            return ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) |
                   ((uint32_t)p[1] << 8)  | (uint32_t)p[2];
        case GL_BGRA:
            return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
                   ((uint32_t)p[1] << 8)  | (uint32_t)p[0];
        case GL_RGB:
            return 0xFF000000u | ((uint32_t)p[0] << 16) |
                   ((uint32_t)p[1] << 8)  | (uint32_t)p[2];
        case GL_BGR:
            return 0xFF000000u | ((uint32_t)p[2] << 16) |
                   ((uint32_t)p[1] << 8)  | (uint32_t)p[0];
        case GL_LUMINANCE_ALPHA:
            return ((uint32_t)p[1] << 24) | ((uint32_t)p[0] << 16) |
                   ((uint32_t)p[0] << 8)  | (uint32_t)p[0];
        case GL_LUMINANCE:
            return 0xFF000000u | ((uint32_t)p[0] << 16) |
                   ((uint32_t)p[0] << 8)  | (uint32_t)p[0];
        case GL_ALPHA:
            return ((uint32_t)p[0] << 24) | 0x00FFFFFFu;
        default:
            return 0xFFFFFFFFu;
    }
}

static int tex_src_bpp(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4) return 2;
    switch (format) {
        case GL_RGBA:
        case GL_BGRA:            return 4;
        case GL_RGB:
        case GL_BGR:             return 3;
        case GL_LUMINANCE_ALPHA: return 2;
        case GL_LUMINANCE:
        case GL_ALPHA:           return 1;
        default:                 return 4;
    }
}

void glTexImage2D(GLenum target, GLint level, GLint internalFormat,
                  GLsizei width, GLsizei height, GLint border,
                  GLenum format, GLenum type, const GLvoid *pixels) {
    (void)internalFormat;
    (void)border;
    if (!s_cur_ctx || target != GL_TEXTURE_2D) return;
    if (level > 0) return; /* base level only */
    if (width <= 0 || height <= 0 || width > AGL_MAX_TEXTURE_SIZE || height > AGL_MAX_TEXTURE_SIZE) {
        gl_set_error(GL_INVALID_VALUE);
        return;
    }
    agl_texture_t *t = &s_cur_ctx->textures[s_cur_ctx->bound_tex];
    t->used = 1;
    uint32_t *buf = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));
    if (!buf) { gl_set_error(GL_OUT_OF_MEMORY); return; }

    if (pixels) {
        int bpp = tex_src_bpp(format, type);
        int align = s_cur_ctx->unpack_align > 0 ? s_cur_ctx->unpack_align : 1;
        size_t row_bytes = (size_t)width * (size_t)bpp;
        size_t pitch = (row_bytes + (size_t)align - 1u) & ~((size_t)align - 1u);
        const uint8_t *src = (const uint8_t *)pixels;
        for (GLsizei y = 0; y < height; y++) {
            const uint8_t *srow = src + (size_t)y * pitch;
            uint32_t *drow = buf + (size_t)y * (size_t)width;
            for (GLsizei x = 0; x < width; x++) {
                drow[x] = unpack_texel(format, type, srow + (size_t)x * (size_t)bpp);
            }
        }
    } else {
        memset(buf, 0, (size_t)width * (size_t)height * sizeof(uint32_t));
    }

    free(t->argb);
    t->argb = buf;
    t->w = width;
    t->h = height;
}

void glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                     GLsizei width, GLsizei height,
                     GLenum format, GLenum type, const GLvoid *pixels) {
    if (!s_cur_ctx || target != GL_TEXTURE_2D || level > 0 || !pixels) return;
    agl_texture_t *t = &s_cur_ctx->textures[s_cur_ctx->bound_tex];
    if (!t->used || !t->argb) return;
    int bpp = tex_src_bpp(format, type);
    int align = s_cur_ctx->unpack_align > 0 ? s_cur_ctx->unpack_align : 1;
    size_t row_bytes = (size_t)width * (size_t)bpp;
    size_t pitch = (row_bytes + (size_t)align - 1u) & ~((size_t)align - 1u);
    const uint8_t *src = (const uint8_t *)pixels;
    for (GLsizei y = 0; y < height; y++) {
        int dy = yoffset + y;
        if (dy < 0 || dy >= t->h) continue;
        const uint8_t *srow = src + (size_t)y * pitch;
        uint32_t *drow = t->argb + (size_t)dy * (size_t)t->w;
        for (GLsizei x = 0; x < width; x++) {
            int dx = xoffset + x;
            if (dx < 0 || dx >= t->w) continue;
            drow[dx] = unpack_texel(format, type, srow + (size_t)x * (size_t)bpp);
        }
    }
}

void glTexParameteri(GLenum target, GLenum pname, GLint param) {
    if (!s_cur_ctx || target != GL_TEXTURE_2D) return;
    agl_texture_t *t = &s_cur_ctx->textures[s_cur_ctx->bound_tex];
    switch (pname) {
        case GL_TEXTURE_MIN_FILTER: t->min_filter = param; break;
        case GL_TEXTURE_MAG_FILTER: t->mag_filter = param; break;
        case GL_TEXTURE_WRAP_S:     t->wrap_s = param; break;
        case GL_TEXTURE_WRAP_T:     t->wrap_t = param; break;
        default: break;
    }
}

void glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
    glTexParameteri(target, pname, (GLint)param);
}

void glTexEnvi(GLenum target, GLenum pname, GLint param) {
    if (!s_cur_ctx) return;
    if (target == GL_TEXTURE_ENV && pname == GL_TEXTURE_ENV_MODE) {
        s_cur_ctx->tex_env_mode = (GLenum)param;
    }
}

void glTexEnvf(GLenum target, GLenum pname, GLfloat param) {
    glTexEnvi(target, pname, (GLint)param);
}

/* =========================================================================
 * Vertex Arrays
 * ========================================================================= */
static void set_client_state(GLenum array, int val) {
    if (!s_cur_ctx) return;
    switch (array) {
        case GL_VERTEX_ARRAY:        s_cur_ctx->va_pos_en = val; break;
        case GL_COLOR_ARRAY:         s_cur_ctx->va_col_en = val; break;
        case GL_TEXTURE_COORD_ARRAY: s_cur_ctx->va_tex_en = val; break;
        case GL_NORMAL_ARRAY:        s_cur_ctx->va_norm_en = val; break;
        default:                     gl_set_error(GL_INVALID_ENUM); break;
    }
}

void glEnableClientState(GLenum array)  { set_client_state(array, 1); }
void glDisableClientState(GLenum array) { set_client_state(array, 0); }

void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
    if (!s_cur_ctx) return;
    s_cur_ctx->va_pos_size = size;
    s_cur_ctx->va_pos_type = type;
    s_cur_ctx->va_pos_stride = stride;
    s_cur_ctx->va_pos_ptr = pointer;
}

void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
    if (!s_cur_ctx) return;
    s_cur_ctx->va_col_size = size;
    s_cur_ctx->va_col_type = type;
    s_cur_ctx->va_col_stride = stride;
    s_cur_ctx->va_col_ptr = pointer;
}

void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
    if (!s_cur_ctx) return;
    s_cur_ctx->va_tex_size = size;
    s_cur_ctx->va_tex_type = type;
    s_cur_ctx->va_tex_stride = stride;
    s_cur_ctx->va_tex_ptr = pointer;
}

void glNormalPointer(GLenum type, GLsizei stride, const GLvoid *pointer) {
    if (!s_cur_ctx) return;
    s_cur_ctx->va_norm_type = type;
    s_cur_ctx->va_norm_stride = stride;
    s_cur_ctx->va_norm_ptr = pointer;
}

static size_t gl_type_size(GLenum type) {
    switch (type) {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:  return 1;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT: return 2;
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:          return 4;
        case GL_DOUBLE:         return 8;
        default:                return 4;
    }
}

static float read_attrib_comp(const uint8_t *p, GLenum type, int normalized) {
    switch (type) {
        case GL_FLOAT: {
            float v;
            memcpy(&v, p, sizeof(v));
            return v;
        }
        case GL_DOUBLE: {
            double v;
            memcpy(&v, p, sizeof(v));
            return (float)v;
        }
        case GL_UNSIGNED_BYTE: {
            uint8_t v = *p;
            return normalized ? ((float)v / 255.0f) : (float)v;
        }
        case GL_BYTE: {
            int8_t v = (int8_t)*p;
            return normalized ? ((float)v / 127.0f) : (float)v;
        }
        case GL_SHORT: {
            int16_t v;
            memcpy(&v, p, sizeof(v));
            return normalized ? ((float)v / 32767.0f) : (float)v;
        }
        case GL_INT: {
            int32_t v;
            memcpy(&v, p, sizeof(v));
            return (float)v;
        }
        default:
            return 0.0f;
    }
}

static void fetch_va_vertex(const struct agl_context *ctx, GLint idx, agl_input_vert_t *out) {
    out->pos[0] = 0.0f; out->pos[1] = 0.0f; out->pos[2] = 0.0f; out->pos[3] = 1.0f;
    if (ctx->va_pos_en && ctx->va_pos_ptr) {
        size_t es = gl_type_size(ctx->va_pos_type);
        size_t stride = ctx->va_pos_stride > 0 ? (size_t)ctx->va_pos_stride
                                               : (size_t)ctx->va_pos_size * es;
        const uint8_t *p = (const uint8_t *)ctx->va_pos_ptr + (size_t)idx * stride;
        for (int c = 0; c < ctx->va_pos_size && c < 4; c++) {
            out->pos[c] = read_attrib_comp(p + (size_t)c * es, ctx->va_pos_type, 0);
        }
    }

    if (ctx->va_col_en && ctx->va_col_ptr) {
        size_t es = gl_type_size(ctx->va_col_type);
        size_t stride = ctx->va_col_stride > 0 ? (size_t)ctx->va_col_stride
                                               : (size_t)ctx->va_col_size * es;
        const uint8_t *p = (const uint8_t *)ctx->va_col_ptr + (size_t)idx * stride;
        out->col[0] = out->col[1] = out->col[2] = 0.0f;
        out->col[3] = 1.0f;
        for (int c = 0; c < ctx->va_col_size && c < 4; c++) {
            out->col[c] = read_attrib_comp(p + (size_t)c * es, ctx->va_col_type, 1);
        }
    } else {
        memcpy(out->col, ctx->cur_col, sizeof(out->col));
    }

    if (ctx->va_tex_en && ctx->va_tex_ptr) {
        size_t es = gl_type_size(ctx->va_tex_type);
        size_t stride = ctx->va_tex_stride > 0 ? (size_t)ctx->va_tex_stride
                                               : (size_t)ctx->va_tex_size * es;
        const uint8_t *p = (const uint8_t *)ctx->va_tex_ptr + (size_t)idx * stride;
        out->tex[0] = out->tex[1] = 0.0f;
        for (int c = 0; c < ctx->va_tex_size && c < 2; c++) {
            out->tex[c] = read_attrib_comp(p + (size_t)c * es, ctx->va_tex_type, 0);
        }
    } else {
        out->tex[0] = ctx->cur_tex[0];
        out->tex[1] = ctx->cur_tex[1];
    }

    if (ctx->va_norm_en && ctx->va_norm_ptr) {
        size_t es = gl_type_size(ctx->va_norm_type);
        size_t stride = ctx->va_norm_stride > 0 ? (size_t)ctx->va_norm_stride : 3u * es;
        const uint8_t *p = (const uint8_t *)ctx->va_norm_ptr + (size_t)idx * stride;
        for (int c = 0; c < 3; c++) {
            out->norm[c] = read_attrib_comp(p + (size_t)c * es, ctx->va_norm_type, 1);
        }
    } else {
        memcpy(out->norm, ctx->cur_norm, sizeof(out->norm));
    }
}

void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if (!s_cur_ctx || count <= 0 || !s_cur_ctx->va_pos_en || !s_cur_ctx->va_pos_ptr) return;
    agl_input_vert_t *buf = (agl_input_vert_t *)malloc((size_t)count * sizeof(*buf));
    if (!buf) { gl_set_error(GL_OUT_OF_MEMORY); return; }
    for (GLsizei i = 0; i < count; i++) {
        fetch_va_vertex(s_cur_ctx, first + i, &buf[i]);
    }
    dispatch_primitive_batch(s_cur_ctx, mode, buf, (size_t)count);
    free(buf);
}

void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices) {
    if (!s_cur_ctx || count <= 0 || !indices || !s_cur_ctx->va_pos_en || !s_cur_ctx->va_pos_ptr) return;
    agl_input_vert_t *buf = (agl_input_vert_t *)malloc((size_t)count * sizeof(*buf));
    if (!buf) { gl_set_error(GL_OUT_OF_MEMORY); return; }

    for (GLsizei i = 0; i < count; i++) {
        GLint idx = 0;
        if (type == GL_UNSIGNED_BYTE) {
            idx = ((const uint8_t *)indices)[i];
        } else if (type == GL_UNSIGNED_SHORT) {
            idx = ((const uint16_t *)indices)[i];
        } else {
            idx = (GLint)((const uint32_t *)indices)[i];
        }
        fetch_va_vertex(s_cur_ctx, idx, &buf[i]);
    }
    dispatch_primitive_batch(s_cur_ctx, mode, buf, (size_t)count);
    free(buf);
}
