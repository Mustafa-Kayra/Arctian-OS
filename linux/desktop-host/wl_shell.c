/*
 * wl_shell.c — Wayland istemcilerini LVGL pencere çerçevelerine kompozit
 * eden köprü (yalnız LVGL/pump thread'inde çalışır).
 *
 * Yüzey anlık görüntüsü wlsrv_snapshot ile alınır; yeni yüzeyler
 * create_window + lv_canvas ile açılır, damage'lı yüzeyler canvas
 * arabelleğine kopyalanıp present edilir (release + frame callback).
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "lvgl.h"
#include "dsk.h"
#include "dpi.h"
#include "wayland_srv.h"

typedef struct wlwin {
    intptr_t id;
    lv_obj_t *win, *canvas;
    uint32_t *cvbuf;
    int w, h;
    int sx, sy;             /* canvas ekran koordinatları (isabet testi) */
    struct wlwin *next;
} wlwin_t;

static wlwin_t *s_wins;
static int s_prev_pressed;
static uint32_t s_prev_btn;

static wlwin_t *ww_find(intptr_t id) {
    for (wlwin_t *w = s_wins; w; w = w->next)
        if (w->id == id) return w;
    return NULL;
}

static void win_destroy(wlwin_t *w) {
    if (!w) return;
    wlwin_t **pp = &s_wins;
    while (*pp && *pp != w) pp = &(*pp)->next;
    if (*pp) *pp = w->next;
    if (w->win) lv_obj_delete(w->win);
    free(w->cvbuf);
    free(w);
}

static int clamp_size(int w, int h, int *ow, int *oh) {
    int sw = g_asi->gfx->width(), sh = g_asi->gfx->height();
    if (w < 64) w = 64;
    if (h < 48) h = 48;
    if (w > sw - 24) w = sw - 24;
    if (h > sh - 24) h = sh - 24;
    *ow = w;
    *oh = h;
    return 0;
}

static wlwin_t *win_create(intptr_t id, const char *title, int w, int h) {
    int cw, ch;
    clamp_size(w, h, &cw, &ch);
    int tbh = dpi_px(36);
    lv_obj_t *win = create_window(title && title[0] ? title : "Wayland",
                                  cw + 2, ch + tbh + 2);
    if (!win) return NULL;
    lv_obj_remove_flag(win, LV_OBJ_FLAG_SCROLLABLE);

    wlwin_t *w2 = calloc(1, sizeof *w2);
    if (!w2) { lv_obj_delete(win); return NULL; }
    w2->id = id;
    w2->w = cw;
    w2->h = ch;
    w2->cvbuf = malloc((size_t)cw * ch * 4);
    if (!w2->cvbuf) { free(w2); lv_obj_delete(win); return NULL; }
    memset(w2->cvbuf, 0, (size_t)cw * ch * 4);

    lv_obj_t *canvas = lv_canvas_create(win);
    lv_canvas_set_buffer(canvas, w2->cvbuf, cw, ch, LV_COLOR_FORMAT_XRGB8888);
    lv_obj_set_pos(canvas, 1, tbh + 1);
    lv_obj_add_flag(canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(canvas, LV_OBJ_FLAG_SCROLLABLE);
    w2->win = win;
    w2->canvas = canvas;
    w2->next = s_wins;
    s_wins = w2;
    return w2;
}

static void win_blit(wlwin_t *w, wlsrv_info_t *inf) {
    if (inf->w != w->w || inf->h != w->h || !inf->data || !w->cvbuf) {
        fprintf(stderr, "[wlshell] blit atlandı: inf %dx%d/%d win %dx%d data=%p cv=%p\n",
                inf->w, inf->h, inf->stride, w->w, w->h, inf->data,
                (void *)w->cvbuf);
        return;
    }
    if (inf->stride < inf->w * 4) {
        fprintf(stderr, "[wlshell] bozuk stride: %d\n", inf->stride);
        return;
    }
    const uint8_t *src = inf->data;
    uint8_t *dst = (uint8_t *)w->cvbuf;
    for (int y = 0; y < w->h; y++)
        memcpy(dst + (size_t)y * w->w * 4,
               src + (size_t)y * inf->stride, (size_t)w->w * 4);
    lv_obj_invalidate(w->canvas);
}

static intptr_t hit_client(int mx, int my) {
    for (wlwin_t *w = s_wins; w; w = w->next) {
        if (!w->canvas) continue;
        lv_area_t a;
        lv_obj_get_coords(w->canvas, &a);
        w->sx = a.x1; w->sy = a.y1;
        if (mx >= a.x1 && mx <= a.x2 && my >= a.y1 && my <= a.y2)
            return w->id;
    }
    return 0;
}

/* main.c pump'ından çağrılır */
void wl_shell_pump(int mx, int my, uint32_t buttons) {
    if (!g_asi || !g_asi->gfx) return;

    wlsrv_info_t arr[16];
    int n = wlsrv_snapshot(arr, 16);
    for (int i = 0; i < n; i++) {
        wlwin_t *w = ww_find(arr[i].id);
        if (arr[i].closed) {
            if (w) win_destroy(w);
            wlsrv_forget(arr[i].id);
            continue;
        }
        if (!w) {
            w = win_create(arr[i].id, arr[i].title, arr[i].w, arr[i].h);
            if (w) fprintf(stderr, "[wlshell] pencere: %s %dx%d\n",
                           arr[i].title ? arr[i].title : "?", arr[i].w, arr[i].h);
        }
        if (w && arr[i].dirty >= 1) {
            win_blit(w, &arr[i]);
            wlsrv_present(arr[i].id, arr[i].cookie);
        }
    }

    /* odak: yeni tık, istemci penceresi üzerindeyse odağı ver */
    int pressed = (buttons & 1) != 0;
    if (pressed && !s_prev_pressed) {
        intptr_t id = hit_client(mx, my);
        wlsrv_focus((int)id);
    }
    s_prev_pressed = pressed;
    s_prev_btn = buttons;

    /* imleç: hangi istemcinin altındaysa koordinatları aktar */
    intptr_t hid = hit_client(mx, my);
    if (hid) {
        wlwin_t *w = ww_find(hid);
        wlsrv_pointer_position((int)hid, mx - w->sx, my - w->sy);
    } else {
        wlsrv_pointer_position(0, 0, 0);
    }
}

/* evinput tuş kancası: istemci odağı varsa olayı ona aktar */
void wl_shell_key(int code, int down) {
    if (wlsrv_focused_id()) wlserver_key_evdev(code, down);
}
