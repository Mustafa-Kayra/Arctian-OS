/* Fotoğraflar (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h.
 * Supports PNG, JPEG, GIF, BMP, TGA, and PPM images via stb_image.h.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arctian_ui.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_THREAD_LOCALS
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wshift-negative-value"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#include "../third_party/stb_image.h"
#pragma GCC diagnostic pop

#define HDR_H           44
#define STATUS_H        28
#define MAX_IMAGES      128
#define PATH_CAP        512
#define MAX_IMG_DIM     8192u
#define MAX_IMG_PIXELS  (16777216ull) /* 16 MP safety cap */

typedef enum {
    FMT_NONE = 0,
    FMT_PNG,
    FMT_JPEG,
    FMT_GIF,
    FMT_BMP,
    FMT_TGA,
    FMT_PPM
} img_fmt_t;

typedef struct {
    uint32_t *pixels;
    uint32_t  w;
    uint32_t  h;
    int       channels;
    img_fmt_t fmt;
    int       loaded;
    char      err[128];
} image_t;

typedef struct {
    char      paths[MAX_IMAGES][PATH_CAP];
    int       count;
    int       index;
    image_t   img;

    /* View state */
    int       fit_mode;   /* 1 = Fit to viewport, 0 = manual zoom */
    double    zoom;       /* Active scale factor */
    double    pan_x;      /* Pan offset in screen pixels from centered */
    double    pan_y;
    int       dragging;
    int32_t   drag_last_x;
    int32_t   drag_last_y;
} viewer_t;

typedef struct {
    aui_rect_t btn_prev;
    aui_rect_t btn_next;
    aui_rect_t btn_zout;
    aui_rect_t btn_fit;
    aui_rect_t btn_zin;
    aui_rect_t btn_rescan;
    aui_rect_t title_area;
    aui_rect_t viewport;
} ui_layout_t;

/* ---- String & Path Helpers ---- */
static int str_ends_ci(const char *s, const char *ext) {
    if (!s || !ext) return 0;
    size_t sl = strlen(s);
    size_t el = strlen(ext);
    if (sl < el) return 0;
    const char *p = s + (sl - el);
    for (size_t i = 0; i < el; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)ext[i])) {
            return 0;
        }
    }
    return 1;
}

static int is_supported_ext(const char *path) {
    return str_ends_ci(path, ".png")  || str_ends_ci(path, ".jpg") ||
           str_ends_ci(path, ".jpeg") || str_ends_ci(path, ".gif") ||
           str_ends_ci(path, ".bmp")  || str_ends_ci(path, ".tga") ||
           str_ends_ci(path, ".ppm");
}

static const char *path_basename(const char *path) {
    if (!path) return "";
    const char *slash = strrchr(path, '/');
    return (slash && slash[1]) ? (slash + 1) : path;
}

static void normalize_path(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0) return;
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < cap; i++) {
        if (in[i] == '/' && j > 0 && out[j - 1] == '/') continue;
        out[j++] = in[i];
    }
    out[j] = '\0';
}

static int cmp_paths_ci(const void *a, const void *b) {
    const char *sa = (const char *)a;
    const char *sb = (const char *)b;
    while (*sa && *sb) {
        int ca = tolower((unsigned char)*sa);
        int cb = tolower((unsigned char)*sb);
        if (ca != cb) return ca - cb;
        sa++;
        sb++;
    }
    return (unsigned char)*sa - (unsigned char)*sb;
}

static void viewer_add_path(viewer_t *v, const char *raw_path) {
    if (!v || !raw_path || !raw_path[0] || v->count >= MAX_IMAGES) return;
    char norm[PATH_CAP];
    normalize_path(raw_path, norm, sizeof(norm));
    if (!norm[0]) return;

    for (int i = 0; i < v->count; i++) {
        if (strcmp(v->paths[i], norm) == 0) return;
    }

    struct stat st;
    if (stat(norm, &st) != 0 || !S_ISREG(st.st_mode)) return;

    snprintf(v->paths[v->count], PATH_CAP, "%s", norm);
    v->count++;
}

