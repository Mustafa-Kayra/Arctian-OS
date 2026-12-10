/*
 * wl_shell.c — Wayland istemcilerini LVGL pencere çerçevelerine kompozit
 * eden köprü (yalnız LVGL/pump thread'inde çalışır).
 *
 * Yüzey anlık görüntüsü wlsrv_snapshot ile alınır; yeni yüzeyler
 * create_window + lv_canvas ile açılır, damage'lı yüzeyler canvas
 * arabelleğine kopyalanıp present edilir (release + frame callback).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lvgl.h"
#include "dsk.h"
#include "dpi.h"
#include "wayland_srv.h"

typedef struct wlwin {
    intptr_t id;
    uint64_t serial;
    int32_t rx, ry, rw, rh;   /* büyütmeden önceki geometri */
    int maximized;
    lv_obj_t *win, *canvas, *bar, *lbl, *btn;
    uint32_t *cvbuf;
    int w, h;
    int sx, sy;             /* canvas ekran koordinatları (isabet testi) */
    int dead;               /* LVGL nesnesi silindi (LV_EVENT_DELETE) */
    struct wlwin *next;
} wlwin_t;

static wlwin_t *s_wins;
static pid_t s_launch_pid;   /* kısayolle başlatılan istemci (zombi birikmesin) */
static int s_prev_pressed;
static uint32_t s_prev_btn;
static intptr_t s_press_surf;   /* basışın yapıldığı istemci yüzeyi */

/* LVGL pencereyi sildiğinde (X düğmesi, lv_obj_clean, tema yenileme...)
 * haber verilir: işaretçiler geçersizleşmeden önce temizlenir. */
static void on_win_deleted(lv_event_t *e) {
    wlwin_t *w = lv_event_get_user_data(e);
    if (!w || w->dead) return;
    w->dead = 1;
    w->win = NULL;
    w->canvas = NULL;
    free(w->cvbuf);
    w->cvbuf = NULL;
    wlserver_close_surface_serial(w->serial);
}

