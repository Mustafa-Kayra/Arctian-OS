/* Masaustu tarafi: Ring-3 POSIX Grafik & Girdi Koprusu (Item 7).
 *
 * Ring-3 surecindeki paylasimli ARGB8888 tamponunu gercek bir masaustu
 * penceresi + lv_canvas uzerine kirli dikdortgen (present_rect) ile aktarir
 * ve fare/klavye/tekerlek/kapanma olaylarini Ring-3 olay kuyruguna iletir.
 */
#include "dsk.h"
#include "dpi.h"
#include "posix_gfx.h"
#include <string.h>

#define PW_MAX_DIRTY_RECTS 8

typedef struct {
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    uint8_t shm_dirty;
} pw_dirty_rect_t;

typedef struct {
    int       used;
    int       win_id;
    lv_obj_t *win;
    lv_obj_t *cv;
    uint32_t *buf;
    uint32_t  w;
    uint32_t  h;
    int       last_mx;
    int       last_my;
    int       last_btn;
    int       drag_active;
    uint32_t  flags;
    int       grab_released;
    int       dirty_pending;
    int       shm_dirty;
    int       dirty_count;
    int       dirty_overflow;
    int32_t   dirty_x0;
    int32_t   dirty_y0;
    int32_t   dirty_x1;
    int32_t   dirty_y1;
    pw_dirty_rect_t dirty_rects[PW_MAX_DIRTY_RECTS];
    uint64_t  last_blit_ms;
} posix_win_t;

/* Dinamik POSIX pencere tablosu: sabit 8 siniri yok, yalnizca mevcut RAM ve
 * oom_state() ile sinirlanir. Her slot kendi heap adresini korur ki LVGL
 * silme callback'i ve kernel desktop_handle pointer'lari asla kaymasin. */
static posix_win_t **s_pw = 0;
static int s_pw_cap = 0;

static char     s_last_dclip[4096];
static uint32_t s_last_kseq = 0;
static int      s_clip_synced = 0;

static posix_win_t *s_grab_pw = 0;
static int          s_cursor_hidden = 0;
static lv_obj_t    *s_grab_toast = 0;
static lv_timer_t  *s_grab_toast_timer = 0;

static void pw_grab_toast_del_cb(lv_event_t *e) {
    (void)e;
    s_grab_toast = 0;
    if (s_grab_toast_timer) {
        lv_timer_delete(s_grab_toast_timer);
        s_grab_toast_timer = 0;
    }
}

static void pw_grab_toast_hide(void) {
    if (s_grab_toast_timer) {
        lv_timer_delete(s_grab_toast_timer);
        s_grab_toast_timer = 0;
    }
    if (s_grab_toast) {
        lv_obj_t *o = s_grab_toast;
        s_grab_toast = 0;
        lv_obj_delete(o);
    }
}

static void pw_grab_toast_timer_cb(lv_timer_t *t) {
    (void)t;
    pw_grab_toast_hide();
}

static void pw_grab_toast_show(void) {
    pw_grab_toast_hide();
    lv_obj_t *top = lv_layer_top();
    if (!top) return;

    int sw = (g_asi && g_asi->gfx && g_asi->gfx->width) ? g_asi->gfx->width() : 1280;
    lv_obj_t *pill = lv_obj_create(top);
    if (!pill) return;

    lv_obj_remove_style_all(pill);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(pill, sw - ui_s(32), 0);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x11151F), 0);
    lv_obj_set_style_bg_opa(pill, 232, 0);
    lv_obj_set_style_radius(pill, ui_s(22), 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(0x3B82F6), 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_50, 0);
    lv_obj_set_style_shadow_width(pill, 16, 0);
    lv_obj_set_style_shadow_opa(pill, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(pill, lv_color_hex(0x000000), 0);
    lv_obj_set_style_pad_left(pill, ui_s(20), 0);
    lv_obj_set_style_pad_right(pill, ui_s(20), 0);
    lv_obj_set_style_pad_top(pill, ui_s(10), 0);
    lv_obj_set_style_pad_bottom(pill, ui_s(10), 0);

    lv_obj_t *lbl = lv_label_create(pill);
    if (lbl) {
        lv_obj_remove_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_label_set_text(lbl, "Fare imleci gizlendi — Z tuşuna basarak geri getirebilirsiniz");
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xF1F5F9), 0);
        lv_obj_set_style_text_font(lbl, adl_font(), 0);
        lv_obj_center(lbl);
    }

    lv_obj_align(pill, LV_ALIGN_BOTTOM_MID, 0, -ui_s(28));
    lv_obj_move_foreground(pill);
    lv_obj_add_event_cb(pill, pw_grab_toast_del_cb, LV_EVENT_DELETE, 0);

    s_grab_toast = pill;
    s_grab_toast_timer = lv_timer_create(pw_grab_toast_timer_cb, 2000, 0);
}

