/* Takvim (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h.
 * Reads real system date via time()/localtime() and renders a monthly grid.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arctian_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HDR_H      54
#define STATUS_H   30
#define PANEL_PAD  14
#define WEEK_H     30
#define GRID_COLS  7
#define GRID_ROWS  6

static const char *const k_months_tr[12] = {
    "Ocak",
    "\xc5\x9eubat",      /* Şubat */
    "Mart",
    "Nisan",
    "May\xc4\xb1s",      /* Mayıs */
    "Haziran",
    "Temmuz",
    "A\xc4\x9fustos",    /* Ağustos */
    "Eyl\xc3\xbcl",      /* Eylül */
    "Ekim",
    "Kas\xc4\xb1m",      /* Kasım */
    "Aral\xc4\xb1k"      /* Aralık */
};

static const char *const k_weekdays_short_tr[7] = {
    "Pzt",
    "Sal",
    "\xc3\x87" "ar",      /* Çar */
    "Per",
    "Cum",
    "Cmt",
    "Paz"
};

static const char *const k_weekdays_full_tr[7] = {
    "Pazartesi",
    "Sal\xc4\xb1",       /* Salı */
    "\xc3\x87" "ar\xc5\x9f" "amba", /* Çarşamba */
    "Per\xc5\x9f" "embe", /* Perşembe */
    "Cuma",
    "Cumartesi",
    "Pazar"
};

typedef struct {
    int year;
    int mon;   /* 0..11 */
    int day;   /* 1..31 */
    int in_cur_month;
} cell_date_t;

typedef struct {
    int today_year;
    int today_mon;
    int today_day;
    int today_hour;
    int today_min;
    int today_sec;

    int view_year;
    int view_mon;

    int sel_year;
    int sel_mon;
    int sel_day;
} cal_state_t;

typedef struct {
    aui_rect_t btn_prev;
    aui_rect_t btn_today;
    aui_rect_t btn_next;
    aui_rect_t panel;
    aui_rect_t grid;
} ui_layout_t;

/* ---- Calendar Math ---- */
static int is_leap_year(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int days_in_month(int y, int m0) {
    static const int k_dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m0 < 0 || m0 > 11) return 30;
    if (m0 == 1 && is_leap_year(y)) return 29;
    return k_dim[m0];
}

/* Sakamoto's algorithm -> 0 = Monday .. 6 = Sunday */
static int day_of_week_mon0(int y, int m0, int d) {
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int yy = y;
    if (m0 < 2) yy -= 1;
    int sun0 = (yy + yy / 4 - yy / 100 + yy / 400 + t[m0] + d) % 7;
    if (sun0 < 0) sun0 += 7;
    return (sun0 + 6) % 7;
}

static void refresh_system_time(cal_state_t *st, int reset_view) {
    time_t now = time(NULL);
    struct tm lt_buf;
    struct tm *lt = localtime(&now);
    if (lt) {
        lt_buf = *lt;
    } else {
        memset(&lt_buf, 0, sizeof(lt_buf));
        lt_buf.tm_year = 2026 - 1900;
        lt_buf.tm_mon = 0;
        lt_buf.tm_mday = 1;
    }

    st->today_year = lt_buf.tm_year + 1900;
    st->today_mon  = lt_buf.tm_mon;
    st->today_day  = lt_buf.tm_mday;
    st->today_hour = lt_buf.tm_hour;
    st->today_min  = lt_buf.tm_min;
    st->today_sec  = lt_buf.tm_sec;

    if (reset_view) {
        st->view_year = st->today_year;
        st->view_mon  = st->today_mon;
        st->sel_year  = st->today_year;
        st->sel_mon   = st->today_mon;
        st->sel_day   = st->today_day;
    }
}

static void step_month(cal_state_t *st, int delta) {
    int m = st->view_mon + delta;
    int y = st->view_year;
    while (m < 0) {
        m += 12;
        y--;
    }
    while (m >= 12) {
        m -= 12;
        y++;
    }
    if (y < 1) y = 1;
    if (y > 9999) y = 9999;
    st->view_year = y;
    st->view_mon  = m;
}

static void step_year(cal_state_t *st, int delta) {
    int y = st->view_year + delta;
    if (y < 1) y = 1;
    if (y > 9999) y = 9999;
    st->view_year = y;
}