/* Ölü köprü kayıtlarını (LVGL nesnesi silinmiş) tablodan düşür. */
static int reap_dead_windows(void) {
    int reaped = 0;
    wlwin_t **pp = &s_wins;
    while (*pp) {
        wlwin_t *w = *pp;
        if (w->dead) {
            *pp = w->next;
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
    /* lv_obj_delete LV_EVENT_DELETE gönderir; on_win_deleted temizliği
     * yapar. Burada yalnız köprü kaydını düşürürüz. */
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

static int s_cascade;

static void close_btn_cb(lv_event_t *e) {
    lv_obj_t *win = lv_event_get_user_data(e);
    if (win) lv_obj_delete(win);   /* LV_EVENT_DELETE -> yüzey kapanır */
}

/* Başlık çubuğundan sürükleme (masaüstü pencere yöneticisi kullanılmıyor). */
typedef struct drag_st { lv_obj_t *win; lv_point_t ofs; int active; } drag_t;

static void bar_press_cb(lv_event_t *e) {
    drag_t *d = lv_event_get_user_data(e);
    if (!d || !d->win) return;
    lv_indev_t *indev = lv_indev_active();
    lv_point_t p = {0, 0};
    if (indev) lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(d->win, &a);
    d->ofs.x = p.x - a.x1;
    d->ofs.y = p.y - a.y1;
    d->active = 1;
}

static void bar_pressing_cb(lv_event_t *e) {
    drag_t *d = lv_event_get_user_data(e);
    if (!d || !d->win || !d->active) return;
    lv_indev_t *indev = lv_indev_active();
    lv_point_t p = {0, 0};
    if (indev) lv_indev_get_point(indev, &p);
    lv_obj_set_pos(d->win, p.x - d->ofs.x, p.y - d->ofs.y);
}

static void bar_release_cb(lv_event_t *e) {
    drag_t *d = lv_event_get_user_data(e);
    if (d) d->active = 0;
}

static void layout_frame(wlwin_t *w) {
    int tbh = dpi_px(36);
    int fw = lv_obj_get_width(w->win);
    if (w->bar) lv_obj_set_size(w->bar, fw - 2, tbh);
    if (w->lbl) lv_obj_set_width(w->lbl, fw - dpi_px(2) - dpi_px(56));
    if (w->btn) lv_obj_align(w->btn, LV_ALIGN_RIGHT_MID, -dpi_px(8), 0);
}

static void bar_dbl_cb(lv_event_t *e) {
    wlwin_t *w = lv_event_get_user_data(e);
    if (!w || !w->win) return;
    if (w->maximized) {
        lv_obj_set_size(w->win, w->rw, w->rh);
        lv_obj_set_pos(w->win, w->rx, w->ry);
        w->maximized = 0;
    } else {
        w->rx = lv_obj_get_x(w->win);
        w->ry = lv_obj_get_y(w->win);
        w->rw = lv_obj_get_width(w->win);
        w->rh = lv_obj_get_height(w->win);
        lv_obj_set_size(w->win, g_asi->gfx->width() - 2,
                        g_asi->gfx->height() - 2);
        lv_obj_set_pos(w->win, 0, 0);
        w->maximized = 1;
    }
    layout_frame(w);
}

/*
 * Wayland istemcisi için kendi çerçevemizi çizeriz. Masaüstünün pencere
 * kayıt sistemine (g_recs) girmeyiz: o tablo lv_obj_clean/tema yenileme
 * gibi yollarda habersiz silinen nesneler için serbest işaretçi tutuyor.
 * Sahiplik tamamen burada: nesneyi biz yaratır, LV_EVENT_DELETE ile
 * silindiğini öğreniriz.
 */
static void layout_frame(wlwin_t *w);

static wlwin_t *win_create(intptr_t id, uint64_t serial, const char *title,
                           int w, int h) {
    int cw, ch;
    clamp_size(w, h, &cw, &ch);
    int tbh = dpi_px(36);
    int sw = g_asi->gfx->width(), sh = g_asi->gfx->height();

    lv_obj_t *win = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(win);
    lv_obj_set_style_bg_color(win, lv_color_hex(0x121722), 0);
    lv_obj_set_style_bg_opa(win, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(win, dpi_px(12), 0);
    lv_obj_set_style_border_width(win, 1, 0);
    lv_obj_set_style_border_color(win, lv_color_hex(0x2A3244), 0);
    lv_obj_set_style_pad_all(win, 0, 0);
    lv_obj_set_size(win, cw + 2, ch + tbh + 2);
    int ox = (sw - (cw + 2)) / 2 + (s_cascade % 6) * dpi_px(24) - dpi_px(60);
    int oy = (sh - (ch + tbh + 2)) / 2 + (s_cascade % 6) * dpi_px(24) - dpi_px(60);
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    lv_obj_set_pos(win, ox, oy);
    lv_obj_remove_flag(win, LV_OBJ_FLAG_SCROLLABLE);
    s_cascade++;

    /* başlık çubuğu */
    lv_obj_t *bar = lv_obj_create(win);
    lv_obj_remove_style_all(bar);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1B2230), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bar, dpi_px(12), 0);
    lv_obj_set_size(bar, cw, tbh);
    lv_obj_set_pos(bar, 1, 1);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    drag_t *drag = calloc(1, sizeof *drag);
    if (drag) {
        drag->win = win;
        lv_obj_add_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(bar, bar_press_cb, LV_EVENT_PRESSED, drag);
        lv_obj_add_event_cb(bar, bar_pressing_cb, LV_EVENT_PRESSING, drag);
        lv_obj_add_event_cb(bar, bar_release_cb, LV_EVENT_RELEASED, drag);
    }

    lv_obj_t *lbl = lv_label_create(bar);
    lv_label_set_text(lbl, title && title[0] ? title : "Wayland");
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl, cw - dpi_px(56));
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xE6EBF5), 0);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, dpi_px(12), 0);

    lv_obj_t *cl = lv_button_create(bar);
    lv_obj_set_size(cl, dpi_px(26), dpi_px(26));
    lv_obj_align(cl, LV_ALIGN_RIGHT_MID, -dpi_px(8), 0);
    lv_obj_set_style_bg_color(cl, lv_color_hex(0xC42B1C), 0);
    lv_obj_set_style_radius(cl, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(cl, close_btn_cb, LV_EVENT_CLICKED, win);
    lv_obj_t *xl = lv_label_create(cl);
    lv_label_set_text(xl, "x");
    lv_obj_set_style_text_color(xl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(xl);

    wlwin_t *w2 = calloc(1, sizeof *w2);
    if (!w2) { lv_obj_delete(win); return NULL; }
    w2->id = id;
    w2->serial = serial;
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
    w2->bar = bar;
    w2->lbl = lbl;
    w2->btn = cl;
    lv_obj_add_event_cb(win, on_win_deleted, LV_EVENT_DELETE, w2);
    lv_obj_add_event_cb(bar, bar_dbl_cb, LV_EVENT_DOUBLE_CLICKED, w2);
    w2->next = s_wins;
    s_wins = w2;
    fprintf(stderr, "[wlshell] pencere: %s %dx%d\n",
            title ? title : "?", cw, ch);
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
    /* Başlık çubuğu ve düğme yeni genişliğe uyar. */
    /* İstemci boyutu değiştiyse maximize oturumu biter: geri yükleme
     * geometrisi artık geçersiz. */
    w->maximized = 0;
    layout_frame(w);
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
    /* Alt yüzeyler ebeveyn penceresinin içine çizilir. */
    wlsrv_composite(w->id, w->cvbuf, w->w * 4, cw, ch);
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

    /* Kısayolle başlatılan istemci çıktıysa zombisini topla. */
    if (s_launch_pid > 0 && waitpid(s_launch_pid, NULL, WNOHANG) == s_launch_pid)
        s_launch_pid = 0;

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
            w = win_create(arr[i].id, arr[i].serial, arr[i].title,
                           arr[i].w, arr[i].h);
            if (w) fprintf(stderr, "[wlshell] pencere: %s %dx%d\n",
                           arr[i].title ? arr[i].title : "?", arr[i].w, arr[i].h);
        }
        if (w && (arr[i].dirty >= 1 || wlsrv_parent_dirty(arr[i].id))) {
            win_blit(w, &arr[i]);
            wlsrv_present(arr[i].id, arr[i].cookie);
        } else {
            wlsrv_unpin(arr[i].cookie);
        }
    }

    /* odak: yeni tık, istemci penceresi üzerindeyse odağı ver */
    int pressed = (buttons & 1) != 0;
    /* Alt yüzeyler kendi penceresini almaz: işaretçi hedefi olarak
     * pencerenin alt yüzey ağacındaki en üst yüzey seçilir. */
    intptr_t win0 = hit_client(mx, my);
    intptr_t hid0 = win0;
    int hx0 = 0, hy0 = 0;
    if (win0) {
        wlwin_t *w0 = ww_find(win0);
        int lx = mx - w0->sx, ly = my - w0->sy;
        hx0 = lx;
        hy0 = ly;
        intptr_t t = wlsrv_hit_test(win0, lx, ly, &hx0, &hy0);
        if (t) hid0 = t;
    }
    if (pressed && !s_prev_pressed) {
        /* Yerel masaüstüne/pencerelere tıklama Wayland odağını bırakır;
         * aksi hâlde klavye istemcide kalır. Tıklanan pencere öne gelir. */
        wlwin_t *wp = ww_find(win0);
        if (wp && wp->win && !wp->dead) lv_obj_move_foreground(wp->win);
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
    intptr_t win = hit_client(mx, my);
    if (win) {
        wlwin_t *w = ww_find(win);
        int lx = mx - w->sx, ly = my - w->sy;
        int hx = lx, hy = ly;
        intptr_t t = wlsrv_hit_test(win, lx, ly, &hx, &hy);
        wlsrv_pointer_position(t ? t : win, hx, hy);
    } else {
        wlsrv_pointer_position(0, 0, 0);
    }
}

