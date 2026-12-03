/* Hesap Makinesi (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arctian_ui.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HDR_H         30
#define PAD           12
#define DISPLAY_H     118
#define GRID_COLS     4
#define GRID_ROWS     5
#define BTN_GAP       8
#define HIST_CAP      3
#define ENTRY_MAX     32

typedef enum {
    BTN_CLEAR_ALL = 0,
    BTN_CLEAR_ENT,
    BTN_PERCENT,
    BTN_OP,
    BTN_DIGIT,
    BTN_DOT,
    BTN_NEG,
    BTN_EQ
} btn_kind_t;

typedef struct {
    const char *label;
    btn_kind_t  kind;
    char        ch;
} calc_btn_t;

static const calc_btn_t s_buttons[GRID_ROWS][GRID_COLS] = {
    { { "C",   BTN_CLEAR_ALL, 'C' }, { "CE", BTN_CLEAR_ENT, 'E' }, { "%", BTN_PERCENT, '%' }, { "/", BTN_OP, '/' } },
    { { "7",   BTN_DIGIT,     '7' }, { "8",  BTN_DIGIT,     '8' }, { "9", BTN_DIGIT,   '9' }, { "*", BTN_OP, '*' } },
    { { "4",   BTN_DIGIT,     '4' }, { "5",  BTN_DIGIT,     '5' }, { "6", BTN_DIGIT,   '6' }, { "-", BTN_OP, '-' } },
    { { "1",   BTN_DIGIT,     '1' }, { "2",  BTN_DIGIT,     '2' }, { "3", BTN_DIGIT,   '3' }, { "+", BTN_OP, '+' } },
    { { "+/-", BTN_NEG,       'N' }, { "0",  BTN_DIGIT,     '0' }, { ".", BTN_DOT,     '.' }, { "=", BTN_EQ, '=' } }
};

typedef struct {
    char     entry[ENTRY_MAX];
    size_t   entry_len;
    int      entering;       /* 1 while typing digits into entry */
    int      error;          /* 1 on /0 or overflow */

    double   acc;
    char     pending_op;     /* '+', '-', '*', '/', or 0 */
    int      has_last_rhs;
    char     last_op;
    double   last_rhs;

    char     expr_cur[96];
    char     hist[HIST_CAP][96];
    int      hist_count;

    /* Button rects & visual press feedback */
    aui_rect_t rects[GRID_ROWS][GRID_COLS];
    int        pressed_r;
    int        pressed_c;
    uint64_t   flash_until_ms;
} calc_t;

/* ---- Formatting & History ---- */
static void fmt_num(double v, char *out, size_t cap) {
    if (isnan(v) || isinf(v)) {
        snprintf(out, cap, "Hata");
        return;
    }
    if (v > -1e-13 && v < 1e-13) v = 0.0;

    double av = (v < 0.0) ? -v : v;
    if (av != 0.0 && (av >= 1e12 || av < 1e-8)) {
        snprintf(out, cap, "%.8g", v);
        return;
    }

    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%.10f", v);
    char *dot = strchr(tmp, '.');
    if (dot) {
        char *end = tmp + strlen(tmp) - 1;
        while (end > dot && *end == '0') *end-- = '\0';
        if (end == dot) *end = '\0';
    }
    if (strcmp(tmp, "-0") == 0) {
        snprintf(out, cap, "0");
    } else {
        snprintf(out, cap, "%s", tmp);
    }
}

static void push_history(calc_t *c, const char *line) {
    if (!line || !line[0]) return;
    if (c->hist_count >= HIST_CAP) {
        for (int i = 0; i < HIST_CAP - 1; i++) {
            snprintf(c->hist[i], sizeof(c->hist[i]), "%s", c->hist[i + 1]);
        }
        c->hist_count = HIST_CAP - 1;
    }
    snprintf(c->hist[c->hist_count], sizeof(c->hist[c->hist_count]), "%s", line);
    c->hist_count++;
}

static void set_entry_double(calc_t *c, double v) {
    fmt_num(v, c->entry, sizeof(c->entry));
    c->entry_len = strlen(c->entry);
}

static double get_entry_double(const calc_t *c) {
    return strtod(c->entry, NULL);
}

static void reset_all(calc_t *c) {
    snprintf(c->entry, sizeof(c->entry), "0");
    c->entry_len = 1;
    c->entering = 0;
    c->error = 0;
    c->acc = 0.0;
    c->pending_op = 0;
    c->has_last_rhs = 0;
    c->last_op = 0;
    c->last_rhs = 0.0;
    c->expr_cur[0] = '\0';
}