static void build_grid_cells(int view_year, int view_mon, cell_date_t out[GRID_ROWS * GRID_COLS]) {
    int first_dow = day_of_week_mon0(view_year, view_mon, 1); /* 0=Pzt..6=Paz */
    int cur_dim   = days_in_month(view_year, view_mon);

    int prev_year = view_year;
    int prev_mon  = view_mon - 1;
    if (prev_mon < 0) {
        prev_mon = 11;
        prev_year--;
    }
    int prev_dim = days_in_month(prev_year, prev_mon);

    int next_year = view_year;
    int next_mon  = view_mon + 1;
    if (next_mon > 11) {
        next_mon = 0;
        next_year++;
    }

    for (int idx = 0; idx < GRID_ROWS * GRID_COLS; idx++) {
        if (idx < first_dow) {
            out[idx].year = prev_year;
            out[idx].mon  = prev_mon;
            out[idx].day  = prev_dim - (first_dow - 1 - idx);
            out[idx].in_cur_month = 0;
        } else if (idx < first_dow + cur_dim) {
            out[idx].year = view_year;
            out[idx].mon  = view_mon;
            out[idx].day  = (idx - first_dow) + 1;
            out[idx].in_cur_month = 1;
        } else {
            out[idx].year = next_year;
            out[idx].mon  = next_mon;
            out[idx].day  = (idx - (first_dow + cur_dim)) + 1;
            out[idx].in_cur_month = 0;
        }
    }
}

/* ---- Layout & Hit Testing ---- */
static ui_layout_t compute_layout(const aui_win_t *win) {
    ui_layout_t L;
    int32_t w = (int32_t)win->w;
    int32_t h = (int32_t)win->h;

    int32_t by = 13;
    int32_t bh = 28;
    L.btn_next  = (aui_rect_t){w - PANEL_PAD - 32, by, 32, bh};
    L.btn_today = (aui_rect_t){L.btn_next.x - 6 - 64, by, 64, bh};
    L.btn_prev  = (aui_rect_t){L.btn_today.x - 6 - 32, by, 32, bh};

    int32_t px = PANEL_PAD;
    int32_t py = HDR_H + 8;
    int32_t pw = w - 2 * PANEL_PAD;
    int32_t ph = h - HDR_H - STATUS_H - 16;
    if (pw < 140) pw = 140;
    if (ph < 120) ph = 120;
    L.panel = (aui_rect_t){px, py, pw, ph};
    L.grid  = (aui_rect_t){px + 8, py + WEEK_H + 6, pw - 16, ph - WEEK_H - 14};
    return L;
}

static aui_rect_t cell_rect(const ui_layout_t *L, int row, int col) {
    int32_t gap = 4;
    int32_t total_w = L->grid.w - gap * (GRID_COLS - 1);
    int32_t total_h = L->grid.h - gap * (GRID_ROWS - 1);
    int32_t cw = total_w / GRID_COLS;
    int32_t ch = total_h / GRID_ROWS;
    int32_t rem_x = total_w - cw * GRID_COLS;
    int32_t x0 = L->grid.x + rem_x / 2;
    return (aui_rect_t){
        x0 + col * (cw + gap),
        L->grid.y + row * (ch + gap),
        cw,
        ch
    };
}