/* Alt+Tab / Alt+Shift+Tab: Wayland pencereleri arasında geçiş.
 * Pencereler LVGL nesnesi olduğundan sıra lv_obj_move_foreground ile
 * belirlenir; klavye odağı da yeni pencereye verilir. */
static int s_alt_down, s_shift_down, s_meta_down, s_f_down;


/* Süper+F: Firefox'u Wayland istemcisi olarak başlat (masaüstü
 * başlatıcısı için ilk kısayol; kabuk içinden tek süreç). */
static void launch_firefox(void) {
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        /* Masaüstü servisi DRM master için root çalışır; Firefox root
         * oturumunda açılmayı reddeder. İstemciyi arctian kullanıcısına
         * düşür (kendi HOME'u ve XDG diziniyle). */
        struct passwd *pw = getpwnam("arctian");
        if (!pw) _exit(1);
        if (geteuid() == 0) {
            /* Herhangi bir adım başarısızsa root yetkisiyle devam etme. */
            if (setgid(pw->pw_gid) != 0) _exit(1);
            if (initgroups(pw->pw_name, pw->pw_gid) != 0) _exit(1);
            if (setuid(pw->pw_uid) != 0) _exit(1);
        }
        int lfd = open("/tmp/firefox-launch.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (lfd >= 0) { dup2(lfd, 1); dup2(lfd, 2); if (lfd > 2) close(lfd); }
        /* Servis ortamında HOME=/var/lib/arctian-desktop; Firefox kendi
         * profilini kullanıcı evinde açar. */
        setenv("HOME", (pw && pw->pw_dir) ? pw->pw_dir : "/home/arctian", 1);
        setenv("USER", "arctian", 1);
        /* Servis ortamındaki XDG_RUNTIME_DIR (/run/arctian-wayland) root'a
         * ait; istemci kendi 0700 dizinini kursun. */
        unsetenv("XDG_RUNTIME_DIR");
        setenv("LOGNAME", "arctian", 1);
        setenv("GDK_BACKEND", "wayland", 1);
        setenv("MOZ_ENABLE_WAYLAND", "1", 1);
        execlp("arctian-wl-run", "arctian-wl-run", "firefox-esr",
               "--no-remote", "about:blank", (char *)NULL);
        fprintf(stderr, "exec hatasi: %s\n", strerror(errno));
        _exit(127);
    }
    if (pid > 0) s_launch_pid = pid;
}