static int apply_binary(double a, char op, double b, double *out) {
    double r = 0.0;
    switch (op) {
        case '+': r = a + b; break;
        case '-': r = a - b; break;
        case '*': r = a * b; break;
        case '/':
            if (b == 0.0) return -1;
            r = a / b;
            break;
        default:
            r = b;
            break;
    }
    if (isnan(r) || isinf(r)) return -1;
    *out = r;
    return 0;
}

/* ---- Calculator Actions ---- */
static void calc_digit(calc_t *c, char d) {
    if (c->error) reset_all(c);
    if (!c->entering) {
        c->entry[0] = d;
        c->entry[1] = '\0';
        c->entry_len = 1;
        c->entering = 1;
        return;
    }
    if (strcmp(c->entry, "0") == 0) {
        c->entry[0] = d;
        c->entry[1] = '\0';
        c->entry_len = 1;
        return;
    }
    if (strcmp(c->entry, "-0") == 0) {
        c->entry[0] = '-';
        c->entry[1] = d;
        c->entry[2] = '\0';
        c->entry_len = 2;
        return;
    }
    if (c->entry_len + 1 < 18) {
        c->entry[c->entry_len++] = d;
        c->entry[c->entry_len] = '\0';
    }
}

static void calc_dot(calc_t *c) {
    if (c->error) reset_all(c);
    if (!c->entering) {
        snprintf(c->entry, sizeof(c->entry), "0.");
        c->entry_len = 2;
        c->entering = 1;
        return;
    }
    if (!strchr(c->entry, '.') && c->entry_len + 1 < 18) {
        c->entry[c->entry_len++] = '.';
        c->entry[c->entry_len] = '\0';
    }
}

static void calc_backspace(calc_t *c) {
    if (c->error) {
        reset_all(c);
        return;
    }
    if (!c->entering) return;
    if (c->entry_len > 1) {
        c->entry[--c->entry_len] = '\0';
        if (strcmp(c->entry, "-") == 0) {
            snprintf(c->entry, sizeof(c->entry), "0");
            c->entry_len = 1;
            c->entering = 0;
        }
    } else {
        snprintf(c->entry, sizeof(c->entry), "0");
        c->entry_len = 1;
        c->entering = 0;
    }
}

static void calc_negate(calc_t *c) {
    if (c->error) return;
    double v = get_entry_double(c);
    if (v == 0.0 && !c->entering) return;
    if (c->entry[0] == '-') {
        memmove(c->entry, c->entry + 1, c->entry_len);
        c->entry_len--;
    } else if (c->entry_len + 1 < ENTRY_MAX) {
        memmove(c->entry + 1, c->entry, c->entry_len + 1);
        c->entry[0] = '-';
        c->entry_len++;
    }
    if (!c->entering) c->acc = -v;
}

static void calc_percent(calc_t *c) {
    if (c->error) return;
    double cur = get_entry_double(c);
    double res = (c->pending_op == '+' || c->pending_op == '-')
                 ? (c->acc * cur / 100.0)
                 : (cur / 100.0);
    set_entry_double(c, res);
    c->entering = 1;
}

static void calc_operator(calc_t *c, char op) {
    if (c->error) return;
    double cur = get_entry_double(c);
    if (c->pending_op && c->entering) {
        double res = 0.0;
        if (apply_binary(c->acc, c->pending_op, cur, &res) < 0) {
            snprintf(c->entry, sizeof(c->entry), "Sifira bolunmez");
            c->entry_len = strlen(c->entry);
            c->error = 1;
            c->pending_op = 0;
            c->expr_cur[0] = '\0';
            return;
        }
        c->acc = res;
        set_entry_double(c, res);
    } else {
        c->acc = cur;
    }
    c->pending_op = op;
    c->entering = 0;
    c->has_last_rhs = 0;

    char abuf[32];
    fmt_num(c->acc, abuf, sizeof(abuf));
    snprintf(c->expr_cur, sizeof(c->expr_cur), "%s %c", abuf, op);
}