/* ---- Rendering ---- */
static void render_ui(aui_win_t *win, const cal_state_t *st) {
    ui_layout_t L = compute_layout(win);
    aui_clear(win, AUI_COL_BG);

    /* Top Header */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, HDR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, HDR_H - 1, (int32_t)win->w, AUI_COL_BORDER);

    char title_buf[64];
    snprintf(title_buf, sizeof(title_buf), "%s %04d", k_months_tr[st->view_mon], st->view_year);
    int32_t title_max_w = L.btn_prev.x - PANEL_PAD - 10;
    if (title_max_w > 20) {
        aui_draw_text_clipped(win, PANEL_PAD, 12, title_max_w, title_buf, AUI_COL_TEXT);
        char sub_buf[64];
        if (st->view_year == st->today_year && st->view_mon == st->today_mon) {
            snprintf(sub_buf, sizeof(sub_buf), "Bu ay \xe2\x80\xa2 %d %s",
                     st->today_day, k_months_tr[st->today_mon]);
        } else {
            snprintf(sub_buf, sizeof(sub_buf), "Bug\xc3\xbcn: %d %s %04d",
                     st->today_day, k_months_tr[st->today_mon], st->today_year);
        }
        aui_draw_text_clipped(win, PANEL_PAD, 31, title_max_w, sub_buf, AUI_COL_TEXT_DIM);
    }

    int is_cur_month = (st->view_year == st->today_year && st->view_mon == st->today_mon);
    aui_draw_button(win, L.btn_prev, "<", 0,
                    aui_rect_contains(L.btn_prev, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_today, "Bug\xc3\xbcn", is_cur_month,
                    aui_rect_contains(L.btn_today, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_next, ">", 0,
                    aui_rect_contains(L.btn_next, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    /* Calendar Panel */
    aui_fill_round_rect(win, L.panel.x, L.panel.y, L.panel.w, L.panel.h, 8, AUI_COL_SURFACE);
    aui_draw_round_rect(win, L.panel.x, L.panel.y, L.panel.w, L.panel.h, 8, AUI_COL_BORDER);

    /* Weekday Headers */
    for (int col = 0; col < GRID_COLS; col++) {
        aui_rect_t cr = cell_rect(&L, 0, col);
        const char *wd = k_weekdays_short_tr[col];
        int32_t tw = (int32_t)aui_utf8_cols(wd) * AUI_FONT_W;
        int32_t tx = cr.x + (cr.w - tw) / 2;
        int32_t ty = L.panel.y + (WEEK_H - AUI_FONT_H) / 2;
        uint32_t fg = (col >= 5) ? AUI_COL_ACCENT_HI : AUI_COL_TEXT_DIM;
        aui_draw_text(win, tx, ty, wd, fg);
    }
    aui_draw_hline(win, L.panel.x + 10, L.panel.y + WEEK_H, L.panel.w - 20, AUI_COL_BORDER);

    /* 6x7 Day Cells */
    cell_date_t cells[GRID_ROWS * GRID_COLS];
    build_grid_cells(st->view_year, st->view_mon, cells);

    for (int row = 0; row < GRID_ROWS; row++) {
        for (int col = 0; col < GRID_COLS; col++) {
            int idx = row * GRID_COLS + col;
            const cell_date_t *c = &cells[idx];
            aui_rect_t r = cell_rect(&L, row, col);

            int is_today = (c->year == st->today_year &&
                            c->mon == st->today_mon &&
                            c->day == st->today_day);
            int is_sel   = (c->year == st->sel_year &&
                            c->mon == st->sel_mon &&
                            c->day == st->sel_day);
            int hovered  = aui_rect_contains(r, win->mouse_x, win->mouse_y);

            uint32_t bg, bd, fg;
            if (is_today) {
                bg = AUI_COL_ACCENT;
                bd = AUI_COL_ACCENT_HI;
                fg = AUI_COL_WHITE;
            } else if (is_sel) {
                bg = AUI_COL_ACCENT_BG;
                bd = AUI_COL_ACCENT_HI;
                fg = AUI_COL_WHITE;
            } else if (c->in_cur_month) {
                bg = hovered ? AUI_COL_SURFACE3 : AUI_COL_SURFACE2;
                bd = hovered ? AUI_COL_ACCENT : AUI_COL_BORDER;
                fg = (col >= 5) ? AUI_COL_ACCENT_HI : AUI_COL_TEXT;
            } else {
                bg = hovered ? AUI_COL_SURFACE2 : AUI_COL_BG;
                bd = AUI_COL_SURFACE2;
                fg = AUI_COL_TEXT_MUTED;
            }

            aui_fill_round_rect(win, r.x, r.y, r.w, r.h, 6, bg);
            aui_draw_round_rect(win, r.x, r.y, r.w, r.h, 6, bd);

            char dnum[8];
            snprintf(dnum, sizeof(dnum), "%d", c->day);
            int32_t tw = (int32_t)aui_utf8_cols(dnum) * AUI_FONT_W;
            int32_t tx = r.x + (r.w - tw) / 2;
            int32_t ty = r.y + (r.h - AUI_FONT_H) / 2;
            aui_draw_text(win, tx, ty, dnum, fg);

            if (is_today && r.h >= 28) {
                aui_fill_rect(win, r.x + r.w / 2 - 4, r.y + r.h - 5, 8, 2, AUI_COL_WHITE);
            }
        }
    }

    /* Bottom Status Bar */
    int32_t sy = (int32_t)win->h - STATUS_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUS_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, AUI_COL_BORDER);

    int sel_dow = day_of_week_mon0(st->sel_year, st->sel_mon, st->sel_day);
    char left_st[128];
    snprintf(left_st, sizeof(left_st), "%d %s %04d, %s",
             st->sel_day, k_months_tr[st->sel_mon], st->sel_year,
             k_weekdays_full_tr[sel_dow]);

    char right_st[48];
    snprintf(right_st, sizeof(right_st), "%02d:%02d:%02d",
             st->today_hour, st->today_min, st->today_sec);

    int32_t rw = (int32_t)aui_utf8_cols(right_st) * AUI_FONT_W;
    int32_t rx = (int32_t)win->w - rw - PANEL_PAD;
    int32_t ty = sy + (STATUS_H - AUI_FONT_H) / 2;
    aui_draw_text_clipped(win, PANEL_PAD, ty, rx - PANEL_PAD - 8, left_st, AUI_COL_TEXT_DIM);
    aui_draw_text(win, rx, ty, right_st, AUI_COL_ACCENT_HI);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    aui_win_t win;
    if (aui_open(&win, "Takvim (Ring-3)", 440, 420) < 0) {
        fprintf(stderr, "[takvim_r3] aui_open failed\n");
        return 1;
    }

    cal_state_t st;
    memset(&st, 0, sizeof(st));
    refresh_system_time(&st, 1);

    render_ui(&win, &st);
    aui_present(&win);

    int last_sec = st.today_sec;
    int last_day = st.today_day;

    while (win.open) {
        arctian_gfx_event_t ev;
        int rc = aui_poll(&win, &ev, 100);
        int need_redraw = 0;

        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                ui_layout_t L = compute_layout(&win);
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            if (aui_rect_contains(L.btn_prev, ev.x, ev.y)) {
                                step_month(&st, -1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_next, ev.x, ev.y)) {
                                step_month(&st, +1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_today, ev.x, ev.y)) {
                                refresh_system_time(&st, 1);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.grid, ev.x, ev.y)) {
                                cell_date_t cells[GRID_ROWS * GRID_COLS];
                                build_grid_cells(st.view_year, st.view_mon, cells);
                                for (int row = 0; row < GRID_ROWS; row++) {
                                    for (int col = 0; col < GRID_COLS; col++) {
                                        aui_rect_t r = cell_rect(&L, row, col);
                                        if (aui_rect_contains(r, ev.x, ev.y)) {
                                            const cell_date_t *c = &cells[row * GRID_COLS + col];
                                            st.view_year = c->year;
                                            st.view_mon  = c->mon;
                                            st.sel_year  = c->year;
                                            st.sel_mon   = c->mon;
                                            st.sel_day   = c->day;
                                            need_redraw = 1;
                                            break;
                                        }
                                    }
                                    if (need_redraw) break;
                                }
                            }
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL:
                        if (ev.delta > 0) {
                            step_month(&st, -1);
                            need_redraw = 1;
                        } else if (ev.delta < 0) {
                            step_month(&st, +1);
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_KEY_DOWN: {
                        uint32_t low = (ev.key >= 'A' && ev.key <= 'Z') ? (ev.key + 32u) : ev.key;
                        if (low == 'q' || ev.key == AUI_KEY_ESC) {
                            win.open = 0;
                        } else if (ev.key == AUI_KEY_LEFT) {
                            step_month(&st, -1);
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_RIGHT) {
                            step_month(&st, +1);
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_UP) {
                            step_year(&st, +1);
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_DOWN) {
                            step_year(&st, -1);
                            need_redraw = 1;
                        } else if (low == 't' || low == 'b' || ev.key == AUI_KEY_HOME) {
                            refresh_system_time(&st, 1);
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

        refresh_system_time(&st, 0);
        if (st.today_sec != last_sec || st.today_day != last_day) {
            last_sec = st.today_sec;
            last_day = st.today_day;
            need_redraw = 1;
        }

        if (win.open && need_redraw) {
            render_ui(&win, &st);
            aui_present(&win);
        }
    }

    aui_close(&win);
    return 0;
}