static void win_cycle(int dir) {
    wlwin_t *live[32];
    int n = 0;
    for (wlwin_t *w = s_wins; w && n < (int)(sizeof live / sizeof live[0]); w = w->next)
        if (w->win && !w->dead) live[n++] = w;
    if (n == 0) return;
    intptr_t cur = wlsrv_focused_id();
    int idx = -1;
    for (int i = 0; i < n; i++)
        if (live[i]->id == cur) idx = i;
    int nxt = idx < 0 ? 0 : ((idx + dir) % n + n) % n;
    lv_obj_move_foreground(live[nxt]->win);
    wlsrv_focus(live[nxt]->id);
}

/* evinput tuş kancası: istemci odağı varsa olayı ona aktar */
void wl_shell_key(int code, int down) {
    switch (code) {
    case 56: case 100:            /* sol/sağ Alt */
        s_alt_down = down;
        return;
    case 125: case 126:           /* sol/sağ Super */
        s_meta_down = down;
        return;
    case 33:                      /* F */
        if (s_meta_down) {
            /* Otomatik tuş tekrarı yeni Firefox başlatmasın. */
            if (down && !s_f_down) {
                s_f_down = 1;
                launch_firefox();
            } else if (!down) {
                s_f_down = 0;
            }
            return;
        }
        break;
    case 42: case 54:             /* sol/sağ Shift */
        s_shift_down = down;
        return;
    case 15:                      /* Tab */
        if (s_alt_down) {
            if (down) win_cycle(s_shift_down ? -1 : 1);
            return;
        }
        break;
    default:
        break;
    }
    if (wlsrv_focused_id()) wlserver_key_evdev(code, down);
}