static void calc_equals(calc_t *c) {
    if (c->error) {
        reset_all(c);
        return;
    }
    char op = c->pending_op;
    double lhs = c->acc;
    double rhs = 0.0;

    if (op) {
        rhs = get_entry_double(c);
        c->last_op = op;
        c->last_rhs = rhs;
        c->has_last_rhs = 1;
    } else if (c->has_last_rhs) {
        op = c->last_op;
        lhs = get_entry_double(c);
        rhs = c->last_rhs;
    } else {
        char a[32];
        fmt_num(get_entry_double(c), a, sizeof(a));
        snprintf(c->expr_cur, sizeof(c->expr_cur), "%s =", a);
        c->entering = 0;
        return;
    }

    double res = 0.0;
    if (apply_binary(lhs, op, rhs, &res) < 0) {
        snprintf(c->entry, sizeof(c->entry), "Sifira bolunmez");
        c->entry_len = strlen(c->entry);
        c->error = 1;
        c->pending_op = 0;
        c->expr_cur[0] = '\0';
        return;
    }

    char lbuf[24], rbuf[24], resbuf[24], hline[96];
    fmt_num(lhs, lbuf, sizeof(lbuf));
    fmt_num(rhs, rbuf, sizeof(rbuf));
    fmt_num(res, resbuf, sizeof(resbuf));
    snprintf(hline, sizeof(hline), "%s %c %s = %s", lbuf, op, rbuf, resbuf);
    push_history(c, hline);

    snprintf(c->expr_cur, sizeof(c->expr_cur), "%s %c %s =", lbuf, op, rbuf);
    c->acc = res;
    set_entry_double(c, res);
    c->pending_op = 0;
    c->entering = 0;
}

static void calc_trigger(calc_t *c, int r, int col) {
    if (r < 0 || r >= GRID_ROWS || col < 0 || col >= GRID_COLS) return;
    c->pressed_r = r;
    c->pressed_c = col;
    c->flash_until_ms = aui_now_ms() + 110ull;

    const calc_btn_t *b = &s_buttons[r][col];
    switch (b->kind) {
        case BTN_CLEAR_ALL:
            reset_all(c);
            break;
        case BTN_CLEAR_ENT:
            if (c->error) {
                reset_all(c);
            } else {
                snprintf(c->entry, sizeof(c->entry), "0");
                c->entry_len = 1;
                c->entering = 0;
            }
            break;
        case BTN_PERCENT:
            calc_percent(c);
            break;
        case BTN_OP:
            calc_operator(c, b->ch);
            break;
        case BTN_DIGIT:
            calc_digit(c, b->ch);
            break;
        case BTN_DOT:
            calc_dot(c);
            break;
        case BTN_NEG:
            calc_negate(c);
            break;
        case BTN_EQ:
            calc_equals(c);
            break;
    }
}

/* ---- Scaled Crisp 2x Bitmap Text Renderer ---- */
static void draw_text_2x_right(aui_win_t *win, int32_t right_x, int32_t y,
                               int32_t max_w, const char *s, uint32_t fg) {
    size_t len = strlen(s);
    int32_t char_w = AUI_FONT_W * 2;
    if ((int32_t)len * char_w <= max_w) {
        int32_t sx = right_x - (int32_t)len * char_w;
        for (size_t i = 0; i < len; i++) {
            const uint8_t *g = aui_glyph_for_cp((unsigned char)s[i]);
            for (int row = 0; row < AUI_FONT_H; row++) {
                uint8_t bits = g[row];
                for (int col = 0; col < AUI_FONT_W; col++) {
                    if (bits & (0x80u >> col)) {
                        aui_fill_rect(win, sx + (int32_t)i * char_w + col * 2,
                                      y + row * 2, 2, 2, fg);
                    }
                }
            }
        }
    } else {
        /* Fallback to 1x if long error or scientific text */
        int32_t cols = (int32_t)aui_utf8_cols(s);
        int32_t tw = cols * AUI_FONT_W;
        int32_t sx = right_x - tw;
        if (sx < right_x - max_w) sx = right_x - max_w;
        aui_draw_text_clipped(win, sx, y + 8, max_w, s, fg);
    }
}

/* ---- Layout & Rendering ---- */
static void compute_grid_rects(const aui_win_t *win, calc_t *c) {
    int32_t gx = PAD;
    int32_t gy = HDR_H + PAD + DISPLAY_H + PAD;
    int32_t gw = (int32_t)win->w - PAD * 2;
    int32_t gh = (int32_t)win->h - gy - PAD;
    if (gw < 160) gw = 160;
    if (gh < 160) gh = 160;

    int32_t bw = (gw - BTN_GAP * (GRID_COLS - 1)) / GRID_COLS;
    int32_t bh = (gh - BTN_GAP * (GRID_ROWS - 1)) / GRID_ROWS;

    for (int r = 0; r < GRID_ROWS; r++) {
        for (int col = 0; col < GRID_COLS; col++) {
            c->rects[r][col] = (aui_rect_t){
                gx + col * (bw + BTN_GAP),
                gy + r * (bh + BTN_GAP),
                bw,
                bh
            };
        }
    }
}