static void pw_set_cursor_hidden(int hide) {
    lv_indev_t *ptr = lv_port_get_indev();
    lv_obj_t *cur = ptr ? lv_indev_get_cursor(ptr) : 0;
    if (hide) {
        if (!s_cursor_hidden) {
            if (cur) lv_obj_add_flag(cur, LV_OBJ_FLAG_HIDDEN);
            s_cursor_hidden = 1;
            pw_grab_toast_show();
        }
    } else {
        if (cur && lv_obj_has_flag(cur, LV_OBJ_FLAG_HIDDEN))
            lv_obj_remove_flag(cur, LV_OBJ_FLAG_HIDDEN);
        s_cursor_hidden = 0;
        pw_grab_toast_hide();
    }
}

static void pw_release_grab(int mark_user_released) {
    if (s_grab_pw) {
        if (mark_user_released)
            s_grab_pw->grab_released = 1;
        s_grab_pw = 0;
    }
    pw_set_cursor_hidden(0);
}

int posix_win_is_grabbed(void) {
    return (s_grab_pw && s_grab_pw->used &&
            (s_grab_pw->flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB)) ? 1 : 0;
}

void posix_win_ungrab(void) {
    pw_release_grab(1);
}

static void pw_clamp_size(int w, int h, uint32_t *out_w, uint32_t *out_h) {
    if (w < 160) w = 160;
    if (h < 120) h = 120;
    if (w > 2560) w = 2560;
    if (h > 1440) h = 1440;
    *out_w = (uint32_t)w;
    *out_h = (uint32_t)h;
}

static posix_win_t *pw_find_by_win(lv_obj_t *win) {
    if (!win || !s_pw) return 0;
    for (int i = 0; i < s_pw_cap; i++) {
        if (s_pw[i] && s_pw[i]->used && s_pw[i]->win == win)
            return s_pw[i];
    }
    return 0;
}

static int pw_streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void pw_sync_clipboard(void) {
    if (!g_asi || !g_asi->posix || !g_asi->posix->clip_seq ||
        !g_asi->posix->clip_get || !g_asi->posix->clip_set)
        return;

    uint32_t kseq = g_asi->posix->clip_seq();
    if (!s_clip_synced) {
        s_clip_synced = 1;
        if (kseq != 0) {
            int n = g_asi->posix->clip_get(s_last_dclip, sizeof(s_last_dclip));
            if (n < 0) s_last_dclip[0] = 0;
            arctian_clipboard_set(s_last_dclip);
            s_last_kseq = kseq;
            return;
        }
        const char *d = arctian_clipboard_get();
        if (!d) d = "";
        size_t dl = strlen(d);
        if (dl >= sizeof(s_last_dclip)) dl = sizeof(s_last_dclip) - 1;
        if (dl > 0) memcpy(s_last_dclip, d, dl);
        s_last_dclip[dl] = 0;
        g_asi->posix->clip_set(s_last_dclip, (uint32_t)dl, &s_last_kseq);
        return;
    }

    if (kseq != s_last_kseq) {
        int n = g_asi->posix->clip_get(s_last_dclip, sizeof(s_last_dclip));
        if (n < 0) s_last_dclip[0] = 0;
        arctian_clipboard_set(s_last_dclip);
        s_last_kseq = kseq;
        return;
    }

    const char *d = arctian_clipboard_get();
    if (!d) d = "";
    if (!pw_streq(d, s_last_dclip)) {
        size_t dl = strlen(d);
        if (dl >= sizeof(s_last_dclip)) dl = sizeof(s_last_dclip) - 1;
        if (dl > 0) memcpy(s_last_dclip, d, dl);
        s_last_dclip[dl] = 0;
        g_asi->posix->clip_set(s_last_dclip, (uint32_t)dl, &s_last_kseq);
    }
}

static void pw_hotkey(int hk) {
    uint32_t ch = 0;
    switch (hk) {
        case 3: ch = 'c'; break;
        case 4: ch = 'x'; break;
        case 5: ch = 'v'; break;
        case 6: ch = 'a'; break;
        case 7: ch = 'z'; break;
        case 8: ch = 'y'; break;
        default: return;
    }
    if (hk == 5) pw_sync_clipboard();
    if (!g_asi || !g_asi->posix || !g_asi->posix->gfx_push_event) return;
    winrec_t *top = winrec_top();
    if (!top || !top->win) return;
    posix_win_t *pw = pw_find_by_win(top->win);
    if (!pw) return;

    uint32_t mods = ARCTIAN_MOD_CTRL;
    if (g_asi->input && g_asi->input->shift_down && g_asi->input->shift_down())
        mods |= ARCTIAN_MOD_SHIFT;

    arctian_gfx_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ARCTIAN_EV_KEY_DOWN;
    ev.key = ch;
    ev.mods = mods;
    g_asi->posix->gfx_push_event(pw->win_id, &ev);

    ev.type = ARCTIAN_EV_KEY_UP;
    g_asi->posix->gfx_push_event(pw->win_id, &ev);
}