static void viewer_scan_dir(viewer_t *v, const char *dir_path) {
    if (!v || !dir_path || v->count >= MAX_IMAGES) return;
    DIR *d = opendir(dir_path);
    if (!d) return;

    char local[MAX_IMAGES][PATH_CAP];
    int lcount = 0;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && lcount < MAX_IMAGES) {
        if (ent->d_name[0] == '.') continue;
        if (!is_supported_ext(ent->d_name)) continue;

        char joined[PATH_CAP];
        if (strcmp(dir_path, "/") == 0) {
            snprintf(joined, sizeof(joined), "/%.*s", (int)(PATH_CAP - 4), ent->d_name);
        } else {
            snprintf(joined, sizeof(joined), "%.*s/%.*s",
                     240, dir_path, 240, ent->d_name);
        }

        struct stat st;
        if (stat(joined, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(local[lcount], PATH_CAP, "%s", joined);
            lcount++;
        }
    }
    closedir(d);

    if (lcount > 1) {
        qsort(local, (size_t)lcount, PATH_CAP, cmp_paths_ci);
    }
    for (int i = 0; i < lcount; i++) {
        viewer_add_path(v, local[i]);
    }
}

static void viewer_scan_all(viewer_t *v, const char *arg1) {
    char prev_path[PATH_CAP];
    prev_path[0] = '\0';
    if (v->count > 0 && v->index >= 0 && v->index < v->count) {
        snprintf(prev_path, sizeof(prev_path), "%s", v->paths[v->index]);
    }

    v->count = 0;
    v->index = 0;

    if (arg1 && arg1[0]) {
        struct stat st;
        if (stat(arg1, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                viewer_scan_dir(v, arg1);
            } else if (S_ISREG(st.st_mode)) {
                viewer_add_path(v, arg1);
                /* Also scan parent directory of arg1 so Prev/Next works */
                const char *slash = strrchr(arg1, '/');
                if (slash) {
                    char parent[PATH_CAP];
                    size_t plen = (size_t)(slash - arg1);
                    if (plen == 0) {
                        snprintf(parent, sizeof(parent), "/");
                    } else {
                        if (plen >= sizeof(parent)) plen = sizeof(parent) - 1;
                        memcpy(parent, arg1, plen);
                        parent[plen] = '\0';
                    }
                    viewer_scan_dir(v, parent);
                }
            }
        }
    }

    viewer_scan_dir(v, "/");
    viewer_scan_dir(v, "/belgeler");
    viewer_scan_dir(v, "/indirilenler");
    viewer_scan_dir(v, "/masaustu");

    if (prev_path[0]) {
        for (int i = 0; i < v->count; i++) {
            if (strcmp(v->paths[i], prev_path) == 0) {
                v->index = i;
                break;
            }
        }
    }
}

/* ---- Image Decoders ---- */
static void image_free(image_t *img) {
    if (!img) return;
    free(img->pixels);
    img->pixels = NULL;
    img->w = 0;
    img->h = 0;
    img->channels = 0;
    img->fmt = FMT_NONE;
    img->loaded = 0;
    img->err[0] = '\0';
}

static img_fmt_t detect_img_format(const char *path) {
    FILE *fp = fopen(path, "rb");
    uint8_t hdr[12];
    size_t nr = 0;
    if (fp) {
        nr = fread(hdr, 1, sizeof(hdr), fp);
        fclose(fp);
    }
    if (nr >= 8 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G') {
        return FMT_PNG;
    }
    if (nr >= 3 && hdr[0] == 0xFF && hdr[1] == 0xD8 && hdr[2] == 0xFF) {
        return FMT_JPEG;
    }
    if (nr >= 6 && hdr[0] == 'G' && hdr[1] == 'I' && hdr[2] == 'F' && hdr[3] == '8') {
        return FMT_GIF;
    }
    if (nr >= 2 && hdr[0] == 'B' && hdr[1] == 'M') {
        return FMT_BMP;
    }
    if (nr >= 2 && hdr[0] == 'P' && (hdr[1] == '6' || hdr[1] == '5')) {
        return FMT_PPM;
    }
    if (str_ends_ci(path, ".png"))  return FMT_PNG;
    if (str_ends_ci(path, ".jpg") || str_ends_ci(path, ".jpeg")) return FMT_JPEG;
    if (str_ends_ci(path, ".gif"))  return FMT_GIF;
    if (str_ends_ci(path, ".bmp"))  return FMT_BMP;
    if (str_ends_ci(path, ".tga"))  return FMT_TGA;
    if (str_ends_ci(path, ".ppm"))  return FMT_PPM;
    return FMT_NONE;
}

