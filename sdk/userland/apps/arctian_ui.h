/* Arctian OS Ring-3 GUI Toolkit Header (arctian_ui.h)
 * Built directly on Arctian OS native Ring-3 posix_gfx syscalls (<arctian/gfx.h>).
 * Single-header C11/C++20 library:
 *   - Window lifecycle (aui_open, aui_close, aui_poll, aui_present)
 *   - XRGB8888 pixel buffer & clipped drawing primitives (rect, round_rect, line)
 *   - Embedded crisp 8x16 bitmap font renderer with UTF-8 & Turkish support
 *   - Clipboard & monotonic millisecond timing helpers
 */
#ifndef ARCTIAN_UI_H
#define ARCTIAN_UI_H

#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE) && !defined(_DEFAULT_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <arctian/gfx.h>

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#ifndef STBTT_STATIC
#define STBTT_STATIC
#endif
#ifndef STB_TRUETYPE_IMPLEMENTATION
#define STB_TRUETYPE_IMPLEMENTATION
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#include "../third_party/stb_truetype.h"
#pragma GCC diagnostic pop

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Dark Arctian Theme Palette (XRGB8888) ---- */
#define AUI_COL_BG         0xFF0E1117u
#define AUI_COL_SURFACE    0xFF161B22u
#define AUI_COL_SURFACE2   0xFF1F2631u
#define AUI_COL_SURFACE3   0xFF28303Eu
#define AUI_COL_BORDER     0xFF2D3646u
#define AUI_COL_TEXT       0xFFE6EDF3u
#define AUI_COL_TEXT_DIM   0xFF8B949Eu
#define AUI_COL_TEXT_MUTED 0xFF5A6577u
#define AUI_COL_ACCENT     0xFF3B82F6u
#define AUI_COL_ACCENT_HI  0xFF60A5FAu
#define AUI_COL_ACCENT_BG  0xFF1A2B47u
#define AUI_COL_GREEN      0xFF22C55Eu
#define AUI_COL_YELLOW     0xFFEAB308u
#define AUI_COL_RED        0xFFEF4444u
#define AUI_COL_CYAN       0xFF06B6D4u
#define AUI_COL_WHITE      0xFFFFFFFFu

/* ---- Arctian Special Key Codes (matches kernel_plus/drivers/keyboard.c) ---- */
#define AUI_KEY_HOME       2u
#define AUI_KEY_END        3u
#define AUI_KEY_BACKSPACE  8u
#define AUI_KEY_TAB        9u
#define AUI_KEY_ENTER      10u
#define AUI_KEY_CR         13u
#define AUI_KEY_UP         17u
#define AUI_KEY_DOWN       18u
#define AUI_KEY_RIGHT      19u
#define AUI_KEY_LEFT       20u
#define AUI_KEY_ESC        27u
#define AUI_KEY_DEL        127u

#define AUI_FONT_W 8
#define AUI_FONT_H 16
#define AUI_TTF_DEFAULT_PX 14
#define AUI_GLYPH_CACHE_CAP 512u

typedef struct {
    int       fd;
    uint32_t *fb;
    uint32_t  w;
    uint32_t  h;
    int       open;
    int32_t   mouse_x;
    int32_t   mouse_y;
    int32_t   mouse_buttons;
} aui_win_t;

typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} aui_rect_t;

static inline uint32_t aui_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline int aui_rect_contains(aui_rect_t r, int32_t px, int32_t py) {
    return px >= r.x && px < (r.x + r.w) && py >= r.y && py < (r.y + r.h);
}

static inline uint64_t aui_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
    }
    return 0;
}

/* ---- Window Lifecycle ---- */
static inline int aui_open(aui_win_t *win, const char *title, uint32_t w, uint32_t h) {
    if (!win || w == 0 || h == 0) return -1;
    memset(win, 0, sizeof(*win));
    win->fd = -1;
    win->mouse_x = -1;
    win->mouse_y = -1;

    int fd = arctian_gfx_create(title ? title : "Arctian App", w, h, 0);
    if (fd < 0) return fd;

    uint32_t *fb = arctian_gfx_mmap(fd, w, h);
    if (!fb) {
        arctian_gfx_destroy(fd);
        return -1;
    }

    win->fd = fd;
    win->fb = fb;
    win->w = w;
    win->h = h;
    win->open = 1;
    return 0;
}

static inline void aui_close(aui_win_t *win) {
    if (!win) return;
    if (win->fb && win->w > 0 && win->h > 0) {
        munmap(win->fb, (size_t)win->w * (size_t)win->h * 4u);
        win->fb = NULL;
    }
    if (win->fd >= 0) {
        arctian_gfx_destroy(win->fd);
        win->fd = -1;
    }
    win->open = 0;
}

static inline int aui_handle_resize(aui_win_t *win, uint32_t nw, uint32_t nh) {
    if (!win || win->fd < 0) return -1;
    if (nw < 120u) nw = 120u;
    if (nh < 80u)  nh = 80u;
    if (nw > 2560u) nw = 2560u;
    if (nh > 1440u) nh = 1440u;
    if (nw == win->w && nh == win->h) return 0;

    if (win->fb && win->w > 0 && win->h > 0) {
        munmap(win->fb, (size_t)win->w * (size_t)win->h * 4u);
        win->fb = NULL;
    }
    if (arctian_gfx_resize(win->fd, nw, nh) < 0) {
        win->open = 0;
        return -1;
    }
    uint32_t *nfb = arctian_gfx_mmap(win->fd, nw, nh);
    if (!nfb) {
        win->open = 0;
        return -1;
    }
    win->fb = nfb;
    win->w = nw;
    win->h = nh;
    return 0;
}

static inline int aui_poll(aui_win_t *win, arctian_gfx_event_t *ev, int timeout_ms) {
    if (!win || !win->open || win->fd < 0 || !ev) return -1;
    memset(ev, 0, sizeof(*ev));
    int rc = arctian_gfx_poll(win->fd, ev, timeout_ms);
    if (rc <= 0) return rc;

    switch (ev->type) {
        case ARCTIAN_EV_CLOSE:
            win->open = 0;
            break;
        case ARCTIAN_EV_RESIZE:
            if (ev->x > 0 && ev->y > 0) {
                aui_handle_resize(win, (uint32_t)ev->x, (uint32_t)ev->y);
            }
            break;
        case ARCTIAN_EV_MOUSE_MOVE:
            win->mouse_x = ev->x;
            win->mouse_y = ev->y;
            win->mouse_buttons = ev->delta;
            break;
        case ARCTIAN_EV_MOUSE_DOWN:
            win->mouse_x = ev->x;
            win->mouse_y = ev->y;
            if (ev->delta >= 1 && ev->delta <= 3) {
                win->mouse_buttons |= (1 << (ev->delta - 1));
            }
            break;
        case ARCTIAN_EV_MOUSE_UP:
            win->mouse_x = ev->x;
            win->mouse_y = ev->y;
            if (ev->delta >= 1 && ev->delta <= 3) {
                win->mouse_buttons &= ~(1 << (ev->delta - 1));
            }
            break;
        default:
            break;
    }
    return rc;
}