static void pw_relayout(lv_obj_t *obj) {
    if (!obj || !g_asi || !g_asi->mem || !g_asi->mem->alloc) return;
    winrec_t *r = winrec_of(obj);
    if (!r || !r->win) return;
    posix_win_t *pw = pw_find_by_win(r->win);
    if (!pw || !pw->cv) return;

    uint32_t new_w = 0, new_h = 0;
    pw_clamp_size(lv_obj_get_width(obj), lv_obj_get_height(obj), &new_w, &new_h);
    if (new_w == pw->w && new_h == pw->h) return;

    size_t buf_bytes = (size_t)new_w * (size_t)new_h * 4u;
    uint32_t *new_buf = (uint32_t *)g_asi->mem->alloc(buf_bytes);
    if (!new_buf) return;
    if (g_asi->mem->memset) g_asi->mem->memset(new_buf, 0, buf_bytes);
    else memset(new_buf, 0, buf_bytes);

    if (pw->buf) {
        uint32_t copy_w = (pw->w < new_w) ? pw->w : new_w;
        uint32_t copy_h = (pw->h < new_h) ? pw->h : new_h;
        for (uint32_t y = 0; y < copy_h; y++) {
            memcpy(new_buf + (size_t)y * new_w,
                   pw->buf + (size_t)y * pw->w,
                   (size_t)copy_w * 4u);
        }
    }

    uint32_t *old_buf = pw->buf;
    lv_obj_set_size(pw->cv, (int32_t)new_w, (int32_t)new_h);
    lv_canvas_set_buffer(pw->cv, new_buf, (int32_t)new_w, (int32_t)new_h, LV_COLOR_FORMAT_XRGB8888);
    pw->buf = new_buf;
    pw->w = new_w;
    pw->h = new_h;
    pw->dirty_pending = 0;
    pw->shm_dirty = 0;
    pw->dirty_count = 0;
    pw->dirty_overflow = 0;
    if (old_buf && g_asi->mem->free) g_asi->mem->free(old_buf);
    lv_obj_update_layout(pw->cv);
    lv_obj_invalidate(pw->cv);

    if (g_asi->posix && g_asi->posix->gfx_resize)
        g_asi->posix->gfx_resize(pw->win_id, new_w, new_h);

    if (g_asi->posix && g_asi->posix->gfx_push_event) {
        arctian_gfx_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = ARCTIAN_EV_RESIZE;
        ev.x = (int32_t)new_w;
        ev.y = (int32_t)new_h;
        g_asi->posix->gfx_push_event(pw->win_id, &ev);
    }
}

static posix_win_t *pw_alloc_slot(void) {
    if (!g_asi || !g_asi->mem || !g_asi->mem->alloc) return 0;
    for (int i = 0; i < s_pw_cap; i++) {
        if (s_pw[i] && !s_pw[i]->used) return s_pw[i];
        if (!s_pw[i]) {
            posix_win_t *slot = (posix_win_t *)g_asi->mem->alloc(sizeof(posix_win_t));
            if (!slot) return 0;
            memset(slot, 0, sizeof(*slot));
            s_pw[i] = slot;
            return slot;
        }
    }
    int new_cap = (s_pw_cap == 0) ? 16 : (s_pw_cap * 2);
    posix_win_t **nt = (posix_win_t **)g_asi->mem->alloc((size_t)new_cap * sizeof(posix_win_t *));
    if (!nt) return 0;
    memset(nt, 0, (size_t)new_cap * sizeof(posix_win_t *));
    for (int i = 0; i < s_pw_cap; i++) nt[i] = s_pw[i];
    if (s_pw && g_asi->mem->free) g_asi->mem->free(s_pw);
    s_pw = nt;
    int idx = s_pw_cap;
    s_pw_cap = new_cap;

    posix_win_t *slot = (posix_win_t *)g_asi->mem->alloc(sizeof(posix_win_t));
    if (!slot) return 0;
    memset(slot, 0, sizeof(*slot));
    s_pw[idx] = slot;
    return slot;
}

static void pw_win_del_cb(lv_event_t *e) {
    posix_win_t *pw = (posix_win_t *)lv_event_get_user_data(e);
    if (!pw || !pw->used) return;
    if (s_grab_pw == pw) {
        pw_release_grab(0);
    } else if (pw->flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB) {
        pw_set_cursor_hidden(0);
    }
    int wid = pw->win_id;
    uint32_t *b = pw->buf;
    pw->used = 0;
    pw->win = 0;
    pw->cv = 0;
    pw->buf = 0;
    pw->drag_active = 0;
    pw->flags = 0;
    pw->grab_released = 0;
    pw->dirty_pending = 0;
    pw->shm_dirty = 0;
    pw->dirty_count = 0;
    pw->dirty_overflow = 0;
    pw->last_blit_ms = 0;
    if (b && g_asi && g_asi->mem && g_asi->mem->free)
        g_asi->mem->free(b);
    if (g_asi && g_asi->posix && g_asi->posix->gfx_push_event) {
        arctian_gfx_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = ARCTIAN_EV_CLOSE;
        g_asi->posix->gfx_push_event(wid, &ev);
    }
}