static void render_calc(aui_win_t *win, calc_t *c) {
    compute_grid_rects(win, c);
    aui_clear(win, AUI_COL_BG);

    /* Subtle top bar */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, HDR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, HDR_H - 1, (int32_t)win->w, AUI_COL_BORDER);
    aui_draw_text(win, 12, 7, "Hesap Makinesi", AUI_COL_TEXT);
    aui_fill_round_rect(win, (int32_t)win->w - 60, 6, 48, 18, 4, AUI_COL_ACCENT_BG);
    aui_draw_round_rect(win, (int32_t)win->w - 60, 6, 48, 18, 4, AUI_COL_ACCENT);
    aui_draw_text(win, (int32_t)win->w - 52, 7, "Ring3", AUI_COL_ACCENT_HI);

    /* Display panel with expression history + active expression + 2x readout */
    int32_t disp_x = PAD;
    int32_t disp_y = HDR_H + PAD;
    int32_t disp_w = (int32_t)win->w - PAD * 2;
    aui_fill_round_rect(win, disp_x, disp_y, disp_w, DISPLAY_H, 8, AUI_COL_SURFACE);
    aui_draw_round_rect(win, disp_x, disp_y, disp_w, DISPLAY_H, 8, AUI_COL_BORDER);

    int32_t inner_r = disp_x + disp_w - 12;
    int32_t max_text_w = disp_w - 24;

    /* Up to 3 history entries */
    for (int i = 0; i < HIST_CAP; i++) {
        int slot = c->hist_count - HIST_CAP + i;
        if (slot < 0) continue;
        int32_t hw = (int32_t)aui_utf8_cols(c->hist[slot]) * AUI_FONT_W;
        int32_t hx = inner_r - hw;
        if (hx < disp_x + 10) hx = disp_x + 10;
        aui_draw_text_clipped(win, hx, disp_y + 6 + i * 16, max_text_w,
                              c->hist[slot], AUI_COL_TEXT_MUTED);
    }

    /* Current pending expression */
    if (c->expr_cur[0]) {
        int32_t ew = (int32_t)aui_utf8_cols(c->expr_cur) * AUI_FONT_W;
        int32_t ex = inner_r - ew;
        if (ex < disp_x + 10) ex = disp_x + 10;
        aui_draw_text_clipped(win, ex, disp_y + 56, max_text_w,
                              c->expr_cur, AUI_COL_ACCENT_HI);
    }

    /* Main numeric readout */
    draw_text_2x_right(win, inner_r, disp_y + 78, max_text_w, c->entry,
                       c->error ? AUI_COL_RED : AUI_COL_WHITE);

    /* 4x5 Button Grid */
    uint64_t now = aui_now_ms();
    int flashing = (c->pressed_r >= 0 && now < c->flash_until_ms);

    for (int r = 0; r < GRID_ROWS; r++) {
        for (int col = 0; col < GRID_COLS; col++) {
            const calc_btn_t *b = &s_buttons[r][col];
            aui_rect_t rc = c->rects[r][col];
            int hov = aui_rect_contains(rc, win->mouse_x, win->mouse_y);
            int down = (flashing && c->pressed_r == r && c->pressed_c == col) ||
                       (hov && (win->mouse_buttons & 1));
            int is_active_op = (b->kind == BTN_OP && c->pending_op == b->ch && !c->entering);

            uint32_t bg = AUI_COL_SURFACE2;
            uint32_t bd = AUI_COL_BORDER;
            uint32_t fg = AUI_COL_TEXT;

            if (b->kind == BTN_EQ) {
                bg = down ? AUI_COL_ACCENT_HI : (hov ? 0xFF4B8DF8u : AUI_COL_ACCENT);
                bd = AUI_COL_ACCENT_HI;
                fg = AUI_COL_WHITE;
            } else if (b->kind == BTN_OP) {
                bg = down ? AUI_COL_ACCENT : (is_active_op ? AUI_COL_ACCENT_BG :
                     (hov ? AUI_COL_SURFACE3 : AUI_COL_SURFACE));
                bd = (is_active_op || hov) ? AUI_COL_ACCENT : AUI_COL_BORDER;
                fg = down ? AUI_COL_WHITE : AUI_COL_ACCENT_HI;
            } else if (b->kind == BTN_CLEAR_ALL || b->kind == BTN_CLEAR_ENT || b->kind == BTN_PERCENT) {
                bg = down ? AUI_COL_BORDER : (hov ? AUI_COL_SURFACE3 : AUI_COL_SURFACE);
                bd = hov ? AUI_COL_ACCENT_HI : AUI_COL_BORDER;
                fg = (b->kind == BTN_CLEAR_ALL) ? AUI_COL_RED :
                     ((b->kind == BTN_CLEAR_ENT) ? AUI_COL_YELLOW : AUI_COL_CYAN);
            } else {
                bg = down ? AUI_COL_SURFACE3 : (hov ? 0xFF262F3Du : AUI_COL_SURFACE2);
                bd = hov ? AUI_COL_ACCENT_HI : AUI_COL_BORDER;
            }

            aui_fill_round_rect(win, rc.x, rc.y, rc.w, rc.h, 7, bg);
            aui_draw_round_rect(win, rc.x, rc.y, rc.w, rc.h, 7, bd);

            int32_t cols = (int32_t)aui_utf8_cols(b->label);
            int32_t tx = rc.x + (rc.w - cols * AUI_FONT_W) / 2;
            int32_t ty = rc.y + (rc.h - AUI_FONT_H) / 2;
            aui_draw_text(win, tx, ty, b->label, fg);
        }
    }
}