static inline int aui_present_rect(aui_win_t *win, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!win || !win->open || win->fd < 0) return -1;
    return arctian_gfx_present(win->fd, x, y, w, h);
}

static inline int aui_present(aui_win_t *win) {
    if (!win || !win->open || win->fd < 0) return -1;
    return arctian_gfx_present(win->fd, 0, 0, (int32_t)win->w, (int32_t)win->h);
}

static inline int aui_clip_get(char *buf, size_t cap) {
    return arctian_clip_get(buf, cap);
}

static inline int aui_clip_set(const char *str, size_t len) {
    return arctian_clip_set(str, len);
}

/* ---- XRGB8888 Drawing Primitives ---- */
static inline void aui_pixel(aui_win_t *win, int32_t x, int32_t y, uint32_t col) {
    if (!win || !win->fb) return;
    if ((uint32_t)x < win->w && (uint32_t)y < win->h) {
        win->fb[(size_t)y * win->w + (size_t)x] = col | 0xFF000000u;
    }
}

static inline void aui_blend_pixel(aui_win_t *win, int32_t x, int32_t y, uint32_t col, uint8_t alpha) {
    if (!win || !win->fb) return;
    if ((uint32_t)x >= win->w || (uint32_t)y >= win->h) return;
    if (alpha == 0) return;
    if (alpha == 255) {
        win->fb[(size_t)y * win->w + (size_t)x] = col | 0xFF000000u;
        return;
    }
    uint32_t dst = win->fb[(size_t)y * win->w + (size_t)x];
    uint32_t a = alpha;
    uint32_t ia = 255u - a;
    uint32_t r = (((col >> 16) & 0xFFu) * a + ((dst >> 16) & 0xFFu) * ia) / 255u;
    uint32_t g = (((col >> 8) & 0xFFu) * a + ((dst >> 8) & 0xFFu) * ia) / 255u;
    uint32_t b = ((col & 0xFFu) * a + (dst & 0xFFu) * ia) / 255u;
    win->fb[(size_t)y * win->w + (size_t)x] = 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline void aui_clear(aui_win_t *win, uint32_t col) {
    if (!win || !win->fb) return;
    uint32_t c = col | 0xFF000000u;
    size_t total = (size_t)win->w * (size_t)win->h;
    for (size_t i = 0; i < total; i++) {
        win->fb[i] = c;
    }
}

static inline void aui_fill_rect(aui_win_t *win, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col) {
    if (!win || !win->fb || w <= 0 || h <= 0) return;
    int32_t x0 = x < 0 ? 0 : x;
    int32_t y0 = y < 0 ? 0 : y;
    int32_t x1 = (x + w > (int32_t)win->w) ? (int32_t)win->w : (x + w);
    int32_t y1 = (y + h > (int32_t)win->h) ? (int32_t)win->h : (y + h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t c = col | 0xFF000000u;
    for (int32_t py = y0; py < y1; py++) {
        uint32_t *row = win->fb + (size_t)py * win->w;
        for (int32_t px = x0; px < x1; px++) {
            row[px] = c;
        }
    }
}

static inline void aui_fill_rect_alpha(aui_win_t *win, int32_t x, int32_t y, int32_t w, int32_t h,
                                       uint32_t col, uint8_t alpha) {
    if (!win || !win->fb || w <= 0 || h <= 0 || alpha == 0) return;
    if (alpha == 255) {
        aui_fill_rect(win, x, y, w, h, col);
        return;
    }
    int32_t x0 = x < 0 ? 0 : x;
    int32_t y0 = y < 0 ? 0 : y;
    int32_t x1 = (x + w > (int32_t)win->w) ? (int32_t)win->w : (x + w);
    int32_t y1 = (y + h > (int32_t)win->h) ? (int32_t)win->h : (y + h);
    for (int32_t py = y0; py < y1; py++) {
        for (int32_t px = x0; px < x1; px++) {
            aui_blend_pixel(win, px, py, col, alpha);
        }
    }
}

static inline void aui_draw_hline(aui_win_t *win, int32_t x, int32_t y, int32_t len, uint32_t col) {
    aui_fill_rect(win, x, y, len, 1, col);
}

static inline void aui_draw_vline(aui_win_t *win, int32_t x, int32_t y, int32_t len, uint32_t col) {
    aui_fill_rect(win, x, y, 1, len, col);
}

static inline void aui_draw_rect(aui_win_t *win, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    aui_draw_hline(win, x, y, w, col);
    if (h > 1) aui_draw_hline(win, x, y + h - 1, w, col);
    if (h > 2) {
        aui_draw_vline(win, x, y + 1, h - 2, col);
        if (w > 1) aui_draw_vline(win, x + w - 1, y + 1, h - 2, col);
    }
}

static inline void aui_fill_round_rect(aui_win_t *win, int32_t x, int32_t y, int32_t w, int32_t h,
                                       int32_t r, uint32_t col) {
    if (!win || !win->fb || w <= 0 || h <= 0) return;
    if (r <= 0) {
        aui_fill_rect(win, x, y, w, h, col);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    /* Middle horizontal band */
    if (h > 2 * r) {
        aui_fill_rect(win, x, y + r, w, h - 2 * r, col);
    }
    /* Top and bottom rounded bands */
    for (int32_t dy = 0; dy < r; dy++) {
        int32_t cy = r - 1 - dy;
        int32_t dx = 0;
        while ((dx + 1) * (dx + 1) + cy * cy <= r * r) {
            dx++;
        }
        int32_t inset = r - dx;
        aui_draw_hline(win, x + inset, y + dy, w - 2 * inset, col);
        aui_draw_hline(win, x + inset, y + h - 1 - dy, w - 2 * inset, col);
    }
}

static inline void aui_draw_round_rect(aui_win_t *win, int32_t x, int32_t y, int32_t w, int32_t h,
                                       int32_t r, uint32_t col) {
    if (!win || !win->fb || w <= 0 || h <= 0) return;
    if (r <= 0) {
        aui_draw_rect(win, x, y, w, h, col);
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    aui_draw_hline(win, x + r, y, w - 2 * r, col);
    aui_draw_hline(win, x + r, y + h - 1, w - 2 * r, col);
    aui_draw_vline(win, x, y + r, h - 2 * r, col);
    aui_draw_vline(win, x + w - 1, y + r, h - 2 * r, col);

    int32_t px = r;
    int32_t py = 0;
    int32_t err = 1 - r;
    while (px >= py) {
        aui_pixel(win, x + r - px, y + r - py, col);
        aui_pixel(win, x + r - py, y + r - px, col);
        aui_pixel(win, x + w - 1 - r + px, y + r - py, col);
        aui_pixel(win, x + w - 1 - r + py, y + r - px, col);
        aui_pixel(win, x + r - px, y + h - 1 - r + py, col);
        aui_pixel(win, x + r - py, y + h - 1 - r + px, col);
        aui_pixel(win, x + w - 1 - r + px, y + h - 1 - r + py, col);
        aui_pixel(win, x + w - 1 - r + py, y + h - 1 - r + px, col);
        py++;
        if (err < 0) {
            err += 2 * py + 1;
        } else {
            px--;
            err += 2 * (py - px) + 1;
        }
    }
}

static inline void aui_draw_line(aui_win_t *win, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t col) {
    int32_t dx = x1 > x0 ? (x1 - x0) : (x0 - x1);
    int32_t sx = x0 < x1 ? 1 : -1;
    int32_t dy = -(y1 > y0 ? (y1 - y0) : (y0 - y1));
    int32_t sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy;
    for (;;) {
        aui_pixel(win, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* ---- UTF-8 Codec Helpers ---- */
static inline uint32_t aui_utf8_decode(const char **p) {
    if (!p || !*p || !**p) return 0;
    const unsigned char *s = (const unsigned char *)(*p);
    uint32_t cp = s[0];
    if (cp < 0x80u) {
        *p += 1;
        return cp;
    }
    if ((cp & 0xE0u) == 0xC0u && (s[1] & 0xC0u) == 0x80u) {
        cp = ((cp & 0x1Fu) << 6) | (s[1] & 0x3Fu);
        *p += 2;
        return cp;
    }
    if ((cp & 0xF0u) == 0xE0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        cp = ((cp & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu);
        *p += 3;
        return cp;
    }
    if ((cp & 0xF8u) == 0xF0u && (s[1] & 0xC0u) == 0x80u &&
        (s[2] & 0xC0u) == 0x80u && (s[3] & 0xC0u) == 0x80u) {
        cp = ((cp & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
             ((uint32_t)(s[2] & 0x3Fu) << 6) | (s[3] & 0x3Fu);
        *p += 4;
        return cp;
    }
    *p += 1;
    return 0xFFFDu;
}

static inline size_t aui_utf8_encode(uint32_t cp, char out[5]) {
    if (cp < 0x80u) {
        out[0] = (char)cp;
        out[1] = '\0';
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        out[2] = '\0';
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        out[3] = '\0';
        return 3;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        out[4] = '\0';
        return 4;
    }
    out[0] = '?';
    out[1] = '\0';
    return 1;
}

static inline size_t aui_utf8_cols(const char *s) {
    if (!s) return 0;
    size_t n = 0;
    const char *p = s;
    while (*p) {
        (void)aui_utf8_decode(&p);
        n++;
    }
    return n;
}

/* ---- Crisp Embedded 8x16 Bitmap Font (ASCII 0x20..0x7E + Turkish + UI glyphs) ---- */
static const uint8_t s_aui_font_ascii[95][16] = {
    /* 0x20 ' ' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x21 '!' */ {0x00,0x00,0x18,0x3C,0x3C,0x3C,0x18,0x18,0x18,0x00,0x18,0x18,0x00,0x00,0x00,0x00},
    /* 0x22 '"' */ {0x00,0x66,0x66,0x66,0x24,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x23 '#' */ {0x00,0x00,0x00,0x6C,0x6C,0xFE,0x6C,0x6C,0x6C,0xFE,0x6C,0x6C,0x00,0x00,0x00,0x00},
    /* 0x24 '$' */ {0x00,0x18,0x18,0x7C,0xC6,0xC2,0xC0,0x7C,0x06,0x86,0xC6,0x7C,0x18,0x18,0x00,0x00},
    /* 0x25 '%' */ {0x00,0x00,0x00,0x00,0xC2,0xC6,0x0C,0x18,0x30,0x60,0xC6,0x86,0x00,0x00,0x00,0x00},
    /* 0x26 '&' */ {0x00,0x00,0x38,0x6C,0x6C,0x38,0x76,0xDC,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00},
    /* 0x27 ''' */ {0x00,0x30,0x30,0x30,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x28 '(' */ {0x00,0x00,0x0C,0x18,0x30,0x30,0x30,0x30,0x30,0x30,0x18,0x0C,0x00,0x00,0x00,0x00},
    /* 0x29 ')' */ {0x00,0x00,0x30,0x18,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x18,0x30,0x00,0x00,0x00,0x00},
    /* 0x2A '*' */ {0x00,0x00,0x00,0x00,0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x2B '+' */ {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x2C ',' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x18,0x30,0x00,0x00},
    /* 0x2D '-' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x2E '.' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00},
    /* 0x2F '/' */ {0x00,0x00,0x00,0x02,0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00,0x00,0x00,0x00,0x00},
    /* 0x30 '0' */ {0x00,0x00,0x7C,0xC6,0xCE,0xDE,0xF6,0xE6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x31 '1' */ {0x00,0x00,0x18,0x38,0x78,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00,0x00,0x00,0x00},
    /* 0x32 '2' */ {0x00,0x00,0x7C,0xC6,0x06,0x0C,0x18,0x30,0x60,0xC6,0xFE,0x00,0x00,0x00,0x00,0x00},
    /* 0x33 '3' */ {0x00,0x00,0x7C,0xC6,0x06,0x06,0x3C,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x34 '4' */ {0x00,0x00,0x0C,0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x0C,0x1E,0x00,0x00,0x00,0x00,0x00},
    /* 0x35 '5' */ {0x00,0x00,0xFE,0xC0,0xC0,0xFC,0x06,0x06,0x06,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x36 '6' */ {0x00,0x00,0x38,0x60,0xC0,0xFC,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x37 '7' */ {0x00,0x00,0xFE,0xC6,0x06,0x0C,0x18,0x30,0x30,0x30,0x30,0x00,0x00,0x00,0x00,0x00},
    /* 0x38 '8' */ {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7C,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x39 '9' */ {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7E,0x06,0x06,0x0C,0x78,0x00,0x00,0x00,0x00,0x00},
    /* 0x3A ':' */ {0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00,0x00},
    /* 0x3B ';' */ {0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x18,0x18,0x30,0x00,0x00,0x00,0x00},
    /* 0x3C '<' */ {0x00,0x00,0x00,0x06,0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x06,0x00,0x00,0x00,0x00},
    /* 0x3D '=' */ {0x00,0x00,0x00,0x00,0x00,0x7E,0x00,0x00,0x7E,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x3E '>' */ {0x00,0x00,0x00,0x60,0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x60,0x00,0x00,0x00,0x00},
    /* 0x3F '?' */ {0x00,0x00,0x7C,0xC6,0xC6,0x0C,0x18,0x18,0x18,0x00,0x18,0x18,0x00,0x00,0x00,0x00},
    /* 0x40 '@' */ {0x00,0x00,0x7C,0xC6,0xC6,0xDE,0xDE,0xDE,0xDC,0xC0,0x7E,0x00,0x00,0x00,0x00,0x00},
    /* 0x41 'A' */ {0x00,0x00,0x18,0x3C,0x66,0x66,0xC6,0xFE,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x42 'B' */ {0x00,0x00,0xFC,0x66,0x66,0x66,0x7C,0x66,0x66,0x66,0xFC,0x00,0x00,0x00,0x00,0x00},
    /* 0x43 'C' */ {0x00,0x00,0x3C,0x66,0xC2,0xC0,0xC0,0xC0,0xC2,0x66,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x44 'D' */ {0x00,0x00,0xF8,0x6C,0x66,0x66,0x66,0x66,0x66,0x6C,0xF8,0x00,0x00,0x00,0x00,0x00},
    /* 0x45 'E' */ {0x00,0x00,0xFE,0x66,0x62,0x68,0x78,0x68,0x62,0x66,0xFE,0x00,0x00,0x00,0x00,0x00},
    /* 0x46 'F' */ {0x00,0x00,0xFE,0x66,0x62,0x68,0x78,0x68,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00},
    /* 0x47 'G' */ {0x00,0x00,0x3C,0x66,0xC2,0xC0,0xC0,0xDE,0xC6,0x66,0x3A,0x00,0x00,0x00,0x00,0x00},
    /* 0x48 'H' */ {0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x49 'I' */ {0x00,0x00,0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x4A 'J' */ {0x00,0x00,0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00,0x00,0x00,0x00,0x00},
    /* 0x4B 'K' */ {0x00,0x00,0xE6,0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0xE6,0x00,0x00,0x00,0x00,0x00},
    /* 0x4C 'L' */ {0x00,0x00,0xF0,0x60,0x60,0x60,0x60,0x60,0x62,0x66,0xFE,0x00,0x00,0x00,0x00,0x00},
    /* 0x4D 'M' */ {0x00,0x00,0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x4E 'N' */ {0x00,0x00,0xC6,0xE6,0xF6,0xFE,0xDE,0xCE,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x4F 'O' */ {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x50 'P' */ {0x00,0x00,0xFC,0x66,0x66,0x66,0x7C,0x60,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00},
    /* 0x51 'Q' */ {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x0E,0x00,0x00,0x00,0x00},
    /* 0x52 'R' */ {0x00,0x00,0xFC,0x66,0x66,0x66,0x7C,0x6C,0x66,0x66,0xE6,0x00,0x00,0x00,0x00,0x00},
    /* 0x53 'S' */ {0x00,0x00,0x7C,0xC6,0xC6,0x60,0x38,0x0C,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x54 'T' */ {0x00,0x00,0xFF,0xDB,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x55 'U' */ {0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x56 'V' */ {0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x10,0x00,0x00,0x00,0x00,0x00},
    /* 0x57 'W' */ {0x00,0x00,0xC6,0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x82,0x00,0x00,0x00,0x00,0x00},
    /* 0x58 'X' */ {0x00,0x00,0xC6,0xC6,0x6C,0x38,0x38,0x6C,0xC6,0xC6,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x59 'Y' */ {0x00,0x00,0xC6,0xC6,0x6C,0x38,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x5A 'Z' */ {0x00,0x00,0xFE,0xC6,0x0C,0x18,0x30,0x60,0xC2,0xC6,0xFE,0x00,0x00,0x00,0x00,0x00},
    /* 0x5B '[' */ {0x00,0x00,0x3C,0x30,0x30,0x30,0x30,0x30,0x30,0x30,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x5C '\' */ {0x00,0x00,0x00,0x80,0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00,0x00,0x00,0x00,0x00},
    /* 0x5D ']' */ {0x00,0x00,0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x5E '^' */ {0x00,0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x5F '_' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0x00},
    /* 0x60 '`' */ {0x00,0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 0x61 'a' */ {0x00,0x00,0x00,0x00,0x00,0x78,0x0C,0x7C,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00},
    /* 0x62 'b' */ {0x00,0x00,0xE0,0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0xDC,0x00,0x00,0x00,0x00,0x00},
    /* 0x63 'c' */ {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xC0,0xC0,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x64 'd' */ {0x00,0x00,0x1C,0x0C,0x0C,0x7C,0xCC,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00},
    /* 0x65 'e' */ {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xFE,0xC0,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x66 'f' */ {0x00,0x00,0x38,0x6C,0x64,0x60,0xF0,0x60,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00},
    /* 0x67 'g' */ {0x00,0x00,0x00,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0xCC,0x78,0x00,0x00,0x00},
    /* 0x68 'h' */ {0x00,0x00,0xE0,0x60,0x60,0x6C,0x76,0x66,0x66,0x66,0xE6,0x00,0x00,0x00,0x00,0x00},
    /* 0x69 'i' */ {0x00,0x00,0x18,0x18,0x00,0x38,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x6A 'j' */ {0x00,0x00,0x0C,0x0C,0x00,0x1C,0x0C,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00,0x00,0x00},
    /* 0x6B 'k' */ {0x00,0x00,0xE0,0x60,0x60,0x66,0x6C,0x78,0x78,0x6C,0xE6,0x00,0x00,0x00,0x00,0x00},
    /* 0x6C 'l' */ {0x00,0x00,0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00},
    /* 0x6D 'm' */ {0x00,0x00,0x00,0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xD6,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x6E 'n' */ {0x00,0x00,0x00,0x00,0x00,0xDC,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00,0x00},
    /* 0x6F 'o' */ {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x70 'p' */ {0x00,0x00,0x00,0x00,0x00,0xDC,0x66,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00,0x00,0x00},
    /* 0x71 'q' */ {0x00,0x00,0x00,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0x0C,0x1E,0x00,0x00,0x00},
    /* 0x72 'r' */ {0x00,0x00,0x00,0x00,0x00,0xDC,0x76,0x66,0x60,0x60,0xF0,0x00,0x00,0x00,0x00,0x00},
    /* 0x73 's' */ {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0x70,0x1C,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00},
    /* 0x74 't' */ {0x00,0x00,0x10,0x30,0x30,0xFC,0x30,0x30,0x30,0x36,0x1C,0x00,0x00,0x00,0x00,0x00},
    /* 0x75 'u' */ {0x00,0x00,0x00,0x00,0x00,0xCC,0xCC,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00},
    /* 0x76 'v' */ {0x00,0x00,0x00,0x00,0x00,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x00,0x00,0x00,0x00,0x00},
    /* 0x77 'w' */ {0x00,0x00,0x00,0x00,0x00,0xC6,0xC6,0xD6,0xD6,0xFE,0x6C,0x00,0x00,0x00,0x00,0x00},
    /* 0x78 'x' */ {0x00,0x00,0x00,0x00,0x00,0xC6,0x6C,0x38,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00,0x00},
    /* 0x79 'y' */ {0x00,0x00,0x00,0x00,0x00,0xC6,0xC6,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00,0x00,0x00},
    /* 0x7A 'z' */ {0x00,0x00,0x00,0x00,0x00,0xFE,0xCC,0x18,0x30,0x66,0xFE,0x00,0x00,0x00,0x00,0x00},
    /* 0x7B '{' */ {0x00,0x00,0x0E,0x18,0x18,0x18,0x70,0x18,0x18,0x18,0x0E,0x00,0x00,0x00,0x00,0x00},
    /* 0x7C '|' */ {0x00,0x00,0x18,0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00,0x00},
    /* 0x7D '}' */ {0x00,0x00,0x70,0x18,0x18,0x18,0x0E,0x18,0x18,0x18,0x70,0x00,0x00,0x00,0x00,0x00},
    /* 0x7E '~' */ {0x00,0x00,0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}
};

static inline const uint8_t *aui_glyph_for_cp(uint32_t cp) {
    /* Turkish & UI glyphs */
    static const uint8_t g_C_cedilla[16] = {0x00,0x00,0x3C,0x66,0xC2,0xC0,0xC0,0xC0,0xC2,0x66,0x3C,0x18,0x18,0x30,0x00,0x00};
    static const uint8_t g_c_cedilla[16] = {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0xC0,0xC0,0xC6,0x7C,0x18,0x18,0x30,0x00,0x00};
    static const uint8_t g_G_breve[16]   = {0x3C,0x18,0x3C,0x66,0xC2,0xC0,0xC0,0xDE,0xC6,0x66,0x3A,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_g_breve[16]   = {0x00,0x3C,0x18,0x00,0x00,0x76,0xCC,0xCC,0xCC,0x7C,0x0C,0xCC,0x78,0x00,0x00,0x00};
    static const uint8_t g_I_dot[16]     = {0x18,0x00,0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_i_dotless[16] = {0x00,0x00,0x00,0x00,0x00,0x38,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_O_umlaut[16]  = {0x66,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_o_umlaut[16]  = {0x00,0x00,0x66,0x00,0x00,0x7C,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_S_cedilla[16] = {0x00,0x00,0x7C,0xC6,0xC6,0x60,0x38,0x0C,0xC6,0xC6,0x7C,0x18,0x18,0x30,0x00,0x00};
    static const uint8_t g_s_cedilla[16] = {0x00,0x00,0x00,0x00,0x00,0x7C,0xC6,0x70,0x1C,0xC6,0x7C,0x18,0x18,0x30,0x00,0x00};
    static const uint8_t g_U_umlaut[16]  = {0x66,0x00,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_u_umlaut[16]  = {0x00,0x00,0x66,0x00,0x00,0xCC,0xCC,0xCC,0xCC,0xCC,0x76,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_bullet[16]    = {0x00,0x00,0x00,0x00,0x00,0x18,0x3C,0x7E,0x7E,0x3C,0x18,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_degree[16]    = {0x00,0x38,0x6C,0x6C,0x38,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_hline[16]     = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_vline[16]     = {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18};
    static const uint8_t g_fallback[16]  = {0x00,0x00,0x7E,0x42,0x5A,0x5A,0x5A,0x42,0x5A,0x42,0x7E,0x00,0x00,0x00,0x00,0x00};

    if (cp >= 0x20u && cp <= 0x7Eu) {
        return s_aui_font_ascii[cp - 0x20u];
    }
    switch (cp) {
        case 0x00C7u: return g_C_cedilla;
        case 0x00E7u: return g_c_cedilla;
        case 0x011Eu: return g_G_breve;
        case 0x011Fu: return g_g_breve;
        case 0x0130u: return g_I_dot;
        case 0x0131u: return g_i_dotless;
        case 0x00D6u: return g_O_umlaut;
        case 0x00F6u: return g_o_umlaut;
        case 0x015Eu: return g_S_cedilla;
        case 0x015Fu: return g_s_cedilla;
        case 0x00DCu: return g_U_umlaut;
        case 0x00FCu: return g_u_umlaut;
        case 0x2022u: return g_bullet;
        case 0x00B0u: return g_degree;
        case 0x2500u: return g_hline;
        case 0x2502u: return g_vline;
        default:      return g_fallback;
    }
}

/* ---- Anti-Aliased TrueType Font Engine (DejaVuSans.ttf + 512-slot Glyph Cache) ---- */
typedef struct {
    uint32_t cp;
    uint16_t px_size;
    uint16_t used;
    uint32_t stamp;
    uint8_t *alpha;
    int16_t  w;
    int16_t  h;
    int16_t  xoff;
    int16_t  yoff;
    int16_t  advance;
    float    fadvance;
    int16_t  ascent;
} aui_glyph_slot_t;

typedef struct {
    int              tried;
    int              ready;
    uint8_t         *ttf_buf;
    stbtt_fontinfo   font;
    int              raw_ascent;
    int              raw_descent;
    int              raw_line_gap;
    uint32_t         tick;
    aui_glyph_slot_t cache[AUI_GLYPH_CACHE_CAP];
} aui_ttf_ctx_t;

static aui_ttf_ctx_t s_aui_ttf;

static inline int aui_ttf_ensure_init(void) {
    if (s_aui_ttf.tried) {
        return s_aui_ttf.ready;
    }
    s_aui_ttf.tried = 1;
    s_aui_ttf.ready = 0;

    static const char * const font_paths[] = {
        "/usr/share/fonts/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/opt/firefox/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/opt/firefox/usr/share/fonts/DejaVuSans.ttf",
        "/dejavu.ttf",
        "/DEJAVU.TTF",
        "design/font/DejaVuSans.ttf"
    };

    for (size_t i = 0; i < sizeof(font_paths) / sizeof(font_paths[0]); i++) {
        FILE *f = fopen(font_paths[i], "rb");
        if (!f) continue;
        if (fseek(f, 0, SEEK_END) != 0) {
            fclose(f);
            continue;
        }
        long sz = ftell(f);
        if (sz <= 128 || sz > 16L * 1024L * 1024L) {
            fclose(f);
            continue;
        }
        if (fseek(f, 0, SEEK_SET) != 0) {
            fclose(f);
            continue;
        }
        uint8_t *buf = (uint8_t *)malloc((size_t)sz);
        if (!buf) {
            fclose(f);
            continue;
        }
        size_t nread = fread(buf, 1, (size_t)sz, f);
        fclose(f);
        if (nread != (size_t)sz) {
            free(buf);
            continue;
        }
        int offset = stbtt_GetFontOffsetForIndex(buf, 0);
        if (offset < 0 || !stbtt_InitFont(&s_aui_ttf.font, buf, offset)) {
            free(buf);
            continue;
        }
        s_aui_ttf.ttf_buf = buf;
        stbtt_GetFontVMetrics(&s_aui_ttf.font,
                              &s_aui_ttf.raw_ascent,
                              &s_aui_ttf.raw_descent,
                              &s_aui_ttf.raw_line_gap);
        s_aui_ttf.ready = 1;
        return 1;
    }
    return 0;
}

static inline int aui_ttf_clamp_px(int px_size) {
    if (px_size < 8) return 8;
    if (px_size > 96) return 96;
    return px_size;
}

static inline const aui_glyph_slot_t *aui_ttf_get_glyph(uint32_t cp, int px_size) {
    if (!aui_ttf_ensure_init()) return NULL;
    px_size = aui_ttf_clamp_px(px_size);

    uint32_t h = (cp * 2654435761u) ^ ((uint32_t)px_size * 40503u);
    uint32_t idx0 = h & (AUI_GLYPH_CACHE_CAP - 1u);
    uint32_t evict_idx = idx0;
    uint32_t oldest_stamp = 0xFFFFFFFFu;

    for (uint32_t probe = 0; probe < 16u; probe++) {
        uint32_t idx = (idx0 + probe) & (AUI_GLYPH_CACHE_CAP - 1u);
        aui_glyph_slot_t *slot = &s_aui_ttf.cache[idx];
        if (slot->used && slot->cp == cp && slot->px_size == (uint16_t)px_size) {
            slot->stamp = ++s_aui_ttf.tick;
            return slot;
        }
        if (!slot->used) {
            evict_idx = idx;
            oldest_stamp = 0;
            break;
        }
        if (slot->stamp < oldest_stamp) {
            oldest_stamp = slot->stamp;
            evict_idx = idx;
        }
    }

    aui_glyph_slot_t *dst = &s_aui_ttf.cache[evict_idx];
    if (dst->used && dst->alpha) {
        free(dst->alpha);
    }
    memset(dst, 0, sizeof(*dst));

    int gid = stbtt_FindGlyphIndex(&s_aui_ttf.font, (int)cp);
    if (gid == 0 && cp != 0xFFFDu) {
        gid = stbtt_FindGlyphIndex(&s_aui_ttf.font, '?');
    }

    float scale = stbtt_ScaleForPixelHeight(&s_aui_ttf.font, (float)px_size);
    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(&s_aui_ttf.font, gid, &adv, &lsb);

    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(&s_aui_ttf.font, gid, scale, scale, &x0, &y0, &x1, &y1);
    int bw = x1 - x0;
    int bh = y1 - y0;
    uint8_t *alpha = NULL;
    if (bw > 0 && bh > 0 && bw <= 256 && bh <= 256) {
        alpha = (uint8_t *)malloc((size_t)bw * (size_t)bh);
        if (alpha) {
            memset(alpha, 0, (size_t)bw * (size_t)bh);
            stbtt_MakeGlyphBitmap(&s_aui_ttf.font, alpha, bw, bh, bw, scale, scale, gid);
        } else {
            bw = 0;
            bh = 0;
        }
    } else {
        bw = 0;
        bh = 0;
    }

    dst->cp       = cp;
    dst->px_size  = (uint16_t)px_size;
    dst->used     = 1;
    dst->stamp    = ++s_aui_ttf.tick;
    dst->alpha    = alpha;
    dst->w        = (int16_t)bw;
    dst->h        = (int16_t)bh;
    dst->xoff     = (int16_t)x0;
    dst->yoff     = (int16_t)y0;
    dst->fadvance = (float)adv * scale;
    dst->advance  = (int16_t)(dst->fadvance + 0.5f);
    dst->ascent   = (int16_t)((float)s_aui_ttf.raw_ascent * scale + 0.5f);
    return dst;
}

static inline int32_t aui_ttf_baseline_y(int32_t y, int px_size, int16_t ascent) {
    px_size = aui_ttf_clamp_px(px_size);
    int32_t top_pad = (px_size <= AUI_FONT_H) ? ((AUI_FONT_H - px_size) / 2) : 0;
    return y + top_pad + (int32_t)ascent;
}

static inline void aui_blend_glyph_aa(aui_win_t *win, int32_t gx, int32_t baseline_y,
                                      const aui_glyph_slot_t *g, uint32_t fg,
                                      int32_t clip_x0, int32_t clip_x1) {
    if (!win || !win->fb || !g || !g->alpha || g->w <= 0 || g->h <= 0) return;

    int32_t x_start = gx + (int32_t)g->xoff;
    int32_t y_start = baseline_y + (int32_t)g->yoff;
    if (x_start >= clip_x1 || x_start + g->w <= clip_x0) return;
    if (y_start >= (int32_t)win->h || y_start + g->h <= 0) return;

    uint32_t fg_c = fg | 0xFF000000u;
    uint32_t fr = (fg >> 16) & 0xFFu;
    uint32_t fg_g = (fg >> 8) & 0xFFu;
    uint32_t fb_b = fg & 0xFFu;

    for (int row = 0; row < (int)g->h; row++) {
        int32_t py = y_start + row;
        if ((uint32_t)py >= win->h) continue;
        uint32_t *dst_row = win->fb + (size_t)py * win->w;
        const uint8_t *src_row = g->alpha + (size_t)row * (size_t)g->w;
        for (int col = 0; col < (int)g->w; col++) {
            int32_t px = x_start + col;
            if (px < clip_x0 || px >= clip_x1) continue;
            uint8_t a = src_row[col];
            if (a == 0) continue;
            if (a == 255) {
                dst_row[px] = fg_c;
            } else {
                uint32_t dst = dst_row[px];
                uint32_t ua = (uint32_t)a;
                uint32_t ia = 255u - ua;
                uint32_t r = (fr * ua + ((dst >> 16) & 0xFFu) * ia + 127u) / 255u;
                uint32_t gr = (fg_g * ua + ((dst >> 8) & 0xFFu) * ia + 127u) / 255u;
                uint32_t b = (fb_b * ua + (dst & 0xFFu) * ia + 127u) / 255u;
                dst_row[px] = 0xFF000000u | (r << 16) | (gr << 8) | b;
            }
        }
    }
}

static inline int32_t aui_text_w_sz(const char *utf8, int px_size) {
    if (!utf8 || !*utf8) return 0;
    if (!aui_ttf_ensure_init()) {
        return (int32_t)aui_utf8_cols(utf8) * AUI_FONT_W;
    }
    px_size = aui_ttf_clamp_px(px_size);
    const char *p = utf8;
    float fx = 0.0f;
    float max_fx = 0.0f;
    const aui_glyph_slot_t *sp = aui_ttf_get_glyph(' ', px_size);
    float space_adv = sp ? sp->fadvance : (float)AUI_FONT_W;
    while (*p) {
        uint32_t cp = aui_utf8_decode(&p);
        if (cp == '\n') {
            if (fx > max_fx) max_fx = fx;
            fx = 0.0f;
            continue;
        }
        if (cp == '\t') {
            fx += space_adv * 4.0f;
            continue;
        }
        const aui_glyph_slot_t *g = aui_ttf_get_glyph(cp, px_size);
        fx += g ? g->fadvance : (float)AUI_FONT_W;
    }
    if (fx > max_fx) max_fx = fx;
    return (int32_t)(max_fx + 0.5f);
}

static inline int32_t aui_text_w(const char *utf8) {
    return aui_text_w_sz(utf8, AUI_TTF_DEFAULT_PX);
}

static inline void aui_draw_glyph_bitmap(aui_win_t *win, int32_t x, int32_t y, uint32_t cp,
                                         uint32_t fg, uint32_t bg, int opaque_bg) {
    if (!win || !win->fb) return;
    if (x + AUI_FONT_W <= 0 || y + AUI_FONT_H <= 0 ||
        x >= (int32_t)win->w || y >= (int32_t)win->h) {
        return;
    }
    const uint8_t *glyph = aui_glyph_for_cp(cp);
    uint32_t fg_c = fg | 0xFF000000u;
    uint32_t bg_c = bg | 0xFF000000u;

    for (int row = 0; row < AUI_FONT_H; row++) {
        int32_t py = y + row;
        if ((uint32_t)py >= win->h) continue;
        uint8_t bits = glyph[row];
        uint32_t *dst = win->fb + (size_t)py * win->w;
        for (int col = 0; col < AUI_FONT_W; col++) {
            int32_t px = x + col;
            if ((uint32_t)px >= win->w) continue;
            if (bits & (0x80u >> col)) {
                dst[px] = fg_c;
            } else if (opaque_bg) {
                dst[px] = bg_c;
            }
        }
    }
}

static inline void aui_draw_glyph(aui_win_t *win, int32_t x, int32_t y, uint32_t cp,
                                  uint32_t fg, uint32_t bg, int opaque_bg) {
    if (!win || !win->fb) return;
    if (opaque_bg) {
        aui_fill_rect(win, x, y, AUI_FONT_W, AUI_FONT_H, bg);
    }
    if (aui_ttf_ensure_init()) {
        const int cell_px = 12;
        const aui_glyph_slot_t *g = aui_ttf_get_glyph(cp, cell_px);
        if (g) {
            int32_t gx = x + (AUI_FONT_W - (int32_t)g->advance) / 2;
            int32_t by = aui_ttf_baseline_y(y, cell_px, g->ascent);
            int32_t c0 = x - 1;
            int32_t c1 = x + AUI_FONT_W + 1;
            if (c0 < 0) c0 = 0;
            if (c1 > (int32_t)win->w) c1 = (int32_t)win->w;
            aui_blend_glyph_aa(win, gx, by, g, fg, c0, c1);
            return;
        }
    }
    aui_draw_glyph_bitmap(win, x, y, cp, fg, bg, opaque_bg);
}

static inline void aui_draw_text_bg_sz(aui_win_t *win, int32_t x, int32_t y, const char *utf8,
                                       uint32_t fg, uint32_t bg, int opaque_bg, int px_size) {
    if (!win || !utf8) return;
    px_size = aui_ttf_clamp_px(px_size);
    if (!aui_ttf_ensure_init()) {
        const char *p = utf8;
        int32_t cx = x;
        while (*p) {
            uint32_t cp = aui_utf8_decode(&p);
            if (cp == '\n') {
                cx = x;
                y += AUI_FONT_H;
                continue;
            }
            if (cp == '\t') {
                cx += AUI_FONT_W * 4;
                continue;
            }
            aui_draw_glyph_bitmap(win, cx, y, cp, fg, bg, opaque_bg);
            cx += AUI_FONT_W;
        }
        return;
    }

    int32_t line_h = (px_size <= AUI_FONT_H) ? AUI_FONT_H : px_size;
    if (opaque_bg) {
        int32_t line_w = aui_text_w_sz(utf8, px_size);
        if (line_w > 0) {
            aui_fill_rect(win, x, y, line_w, line_h, bg);
        }
    }

    const aui_glyph_slot_t *sp = aui_ttf_get_glyph(' ', px_size);
    float space_adv = sp ? sp->fadvance : (float)AUI_FONT_W;
    const char *p = utf8;
    float fx = (float)x;
    int32_t clip_x0 = 0;
    int32_t clip_x1 = (int32_t)win->w;
    while (*p) {
        uint32_t cp = aui_utf8_decode(&p);
        if (cp == '\n') {
            fx = (float)x;
            y += line_h;
            continue;
        }
        if (cp == '\t') {
            fx += space_adv * 4.0f;
            continue;
        }
        const aui_glyph_slot_t *g = aui_ttf_get_glyph(cp, px_size);
        if (g) {
            int32_t gx = (int32_t)(fx + 0.5f);
            int32_t by = aui_ttf_baseline_y(y, px_size, g->ascent);
            aui_blend_glyph_aa(win, gx, by, g, fg, clip_x0, clip_x1);
            fx += g->fadvance;
        } else {
            fx += (float)AUI_FONT_W;
        }
    }
}

static inline void aui_draw_text_bg(aui_win_t *win, int32_t x, int32_t y, const char *utf8,
                                    uint32_t fg, uint32_t bg, int opaque_bg) {
    aui_draw_text_bg_sz(win, x, y, utf8, fg, bg, opaque_bg, AUI_TTF_DEFAULT_PX);
}

static inline void aui_draw_text_sz(aui_win_t *win, int32_t x, int32_t y, const char *utf8,
                                    uint32_t fg, int px_size) {
    aui_draw_text_bg_sz(win, x, y, utf8, fg, 0, 0, px_size);
}

static inline void aui_draw_text(aui_win_t *win, int32_t x, int32_t y, const char *utf8, uint32_t fg) {
    aui_draw_text_bg_sz(win, x, y, utf8, fg, 0, 0, AUI_TTF_DEFAULT_PX);
}

static inline void aui_draw_text_clipped_sz(aui_win_t *win, int32_t x, int32_t y, int32_t max_w,
                                            const char *utf8, uint32_t fg, int px_size) {
    if (!win || !utf8 || max_w <= 0) return;
    px_size = aui_ttf_clamp_px(px_size);
    if (!aui_ttf_ensure_init()) {
        if (max_w < AUI_FONT_W) return;
        const char *p = utf8;
        int32_t cx = x;
        int32_t limit = x + max_w;
        while (*p && cx + AUI_FONT_W <= limit) {
            uint32_t cp = aui_utf8_decode(&p);
            if (cp == '\n') break;
            if (cp == '\t') {
                cx += AUI_FONT_W * 4;
                continue;
            }
            aui_draw_glyph_bitmap(win, cx, y, cp, fg, 0, 0);
            cx += AUI_FONT_W;
        }
        return;
    }

    int32_t clip_x0 = x < 0 ? 0 : x;
    int32_t clip_x1 = x + max_w;
    if (clip_x1 > (int32_t)win->w) clip_x1 = (int32_t)win->w;
    if (clip_x0 >= clip_x1) return;

    const aui_glyph_slot_t *sp = aui_ttf_get_glyph(' ', px_size);
    float space_adv = sp ? sp->fadvance : (float)AUI_FONT_W;
    const char *p = utf8;
    float fx = (float)x;
    float flimit = (float)(x + max_w);
    while (*p && fx < flimit) {
        uint32_t cp = aui_utf8_decode(&p);
        if (cp == '\n') break;
        if (cp == '\t') {
            fx += space_adv * 4.0f;
            continue;
        }
        const aui_glyph_slot_t *g = aui_ttf_get_glyph(cp, px_size);
        if (g) {
            if (fx + g->fadvance > flimit + 0.5f) break;
            int32_t gx = (int32_t)(fx + 0.5f);
            int32_t by = aui_ttf_baseline_y(y, px_size, g->ascent);
            aui_blend_glyph_aa(win, gx, by, g, fg, clip_x0, clip_x1);
            fx += g->fadvance;
        } else {
            fx += (float)AUI_FONT_W;
        }
    }
}

static inline void aui_draw_text_clipped(aui_win_t *win, int32_t x, int32_t y, int32_t max_w,
                                         const char *utf8, uint32_t fg) {
    aui_draw_text_clipped_sz(win, x, y, max_w, utf8, fg, AUI_TTF_DEFAULT_PX);
}

static inline int32_t ui_text_w(const char *utf8) {
    return aui_text_w(utf8);
}

static inline void ui_draw_text(aui_win_t *win, int32_t x, int32_t y, const char *utf8, uint32_t fg) {
    aui_draw_text(win, x, y, utf8, fg);
}

static inline void ui_draw_text_clip(aui_win_t *win, int32_t x, int32_t y, int32_t max_w,
                                     const char *utf8, uint32_t fg) {
    aui_draw_text_clipped(win, x, y, max_w, utf8, fg);
}

static inline void ui_draw_text_sz(aui_win_t *win, int32_t x, int32_t y, const char *utf8,
                                   uint32_t fg, int px_size) {
    aui_draw_text_sz(win, x, y, utf8, fg, px_size);
}

static inline void aui_draw_button(aui_win_t *win, aui_rect_t r, const char *label,
                                   int active, int hovered, uint32_t accent) {
    uint32_t bg = active ? accent : (hovered ? AUI_COL_SURFACE3 : AUI_COL_SURFACE2);
    uint32_t bd = active ? accent : (hovered ? AUI_COL_ACCENT_HI : AUI_COL_BORDER);
    uint32_t fg = active ? AUI_COL_WHITE : AUI_COL_TEXT;

    aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 5, bg);
    aui_draw_round_rect(win, r.x, r.y, r.w, r.h, 5, bd);

    int32_t tw = aui_text_w(label);
    int32_t tx = r.x + (r.w - tw) / 2;
    int32_t ty = r.y + (r.h - AUI_FONT_H) / 2;
    if (tx < r.x + 4) tx = r.x + 4;
    aui_draw_text_clipped(win, tx, ty, r.w - 8, label, fg);
}

#ifdef __cplusplus
}
#endif

#endif /* ARCTIAN_UI_H */