static void *pw_on_open(int win_id, const char *title, uint32_t w, uint32_t h) {
    if (!g_asi || !g_asi->mem || !g_asi->mem->alloc) return 0;
    if (w == 0 || h == 0 || w > 3840 || h > 2160) return 0;
    if (g_asi->proc && g_asi->proc->oom_state &&
        g_asi->proc->oom_state() >= ASI_OOM_CRITICAL)
        return 0;

    posix_win_t *pw = pw_alloc_slot();
    if (!pw) return 0;

    int tbh = dpi_px(36);
    lv_obj_t *win = create_window(title ? title : "Ring-3 App", (int)w + 4, (int)h + tbh + 6);
    if (!win) return 0;
    lv_obj_update_layout(win);

    lv_obj_t *body = lv_obj_create(win);
    if (!body) {
        win_close_rec(winrec_of(win));
        return 0;
    }
    int bw = lv_obj_get_width(win) - 4;
    int bh = lv_obj_get_height(win) - (tbh + 6);
    lv_obj_remove_style_all(body);
    lv_obj_set_style_bg_color(body, lv_color_hex(ADL_SURFACE), 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_pos(body, 2, tbh + 2);
    lv_obj_set_size(body, bw, bh);
    lv_obj_remove_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(body, LV_OBJ_FLAG_USER_2);

    uint32_t cw = w, ch = h;
    if (bw != (int)w || bh != (int)h)
        pw_clamp_size(bw, bh, &cw, &ch);

    size_t buf_bytes = (size_t)cw * (size_t)ch * 4u;
    uint32_t *buf = (uint32_t *)g_asi->mem->alloc(buf_bytes);
    if (!buf) {
        win_close_rec(winrec_of(win));
        return 0;
    }
    if (g_asi->mem->memset) g_asi->mem->memset(buf, 0, buf_bytes);
    else memset(buf, 0, buf_bytes);

    lv_obj_t *cv = lv_canvas_create(body);
    if (!cv) {
        win_close_rec(winrec_of(win));
        g_asi->mem->free(buf);
        return 0;
    }
    lv_obj_remove_style_all(cv);
    lv_obj_remove_flag(cv, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(cv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(cv, lv_color_hex(ADL_SURFACE), 0);
    lv_obj_set_style_bg_opa(cv, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(cv, LV_OPA_COVER, 0);
    lv_obj_set_pos(cv, 0, 0);
    lv_obj_set_size(cv, (int32_t)cw, (int32_t)ch);
    lv_canvas_set_buffer(cv, buf, (int32_t)cw, (int32_t)ch, LV_COLOR_FORMAT_XRGB8888);
    lv_obj_update_layout(win);

    memset(pw, 0, sizeof(*pw));
    pw->used = 1;
    pw->win_id = win_id;
    pw->win = win;
    pw->cv = cv;
    pw->buf = buf;
    pw->w = cw;
    pw->h = ch;
    pw->last_mx = -1;
    pw->last_my = -1;

    win_set_relayout(win, pw_relayout);
    win_set_hotkey(win, pw_hotkey);
    lv_obj_add_event_cb(win, pw_win_del_cb, LV_EVENT_DELETE, pw);
    dsk_loading_hide();

    if (cw != w || ch != h) {
        if (g_asi->posix && g_asi->posix->gfx_resize)
            g_asi->posix->gfx_resize(win_id, cw, ch);
        if (g_asi->posix && g_asi->posix->gfx_push_event) {
            arctian_gfx_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = ARCTIAN_EV_RESIZE;
            ev.x = (int32_t)cw;
            ev.y = (int32_t)ch;
            g_asi->posix->gfx_push_event(win_id, &ev);
        }
    }
    return pw;
}

static void pw_dirty_add(posix_win_t *pw, int32_t x0, int32_t y0,
                         int32_t x1, int32_t y1, int shm_dirty) {
    if (!pw->dirty_pending) {
        pw->dirty_x0 = x0;
        pw->dirty_y0 = y0;
        pw->dirty_x1 = x1;
        pw->dirty_y1 = y1;
        pw->dirty_pending = 1;
        pw->dirty_count = 0;
        pw->dirty_overflow = 0;
    } else {
        if (x0 < pw->dirty_x0) pw->dirty_x0 = x0;
        if (y0 < pw->dirty_y0) pw->dirty_y0 = y0;
        if (x1 > pw->dirty_x1) pw->dirty_x1 = x1;
        if (y1 > pw->dirty_y1) pw->dirty_y1 = y1;
    }
    if (shm_dirty) pw->shm_dirty = 1;
    if (pw->dirty_overflow) return;

    int64_t new_area = (int64_t)(x1 - x0 + 1) * (int64_t)(y1 - y0 + 1);
    for (int i = 0; i < pw->dirty_count; i++) {
        pw_dirty_rect_t *r = &pw->dirty_rects[i];
        if (x0 >= r->x0 && x1 <= r->x1 && y0 >= r->y0 && y1 <= r->y1) {
            if (shm_dirty) r->shm_dirty = 1;
            return;
        }
        if (r->x0 >= x0 && r->x1 <= x1 && r->y0 >= y0 && r->y1 <= y1) {
            r->x0 = x0; r->y0 = y0; r->x1 = x1; r->y1 = y1;
            if (shm_dirty) r->shm_dirty = 1;
            return;
        }
        if (x0 <= r->x1 + 1 && x1 + 1 >= r->x0 &&
            y0 <= r->y1 + 1 && y1 + 1 >= r->y0) {
            int32_t ux0 = (x0 < r->x0) ? x0 : r->x0;
            int32_t uy0 = (y0 < r->y0) ? y0 : r->y0;
            int32_t ux1 = (x1 > r->x1) ? x1 : r->x1;
            int32_t uy1 = (y1 > r->y1) ? y1 : r->y1;
            int64_t u_area = (int64_t)(ux1 - ux0 + 1) * (int64_t)(uy1 - uy0 + 1);
            int64_t r_area = (int64_t)(r->x1 - r->x0 + 1) * (int64_t)(r->y1 - r->y0 + 1);
            if (u_area <= r_area + new_area) {
                r->x0 = ux0; r->y0 = uy0; r->x1 = ux1; r->y1 = uy1;
                if (shm_dirty) r->shm_dirty = 1;
                return;
            }
        }
    }

    if (pw->dirty_count < PW_MAX_DIRTY_RECTS) {
        pw_dirty_rect_t *dst = &pw->dirty_rects[pw->dirty_count++];
        dst->x0 = x0;
        dst->y0 = y0;
        dst->x1 = x1;
        dst->y1 = y1;
        dst->shm_dirty = shm_dirty ? 1u : 0u;
    } else {
        pw->dirty_overflow = 1;
    }
}

static void pw_invalidate_win_rect(posix_win_t *pw, const lv_area_t *cv_coords,
                                   int sw, int sh,
                                   int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= (int32_t)pw->w) x1 = (int32_t)pw->w - 1;
    if (y1 >= (int32_t)pw->h) y1 = (int32_t)pw->h - 1;
    if (x0 > x1 || y0 > y1) return;

    lv_area_t dirty;
    dirty.x1 = cv_coords->x1 + x0;
    dirty.y1 = cv_coords->y1 + y0;
    dirty.x2 = cv_coords->x1 + x1;
    dirty.y2 = cv_coords->y1 + y1;
    if (dirty.x1 < 0) dirty.x1 = 0;
    if (dirty.y1 < 0) dirty.y1 = 0;
    if (dirty.x2 >= sw) dirty.x2 = sw - 1;
    if (dirty.y2 >= sh) dirty.y2 = sh - 1;
    if (dirty.x1 <= dirty.x2 && dirty.y1 <= dirty.y2)
        lv_obj_invalidate_area(pw->cv, &dirty);
}

static int pw_flush_one(posix_win_t *pw, uint64_t now_ms) {
    if (!pw || !pw->used || !pw->dirty_pending || !pw->cv || !pw->buf) return 0;
    if (!g_asi || !g_asi->posix || !g_asi->posix->gfx_copy_rect) return 0;
    if (pw->win && lv_obj_has_flag(pw->win, LV_OBJ_FLAG_HIDDEN)) return 0;

    if (!pw->dirty_overflow && pw->dirty_count > 0) {
        if (pw->shm_dirty) {
            for (int i = 0; i < pw->dirty_count; i++) {
                pw_dirty_rect_t *r = &pw->dirty_rects[i];
                if (!r->shm_dirty) continue;
                int32_t x0 = r->x0 < 0 ? 0 : r->x0;
                int32_t y0 = r->y0 < 0 ? 0 : r->y0;
                int32_t x1 = r->x1 >= (int32_t)pw->w ? (int32_t)pw->w - 1 : r->x1;
                int32_t y1 = r->y1 >= (int32_t)pw->h ? (int32_t)pw->h - 1 : r->y1;
                if (x0 <= x1 && y0 <= y1) {
                    if (g_asi->posix->gfx_copy_rect(pw->win_id, pw->buf, pw->w,
                                                    x0, y0, x1 - x0 + 1, y1 - y0 + 1) != 0)
                        return 0;
                }
                r->shm_dirty = 0;
            }
            pw->shm_dirty = 0;
        }

        lv_area_t a;
        lv_obj_get_coords(pw->cv, &a);
        int sw = (g_asi->gfx && g_asi->gfx->width) ? g_asi->gfx->width() : 3840;
        int sh = (g_asi->gfx && g_asi->gfx->height) ? g_asi->gfx->height() : 2160;
        for (int i = 0; i < pw->dirty_count; i++) {
            const pw_dirty_rect_t *r = &pw->dirty_rects[i];
            pw_invalidate_win_rect(pw, &a, sw, sh, r->x0, r->y0, r->x1, r->y1);
        }

        pw->dirty_pending = 0;
        pw->dirty_count = 0;
        pw->dirty_overflow = 0;
        pw->last_blit_ms = now_ms;
        return 1;
    }

    int32_t x0 = pw->dirty_x0;
    int32_t y0 = pw->dirty_y0;
    int32_t x1 = pw->dirty_x1;
    int32_t y1 = pw->dirty_y1;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= (int32_t)pw->w) x1 = (int32_t)pw->w - 1;
    if (y1 >= (int32_t)pw->h) y1 = (int32_t)pw->h - 1;
    if (x0 > x1 || y0 > y1) {
        pw->dirty_pending = 0;
        pw->shm_dirty = 0;
        pw->dirty_count = 0;
        pw->dirty_overflow = 0;
        return 0;
    }

    if (pw->shm_dirty) {
        int32_t w = x1 - x0 + 1;
        int32_t h = y1 - y0 + 1;
        if (g_asi->posix->gfx_copy_rect(pw->win_id, pw->buf, pw->w, x0, y0, w, h) != 0)
            return 0;
        pw->shm_dirty = 0;
    }

    pw->dirty_pending = 0;
    pw->dirty_count = 0;
    pw->dirty_overflow = 0;
    pw->last_blit_ms = now_ms;

    lv_area_t a;
    lv_obj_get_coords(pw->cv, &a);
    int sw = (g_asi->gfx && g_asi->gfx->width) ? g_asi->gfx->width() : 3840;
    int sh = (g_asi->gfx && g_asi->gfx->height) ? g_asi->gfx->height() : 2160;
    pw_invalidate_win_rect(pw, &a, sw, sh, x0, y0, x1, y1);
    return 1;
}

static void pw_on_blit(void *handle, int win_id, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)win_id;
    posix_win_t *pw = (posix_win_t *)handle;
    if (!pw || !pw->used || !pw->cv || !pw->buf) return;
    if (!g_asi || !g_asi->posix || !g_asi->posix->gfx_copy_rect) return;
    if (w <= 0 || h <= 0 || x >= (int32_t)pw->w || y >= (int32_t)pw->h) return;
    if (x < 0) { if (w <= -x) return; w += x; x = 0; }
    if (y < 0) { if (h <= -y) return; h += y; y = 0; }
    if (w > (int32_t)pw->w - x) w = (int32_t)pw->w - x;
    if (h > (int32_t)pw->h - y) h = (int32_t)pw->h - y;
    if (w <= 0 || h <= 0) return;

    int32_t x1 = x + w - 1;
    int32_t y1 = y + h - 1;

    if (pw->win && lv_obj_has_flag(pw->win, LV_OBJ_FLAG_HIDDEN)) {
        pw_dirty_add(pw, x, y, x1, y1, 1);
        return;
    }

    /* Sunulan dikdortgeni hemen yerel canvas tamponuna kopyala (Ring-3 bir
     * sonraki kareyi SHM'ye yazmaya baslamadan once tutarli goruntu alinir);
     * LVGL invalidasyonu ise posix_win_flush_dirty() icinde kare basina tek
     * seferde yapilir. */
    int copy_fail = (g_asi->posix->gfx_copy_rect(pw->win_id, pw->buf, pw->w, x, y, w, h) != 0) ? 1 : 0;
    pw_dirty_add(pw, x, y, x1, y1, copy_fail);
}

void posix_win_flush_dirty(void) {
    if (!s_pw || s_pw_cap <= 0) return;
    uint64_t now_ms = (g_asi && g_asi->time && g_asi->time->ticks_ms)
                      ? g_asi->time->ticks_ms() : 0;
    static int s_flush_rr = 0;
    int budget = 4; /* kare basina en fazla 4 Ring-3 penceresi kopyala */
    int start = (s_flush_rr >= 0 && s_flush_rr < s_pw_cap) ? s_flush_rr : 0;
    for (int k = 0; k < s_pw_cap && budget > 0; k++) {
        int idx = (start + k) % s_pw_cap;
        posix_win_t *pw = s_pw[idx];
        if (!pw || !pw->used || !pw->dirty_pending) continue;
        if (pw->win && lv_obj_has_flag(pw->win, LV_OBJ_FLAG_HIDDEN)) continue;
        if (now_ms && pw->last_blit_ms != 0 && (now_ms - pw->last_blit_ms) < 15u)
            continue;
        if (pw_flush_one(pw, now_ms)) {
            budget--;
            s_flush_rr = (idx + 1) % s_pw_cap;
        }
    }
}

int posix_win_has_visible(void) {
    if (!s_pw) return 0;
    for (int i = 0; i < s_pw_cap; i++) {
        posix_win_t *pw = s_pw[i];
        if (pw && pw->used && pw->win && !lv_obj_has_flag(pw->win, LV_OBJ_FLAG_HIDDEN))
            return 1;
    }
    return 0;
}

int posix_win_has_pending_dirty(void) {
    if (!s_pw) return 0;
    for (int i = 0; i < s_pw_cap; i++) {
        posix_win_t *pw = s_pw[i];
        if (pw && pw->used && pw->dirty_pending && pw->win &&
            !lv_obj_has_flag(pw->win, LV_OBJ_FLAG_HIDDEN))
            return 1;
    }
    return 0;
}

static void pw_on_close(void *handle) {
    posix_win_t *pw = (posix_win_t *)handle;
    if (!pw || !pw->used) return;
    if (s_grab_pw == pw) {
        pw_release_grab(0);
    } else if (pw->flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB) {
        pw_set_cursor_hidden(0);
    }
    lv_obj_t *win = pw->win;
    if (win) {
        winrec_t *r = winrec_of(win);
        if (r) {
            win_close_rec(r);
            return;
        }
    }
    uint32_t *b = pw->buf;
    pw->used = 0;
    pw->win = 0;
    pw->cv = 0;
    pw->buf = 0;
    pw->drag_active = 0;
    pw->flags = 0;
    pw->grab_released = 0;
    pw->dirty_pending = 0;
    pw->shm_dirty = 0;
    pw->dirty_count = 0;
    pw->dirty_overflow = 0;
    pw->last_blit_ms = 0;
    if (b && g_asi && g_asi->mem && g_asi->mem->free)
        g_asi->mem->free(b);
}

static void pw_on_set_flags(void *handle, uint32_t flags) {
    posix_win_t *pw = (posix_win_t *)handle;
    if (!pw || !pw->used) return;
    pw->flags = flags;
    if (pw->win) {
        win_set_maximized(pw->win, (flags & ARCTIAN_GFX_FLAG_MAXIMIZED) != 0);
    }
    if (!(flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB)) {
        pw->grab_released = 0;
        if (s_grab_pw == pw)
            pw_release_grab(0);
    }
}

void posix_win_init(void) {
    s_grab_pw = 0;
    pw_set_cursor_hidden(0);
    for (int i = 0; i < s_pw_cap; i++) {
        if (s_pw[i]) s_pw[i]->used = 0;
    }
    if (g_asi && g_asi->posix && g_asi->posix->gfx_register_desktop)
        g_asi->posix->gfx_register_desktop(pw_on_open, pw_on_blit, pw_on_close);
    if (g_asi && g_asi->posix && g_asi->posix->gfx_register_set_flags)
        g_asi->posix->gfx_register_set_flags(pw_on_set_flags);
}

int posix_win_ram_kb(lv_obj_t *win) {
    if (!win || !s_pw) return 0;
    for (int i = 0; i < s_pw_cap; i++) {
        posix_win_t *pw = s_pw[i];
        if (pw && pw->used && pw->win == win) {
            /* Masaustu canvas + Ring-3 SHM cift tampon bellegi (KB) */
            uint64_t bytes = (uint64_t)pw->w * (uint64_t)pw->h * 8ull;
            int kb = (int)(bytes / 1024ull);
            return kb > 0 ? kb : 64;
        }
    }
    return 0;
}

int posix_win_count(void) {
    int n = 0;
    if (!s_pw) return 0;
    for (int i = 0; i < s_pw_cap; i++) {
        if (s_pw[i] && s_pw[i]->used) n++;
    }
    return n;
}

void posix_win_poll_input(void) {
    if (!g_asi || !g_asi->posix)
        return;

    {
        static uint64_t s_clip_ms = 0;
        uint64_t now_ms = (g_asi->time && g_asi->time->ticks_ms)
                          ? g_asi->time->ticks_ms() : 0;
        if (!now_ms || !s_clip_ms || (now_ms - s_clip_ms) >= 100u) {
            s_clip_ms = now_ms;
            pw_sync_clipboard();
        }
    }

    if (!g_asi->input || !g_asi->posix->gfx_push_event)
        return;
    if (!s_pw) return;

    /* Kabuk acilir menusu / baslat menusu / modal / Alt+Tab / Win peek acikken
     * POSIX penceresi klavye/fare olaylarini calma ve pointer lock'u birak. */
    int win_key = (g_asi->input->win_down && g_asi->input->win_down()) ? 1 : 0;
    int overlay = (g_modal || g_net_panel || g_bat_panel || g_tb_menu ||
                   g_cal_overlay || g_context_menu || g_lock_request ||
                   switcher_is_open() || tb_peek_active() || win_resize_is_active() ||
                   (g_start_menu && !lv_obj_has_flag(g_start_menu, LV_OBJ_FLAG_HIDDEN)));

    /* En ust pencere bir POSIX Ring-3 penceresiyse girdi olaylarini ilet */
    winrec_t *top = winrec_top();
    for (int i = 0; i < s_pw_cap; i++) {
        if (s_pw[i] && s_pw[i]->used && (!top || s_pw[i]->win != top->win))
            s_pw[i]->grab_released = 0;
    }

    if (overlay || win_key) {
        pw_release_grab(1);
        if (overlay) return;
    }

    if (!top || !top->win) {
        pw_release_grab(0);
        return;
    }

    posix_win_t *pw = pw_find_by_win(top->win);
    if (!pw || !pw->cv || lv_obj_has_flag(pw->win, LV_OBJ_FLAG_HIDDEN)) {
        pw_release_grab(0);
        return;
    }
    if (s_grab_pw && s_grab_pw != pw) {
        pw_release_grab(0);
    }

    lv_area_t a;
    lv_obj_get_coords(pw->cv, &a);
    int mx = g_asi->input->mouse_x ? g_asi->input->mouse_x() : 0;
    int my = g_asi->input->mouse_y ? g_asi->input->mouse_y() : 0;
    int btn = g_asi->input->mouse_buttons ? g_asi->input->mouse_buttons() : 0;
    uint32_t mods =
        ((g_asi->input->shift_down && g_asi->input->shift_down()) ? ARCTIAN_MOD_SHIFT : 0u) |
        ((g_asi->input->ctrl_down && g_asi->input->ctrl_down()) ? ARCTIAN_MOD_CTRL : 0u) |
        ((g_asi->input->alt_down && g_asi->input->alt_down()) ? ARCTIAN_MOD_ALT : 0u);
    int rx = mx - a.x1;
    int ry = my - a.y1;
    int inside = (rx >= 0 && ry >= 0 && rx < (int)pw->w && ry < (int)pw->h);

    if (pw->flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB) {
        if (pw->grab_released && !win_key) {
            if (inside && (btn & 1) && !(pw->last_btn & 1)) {
                pw->grab_released = 0;
                pw->last_btn = btn;
            }
        }
        if (!pw->grab_released && !win_key && s_grab_pw != pw) {
            s_grab_pw = pw;
            pw_set_cursor_hidden(1);
            if (g_asi->input->mouse_delta) {
                int ddx = 0, ddy = 0;
                g_asi->input->mouse_delta(&ddx, &ddy);
            }
            pw->last_mx = rx;
            pw->last_my = ry;
            pw->last_btn = btn;
            pw->drag_active = 0;
        }
    } else if (s_grab_pw == pw) {
        pw_release_grab(0);
    }

    int grabbed = (s_grab_pw == pw) ? 1 : 0;

    if (grabbed) {
        int dx = 0, dy = 0;
        if (g_asi->input->mouse_delta) {
            g_asi->input->mouse_delta(&dx, &dy);
        } else {
            dx = rx - pw->last_mx;
            dy = ry - pw->last_my;
            pw->last_mx = rx;
            pw->last_my = ry;
        }
        if (dx != 0 || dy != 0) {
            arctian_gfx_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = ARCTIAN_EV_MOUSE_MOVE;
            ev.x = dx; ev.y = dy;
            ev.delta = btn;
            ev.mods = mods;
            g_asi->posix->gfx_push_event(pw->win_id, &ev);
        }
        if (btn != pw->last_btn) {
            int diff = btn ^ pw->last_btn;
            for (int b = 0; b < 3; b++) {
                if (diff & (1 << b)) {
                    int is_down = (btn & (1 << b)) != 0;
                    arctian_gfx_event_t ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.type = is_down ? ARCTIAN_EV_MOUSE_DOWN : ARCTIAN_EV_MOUSE_UP;
                    ev.x = 0; ev.y = 0;
                    ev.delta = b + 1;
                    ev.mods = mods;
                    g_asi->posix->gfx_push_event(pw->win_id, &ev);
                }
            }
            pw->last_btn = btn;
        }
        if (g_asi->input->mouse_scroll) {
            int sc = g_asi->input->mouse_scroll();
            if (sc != 0) {
                arctian_gfx_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = ARCTIAN_EV_MOUSE_WHEEL;
                ev.x = 0; ev.y = 0;
                ev.delta = sc;
                ev.mods = mods;
                g_asi->posix->gfx_push_event(pw->win_id, &ev);
            }
        }
    } else {
        if ((inside || pw->drag_active) && (rx != pw->last_mx || ry != pw->last_my)) {
            arctian_gfx_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = ARCTIAN_EV_MOUSE_MOVE;
            ev.x = rx; ev.y = ry;
            ev.delta = btn;
            ev.mods = mods;
            g_asi->posix->gfx_push_event(pw->win_id, &ev);
            pw->last_mx = rx;
            pw->last_my = ry;
        }

        if (btn != pw->last_btn) {
            if (inside || pw->drag_active) {
                int diff = btn ^ pw->last_btn;
                for (int b = 0; b < 3; b++) {
                    if (diff & (1 << b)) {
                        int is_down = (btn & (1 << b)) != 0;
                        if (is_down && !inside) continue;
                        if (!is_down && !pw->drag_active) continue;
                        arctian_gfx_event_t ev;
                        memset(&ev, 0, sizeof(ev));
                        ev.type = is_down ? ARCTIAN_EV_MOUSE_DOWN : ARCTIAN_EV_MOUSE_UP;
                        ev.x = rx; ev.y = ry;
                        ev.delta = b + 1;
                        ev.mods = mods;
                        g_asi->posix->gfx_push_event(pw->win_id, &ev);
                    }
                }
                if (inside && btn != 0) {
                    pw->drag_active = 1;
                } else if (btn == 0) {
                    pw->drag_active = 0;
                }
            } else if (btn == 0) {
                pw->drag_active = 0;
            }
            pw->last_btn = btn;
        }

        if (inside && g_asi->input->mouse_scroll) {
            int sc = g_asi->input->mouse_scroll();
            if (sc != 0) {
                arctian_gfx_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = ARCTIAN_EV_MOUSE_WHEEL;
                ev.x = rx; ev.y = ry;
                ev.delta = sc;
                ev.mods = mods;
                g_asi->posix->gfx_push_event(pw->win_id, &ev);
            }
        }
    }

    if (g_asi->input->key_avail && (g_asi->input->key_pop_cp || g_asi->input->key_pop)) {
        while (g_asi->input->key_avail()) {
            uint32_t cp = 0;
            if (g_asi->input->key_pop_cp) {
                cp = g_asi->input->key_pop_cp();
                if (cp == 0) break;
            } else {
                int ch = g_asi->input->key_pop();
                if (ch < 0) break;
                cp = (uint32_t)ch;
            }
            if (posix_win_is_grabbed() &&
                !(mods & (ARCTIAN_MOD_CTRL | ARCTIAN_MOD_ALT)) &&
                (cp == 'z' || cp == 'Z')) {
                posix_win_ungrab();
                continue;
            }
            arctian_gfx_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = ARCTIAN_EV_KEY_DOWN;
            ev.key = cp;
            ev.mods = mods;
            g_asi->posix->gfx_push_event(pw->win_id, &ev);

            ev.type = ARCTIAN_EV_KEY_UP;
            g_asi->posix->gfx_push_event(pw->win_id, &ev);
        }
    }
}