/* ---- Keyboard Input ---- */
static void handle_key(calc_t *c, uint32_t key, uint32_t mods) {
    int ctrl = (mods & ARCTIAN_MOD_CTRL) != 0;
    uint32_t low = (key < 128u) ? (uint32_t)tolower((int)key) : key;

    if (ctrl || key == 3u || key == 22u) {
        if (low == 'c' || key == 3u) {
            aui_clip_set(c->entry, c->entry_len);
            return;
        }
        if (low == 'v' || key == 22u) {
            char buf[64];
            int n = aui_clip_get(buf, sizeof(buf) - 1);
            if (n > 0) {
                buf[n] = '\0';
                char *end = NULL;
                double v = strtod(buf, &end);
                if (end != buf) {
                    if (c->error) reset_all(c);
                    set_entry_double(c, v);
                    c->entering = 1;
                }
            }
            return;
        }
        if (ctrl) return;
    }

    if (key >= '0' && key <= '9') {
        for (int r = 1; r <= 4; r++) {
            for (int col = 0; col < 3; col++) {
                if (s_buttons[r][col].kind == BTN_DIGIT &&
                    s_buttons[r][col].ch == (char)key) {
                    calc_trigger(c, r, col);
                    return;
                }
            }
        }
        return;
    }

    switch (key) {
        case '.':
        case ',':
            calc_trigger(c, 4, 2);
            break;
        case '/':
            calc_trigger(c, 0, 3);
            break;
        case '*':
        case 'x':
        case 'X':
            calc_trigger(c, 1, 3);
            break;
        case '-':
            calc_trigger(c, 2, 3);
            break;
        case '+':
            calc_trigger(c, 3, 3);
            break;
        case '%':
            calc_trigger(c, 0, 2);
            break;
        case '=':
        case AUI_KEY_ENTER:
        case AUI_KEY_CR:
            calc_trigger(c, 4, 3);
            break;
        case AUI_KEY_BACKSPACE:
            calc_backspace(c);
            break;
        case AUI_KEY_ESC:
        case 'c':
        case 'C':
            calc_trigger(c, 0, 0);
            break;
        case AUI_KEY_DEL:
        case 'e':
        case 'E':
            calc_trigger(c, 0, 1);
            break;
        case 'n':
        case 'N':
        case '_':
            calc_trigger(c, 4, 0);
            break;
        default:
            break;
    }
}

int main(void) {
    aui_win_t win;
    if (aui_open(&win, "Hesap Makinesi (Ring-3)", 320, 440) < 0) {
        fprintf(stderr, "[calc_r3] aui_open failed\n");
        return 1;
    }

    calc_t c;
    memset(&c, 0, sizeof(c));
    c.pressed_r = -1;
    c.pressed_c = -1;
    reset_all(&c);

    render_calc(&win, &c);
    aui_present(&win);

    while (win.open) {
        arctian_gfx_event_t ev;
        int rc = aui_poll(&win, &ev, 32);
        int need_redraw = 0;

        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            compute_grid_rects(&win, &c);
                            for (int r = 0; r < GRID_ROWS; r++) {
                                for (int col = 0; col < GRID_COLS; col++) {
                                    if (aui_rect_contains(c.rects[r][col], ev.x, ev.y)) {
                                        calc_trigger(&c, r, col);
                                        break;
                                    }
                                }
                            }
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_UP:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_KEY_DOWN:
                        handle_key(&c, ev.key, ev.mods);
                        need_redraw = 1;
                        break;

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        if (c.pressed_r >= 0 && aui_now_ms() >= c.flash_until_ms) {
            c.pressed_r = -1;
            c.pressed_c = -1;
            need_redraw = 1;
        }

        if (win.open && need_redraw) {
            render_calc(&win, &c);
            aui_present(&win);
        }
    }

    aui_close(&win);
    return 0;
}
