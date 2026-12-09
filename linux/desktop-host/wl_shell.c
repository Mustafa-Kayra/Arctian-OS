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
    winrec_t *rec;          /* LVGL pencere kaydı: canlılık buradan sorulur */
    int owns_win;           /* kayıt yoksa pencereyi biz silmeliyiz */
    uint32_t *cvbuf;
    int w, h;
    int sx, sy;             /* canvas ekran koordinatları (isabet testi) */
    struct wlwin *next;
} wlwin_t;

static wlwin_t *s_wins;
static int s_prev_pressed;
static uint32_t s_prev_btn;
static intptr_t s_press_surf;   /* basışın yapıldığı istemci yüzeyi */

/* LVGL tarafından (X düğmesi vb.) silinen pencereleri temizle. */
static int reap_dead_windows(void) {
    int reaped = 0;
    wlwin_t **pp = &s_wins;
    while (*pp) {
        wlwin_t *w = *pp;
        /* lv_obj_is_valid serbest bırakılmış işaretçide tanımsızdır;
         * canlılık pencere kaydından (winrec) sorulur. Kaydı olmayan
         * pencereler (g_recs doluyken açılanlar) sağdır — onları yalnız
         * yüzey kapandığında bırakırız. */
        if (w->win && w->rec && !winrec_alive(w->rec)) {
            *pp = w->next;
            wlserver_close_surface(w->id);
            /* Kayıtlı pencereyi win_close_rec zaten sildi; kaydı olmayan
             * (create_window g_recs'e yazamadı) pencereyi biz bırakırız. */
            if (w->owns_win && w->win) lv_obj_delete(w->win);
            free(w->cvbuf);
            free(w);
            reaped = 1;
            continue;
        }
        pp = &w->next;
    }
    return reaped;
}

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
    /* Pencere kaydı (g_recs) da kapatılmalı: aksi hâlde serbest bırakılmış
     * lv_obj_t işaretçisi masaüstü pencere tablosunda kalır. */
    if (w->rec && winrec_alive(w->rec)) win_close_rec(w->rec);
    else if (w->win) lv_obj_delete(w->win);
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
    w2->rec = winrec_of(win);
    w2->owns_win = (w2->rec == NULL);
    w2->next = s_wins;
    s_wins = w2;
    return w2;
}

/* Canvas'ı istemci buffer boyutuna göre yeniden kurar. */
static int win_resize_canvas(wlwin_t *w, int cw, int ch) {
    int sw, sh;
    clamp_size(cw, ch, &sw, &sh);
    uint32_t *nb = realloc(w->cvbuf, (size_t)sw * sh * 4);
    if (!nb) return -1;
    memset(nb, 0, (size_t)sw * sh * 4);
    w->cvbuf = nb;
    w->w = sw;
    w->h = sh;
    lv_canvas_set_buffer(w->canvas, w->cvbuf, sw, sh, LV_COLOR_FORMAT_XRGB8888);
    int tbh = dpi_px(36);
    lv_obj_set_size(w->win, sw + 2, sh + tbh + 2);
    lv_obj_set_pos(w->canvas, 1, tbh + 1);
    return 0;
}

static void win_blit(wlwin_t *w, wlsrv_info_t *inf) {
    if (!inf->data || !w->cvbuf) return;
    if (inf->stride < inf->w * 4) return;
    /* Kırpılmış hedef boyutla karşılaştır: ekrandan büyük istemci
     * yüzeyleri her karede yeniden ayırma tetiklemesin. */
    int tw = inf->w, th = inf->h;
    clamp_size(inf->w, inf->h, &tw, &th);
    if (tw != w->w || th != w->h) {
        if (win_resize_canvas(w, inf->w, inf->h) != 0) return;
    }
    int cw = w->w < inf->w ? w->w : inf->w;
    int ch = w->h < inf->h ? w->h : inf->h;
    /* Kopyalama compositor kilidi altında yapılır: istemci tam bu sırada
     * wl_shm_pool.resize yapsa bile eşleme taşınamaz. */
    if (wlsrv_copy_pixels(inf->cookie, w->cvbuf, w->w * 4, cw, ch) <= 0)
        return;
    static int dbg;
    if (dbg < 2) {
        dbg++;
        const uint8_t *q = (const uint8_t *)w->cvbuf;
        fprintf(stderr, "[wlshell] blit %dx%d stride=%d px0=%02x%02x%02x pxmid=%02x%02x%02x\n",
                w->w, w->h, inf->stride, q[2], q[1], q[0],
                q[(w->h / 2 * w->w + w->w / 2) * 4 + 2],
                q[(w->h / 2 * w->w + w->w / 2) * 4 + 1],
                q[(w->h / 2 * w->w + w->w / 2) * 4]);
    }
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

    /* Kapatılan pencerenin yüzeyi WL thread'de henüz işlenmemiş olabilir;
     * aynı karede yeniden pencere açmamak için bu pump atlanır. */
    if (reap_dead_windows()) {
        wlserver_wake();
        return;
    }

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
        } else {
            wlsrv_unpin(arr[i].cookie);
        }
    }

    /* odak: yeni tık, istemci penceresi üzerindeyse odağı ver */
    int pressed = (buttons & 1) != 0;
    intptr_t hid0 = hit_client(mx, my);
    if (pressed && !s_prev_pressed) {
        /* Yerel masaüstüne/pencerelere tıklama Wayland odağını bırakır;
         * aksi hâlde klavye istemcide kalır. */
        wlsrv_focus(hid0);
    }

    /* Düğme geçişlerini, basışın yapıldığı yüzeye ilet: istemci dışına
     * sürükleyip bırakıldığında da bırakma olayı yerine ulaşır. */
    if (buttons != s_prev_btn) {
        for (int b = 0; b < 3; b++) {
            uint32_t bit = 1u << b;
            int was = (s_prev_btn & bit) != 0;
            int now = (buttons & bit) != 0;
            if (was == now) continue;
            if (now) s_press_surf = hid0;
            intptr_t target = s_press_surf;
            if (target) wlsrv_pointer_button_to(target, b, now ? 1 : 0);
            if (!now && s_press_surf == target) s_press_surf = 0;
        }
    }
    s_prev_pressed = pressed;
    s_prev_btn = buttons;

    /* imleç: hangi istemcinin altındaysa koordinatları aktar */
    intptr_t hid = hit_client(mx, my);
    if (hid) {
        wlwin_t *w = ww_find(hid);
        wlsrv_pointer_position(hid, mx - w->sx, my - w->sy);
    } else {
        wlsrv_pointer_position(0, 0, 0);
    }
}

/* evinput tuş kancası: istemci odağı varsa olayı ona aktar */
void wl_shell_key(int code, int down) {
    if (wlsrv_focused_id()) wlserver_key_evdev(code, down);
}