static int load_image_stbi(const char *path, image_t *out) {
    int iw = 0, ih = 0, ic = 0;
    if (stbi_info(path, &iw, &ih, &ic)) {
        if (iw <= 0 || ih <= 0 || (uint32_t)iw > MAX_IMG_DIM || (uint32_t)ih > MAX_IMG_DIM ||
            (uint64_t)iw * (uint64_t)ih > MAX_IMG_PIXELS) {
            snprintf(out->err, sizeof(out->err), "Goruntu boyutu siniri asildi (%dx%d)", iw, ih);
            return -1;
        }
    }

    int w = 0, h = 0, comp = 0;
    unsigned char *rgba = stbi_load(path, &w, &h, &comp, 4);
    if (!rgba) {
        const char *reason = stbi_failure_reason();
        snprintf(out->err, sizeof(out->err), "%s",
                 (reason && reason[0]) ? reason : "Goruntu cozulemedi");
        return -1;
    }

    if (w <= 0 || h <= 0 || (uint32_t)w > MAX_IMG_DIM || (uint32_t)h > MAX_IMG_DIM ||
        (uint64_t)w * (uint64_t)h > MAX_IMG_PIXELS) {
        stbi_image_free(rgba);
        snprintf(out->err, sizeof(out->err), "Goruntu boyutu siniri asildi (%dx%d)", w, h);
        return -1;
    }

    size_t npix = (size_t)w * (size_t)h;
    uint32_t *pix = (uint32_t *)malloc(npix * sizeof(uint32_t));
    if (!pix) {
        stbi_image_free(rgba);
        snprintf(out->err, sizeof(out->err), "Piksel bellegi ayrilamadi");
        return -1;
    }

    /* Convert RGBA bytes from stb_image to ARGB8888 for arctian_ui.h */
    for (size_t i = 0; i < npix; i++) {
        uint8_t r = rgba[i * 4u + 0];
        uint8_t g = rgba[i * 4u + 1];
        uint8_t b = rgba[i * 4u + 2];
        uint8_t a = rgba[i * 4u + 3];
        pix[i] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
    stbi_image_free(rgba);

    out->pixels = pix;
    out->w = (uint32_t)w;
    out->h = (uint32_t)h;
    out->channels = comp;
    out->fmt = detect_img_format(path);
    out->loaded = 1;
    return 0;
}

static void viewer_load_current(viewer_t *v) {
    image_free(&v->img);
    v->fit_mode = 1;
    v->zoom = 1.0;
    v->pan_x = 0.0;
    v->pan_y = 0.0;

    if (v->count <= 0 || v->index < 0 || v->index >= v->count) {
        return;
    }

    (void)load_image_stbi(v->paths[v->index], &v->img);
}

/* ---- Layout & Zoom Math ---- */
static ui_layout_t compute_layout(const aui_win_t *win) {
    ui_layout_t L;
    int32_t w = (int32_t)win->w;
    int32_t h = (int32_t)win->h;
    int32_t y = 8;
    int32_t bh = 28;

    L.btn_prev   = (aui_rect_t){10, y, 86, bh};
    L.btn_next   = (aui_rect_t){102, y, 86, bh};

    L.btn_rescan = (aui_rect_t){w - 78, y, 68, bh};
    L.btn_zin    = (aui_rect_t){w - 116, y, 32, bh};
    L.btn_fit    = (aui_rect_t){w - 166, y, 44, bh};
    L.btn_zout   = (aui_rect_t){w - 204, y, 32, bh};

    int32_t tx0 = L.btn_next.x + L.btn_next.w + 10;
    int32_t tx1 = L.btn_zout.x - 10;
    L.title_area = (aui_rect_t){tx0, y, (tx1 > tx0) ? (tx1 - tx0) : 0, bh};

    int32_t vp_h = h - HDR_H - STATUS_H;
    if (vp_h < 1) vp_h = 1;
    L.viewport = (aui_rect_t){0, HDR_H, w, vp_h};
    return L;
}

static double compute_fit_scale(const viewer_t *v, const ui_layout_t *L) {
    if (!v->img.loaded || v->img.w == 0 || v->img.h == 0) return 1.0;
    int32_t avail_w = L->viewport.w - 28;
    int32_t avail_h = L->viewport.h - 28;
    if (avail_w < 16) avail_w = 16;
    if (avail_h < 16) avail_h = 16;

    double sx = (double)avail_w / (double)v->img.w;
    double sy = (double)avail_h / (double)v->img.h;
    double s = (sx < sy) ? sx : sy;
    if (s < 0.02) s = 0.02;
    if (s > 16.0) s = 16.0;
    return s;
}

static double active_scale(const viewer_t *v, const ui_layout_t *L) {
    return v->fit_mode ? compute_fit_scale(v, L) : v->zoom;
}

static void zoom_step(viewer_t *v, const ui_layout_t *L, int dir) {
    if (!v->img.loaded) return;
    double cur = active_scale(v, L);
    double next = (dir > 0) ? (cur * 1.25) : (cur / 1.25);
    if (next < 0.05) next = 0.05;
    if (next > 16.0) next = 16.0;
    v->fit_mode = 0;
    v->zoom = next;
}

static void clamp_pan(viewer_t *v, const ui_layout_t *L) {
    if (!v->img.loaded || v->fit_mode) {
        v->pan_x = 0.0;
        v->pan_y = 0.0;
        return;
    }
    double sc = active_scale(v, L);
    double dw = (double)v->img.w * sc;
    double dh = (double)v->img.h * sc;
    double max_px = (dw > (double)L->viewport.w) ? ((dw - (double)L->viewport.w) * 0.5 + 32.0) : 0.0;
    double max_py = (dh > (double)L->viewport.h) ? ((dh - (double)L->viewport.h) * 0.5 + 32.0) : 0.0;
    if (v->pan_x < -max_px) v->pan_x = -max_px;
    if (v->pan_x >  max_px) v->pan_x =  max_px;
    if (v->pan_y < -max_py) v->pan_y = -max_py;
    if (v->pan_y >  max_py) v->pan_y =  max_py;
}

/* ---- Rendering ---- */
static void render_image_viewport(aui_win_t *win, viewer_t *v, const ui_layout_t *L) {
    aui_rect_t vp = L->viewport;
    aui_fill_rect(win, vp.x, vp.y, vp.w, vp.h, AUI_COL_BG);

    if (v->count == 0) {
        int32_t cw = (vp.w > 480) ? 460 : (vp.w - 32);
        int32_t ch = 152;
        int32_t cx = vp.x + (vp.w - cw) / 2;
        int32_t cy = vp.y + (vp.h - ch) / 2;
        aui_fill_round_rect(win, cx, cy, cw, ch, 8, AUI_COL_SURFACE);
        aui_draw_round_rect(win, cx, cy, cw, ch, 8, AUI_COL_BORDER);
        aui_draw_text_clipped(win, cx + 20, cy + 20, cw - 40,
                              "G\xc3\xb6r\xc3\xbcnt\xc3\xbc dosyas\xc4\xb1 bulunamad\xc4\xb1.", AUI_COL_TEXT);
        aui_draw_text_clipped(win, cx + 20, cy + 50, cw - 40,
                              "Taranan: /, /belgeler, /indirilenler, /masaustu", AUI_COL_TEXT_DIM);
        aui_draw_text_clipped(win, cx + 20, cy + 74, cw - 40,
                              "Bi\xc3\xa7imler: PNG, JPEG, GIF, BMP, TGA, PPM", AUI_COL_TEXT_DIM);
        aui_draw_text_clipped(win, cx + 20, cy + 106, cw - 40,
                              "Kullan\xc4\xb1m: foto_r3.elf <goruntu_dosyasi>", AUI_COL_ACCENT_HI);
        return;
    }

    if (!v->img.loaded || !v->img.pixels) {
        int32_t cw = (vp.w > 480) ? 460 : (vp.w - 32);
        int32_t ch = 112;
        int32_t cx = vp.x + (vp.w - cw) / 2;
        int32_t cy = vp.y + (vp.h - ch) / 2;
        aui_fill_round_rect(win, cx, cy, cw, ch, 8, AUI_COL_SURFACE);
        aui_draw_round_rect(win, cx, cy, cw, ch, 8, AUI_COL_RED);
        aui_draw_text_clipped(win, cx + 20, cy + 22, cw - 40,
                              "G\xc3\xb6r\xc3\xbcnt\xc3\xbc y\xc3\xbcklenemedi:", AUI_COL_RED);
        aui_draw_text_clipped(win, cx + 20, cy + 48, cw - 40,
                              v->img.err[0] ? v->img.err : "Bilinmeyen hata", AUI_COL_TEXT);
        aui_draw_text_clipped(win, cx + 20, cy + 74, cw - 40,
                              v->paths[v->index], AUI_COL_TEXT_DIM);
        return;
    }

    clamp_pan(v, L);
    double sc = active_scale(v, L);
    int32_t dst_w = (int32_t)((double)v->img.w * sc + 0.5);
    int32_t dst_h = (int32_t)((double)v->img.h * sc + 0.5);
    if (dst_w < 1) dst_w = 1;
    if (dst_h < 1) dst_h = 1;

    int32_t dst_x0 = vp.x + (vp.w - dst_w) / 2 + (int32_t)v->pan_x;
    int32_t dst_y0 = vp.y + (vp.h - dst_h) / 2 + (int32_t)v->pan_y;

    /* Subtle frame behind the image */
    aui_draw_rect(win, dst_x0 - 1, dst_y0 - 1, dst_w + 2, dst_h + 2, AUI_COL_BORDER);

    /* Clip destination rect to viewport */
    int32_t x_start = (dst_x0 < vp.x) ? vp.x : dst_x0;
    int32_t y_start = (dst_y0 < vp.y) ? vp.y : dst_y0;
    int32_t x_end   = (dst_x0 + dst_w > vp.x + vp.w) ? (vp.x + vp.w) : (dst_x0 + dst_w);
    int32_t y_end   = (dst_y0 + dst_h > vp.y + vp.h) ? (vp.y + vp.h) : (dst_y0 + dst_h);

    if (x_start < 0) x_start = 0;
    if (y_start < 0) y_start = 0;
    if (x_end > (int32_t)win->w) x_end = (int32_t)win->w;
    if (y_end > (int32_t)win->h) y_end = (int32_t)win->h;

    if (x_start >= x_end || y_start >= y_end) return;

    /* 16.16 fixed-point nearest-neighbor scaling */
    uint64_t step_x = ((uint64_t)v->img.w << 16) / (uint64_t)dst_w;
    uint64_t step_y = ((uint64_t)v->img.h << 16) / (uint64_t)dst_h;
    uint64_t base_sx = (uint64_t)(x_start - dst_x0) * step_x + (step_x >> 1);
    uint64_t cur_sy  = (uint64_t)(y_start - dst_y0) * step_y + (step_y >> 1);

    for (int32_t py = y_start; py < y_end; py++) {
        uint32_t sy = (uint32_t)(cur_sy >> 16);
        if (sy >= v->img.h) sy = v->img.h - 1u;
        const uint32_t *src_row = v->img.pixels + (size_t)sy * v->img.w;
        uint32_t *dst_row = win->fb + (size_t)py * win->w;

        uint64_t cur_sx = base_sx;
        for (int32_t px = x_start; px < x_end; px++) {
            uint32_t sx = (uint32_t)(cur_sx >> 16);
            if (sx >= v->img.w) sx = v->img.w - 1u;
            uint32_t spx = src_row[sx];
            uint32_t a = spx >> 24;
            if (a == 0xFFu) {
                dst_row[px] = spx;
            } else {
                uint32_t bg = ((((px >> 3) ^ (py >> 3)) & 1) != 0) ? 0xFF1B222Cu : 0xFF131820u;
                if (a == 0u) {
                    dst_row[px] = bg;
                } else {
                    uint32_t ia = 255u - a;
                    uint32_t r = (((spx >> 16) & 0xFFu) * a + ((bg >> 16) & 0xFFu) * ia) / 255u;
                    uint32_t g = (((spx >> 8) & 0xFFu) * a + ((bg >> 8) & 0xFFu) * ia) / 255u;
                    uint32_t b = ((spx & 0xFFu) * a + (bg & 0xFFu) * ia) / 255u;
                    dst_row[px] = 0xFF000000u | (r << 16) | (g << 8) | b;
                }
            }
            cur_sx += step_x;
        }
        cur_sy += step_y;
    }
}

static void render_ui(aui_win_t *win, viewer_t *v) {
    ui_layout_t L = compute_layout(win);

    /* Top Header Bar */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, HDR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, HDR_H - 1, (int32_t)win->w, AUI_COL_BORDER);

    aui_draw_button(win, L.btn_prev, "< \xc3\x96nceki", 0,
                    aui_rect_contains(L.btn_prev, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_next, "Sonraki >", 0,
                    aui_rect_contains(L.btn_next, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    aui_draw_button(win, L.btn_zout, "-", 0,
                    aui_rect_contains(L.btn_zout, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_fit, "Fit", v->fit_mode,
                    aui_rect_contains(L.btn_fit, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_zin, "+", 0,
                    aui_rect_contains(L.btn_zin, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_rescan, "Tara", 0,
                    aui_rect_contains(L.btn_rescan, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    if (L.title_area.w >= 40) {
        char top_info[320];
        if (v->count > 0) {
            const char *fname = path_basename(v->paths[v->index]);
            if (v->img.loaded) {
                snprintf(top_info, sizeof(top_info), "%.*s (%ux%u)",
                         180, fname, v->img.w, v->img.h);
            } else {
                snprintf(top_info, sizeof(top_info), "%.*s", 180, fname);
            }
        } else {
            snprintf(top_info, sizeof(top_info), "Foto\xc4\x9fraflar (Ring-3)");
        }
        int32_t ty = L.title_area.y + (L.title_area.h - AUI_FONT_H) / 2;
        aui_draw_text_clipped(win, L.title_area.x, ty, L.title_area.w, top_info, AUI_COL_TEXT);
    }

    /* Viewport */
    render_image_viewport(win, v, &L);

    /* Bottom Status Bar */
    int32_t sy = (int32_t)win->h - STATUS_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUS_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, AUI_COL_BORDER);

    char left_st[384];
    char right_st[128];
    if (v->count > 0) {
        const char *fmt_s = "Goruntu";
        switch (v->img.fmt) {
            case FMT_PNG:  fmt_s = "PNG"; break;
            case FMT_JPEG: fmt_s = "JPEG"; break;
            case FMT_GIF:  fmt_s = "GIF"; break;
            case FMT_BMP:  fmt_s = "BMP"; break;
            case FMT_TGA:  fmt_s = "TGA"; break;
            case FMT_PPM:  fmt_s = "PPM"; break;
            default: break;
        }

        if (v->img.loaded) {
            snprintf(left_st, sizeof(left_st), "[%d/%d] %.*s  |  %ux%u px  |  %s",
                     v->index + 1, v->count, 180, v->paths[v->index],
                     v->img.w, v->img.h, fmt_s);
        } else {
            snprintf(left_st, sizeof(left_st), "[%d/%d] %.*s  |  Hata",
                     v->index + 1, v->count, 180, v->paths[v->index]);
        }
    } else {
        snprintf(left_st, sizeof(left_st), "0 g\xc3\xb6r\xc3\xbcnt\xc3\xbc  |  /, /belgeler, /indirilenler, /masaustu");
    }

    double sc = active_scale(v, &L);
    int pct = (int)(sc * 100.0 + 0.5);
    snprintf(right_st, sizeof(right_st), "%s %d%%  |  <-/-> +/- Fit",
             v->fit_mode ? "Fit" : "Zoom", pct);

    int32_t rw = (int32_t)aui_utf8_cols(right_st) * AUI_FONT_W;
    int32_t rx = (int32_t)win->w - rw - 10;
    if (rx < 180) rx = 180;
    int32_t ty = sy + (STATUS_H - AUI_FONT_H) / 2;
    aui_draw_text_clipped(win, 10, ty, rx - 20, left_st, AUI_COL_TEXT_DIM);
    aui_draw_text_clipped(win, rx, ty, (int32_t)win->w - rx - 8, right_st, AUI_COL_ACCENT_HI);
}

static void step_image(viewer_t *v, int delta) {
    if (v->count <= 1) return;
    v->index = (v->index + delta + v->count) % v->count;
    viewer_load_current(v);
}

int main(int argc, char **argv) {
    const char *arg1 = (argc >= 2) ? argv[1] : NULL;

    aui_win_t win;
    if (aui_open(&win, "Foto\xc4\x9fraflar (Ring-3)", 760, 520) < 0) {
        fprintf(stderr, "[foto_r3] aui_open failed\n");
        return 1;
    }

    viewer_t v;
    memset(&v, 0, sizeof(v));
    v.fit_mode = 1;
    v.zoom = 1.0;

    viewer_scan_all(&v, arg1);
    viewer_load_current(&v);

    render_ui(&win, &v);
    aui_present(&win);

    while (win.open) {
        arctian_gfx_event_t ev;
        int rc = aui_poll(&win, &ev, 32);
        int need_redraw = 0;

        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                ui_layout_t L = compute_layout(&win);
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        if (v.dragging && !v.fit_mode && v.img.loaded) {
                            v.pan_x += (double)(ev.x - v.drag_last_x);
                            v.pan_y += (double)(ev.y - v.drag_last_y);
                            v.drag_last_x = ev.x;
                            v.drag_last_y = ev.y;
                            need_redraw = 1;
                        } else if (ev.y < HDR_H) {
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            if (aui_rect_contains(L.btn_prev, ev.x, ev.y)) {
                                step_image(&v, -1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_next, ev.x, ev.y)) {
                                step_image(&v, +1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_zout, ev.x, ev.y)) {
                                zoom_step(&v, &L, -1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_zin, ev.x, ev.y)) {
                                zoom_step(&v, &L, +1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_fit, ev.x, ev.y)) {
                                v.fit_mode = 1;
                                v.pan_x = 0.0;
                                v.pan_y = 0.0;
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_rescan, ev.x, ev.y)) {
                                viewer_scan_all(&v, arg1);
                                viewer_load_current(&v);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.viewport, ev.x, ev.y) &&
                                       !v.fit_mode && v.img.loaded) {
                                v.dragging = 1;
                                v.drag_last_x = ev.x;
                                v.drag_last_y = ev.y;
                            }
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_UP:
                        if (ev.delta == 1) {
                            v.dragging = 0;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL:
                        if (v.img.loaded && ev.delta != 0) {
                            zoom_step(&v, &L, (ev.delta > 0) ? +1 : -1);
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_KEY_DOWN: {
                        uint32_t low = (ev.key >= 'A' && ev.key <= 'Z') ? (ev.key + 32u) : ev.key;
                        if (low == 'q' || ev.key == AUI_KEY_ESC) {
                            win.open = 0;
                        } else if (ev.key == AUI_KEY_LEFT || low == 'p') {
                            step_image(&v, -1);
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_RIGHT || low == 'n' || ev.key == ' ') {
                            step_image(&v, +1);
                            need_redraw = 1;
                        } else if (ev.key == '+' || ev.key == '=') {
                            zoom_step(&v, &L, +1);
                            need_redraw = 1;
                        } else if (ev.key == '-' || ev.key == '_') {
                            zoom_step(&v, &L, -1);
                            need_redraw = 1;
                        } else if (low == 'f' || ev.key == '0') {
                            v.fit_mode = 1;
                            v.pan_x = 0.0;
                            v.pan_y = 0.0;
                            need_redraw = 1;
                        } else if (ev.key == '1' && v.img.loaded) {
                            v.fit_mode = 0;
                            v.zoom = 1.0;
                            v.pan_x = 0.0;
                            v.pan_y = 0.0;
                            need_redraw = 1;
                        } else if (low == 'r') {
                            viewer_scan_all(&v, arg1);
                            viewer_load_current(&v);
                            need_redraw = 1;
                        }
                        break;
                    }

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        if (win.open && need_redraw) {
            render_ui(&win, &v);
            aui_present(&win);
        }
    }

    image_free(&v.img);
    aui_close(&win);
    return 0;
}
