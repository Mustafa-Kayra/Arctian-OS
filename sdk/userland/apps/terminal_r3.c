/* Terminal (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h and POSIX fork/execve/pipe.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arctian_ui.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#define TAB_BAR_H        38
#define PAD_X            12
#define PAD_Y            10
#define LINE_H           18
#define SCROLLBAR_W      6

#define MAX_TABS         6
#define MAX_LINES        512
#define HISTORY_MAX      32
#define INPUT_MAX        1024
#define MAX_ARGS         64
#define CWD_MAX          256
#define CLIP_CAP         4096

/* Sleek Arctian Terminal Palette (XRGB8888) */
#define TERM_COL_BG           0xFF090B0Eu
#define TERM_COL_TABBAR       0xFF11141Bu
#define TERM_COL_TAB_BORDER   0xFF1E2330u
#define TERM_COL_TAB_ACTIVE   0xFF1E232Eu
#define TERM_COL_TAB_INACTIVE 0xFF141821u
#define TERM_COL_TAB_HOVER    0xFF191E29u
#define TERM_COL_BADGE_ACT    0xFF1E4E8Cu
#define TERM_COL_BADGE_DIM    0xFF163560u
#define TERM_COL_CLOSE_HOV    0xFF2D3546u
#define TERM_COL_BTN_HOV      0xFF1E232Eu
#define TERM_COL_MENU_BG      0xFF161B24u
#define TERM_COL_MENU_BORDER  0xFF283142u
#define TERM_COL_MENU_HOV     0xFF232B3Au

#define TERM_COL_TEXT         0xFFE6EDF3u
#define TERM_COL_PROMPT       0xFFE6E6E6u
#define TERM_COL_DIM          0xFF8B949Eu
#define TERM_COL_MUTED        0xFF565E6Eu
#define TERM_COL_PATH         0xFF60A5FAu
#define TERM_COL_CURSOR       0xFFFFFFFFu
#define TERM_COL_SCROLL_THUMB 0xFF252B37u

typedef struct {
    uint32_t cp;
    uint32_t fg;
} term_cell_t;

typedef struct {
    term_cell_t *cells;
    size_t       len;
    size_t       cap;
} term_line_t;

typedef struct {
    /* Scrollback buffer */
    term_line_t lines[MAX_LINES];
    size_t      line_count;
    size_t      cur_col;        /* Logical insertion column on last line */
    size_t      scroll_up;      /* Visual rows scrolled up from bottom */

    /* ANSI escape sequence parser state */
    int         esc_state;      /* 0=normal, 1=ESC, 2=CSI */
    char        esc_buf[32];
    size_t      esc_len;
    uint32_t    cur_fg;
    int         bold;

    /* Interactive input line */
    char        input[INPUT_MAX];
    size_t      input_len;
    size_t      input_cursor;   /* Byte offset into input */
    char        cwd[CWD_MAX];

    /* 32-entry command history */
    char        history[HISTORY_MAX][INPUT_MAX];
    size_t      hist_count;
    int         hist_pos;       /* -1 when editing fresh line */
    char        hist_saved[INPUT_MAX];

    /* Foreground child process state */
    pid_t       child_pid;
    int         out_fd;         /* Non-blocking pipe read end */
    int         in_fd;          /* Pipe write end */
    char        child_name[64];

    /* Built-in 'wf' async install state */
    int         wf_state;       /* 0=none, 1=catalog, 2=package */
    int         wf_cancelled;
    char        wf_name[64];
    char        wf_dest[128];

    /* UTF-8 partial sequence buffer for pipe output */
    uint8_t     u8_buf[4];
    size_t      u8_len;
    size_t      u8_need;

    uint64_t    blink_epoch_ms;
} term_tab_t;

typedef struct {
    term_tab_t  tabs[MAX_TABS];
    int         tab_count;
    int         active_tab;
    int         menu_open;

    /* Hit rects computed during render */
    aui_rect_t  tab_rects[MAX_TABS];
    aui_rect_t  close_rects[MAX_TABS];
    aui_rect_t  btn_new_tab;
    aui_rect_t  btn_menu;
    aui_rect_t  menu_rect;
    aui_rect_t  menu_items[3];
} term_app_t;

/* ---- UTF-8 Helpers ---- */
static size_t utf8_prev_byte(const char *s, size_t len, size_t pos) {
    if (pos == 0 || len == 0) return 0;
    if (pos > len) pos = len;
    size_t i = pos - 1;
    while (i > 0 && (((unsigned char)s[i]) & 0xC0u) == 0x80u) i--;
    return i;
}

static size_t utf8_next_byte(const char *s, size_t len, size_t pos) {
    if (pos >= len) return len;
    size_t i = pos + 1;
    while (i < len && (((unsigned char)s[i]) & 0xC0u) == 0x80u) i++;
    return i;
}

static size_t utf8_byte_to_col(const char *s, size_t len, size_t byte_pos) {
    if (byte_pos > len) byte_pos = len;
    size_t col = 0;
    size_t i = 0;
    while (i < byte_pos) {
        i = utf8_next_byte(s, len, i);
        col++;
    }
    return col;
}

/* ---- Terminal Line Buffer ---- */
static void line_clear(term_line_t *ln) {
    ln->len = 0;
}

static int line_ensure(term_line_t *ln, size_t need) {
    if (need <= ln->cap) return 0;
    size_t ncap = ln->cap ? ln->cap : 64;
    while (ncap < need) ncap *= 2;
    term_cell_t *nb = (term_cell_t *)realloc(ln->cells, ncap * sizeof(term_cell_t));
    if (!nb) return -1;
    ln->cells = nb;
    ln->cap = ncap;
    return 0;
}

static void term_free_lines(term_tab_t *t) {
    for (size_t i = 0; i < MAX_LINES; i++) {
        free(t->lines[i].cells);
        t->lines[i].cells = NULL;
        t->lines[i].len = 0;
        t->lines[i].cap = 0;
    }
    t->line_count = 0;
}

static void term_newline(term_tab_t *t) {
    if (t->line_count >= MAX_LINES) {
        term_line_t recycled = t->lines[0];
        memmove(&t->lines[0], &t->lines[1], (MAX_LINES - 1) * sizeof(term_line_t));
        recycled.len = 0;
        t->lines[MAX_LINES - 1] = recycled;
    } else {
        t->lines[t->line_count].len = 0;
        t->line_count++;
    }
    t->cur_col = 0;
}

static void term_reset_screen(term_tab_t *t) {
    for (size_t i = 0; i < t->line_count; i++) {
        line_clear(&t->lines[i]);
    }
    t->line_count = 1;
    t->cur_col = 0;
    t->scroll_up = 0;
    t->esc_state = 0;
    t->esc_len = 0;
    t->u8_len = 0;
    t->u8_need = 0;
    t->cur_fg = TERM_COL_TEXT;
    t->bold = 0;
}

static void term_put_cell(term_tab_t *t, uint32_t cp, uint32_t fg) {
    if (t->line_count == 0) {
        t->line_count = 1;
        t->lines[0].len = 0;
    }
    term_line_t *ln = &t->lines[t->line_count - 1];
    if (t->cur_col > ln->len) {
        if (line_ensure(ln, t->cur_col + 1) < 0) return;
        for (size_t i = ln->len; i < t->cur_col; i++) {
            ln->cells[i].cp = ' ';
            ln->cells[i].fg = TERM_COL_TEXT;
        }
        ln->len = t->cur_col;
    }
    if (t->cur_col == ln->len) {
        if (line_ensure(ln, ln->len + 1) < 0) return;
        ln->len++;
    }
    ln->cells[t->cur_col].cp = cp;
    ln->cells[t->cur_col].fg = fg;
    t->cur_col++;
}

static uint32_t ansi_color_code(int code, int bright) {
    static const uint32_t norm[8] = {
        0xFF484F58u, /* 0 black/gray */
        0xFFEF4444u, /* 1 red */
        0xFF22C55Eu, /* 2 green */
        0xFFEAB308u, /* 3 yellow */
        0xFF3B82F6u, /* 4 blue */
        0xFFC084FCu, /* 5 magenta */
        0xFF06B6D4u, /* 6 cyan */
        0xFFE6EDF3u  /* 7 white */
    };
    static const uint32_t hi[8] = {
        0xFF8B949Eu,
        0xFFF87171u,
        0xFF4ADE80u,
        0xFFFACC15u,
        0xFF60A5FAu,
        0xFFD8B4FEu,
        0xFF22D3EEu,
        0xFFFFFFFFu
    };
    if (code < 0 || code > 7) return TERM_COL_TEXT;
    return bright ? hi[code] : norm[code];
}

static void term_apply_sgr(term_tab_t *t, const char *params) {
    if (!params[0]) {
        t->cur_fg = TERM_COL_TEXT;
        t->bold = 0;
        return;
    }
    const char *p = params;
    while (*p) {
        int val = 0;
        int has_digit = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10 + (*p - '0');
            has_digit = 1;
            p++;
        }
        if (!has_digit) val = 0;
        if (val == 0) {
            t->cur_fg = TERM_COL_TEXT;
            t->bold = 0;
        } else if (val == 1) {
            t->bold = 1;
        } else if (val == 22) {
            t->bold = 0;
        } else if (val == 39) {
            t->cur_fg = TERM_COL_TEXT;
        } else if (val >= 30 && val <= 37) {
            t->cur_fg = ansi_color_code(val - 30, t->bold);
        } else if (val >= 90 && val <= 97) {
            t->cur_fg = ansi_color_code(val - 90, 1);
        }
        if (*p == ';') p++;
        else if (*p) p++;
    }
}

static void term_handle_csi(term_tab_t *t, char final_ch) {
    t->esc_buf[t->esc_len] = '\0';
    if (final_ch == 'm') {
        term_apply_sgr(t, t->esc_buf);
    } else if (final_ch == 'J') {
        int mode = atoi(t->esc_buf);
        if (mode == 2 || mode == 3) {
            term_reset_screen(t);
        }
    } else if (final_ch == 'K') {
        if (t->line_count > 0) {
            term_line_t *ln = &t->lines[t->line_count - 1];
            if (t->cur_col < ln->len) ln->len = t->cur_col;
        }
    } else if (final_ch == 'H' || final_ch == 'f') {
        if (t->esc_len == 0) {
            t->cur_col = 0;
        }
    }
}

static void term_emit_cp(term_tab_t *t, uint32_t cp, uint32_t fg) {
    if (t->esc_state == 1) {
        if (cp == '[') {
            t->esc_state = 2;
            t->esc_len = 0;
        } else {
            t->esc_state = 0;
        }
        return;
    }
    if (t->esc_state == 2) {
        if (cp >= 0x40u && cp <= 0x7Eu) {
            term_handle_csi(t, (char)cp);
            t->esc_state = 0;
        } else if (t->esc_len + 1 < sizeof(t->esc_buf) && cp < 0x80u) {
            t->esc_buf[t->esc_len++] = (char)cp;
        } else if (cp >= 0x80u) {
            t->esc_state = 0;
        }
        return;
    }

    if (cp == 0x1Bu) {
        t->esc_state = 1;
        return;
    }
    if (cp == '\r') {
        t->cur_col = 0;
        return;
    }
    if (cp == '\n') {
        term_newline(t);
        t->scroll_up = 0;
        return;
    }
    if (cp == '\b' || cp == 0x7Fu) {
        if (t->cur_col > 0) {
            t->cur_col--;
            if (t->line_count > 0) {
                term_line_t *ln = &t->lines[t->line_count - 1];
                if (t->cur_col + 1 == ln->len) ln->len--;
            }
        }
        return;
    }
    if (cp == '\t') {
        size_t next = (t->cur_col + 4u) & ~3u;
        while (t->cur_col < next) {
            term_put_cell(t, ' ', fg);
        }
        return;
    }
    if (cp < 0x20u) return;

    term_put_cell(t, cp, fg);
    t->scroll_up = 0;
}

static void term_write_utf8_col(term_tab_t *t, const char *s, uint32_t fg) {
    if (!s) return;
    const char *p = s;
    while (*p) {
        uint32_t cp = aui_utf8_decode(&p);
        term_emit_cp(t, cp, fg);
    }
}

static void term_write_bytes(term_tab_t *t, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t b = data[i];
        if (t->u8_need > 0) {
            if ((b & 0xC0u) == 0x80u) {
                t->u8_buf[t->u8_len++] = b;
                if (t->u8_len == t->u8_need) {
                    uint32_t cp = 0xFFFDu;
                    if (t->u8_need == 2) {
                        cp = ((uint32_t)(t->u8_buf[0] & 0x1Fu) << 6) | (t->u8_buf[1] & 0x3Fu);
                    } else if (t->u8_need == 3) {
                        cp = ((uint32_t)(t->u8_buf[0] & 0x0Fu) << 12) |
                             ((uint32_t)(t->u8_buf[1] & 0x3Fu) << 6) |
                             (t->u8_buf[2] & 0x3Fu);
                    } else if (t->u8_need == 4) {
                        cp = ((uint32_t)(t->u8_buf[0] & 0x07u) << 18) |
                             ((uint32_t)(t->u8_buf[1] & 0x3Fu) << 12) |
                             ((uint32_t)(t->u8_buf[2] & 0x3Fu) << 6) |
                             (t->u8_buf[3] & 0x3Fu);
                    }
                    t->u8_len = 0;
                    t->u8_need = 0;
                    term_emit_cp(t, cp, t->cur_fg);
                }
                continue;
            } else {
                t->u8_len = 0;
                t->u8_need = 0;
            }
        }

        if (b < 0x80u) {
            term_emit_cp(t, b, t->cur_fg);
        } else if ((b & 0xE0u) == 0xC0u) {
            t->u8_buf[0] = b;
            t->u8_len = 1;
            t->u8_need = 2;
        } else if ((b & 0xF0u) == 0xE0u) {
            t->u8_buf[0] = b;
            t->u8_len = 1;
            t->u8_need = 3;
        } else if ((b & 0xF8u) == 0xF0u) {
            t->u8_buf[0] = b;
            t->u8_len = 1;
            t->u8_need = 4;
        } else {
            term_emit_cp(t, 0xFFFDu, t->cur_fg);
        }
    }
}

static void term_printf(term_tab_t *t, uint32_t fg, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    term_write_utf8_col(t, buf, fg);
}

static void term_refresh_cwd(term_tab_t *t) {
    if (!getcwd(t->cwd, sizeof(t->cwd))) {
        snprintf(t->cwd, sizeof(t->cwd), "/");
    }
}

static void term_emit_prompt(term_tab_t *t) {
    if (t->line_count > 0 && t->lines[t->line_count - 1].len > 0) {
        term_newline(t);
    }
    term_write_utf8_col(t, "arctian", TERM_COL_PROMPT);
    if (t->cwd[0] && strcmp(t->cwd, "/") != 0) {
        term_write_utf8_col(t, " ", TERM_COL_PROMPT);
        term_write_utf8_col(t, t->cwd, TERM_COL_PATH);
    }
    term_write_utf8_col(t, "> ", TERM_COL_PROMPT);
}

static void term_print_banner(term_tab_t *t) {
    term_write_utf8_col(t, "Arctian Terminal\n", TERM_COL_PROMPT);
    term_write_utf8_col(t, "Tum sistem terminalden yonetilir. Komutlar icin: help\n\n", TERM_COL_DIM);
}

/* ---- Tab Management ---- */
static void tab_init(term_tab_t *t, const char *initial_cwd) {
    memset(t, 0, sizeof(*t));
    t->cur_fg = TERM_COL_TEXT;
    t->hist_pos = -1;
    t->child_pid = -1;
    t->out_fd = -1;
    t->in_fd = -1;
    t->blink_epoch_ms = aui_now_ms();
    t->line_count = 1;

    if (initial_cwd && initial_cwd[0]) {
        snprintf(t->cwd, sizeof(t->cwd), "%s", initial_cwd);
    } else {
        term_refresh_cwd(t);
    }
    if (chdir(t->cwd) < 0) {
        snprintf(t->cwd, sizeof(t->cwd), "/");
        if (chdir("/") < 0) { /* ignore */ }
    }

    term_print_banner(t);
    term_emit_prompt(t);
}

static void tab_destroy(term_tab_t *t) {
    if (t->child_pid > 0) {
        (void)kill(-t->child_pid, SIGTERM);
        (void)kill(t->child_pid, SIGTERM);
        waitpid(t->child_pid, NULL, WNOHANG);
        t->child_pid = -1;
    }
    if (t->out_fd >= 0) {
        close(t->out_fd);
        t->out_fd = -1;
    }
    if (t->in_fd >= 0) {
        close(t->in_fd);
        t->in_fd = -1;
    }
    term_free_lines(t);
}

static void tab_activate(term_app_t *app, int idx) {
    if (idx < 0 || idx >= app->tab_count) return;
    app->active_tab = idx;
    term_tab_t *t = &app->tabs[idx];
    if (t->cwd[0] && chdir(t->cwd) < 0) {
        /* keep stored cwd */
    }
    t->blink_epoch_ms = aui_now_ms();
}

static int tab_open(term_app_t *app) {
    if (app->tab_count >= MAX_TABS) return -1;
    int idx = app->tab_count++;
    tab_init(&app->tabs[idx], "/");
    tab_activate(app, idx);
    return idx;
}

static void tab_close(term_app_t *app, int idx) {
    if (idx < 0 || idx >= app->tab_count) return;
    if (app->tab_count <= 1) {
        term_tab_t *t = &app->tabs[0];
        term_reset_screen(t);
        if (t->child_pid <= 0) term_emit_prompt(t);
        return;
    }
    tab_destroy(&app->tabs[idx]);
    for (int i = idx; i < app->tab_count - 1; i++) {
        app->tabs[i] = app->tabs[i + 1];
    }
    app->tab_count--;
    memset(&app->tabs[app->tab_count], 0, sizeof(term_tab_t));
    if (app->active_tab >= app->tab_count) {
        app->active_tab = app->tab_count - 1;
    } else if (app->active_tab > idx) {
        app->active_tab--;
    }
    tab_activate(app, app->active_tab);
}

/* ---- Layout & Visual Wrapping ---- */
typedef struct {
    int32_t grid_x;
    int32_t grid_y;
    int32_t grid_w;
    int32_t grid_h;
    size_t  vis_cols;
    size_t  vis_rows;
} term_layout_t;

static term_layout_t compute_layout(const aui_win_t *win) {
    term_layout_t L;
    L.grid_x = PAD_X;
    L.grid_y = TAB_BAR_H + PAD_Y;
    L.grid_w = (int32_t)win->w - PAD_X * 2 - SCROLLBAR_W - 4;
    L.grid_h = (int32_t)win->h - TAB_BAR_H - PAD_Y * 2;
    if (L.grid_w < AUI_FONT_W * 10) L.grid_w = AUI_FONT_W * 10;
    if (L.grid_h < LINE_H * 4) L.grid_h = LINE_H * 4;
    L.vis_cols = (size_t)(L.grid_w / AUI_FONT_W);
    L.vis_rows = (size_t)(L.grid_h / LINE_H);
    if (L.vis_cols < 8) L.vis_cols = 8;
    if (L.vis_rows < 2) L.vis_rows = 2;
    return L;
}

static size_t line_visual_rows(size_t cell_len, size_t vis_cols) {
    if (cell_len == 0) return 1;
    return (cell_len + vis_cols - 1u) / vis_cols;
}

static size_t term_total_visual_rows(const term_tab_t *t, size_t vis_cols, size_t extra_input_cols) {
    size_t total = 0;
    for (size_t i = 0; i < t->line_count; i++) {
        size_t len = t->lines[i].len;
        if (i + 1 == t->line_count && t->child_pid <= 0) {
            len += extra_input_cols;
        }
        total += line_visual_rows(len, vis_cols);
    }
    return total ? total : 1;
}

static size_t term_max_scroll(const term_tab_t *t, const term_layout_t *L) {
    size_t in_cols = (t->child_pid <= 0) ? aui_utf8_cols(t->input) : 0;
    size_t total = term_total_visual_rows(t, L->vis_cols, in_cols);
    return (total > L->vis_rows) ? (total - L->vis_rows) : 0;
}

/* ---- History & Line Editing ---- */
static void copy_cstr(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strnlen(src, cap - 1);
    if (n > 0) memmove(dst, src, n);
    dst[n] = '\0';
}

static void history_push(term_tab_t *t, const char *cmd) {
    if (!cmd || !cmd[0]) return;
    if (t->hist_count > 0 && strcmp(t->history[t->hist_count - 1], cmd) == 0) {
        return;
    }
    if (t->hist_count >= HISTORY_MAX) {
        memmove(&t->history[0], &t->history[1], (HISTORY_MAX - 1) * INPUT_MAX);
        t->hist_count = HISTORY_MAX - 1;
    }
    copy_cstr(t->history[t->hist_count], INPUT_MAX, cmd);
    t->hist_count++;
}

static void input_set_str(term_tab_t *t, const char *s) {
    copy_cstr(t->input, INPUT_MAX, s);
    t->input_len = strlen(t->input);
    t->input_cursor = t->input_len;
}

static void input_insert(term_tab_t *t, const char *data, size_t dlen) {
    if (!data || dlen == 0) return;
    if (t->input_len + dlen >= INPUT_MAX) {
        dlen = (INPUT_MAX - 1 > t->input_len) ? (INPUT_MAX - 1 - t->input_len) : 0;
        if (dlen == 0) return;
    }
    if (t->input_cursor < t->input_len) {
        memmove(t->input + t->input_cursor + dlen,
                t->input + t->input_cursor,
                t->input_len - t->input_cursor);
    }
    memcpy(t->input + t->input_cursor, data, dlen);
    t->input_len += dlen;
    t->input_cursor += dlen;
    t->input[t->input_len] = '\0';
}

/* ---- Path Resolution & External Execution ---- */
static int file_exists_regular(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : 0;
}

static int resolve_binary_direct(const char *cmd, char *out, size_t cap) {
    if (!cmd || !cmd[0]) return 0;
    if (strchr(cmd, '/')) {
        if (file_exists_regular(cmd)) {
            snprintf(out, cap, "%s", cmd);
            return 1;
        }
        snprintf(out, cap, "%s.wlf", cmd);
        if (file_exists_regular(out)) return 1;
        snprintf(out, cap, "%s.elf", cmd);
        if (file_exists_regular(out)) return 1;
        return 0;
    }

    static const char *const dirs[] = { "/apps/", "/", "/bin/", "/usr/bin/" };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(out, cap, "%s%s", dirs[i], cmd);
        if (file_exists_regular(out)) return 1;
        snprintf(out, cap, "%s%s.wlf", dirs[i], cmd);
        if (file_exists_regular(out)) return 1;
        snprintf(out, cap, "%s%s.elf", dirs[i], cmd);
        if (file_exists_regular(out)) return 1;
    }
    return 0;
}

static int resolve_binary(const char *cmd, char *out, size_t cap) {
    if (resolve_binary_direct(cmd, out, cap)) return 1;
    if (!cmd || strchr(cmd, '/')) return 0;

    static const struct {
        const char *alias;
        const char *target;
    } cmd_aliases[] = {
        { "python3", "python" },
        { "kilo",    "nano"   },
        { "curl",    "fetch"  },
        { "wget",    "fetch"  },
    };
    for (size_t i = 0; i < sizeof(cmd_aliases) / sizeof(cmd_aliases[0]); i++) {
        if (strcmp(cmd, cmd_aliases[i].alias) == 0) {
            return resolve_binary_direct(cmd_aliases[i].target, out, cap);
        }
    }
    return 0;
}

static int find_busybox(char *out, size_t cap) {
    static const char *const cands[] = {
        "/apps/busybox.wlf", "/busybox.elf", "/bin/busybox.elf", "/usr/bin/busybox.elf",
        "/busybox", "/bin/busybox", "/usr/bin/busybox"
    };
    for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
        if (file_exists_regular(cands[i])) {
            snprintf(out, cap, "%s", cands[i]);
            return 1;
        }
    }
    return 0;
}

static int has_shell_metachars(const char *s) {
    int in_sq = 0, in_dq = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '\\' && !in_sq && p[1]) {
            p++;
            continue;
        }
        if (*p == '\'' && !in_dq) in_sq = !in_sq;
        else if (*p == '"' && !in_sq) in_dq = !in_dq;
        else if (!in_sq && !in_dq) {
            if (*p == '|' || *p == '>' || *p == '<' || *p == ';' || *p == '&') {
                return 1;
            }
        }
    }
    return 0;
}

static int tokenize_cmd(char *buf, char *argv[MAX_ARGS]) {
    int argc = 0;
    char *p = buf;
    while (*p && argc < MAX_ARGS - 1) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;

        char *dst = p;
        char *start = dst;
        int sq = 0, dq = 0;
        while (*p) {
            if (!sq && !dq && (*p == ' ' || *p == '\t')) {
                p++;
                break;
            }
            if (*p == '\'' && !dq) {
                sq = !sq;
                p++;
            } else if (*p == '"' && !sq) {
                dq = !dq;
                p++;
            } else if (*p == '\\' && !sq && p[1]) {
                p++;
                *dst++ = *p++;
            } else {
                *dst++ = *p++;
            }
        }
        *dst = '\0';
        argv[argc++] = start;
    }
    argv[argc] = NULL;
    return argc;
}

static void spawn_external(term_tab_t *t, aui_win_t *win, const char *path,
                           char *const argv[], const char *label) {
    int out_p[2];
    int in_p[2];
    if (pipe(out_p) < 0) {
        term_printf(t, AUI_COL_RED, "pipe hatasi: %s\n", strerror(errno));
        return;
    }
    if (pipe(in_p) < 0) {
        close(out_p[0]);
        close(out_p[1]);
        term_printf(t, AUI_COL_RED, "pipe hatasi: %s\n", strerror(errno));
        return;
    }

    int fl = fcntl(out_p[0], F_GETFL, 0);
    if (fl >= 0) fcntl(out_p[0], F_SETFL, fl | O_NONBLOCK);

    pid_t pid = fork();
    if (pid < 0) {
        close(out_p[0]);
        close(out_p[1]);
        close(in_p[0]);
        close(in_p[1]);
        term_printf(t, AUI_COL_RED, "fork hatasi: %s\n", strerror(errno));
        return;
    }

    if (pid == 0) {
        (void)setpgid(0, 0);
        if (t->cwd[0] && chdir(t->cwd) < 0) {
            /* keep inherited cwd if unavailable */
        }
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        dup2(out_p[1], STDERR_FILENO);

        close(in_p[0]);
        close(in_p[1]);
        close(out_p[0]);
        close(out_p[1]);
        if (win->fd >= 0) close(win->fd);

        execve(path, argv, environ);
        fprintf(stderr, "execve('%s'): %s\n", path, strerror(errno));
        _exit(127);
    }

    (void)setpgid(pid, pid);
    close(out_p[1]);
    close(in_p[0]);
    t->child_pid = pid;
    t->out_fd = out_p[0];
    t->in_fd = in_p[1];
    t->u8_len = 0;
    t->u8_need = 0;
    snprintf(t->child_name, sizeof(t->child_name), "%s", label ? label : path);
}

/* ---- Built-in Commands ---- */
static void cmd_help(term_tab_t *t) {
    term_write_utf8_col(t, "Arctian Terminal\n", TERM_COL_PATH);
    term_write_utf8_col(t, "Dahili komutlar:\n", TERM_COL_TEXT);
    term_write_utf8_col(t, "  help             Bu yardim mesajini goster\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  cd [dizin]       Calisma dizinini degistir\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  pwd              Gecerli dizini yazdir\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  ls [-l] [yol]    Dizin icerigini listele\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  cat <dosya...>   Dosya icerigini yazdir\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  uname [-a]       Sistem bilgisini goster\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  echo [...]       Metin yazdir\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  wf <komut>       Paket yonetimi (list, install, remove)\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  clear            Ekrani temizle (Ctrl+L)\n", TERM_COL_DIM);
    term_write_utf8_col(t, "  exit             Sekmeyi/terminali kapat\n", TERM_COL_DIM);
    term_write_utf8_col(t, "Harici uygulamalar: /apps/*.wlf (python, lua, sqlite3, make, nano, fetch, tcc, busybox)\n", AUI_COL_CYAN);
    term_write_utf8_col(t, "Kisayollar: Ctrl+T yeni sekme, Ctrl+W kapat, Ctrl+Tab gecis, Ctrl+C/L/V\n", TERM_COL_MUTED);
}

static void cmd_ls(term_tab_t *t, int argc, char *argv[]) {
    int long_fmt = 0;
    int show_all = 0;
    const char *target = ".";
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-') {
            for (const char *f = argv[i] + 1; *f; f++) {
                if (*f == 'l') long_fmt = 1;
                else if (*f == 'a') show_all = 1;
            }
        } else {
            target = argv[i];
        }
    }

    DIR *d = opendir(target);
    if (!d) {
        term_printf(t, AUI_COL_RED, "ls: '%s': %s\n", target, strerror(errno));
        return;
    }

    struct dirent *de;
    int col_idx = 0;
    while ((de = readdir(d)) != NULL) {
        if (!show_all && de->d_name[0] == '.') continue;
        char full[512];
        if (strcmp(target, "/") == 0) {
            snprintf(full, sizeof(full), "/%s", de->d_name);
        } else {
            snprintf(full, sizeof(full), "%s/%s", target, de->d_name);
        }

        struct stat st;
        int have_st = (stat(full, &st) == 0);
        int is_dir = have_st ? S_ISDIR(st.st_mode) : (de->d_type == DT_DIR);
        size_t nlen = strlen(de->d_name);
        int is_elf = (!is_dir && nlen > 4 &&
                      (strcmp(de->d_name + nlen - 4, ".elf") == 0 ||
                       strcmp(de->d_name + nlen - 4, ".wlf") == 0));
        uint32_t col = is_dir ? TERM_COL_PATH : (is_elf ? AUI_COL_GREEN : TERM_COL_TEXT);

        if (long_fmt) {
            unsigned long long sz = have_st ? (unsigned long long)st.st_size : 0ull;
            term_printf(t, TERM_COL_DIM, "%c %9llu  ", is_dir ? 'd' : '-', sz);
            term_write_utf8_col(t, de->d_name, col);
            if (is_dir) term_write_utf8_col(t, "/", TERM_COL_DIM);
            term_write_utf8_col(t, "\n", TERM_COL_TEXT);
        } else {
            term_write_utf8_col(t, de->d_name, col);
            if (is_dir) term_write_utf8_col(t, "/", TERM_COL_DIM);
            col_idx++;
            if (col_idx % 4 == 0) {
                term_write_utf8_col(t, "\n", TERM_COL_TEXT);
            } else {
                size_t pad = 18;
                size_t disp = aui_utf8_cols(de->d_name) + (is_dir ? 1u : 0u);
                size_t sp = (disp < pad) ? (pad - disp) : 2u;
                for (size_t s = 0; s < sp; s++) {
                    term_write_utf8_col(t, " ", TERM_COL_TEXT);
                }
            }
        }
    }
    if (!long_fmt && (col_idx % 4) != 0) {
        term_write_utf8_col(t, "\n", TERM_COL_TEXT);
    }
    closedir(d);
}

static void cmd_cat(term_tab_t *t, int argc, char *argv[]) {
    if (argc < 2) {
        term_write_utf8_col(t, "cat: dosya adi belirtin\n", AUI_COL_YELLOW);
        return;
    }
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            term_printf(t, AUI_COL_RED, "cat: '%s': %s\n", argv[i], strerror(errno));
            continue;
        }
        uint8_t buf[512];
        t->u8_len = 0;
        t->u8_need = 0;
        t->cur_fg = TERM_COL_TEXT;
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n <= 0) break;
            term_write_bytes(t, buf, (size_t)n);
        }
        close(fd);
    }
    if (t->line_count > 0 && t->cur_col > 0) {
        term_newline(t);
    }
}

static void cmd_uname(term_tab_t *t, int argc, char *argv[]) {
    struct utsname u;
    memset(&u, 0, sizeof(u));
    if (uname(&u) < 0) {
        snprintf(u.sysname, sizeof(u.sysname), "ArctianOS");
        snprintf(u.machine, sizeof(u.machine), "x86_64");
    }
    int all = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-a") == 0) all = 1;
    }
    if (all) {
        term_printf(t, TERM_COL_TEXT, "%s %s %s %s %s\n",
                    u.sysname[0] ? u.sysname : "ArctianOS",
                    u.nodename[0] ? u.nodename : "arctian",
                    u.release[0] ? u.release : "1.0",
                    u.version[0] ? u.version : "Ring-3",
                    u.machine[0] ? u.machine : "x86_64");
    } else {
        term_printf(t, TERM_COL_TEXT, "%s\n", u.sysname[0] ? u.sysname : "ArctianOS");
    }
}

/* ---- Built-in Package Manager: wf ---- */
#define WF_NONE          0
#define WF_PHASE_CATALOG 1
#define WF_PHASE_PKG     2
#define WF_CATALOG_URL \
    "https://github.com/withermen/Arctian-OS/releases/download/apps-v1/catalog.txt"
#define WF_APPS_BASE_URL \
    "https://github.com/withermen/Arctian-OS/releases/download/apps-v1"
#define WF_CATALOG_TMP   "/tmp/wf_catalog.txt"

static int wf_ends_with_ci(const char *s, const char *suf) {
    size_t sl = strlen(s);
    size_t fl = strlen(suf);
    if (sl < fl) return 0;
    for (size_t i = 0; i < fl; i++) {
        if (tolower((unsigned char)s[sl - fl + i]) != tolower((unsigned char)suf[i])) {
            return 0;
        }
    }
    return 1;
}

static int wf_is_url(const char *s) {
    return strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0;
}

static int wf_sanitize_name(const char *raw, char *out, size_t cap) {
    if (!raw || !raw[0] || strchr(raw, '/') || strstr(raw, "..")) return -1;
    size_t len = strlen(raw);
    if (len > 4 && wf_ends_with_ci(raw, ".wlf")) {
        len -= 4;
    }
    if (len == 0 || len >= cap) return -1;
    memcpy(out, raw, len);
    out[len] = '\0';
    return 0;
}

static int wf_url_to_dest(const char *url, char *dest, size_t cap) {
    const char *p = strstr(url, "://");
    if (!p) return -1;
    p += 3;
    const char *slash = strrchr(p, '/');
    if (!slash || !slash[1]) return -1;
    const char *base = slash + 1;
    size_t blen = strcspn(base, "?#");
    if (blen == 0 || blen >= 64) return -1;
    char clean[64];
    memcpy(clean, base, blen);
    clean[blen] = '\0';
    if (strchr(clean, '/') || strstr(clean, "..")) return -1;
    if (wf_ends_with_ci(clean, ".wlf")) {
        snprintf(dest, cap, "/apps/%s", clean);
    } else {
        snprintf(dest, cap, "/apps/%s.wlf", clean);
    }
    return 0;
}

static int wf_parse_catalog(const char *cat_path, const char *name,
                            char *url_out, size_t url_cap) {
    int fd = open(cat_path, O_RDONLY);
    if (fd < 0) return -1;

    char *buf = (char *)malloc(65536);
    if (!buf) {
        close(fd);
        return -1;
    }
    size_t total = 0;
    while (total + 1 < 65536) {
        ssize_t n = read(fd, buf + total, 65535 - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    close(fd);
    buf[total] = '\0';

    int found = 0;
    int in_dsf = 0;
    int match_dsf = 0;
    size_t i = 0;
    while (i < total && !found) {
        size_t s = i;
        while (i < total && buf[i] != '\n' && buf[i] != '\r') i++;
        size_t e = i;
        while (i < total && (buf[i] == '\n' || buf[i] == '\r')) i++;

        while (s < e && (buf[s] == ' ' || buf[s] == '\t')) s++;
        while (e > s && (buf[e - 1] == ' ' || buf[e - 1] == '\t')) e--;
        if (e <= s || buf[s] == '#') continue;

        if (e - s == 4 && memcmp(buf + s, "@app", 4) == 0) {
            in_dsf = 1;
            match_dsf = 0;
            continue;
        }

        const char *eq = (const char *)memchr(buf + s, '=', e - s);
        if (!eq) continue;
        size_t ks = s, ke = (size_t)(eq - buf);
        while (ke > ks && (buf[ke - 1] == ' ' || buf[ke - 1] == '\t')) ke--;
        size_t vs = (size_t)(eq - buf) + 1, ve = e;
        while (vs < ve && (buf[vs] == ' ' || buf[vs] == '\t')) vs++;
        size_t kl = ke - ks;
        size_t vl = ve - vs;

        if (in_dsf) {
            if (kl == 2 && memcmp(buf + ks, "id", 2) == 0) {
                match_dsf = (vl == strlen(name) && memcmp(buf + vs, name, vl) == 0);
            } else if (match_dsf && kl == 7 && memcmp(buf + ks, "package", 7) == 0) {
                if (vl > 0 && vl < url_cap) {
                    memcpy(url_out, buf + vs, vl);
                    url_out[vl] = '\0';
                    found = 1;
                }
            }
            continue;
        }

        if (kl == strlen(name) && memcmp(buf + ks, name, kl) == 0) {
            if (vl > 0 && vl < url_cap) {
                memcpy(url_out, buf + vs, vl);
                url_out[vl] = '\0';
                found = 1;
            }
        }
    }

    free(buf);
    return found ? 0 : -1;
}

static void wf_start_fetch(term_tab_t *t, aui_win_t *win,
                           const char *url, const char *dest, const char *label) {
    char *f_argv[5];
    f_argv[0] = "fetch";
    f_argv[1] = "-o";
    f_argv[2] = (char *)dest;
    f_argv[3] = (char *)url;
    f_argv[4] = NULL;
    spawn_external(t, win, "/apps/fetch.wlf", f_argv, label);
}

static void wf_verify_installed(term_tab_t *t, const char *dest) {
    struct stat st;
    if (stat(dest, &st) != 0) {
        term_printf(t, AUI_COL_RED, "[wf] Dosya olusturulamadi: %s\n", dest);
        return;
    }
    int fd = open(dest, O_RDONLY);
    uint8_t mag[4] = { 0, 0, 0, 0 };
    ssize_t rn = (fd >= 0) ? read(fd, mag, sizeof(mag)) : 0;
    if (fd >= 0) close(fd);
    if (rn == 4 && mag[0] == 'W' && mag[1] == 'L' && mag[2] == 'F' && mag[3] == '1') {
        term_printf(t, AUI_COL_GREEN, "[wf] Kuruldu: %s (%llu bayt)\n",
                    dest, (unsigned long long)st.st_size);
    } else {
        term_printf(t, AUI_COL_YELLOW,
                    "[wf] Uyari: %s indirildi (%llu bayt) ancak WLF1 imzasi dogrulanamadi\n",
                    dest, (unsigned long long)st.st_size);
    }
}

static void cmd_wf(term_tab_t *t, aui_win_t *win, int argc, char *argv[]) {
    if (argc < 2) {
        term_write_utf8_col(t, "Kullanim:\n", TERM_COL_TEXT);
        term_write_utf8_col(t, "  wf list\n", TERM_COL_DIM);
        term_write_utf8_col(t, "  wf install <ad|url>\n", TERM_COL_DIM);
        term_write_utf8_col(t, "  wf remove <ad>\n", TERM_COL_DIM);
        return;
    }

    const char *sub = argv[1];
    if (strcmp(sub, "list") == 0) {
        DIR *d = opendir("/apps");
        if (!d) {
            term_printf(t, AUI_COL_RED, "wf list: /apps acilamadi: %s\n", strerror(errno));
            return;
        }
        int count = 0;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            if (!wf_ends_with_ci(de->d_name, ".wlf")) continue;
            char full[320];
            snprintf(full, sizeof(full), "/apps/%s", de->d_name);
            struct stat st;
            unsigned long long sz = (stat(full, &st) == 0) ? (unsigned long long)st.st_size : 0ull;
            term_printf(t, AUI_COL_GREEN, "  %-24s", de->d_name);
            term_printf(t, TERM_COL_DIM, " %10llu bayt\n", sz);
            count++;
        }
        closedir(d);
        if (count == 0) {
            term_write_utf8_col(t, "(kurulu .wlf uygulamasi yok)\n", TERM_COL_DIM);
        } else {
            term_printf(t, TERM_COL_DIM, "Toplam %d uygulama (/apps/)\n", count);
        }
        return;
    }

    if (strcmp(sub, "remove") == 0) {
        if (argc < 3 || !argv[2][0]) {
            term_write_utf8_col(t, "wf remove: uygulama adi belirtin\n", AUI_COL_YELLOW);
            return;
        }
        char name[64];
        if (wf_sanitize_name(argv[2], name, sizeof(name)) != 0) {
            term_printf(t, AUI_COL_RED, "wf remove: gecersiz uygulama adi: %s\n", argv[2]);
            return;
        }
        char path[128];
        snprintf(path, sizeof(path), "/apps/%s.wlf", name);
        if (unlink(path) == 0) {
            term_printf(t, AUI_COL_GREEN, "[wf] Kaldirildi: %s\n", path);
        } else if (errno == EPERM) {
            term_write_utf8_col(t, "Sistem uygulamasi silinemez (korumali)\n", AUI_COL_RED);
        } else if (errno == ENOENT) {
            term_printf(t, AUI_COL_YELLOW, "[wf] Bulunamadi: %s\n", path);
        } else {
            term_printf(t, AUI_COL_RED, "wf remove hatasi (%s): %s\n", path, strerror(errno));
        }
        return;
    }

    if (strcmp(sub, "install") == 0) {
        if (argc < 3 || !argv[2][0]) {
            term_write_utf8_col(t, "wf install: uygulama adi veya URL belirtin\n", AUI_COL_YELLOW);
            return;
        }
        if (!file_exists_regular("/apps/fetch.wlf")) {
            term_write_utf8_col(t, "wf install: /apps/fetch.wlf bulunamadi\n", AUI_COL_RED);
            return;
        }
        mkdir("/apps", 0755);
        mkdir("/tmp", 0755);

        const char *target = argv[2];
        t->wf_cancelled = 0;
        if (wf_is_url(target)) {
            if (wf_url_to_dest(target, t->wf_dest, sizeof(t->wf_dest)) != 0) {
                term_printf(t, AUI_COL_RED, "wf install: gecersiz URL: %s\n", target);
                return;
            }
            t->wf_name[0] = '\0';
            t->wf_state = WF_PHASE_PKG;
            term_printf(t, AUI_COL_CYAN, "[wf] Indiriliyor: %s -> %s\n", target, t->wf_dest);
            wf_start_fetch(t, win, target, t->wf_dest, "wf-fetch");
            if (t->child_pid <= 0) t->wf_state = WF_NONE;
            return;
        }

        char clean_name[64];
        if (wf_sanitize_name(target, clean_name, sizeof(clean_name)) != 0) {
            term_printf(t, AUI_COL_RED, "wf install: gecersiz uygulama adi: %s\n", target);
            return;
        }
        copy_cstr(t->wf_name, sizeof(t->wf_name), clean_name);
        snprintf(t->wf_dest, sizeof(t->wf_dest), "/apps/%s.wlf", clean_name);
        t->wf_state = WF_PHASE_CATALOG;
        unlink(WF_CATALOG_TMP);
        term_printf(t, AUI_COL_CYAN, "[wf] Katalog aliniyor (%s)...\n", t->wf_name);
        wf_start_fetch(t, win, WF_CATALOG_URL, WF_CATALOG_TMP, "wf-catalog");
        if (t->child_pid <= 0) t->wf_state = WF_NONE;
        return;
    }

    term_printf(t, AUI_COL_YELLOW, "wf: bilinmeyen alt komut '%s' (list | install | remove)\n", sub);
}

static void execute_command_line(term_app_t *app, int tab_idx, aui_win_t *win, const char *raw) {
    term_tab_t *t = &app->tabs[tab_idx];
    if (t->cwd[0] && chdir(t->cwd) < 0) {
        /* keep stored cwd */
    }

    char trimmed[INPUT_MAX];
    snprintf(trimmed, sizeof(trimmed), "%s", raw ? raw : "");
    size_t len = strlen(trimmed);
    while (len > 0 && (trimmed[len - 1] == ' ' || trimmed[len - 1] == '\t')) {
        trimmed[--len] = '\0';
    }
    const char *start = trimmed;
    while (*start == ' ' || *start == '\t') start++;

    if (!*start) {
        term_emit_prompt(t);
        return;
    }

    history_push(t, start);

    /* Shell metacharacters (|, >, <, ;, &&) -> delegate to busybox sh -c */
    if (has_shell_metachars(start)) {
        char bb[128];
        if (find_busybox(bb, sizeof(bb))) {
            char *sh_argv[5];
            sh_argv[0] = "busybox";
            sh_argv[1] = "sh";
            sh_argv[2] = "-c";
            sh_argv[3] = (char *)start;
            sh_argv[4] = NULL;
            spawn_external(t, win, bb, sh_argv, "sh");
            if (t->child_pid <= 0) term_emit_prompt(t);
            return;
        }
    }

    char copy[INPUT_MAX];
    snprintf(copy, sizeof(copy), "%s", start);
    char *argv[MAX_ARGS];
    int argc = tokenize_cmd(copy, argv);
    if (argc == 0) {
        term_emit_prompt(t);
        return;
    }

    const char *cmd = argv[0];
    if (strcmp(cmd, "help") == 0) {
        cmd_help(t);
        term_emit_prompt(t);
    } else if (strcmp(cmd, "clear") == 0) {
        term_reset_screen(t);
        term_emit_prompt(t);
    } else if (strcmp(cmd, "exit") == 0) {
        if (app->tab_count > 1) {
            tab_close(app, tab_idx);
        } else {
            win->open = 0;
        }
    } else if (strcmp(cmd, "pwd") == 0) {
        term_printf(t, TERM_COL_TEXT, "%s\n", t->cwd);
        term_emit_prompt(t);
    } else if (strcmp(cmd, "cd") == 0) {
        const char *dst = (argc > 1 && argv[1][0]) ? argv[1] : "/";
        if (chdir(dst) < 0) {
            term_printf(t, AUI_COL_RED, "cd: '%s': %s\n", dst, strerror(errno));
        } else {
            term_refresh_cwd(t);
        }
        term_emit_prompt(t);
    } else if (strcmp(cmd, "ls") == 0) {
        cmd_ls(t, argc, argv);
        term_emit_prompt(t);
    } else if (strcmp(cmd, "cat") == 0) {
        cmd_cat(t, argc, argv);
        term_emit_prompt(t);
    } else if (strcmp(cmd, "uname") == 0) {
        cmd_uname(t, argc, argv);
        term_emit_prompt(t);
    } else if (strcmp(cmd, "wf") == 0) {
        cmd_wf(t, win, argc, argv);
        if (t->child_pid <= 0) term_emit_prompt(t);
    } else if (strcmp(cmd, "echo") == 0) {
        for (int i = 1; i < argc; i++) {
            if (i > 1) term_write_utf8_col(t, " ", TERM_COL_TEXT);
            term_write_utf8_col(t, argv[i], TERM_COL_TEXT);
        }
        term_write_utf8_col(t, "\n", TERM_COL_TEXT);
        term_emit_prompt(t);
    } else {
        char bin[256];
        if (resolve_binary(cmd, bin, sizeof(bin))) {
            spawn_external(t, win, bin, argv, cmd);
            if (t->child_pid <= 0) term_emit_prompt(t);
            return;
        }

        char bb[128];
        if (find_busybox(bb, sizeof(bb))) {
            char *bb_argv[MAX_ARGS + 1];
            bb_argv[0] = "busybox";
            for (int i = 0; i < argc && i < MAX_ARGS - 1; i++) {
                bb_argv[i + 1] = argv[i];
            }
            bb_argv[argc + 1] = NULL;
            spawn_external(t, win, bb, bb_argv, cmd);
            if (t->child_pid <= 0) term_emit_prompt(t);
            return;
        }

        term_printf(t, AUI_COL_RED, "komut bulunamadi: %s\n", cmd);
        term_emit_prompt(t);
    }
}

/* ---- Child Process Polling & Output Drain ---- */
static int pump_child(term_tab_t *t, aui_win_t *win) {
    if (t->child_pid <= 0) return 0;
    int got_data = 0;

    if (t->out_fd >= 0) {
        uint8_t buf[1024];
        for (int iter = 0; iter < 16; iter++) {
            ssize_t n = read(t->out_fd, buf, sizeof(buf));
            if (n > 0) {
                term_write_bytes(t, buf, (size_t)n);
                got_data = 1;
            } else if (n == 0) {
                close(t->out_fd);
                t->out_fd = -1;
                break;
            } else {
                if (errno == EINTR) continue;
                break;
            }
        }
    }

    int st = 0;
    pid_t wr = waitpid(t->child_pid, &st, WNOHANG);
    if (wr > 0) {
        if (t->out_fd >= 0) {
            uint8_t buf[1024];
            for (;;) {
                ssize_t n = read(t->out_fd, buf, sizeof(buf));
                if (n > 0) {
                    term_write_bytes(t, buf, (size_t)n);
                    got_data = 1;
                } else {
                    break;
                }
            }
            close(t->out_fd);
            t->out_fd = -1;
        }
        if (t->in_fd >= 0) {
            close(t->in_fd);
            t->in_fd = -1;
        }
        if (WIFEXITED(st) && WEXITSTATUS(st) != 0) {
            term_printf(t, AUI_COL_YELLOW, "[cikis kodu: %d]\n", WEXITSTATUS(st));
        } else if (WIFSIGNALED(st)) {
            term_printf(t, AUI_COL_YELLOW, "[sinyal: %d]\n", WTERMSIG(st));
        }
        t->child_pid = -1;
        t->child_name[0] = '\0';
        t->cur_fg = TERM_COL_TEXT;
        t->bold = 0;

        if (t->wf_state == WF_PHASE_CATALOG) {
            int aborted = (t->wf_cancelled || WIFSIGNALED(st));
            char url[512];
            int parsed = 0;
            if (!aborted && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
                parsed = (wf_parse_catalog(WF_CATALOG_TMP, t->wf_name, url, sizeof(url)) == 0);
            }
            unlink(WF_CATALOG_TMP);
            if (!aborted) {
                if (!parsed) {
                    snprintf(url, sizeof(url), "%s/%s.wlf", WF_APPS_BASE_URL, t->wf_name);
                    term_printf(t, TERM_COL_DIM, "[wf] Yedek adres: %s\n", url);
                } else {
                    term_printf(t, AUI_COL_CYAN, "[wf] Indiriliyor: %s -> %s\n", url, t->wf_dest);
                }
                t->wf_state = WF_PHASE_PKG;
                wf_start_fetch(t, win, url, t->wf_dest, "wf-fetch");
                if (t->child_pid > 0) {
                    return 1;
                }
            }
            t->wf_state = WF_NONE;
            t->wf_cancelled = 0;
        } else if (t->wf_state == WF_PHASE_PKG) {
            int ok = (!t->wf_cancelled && WIFEXITED(st) && WEXITSTATUS(st) == 0);
            t->wf_state = WF_NONE;
            t->wf_cancelled = 0;
            if (ok) {
                wf_verify_installed(t, t->wf_dest);
            }
        }

        term_emit_prompt(t);
        got_data = 1;
    }

    return got_data;
}

/* ---- Rendering ---- */
static void render_tabbar(aui_win_t *win, term_app_t *app) {
    /* Top 38px bar (#11141B) with subtle bottom border (#1E2330) */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, TAB_BAR_H, TERM_COL_TABBAR);
    aui_draw_hline(win, 0, TAB_BAR_H - 1, (int32_t)win->w, TERM_COL_TAB_BORDER);

    /* Right-side '+' and 'v' buttons */
    int32_t btn_sz = 26;
    int32_t btn_y = (TAB_BAR_H - btn_sz) / 2;
    app->btn_menu    = (aui_rect_t){ (int32_t)win->w - 34, btn_y, btn_sz, btn_sz };
    app->btn_new_tab = (aui_rect_t){ (int32_t)win->w - 64, btn_y, btn_sz, btn_sz };

    int hov_plus = aui_rect_contains(app->btn_new_tab, win->mouse_x, win->mouse_y);
    int hov_menu = aui_rect_contains(app->btn_menu, win->mouse_x, win->mouse_y);

    if (hov_plus && app->tab_count < MAX_TABS) {
        aui_fill_round_rect(win, app->btn_new_tab.x, app->btn_new_tab.y,
                            btn_sz, btn_sz, 6, TERM_COL_BTN_HOV);
    }
    uint32_t plus_col = (app->tab_count >= MAX_TABS)
                        ? TERM_COL_MUTED
                        : (hov_plus ? TERM_COL_CURSOR : TERM_COL_DIM);
    aui_draw_text(win, app->btn_new_tab.x + 9, app->btn_new_tab.y + 5, "+", plus_col);

    if (hov_menu || app->menu_open) {
        aui_fill_round_rect(win, app->btn_menu.x, app->btn_menu.y,
                            btn_sz, btn_sz, 6, TERM_COL_BTN_HOV);
    }
    aui_draw_text(win, app->btn_menu.x + 9, app->btn_menu.y + 5, "v",
                  (hov_menu || app->menu_open) ? TERM_COL_CURSOR : TERM_COL_DIM);

    /* Tabs on the left */
    int32_t area_x = 8;
    int32_t area_w = app->btn_new_tab.x - area_x - 8;
    if (area_w < 90) area_w = 90;
    int32_t gap = 4;
    int32_t tab_w = (area_w - (app->tab_count - 1) * gap) / app->tab_count;
    if (tab_w > 192) tab_w = 192;
    if (tab_w < 84)  tab_w = 84;

    int32_t tab_y = 5;
    int32_t tab_h = 28;
    int32_t x = area_x;

    for (int i = 0; i < MAX_TABS; i++) {
        app->tab_rects[i] = (aui_rect_t){ 0, 0, 0, 0 };
        app->close_rects[i] = (aui_rect_t){ 0, 0, 0, 0 };
    }

    for (int i = 0; i < app->tab_count; i++) {
        if (x + tab_w > app->btn_new_tab.x - 4) break;

        aui_rect_t tr = { x, tab_y, tab_w, tab_h };
        app->tab_rects[i] = tr;

        int is_active = (i == app->active_tab);
        int is_hov = aui_rect_contains(tr, win->mouse_x, win->mouse_y);
        uint32_t bg = is_active ? TERM_COL_TAB_ACTIVE
                                : (is_hov ? TERM_COL_TAB_HOVER : TERM_COL_TAB_INACTIVE);
        aui_fill_round_rect(win, tr.x, tr.y, tr.w, tr.h, 8, bg);

        /* Small blue '>_' badge */
        int32_t bx = tr.x + 8;
        int32_t by = tr.y + (tr.h - 18) / 2;
        aui_fill_round_rect(win, bx, by, 20, 18, 4,
                            is_active ? TERM_COL_BADGE_ACT : TERM_COL_BADGE_DIM);
        aui_draw_text(win, bx + 2, by + 1, ">_", TERM_COL_CURSOR);

        /* Subtle 'x' close button */
        aui_rect_t cr = { tr.x + tr.w - 24, tr.y + (tr.h - 20) / 2, 18, 20 };
        app->close_rects[i] = cr;
        int cls_hov = aui_rect_contains(cr, win->mouse_x, win->mouse_y);
        if (cls_hov) {
            aui_fill_round_rect(win, cr.x, cr.y, cr.w, cr.h, 5, TERM_COL_CLOSE_HOV);
        }
        aui_draw_text(win, cr.x + 5, cr.y + 2, "x",
                      cls_hov ? TERM_COL_CURSOR : TERM_COL_DIM);

        /* "Terminal N" label */
        char title[20];
        snprintf(title, sizeof(title), "Terminal %d", i + 1);
        int32_t lbl_x = bx + 26;
        int32_t lbl_max_w = cr.x - lbl_x - 4;
        if (lbl_max_w >= AUI_FONT_W) {
            aui_draw_text_clipped(win, lbl_x, tr.y + (tr.h - AUI_FONT_H) / 2,
                                  lbl_max_w, title,
                                  is_active ? TERM_COL_TEXT : TERM_COL_DIM);
        }

        x += tab_w + gap;
    }
}

static void render_dropdown_menu(aui_win_t *win, term_app_t *app) {
    if (!app->menu_open) return;

    int32_t mw = 136;
    int32_t mh = 94;
    int32_t mx = (int32_t)win->w - mw - 10;
    if (mx < 4) mx = 4;
    int32_t my = TAB_BAR_H + 4;

    app->menu_rect = (aui_rect_t){ mx, my, mw, mh };
    aui_fill_round_rect(win, mx, my, mw, mh, 8, TERM_COL_MENU_BG);
    aui_draw_round_rect(win, mx, my, mw, mh, 8, TERM_COL_MENU_BORDER);

    static const char *const labels[3] = {
        "Yeni sekme",
        "Yapistir",
        "Temizle"
    };

    for (int i = 0; i < 3; i++) {
        aui_rect_t ir = { mx + 5, my + 5 + i * 28, mw - 10, 26 };
        app->menu_items[i] = ir;
        int hov = aui_rect_contains(ir, win->mouse_x, win->mouse_y);
        int disabled = (i == 0 && app->tab_count >= MAX_TABS);
        if (hov && !disabled) {
            aui_fill_round_rect(win, ir.x, ir.y, ir.w, ir.h, 5, TERM_COL_MENU_HOV);
        }
        uint32_t fg = disabled ? TERM_COL_MUTED
                               : (hov ? TERM_COL_CURSOR : TERM_COL_TEXT);
        aui_draw_text_clipped(win, ir.x + 10, ir.y + 5, ir.w - 16, labels[i], fg);
    }
}

static void render_terminal(aui_win_t *win, term_app_t *app) {
    term_tab_t *t = &app->tabs[app->active_tab];
    term_layout_t L = compute_layout(win);

    /* Pure deep dark #090B0E canvas + 38px tab bar */
    aui_clear(win, TERM_COL_BG);
    render_tabbar(win, app);

    /* Decode active input line into temporary cells */
    size_t cursor_in_col = (t->child_pid <= 0)
                           ? utf8_byte_to_col(t->input, t->input_len, t->input_cursor)
                           : 0;

    term_cell_t in_cells[INPUT_MAX];
    size_t in_n = 0;
    if (t->child_pid <= 0 && t->input_len > 0) {
        const char *p = t->input;
        while (*p && in_n < INPUT_MAX) {
            in_cells[in_n].cp = aui_utf8_decode(&p);
            in_cells[in_n].fg = TERM_COL_PROMPT;
            in_n++;
        }
    }

    size_t total_vrows = term_total_visual_rows(t, L.vis_cols, in_n);
    size_t max_scroll = (total_vrows > L.vis_rows) ? (total_vrows - L.vis_rows) : 0;
    if (t->scroll_up > max_scroll) t->scroll_up = max_scroll;
    size_t first_vrow = max_scroll - t->scroll_up;
    size_t last_vrow = first_vrow + L.vis_rows;

    uint64_t now = aui_now_ms();
    int blink_on = (((now - t->blink_epoch_ms) / 500ull) % 2ull) == 0;

    size_t cur_vrow = 0;
    int32_t cursor_px = -1;
    int32_t cursor_py = -1;

    for (size_t li = 0; li < t->line_count; li++) {
        const term_line_t *ln = &t->lines[li];
        int is_last = (li + 1 == t->line_count);
        size_t combined_len = ln->len + ((is_last && t->child_pid <= 0) ? in_n : 0);
        size_t vrows = line_visual_rows(combined_len, L.vis_cols);

        if (is_last) {
            size_t c_pos = (t->child_pid <= 0) ? (ln->len + cursor_in_col) : t->cur_col;
            size_t c_vrow = cur_vrow + (c_pos / L.vis_cols);
            size_t c_vcol = c_pos % L.vis_cols;
            if (c_vrow >= first_vrow && c_vrow < last_vrow) {
                cursor_px = L.grid_x + (int32_t)c_vcol * AUI_FONT_W;
                cursor_py = L.grid_y + (int32_t)(c_vrow - first_vrow) * LINE_H;
            }
        }

        if (cur_vrow + vrows <= first_vrow || cur_vrow >= last_vrow) {
            cur_vrow += vrows;
            continue;
        }

        for (size_t r = 0; r < vrows; r++) {
            size_t vr = cur_vrow + r;
            if (vr < first_vrow || vr >= last_vrow) continue;
            int32_t py = L.grid_y + (int32_t)(vr - first_vrow) * LINE_H;
            size_t start_c = r * L.vis_cols;
            for (size_t c = 0; c < L.vis_cols; c++) {
                size_t idx = start_c + c;
                if (idx >= combined_len) break;
                uint32_t cp;
                uint32_t fg;
                if (idx < ln->len) {
                    cp = ln->cells[idx].cp;
                    fg = ln->cells[idx].fg;
                } else {
                    size_t ii = idx - ln->len;
                    cp = in_cells[ii].cp;
                    fg = in_cells[ii].fg;
                }
                if (cp != ' ') {
                    aui_draw_glyph(win, L.grid_x + (int32_t)c * AUI_FONT_W, py + 1, cp, fg, 0, 0);
                }
            }
        }
        cur_vrow += vrows;
    }

    /* Muted gray placeholder when input buffer is empty */
    if (t->child_pid <= 0 && t->input_len == 0 && cursor_px >= 0 && cursor_py >= 0) {
        int32_t ph_x = cursor_px + 4;
        int32_t ph_max_w = (L.grid_x + L.grid_w) - ph_x;
        if (ph_max_w >= AUI_FONT_W) {
            aui_draw_text_clipped(win, ph_x, cursor_py + 1, ph_max_w,
                                  "komut yaz (help)", TERM_COL_MUTED);
        }
    }

    /* Crisp 2px white vertical bar cursor */
    if (blink_on && cursor_px >= 0 && cursor_py >= 0) {
        int32_t cx = (t->child_pid <= 0 && cursor_in_col > 0 && t->input_len > 0)
                     ? (cursor_px - 1)
                     : cursor_px;
        if (cx < L.grid_x) cx = L.grid_x;
        aui_fill_rect(win, cx, cursor_py + 1, 2, AUI_FONT_H, TERM_COL_CURSOR);
    }

    /* Subtle scrollbar only when scrollback exceeds viewport */
    if (total_vrows > L.vis_rows && L.grid_h > 16) {
        int32_t sb_x = (int32_t)win->w - SCROLLBAR_W - 4;
        int32_t sb_y = L.grid_y;
        int32_t sb_h = L.grid_h;
        int32_t thumb_h = (int32_t)((sb_h * (int32_t)L.vis_rows) / (int32_t)total_vrows);
        if (thumb_h < 20) thumb_h = 20;
        int32_t travel = sb_h - thumb_h;
        int32_t thumb_y = sb_y + (int32_t)((travel * (int32_t)(max_scroll - t->scroll_up)) / (int32_t)max_scroll);
        aui_fill_round_rect(win, sb_x, thumb_y, SCROLLBAR_W, thumb_h, 3, TERM_COL_SCROLL_THUMB);
    }

    render_dropdown_menu(win, app);
}

/* ---- Input Handling ---- */
static void term_paste_clipboard(term_tab_t *t) {
    char buf[CLIP_CAP];
    int n = aui_clip_get(buf, sizeof(buf) - 1);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1);
    buf[n] = '\0';

    /* Normalize CR/LF so pasted snippets stay safe on the prompt line */
    char clean[INPUT_MAX];
    size_t cl = 0;
    for (int i = 0; i < n && cl + 1 < sizeof(clean); i++) {
        unsigned char c = (unsigned char)buf[i];
        if (c == '\r') continue;
        if (c == '\n' || c == '\t') clean[cl++] = ' ';
        else if (c >= 0x20u) clean[cl++] = (char)c;
    }
    clean[cl] = '\0';

    if (t->child_pid > 0 && t->in_fd >= 0) {
        ssize_t wr = write(t->in_fd, clean, cl);
        (void)wr;
    } else if (cl > 0) {
        input_insert(t, clean, cl);
        t->scroll_up = 0;
    }
}

static void handle_key(term_app_t *app, aui_win_t *win, uint32_t key, uint32_t mods) {
    int ctrl = (mods & ARCTIAN_MOD_CTRL) != 0;
    int shift = (mods & ARCTIAN_MOD_SHIFT) != 0;
    uint32_t low = (key < 128u) ? (uint32_t)tolower((int)key) : key;

    if (app->menu_open) {
        app->menu_open = 0;
        if (key == AUI_KEY_ESC) return;
    }

    /* Tab & global shortcuts */
    if (ctrl) {
        if (low == 't') {
            tab_open(app);
            return;
        }
        if (low == 'w') {
            if (app->tab_count > 1) {
                tab_close(app, app->active_tab);
            }
            return;
        }
        if (key == AUI_KEY_TAB) {
            if (app->tab_count > 1) {
                int next = shift
                           ? (app->active_tab + app->tab_count - 1) % app->tab_count
                           : (app->active_tab + 1) % app->tab_count;
                tab_activate(app, next);
            }
            return;
        }
    }

    term_tab_t *t = &app->tabs[app->active_tab];
    t->blink_epoch_ms = aui_now_ms();

    if (ctrl || key == 3u || key == 12u || key == 22u) {
        if (low == 'c' || key == 3u) {
            if (t->child_pid > 0) {
                t->wf_cancelled = 1;
                (void)kill(-t->child_pid, SIGINT);
                (void)kill(t->child_pid, SIGINT);
                term_write_utf8_col(t, "^C\n", AUI_COL_YELLOW);
            } else {
                term_write_utf8_col(t, t->input, TERM_COL_TEXT);
                term_write_utf8_col(t, "^C\n", AUI_COL_YELLOW);
                t->input[0] = '\0';
                t->input_len = 0;
                t->input_cursor = 0;
                t->hist_pos = -1;
                term_emit_prompt(t);
            }
            return;
        }
        if (low == 'l' || key == 12u) {
            term_reset_screen(t);
            if (t->child_pid <= 0) term_emit_prompt(t);
            return;
        }
        if (low == 'v' || key == 22u) {
            term_paste_clipboard(t);
            return;
        }
        if (ctrl && low == 'u' && t->child_pid <= 0) {
            t->input[0] = '\0';
            t->input_len = 0;
            t->input_cursor = 0;
            return;
        }
        if (ctrl && low == 'a' && t->child_pid <= 0) {
            t->input_cursor = 0;
            return;
        }
        if (ctrl && low == 'e' && t->child_pid <= 0) {
            t->input_cursor = t->input_len;
            return;
        }
        if (ctrl && low == 'd' && t->child_pid > 0 && t->in_fd >= 0) {
            close(t->in_fd);
            t->in_fd = -1;
            return;
        }
        if (ctrl) return;
    }

    /* Forward stdin if a foreground process is active */
    if (t->child_pid > 0) {
        if (t->in_fd >= 0) {
            if (key == AUI_KEY_ENTER || key == AUI_KEY_CR) {
                char nl = '\n';
                ssize_t wr = write(t->in_fd, &nl, 1);
                (void)wr;
                term_emit_cp(t, '\n', TERM_COL_TEXT);
            } else if ((key >= 0x20u && key <= 0x7Eu) || (key >= 0x80u && key <= 0x10FFFFu)) {
                char u8[5];
                size_t ulen = aui_utf8_encode(key, u8);
                ssize_t wr = write(t->in_fd, u8, ulen);
                (void)wr;
                term_emit_cp(t, key, TERM_COL_TEXT);
            }
        }
        return;
    }

    switch (key) {
        case AUI_KEY_UP:
            if (t->hist_count > 0) {
                if (t->hist_pos < 0) {
                    copy_cstr(t->hist_saved, INPUT_MAX, t->input);
                    t->hist_pos = (int)t->hist_count - 1;
                } else if (t->hist_pos > 0) {
                    t->hist_pos--;
                }
                input_set_str(t, t->history[t->hist_pos]);
            }
            t->scroll_up = 0;
            break;

        case AUI_KEY_DOWN:
            if (t->hist_pos >= 0) {
                if (t->hist_pos + 1 < (int)t->hist_count) {
                    t->hist_pos++;
                    input_set_str(t, t->history[t->hist_pos]);
                } else {
                    t->hist_pos = -1;
                    input_set_str(t, t->hist_saved);
                }
            }
            t->scroll_up = 0;
            break;

        case AUI_KEY_LEFT:
            t->input_cursor = utf8_prev_byte(t->input, t->input_len, t->input_cursor);
            break;

        case AUI_KEY_RIGHT:
            t->input_cursor = utf8_next_byte(t->input, t->input_len, t->input_cursor);
            break;

        case AUI_KEY_HOME:
            t->input_cursor = 0;
            break;

        case AUI_KEY_END:
            t->input_cursor = t->input_len;
            break;

        case AUI_KEY_BACKSPACE:
            if (t->input_cursor > 0) {
                size_t prev = utf8_prev_byte(t->input, t->input_len, t->input_cursor);
                size_t dlen = t->input_cursor - prev;
                memmove(t->input + prev, t->input + t->input_cursor,
                        t->input_len - t->input_cursor);
                t->input_len -= dlen;
                t->input_cursor = prev;
                t->input[t->input_len] = '\0';
            }
            t->scroll_up = 0;
            break;

        case AUI_KEY_DEL:
            if (t->input_cursor < t->input_len) {
                size_t next = utf8_next_byte(t->input, t->input_len, t->input_cursor);
                size_t dlen = next - t->input_cursor;
                memmove(t->input + t->input_cursor, t->input + next, t->input_len - next);
                t->input_len -= dlen;
                t->input[t->input_len] = '\0';
            }
            t->scroll_up = 0;
            break;

        case AUI_KEY_ENTER:
        case AUI_KEY_CR: {
            char cmd[INPUT_MAX];
            snprintf(cmd, sizeof(cmd), "%s", t->input);
            term_write_utf8_col(t, cmd, TERM_COL_PROMPT);
            term_newline(t);
            t->input[0] = '\0';
            t->input_len = 0;
            t->input_cursor = 0;
            t->hist_pos = -1;
            t->hist_saved[0] = '\0';
            t->scroll_up = 0;
            execute_command_line(app, app->active_tab, win, cmd);
            break;
        }

        default:
            if ((key >= 0x20u && key <= 0x7Eu) || (key >= 0x80u && key <= 0x10FFFFu)) {
                char u8[5];
                size_t ulen = aui_utf8_encode(key, u8);
                input_insert(t, u8, ulen);
                t->scroll_up = 0;
            }
            break;
    }
}

static void handle_mouse_down(term_app_t *app, int32_t mx, int32_t my) {
    if (app->menu_open) {
        if (aui_rect_contains(app->menu_rect, mx, my)) {
            for (int i = 0; i < 3; i++) {
                if (aui_rect_contains(app->menu_items[i], mx, my)) {
                    app->menu_open = 0;
                    if (i == 0) {
                        tab_open(app);
                    } else if (i == 1) {
                        term_paste_clipboard(&app->tabs[app->active_tab]);
                    } else if (i == 2) {
                        term_tab_t *t = &app->tabs[app->active_tab];
                        term_reset_screen(t);
                        if (t->child_pid <= 0) term_emit_prompt(t);
                    }
                    return;
                }
            }
            return;
        }
        app->menu_open = 0;
        if (aui_rect_contains(app->btn_menu, mx, my)) {
            return;
        }
    }

    if (aui_rect_contains(app->btn_new_tab, mx, my)) {
        tab_open(app);
        return;
    }
    if (aui_rect_contains(app->btn_menu, mx, my)) {
        app->menu_open = 1;
        return;
    }

    for (int i = 0; i < app->tab_count; i++) {
        if (aui_rect_contains(app->close_rects[i], mx, my)) {
            tab_close(app, i);
            return;
        }
        if (aui_rect_contains(app->tab_rects[i], mx, my)) {
            tab_activate(app, i);
            return;
        }
    }
}

int main(void) {
    aui_win_t win;
    if (aui_open(&win, "Terminal", 780, 470) < 0) {
        fprintf(stderr, "[terminal_r3] aui_open failed\n");
        return 1;
    }

    term_app_t *app = (term_app_t *)calloc(1, sizeof(term_app_t));
    if (!app) {
        aui_close(&win);
        return 1;
    }
    app->tab_count = 1;
    app->active_tab = 0;
    tab_init(&app->tabs[0], NULL);

    render_terminal(&win, app);
    aui_present(&win);

    uint64_t last_blink = aui_now_ms();
    while (win.open) {
        int any_running = 0;
        for (int i = 0; i < app->tab_count; i++) {
            if (app->tabs[i].child_pid > 0) {
                any_running = 1;
                break;
            }
        }

        arctian_gfx_event_t ev;
        int timeout = any_running ? 16 : 32;
        int rc = aui_poll(&win, &ev, timeout);
        int need_redraw = 0;

        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        if (ev.y < TAB_BAR_H || app->menu_open) need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            handle_mouse_down(app, ev.x, ev.y);
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL: {
                        term_tab_t *t = &app->tabs[app->active_tab];
                        term_layout_t L = compute_layout(&win);
                        size_t max_s = term_max_scroll(t, &L);
                        if (ev.delta > 0) {
                            t->scroll_up += 3;
                            if (t->scroll_up > max_s) t->scroll_up = max_s;
                        } else if (ev.delta < 0) {
                            t->scroll_up = (t->scroll_up > 3) ? (t->scroll_up - 3) : 0;
                        }
                        need_redraw = 1;
                        break;
                    }

                    case ARCTIAN_EV_KEY_DOWN:
                        handle_key(app, &win, ev.key, ev.mods);
                        need_redraw = 1;
                        break;

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        for (int i = 0; i < app->tab_count; i++) {
            if (pump_child(&app->tabs[i], &win) && i == app->active_tab) {
                need_redraw = 1;
            }
        }

        uint64_t now = aui_now_ms();
        if (now - last_blink >= 500ull) {
            last_blink = now;
            need_redraw = 1;
        }

        if (win.open && need_redraw) {
            render_terminal(&win, app);
            aui_present(&win);
        }
    }

    for (int i = 0; i < app->tab_count; i++) {
        tab_destroy(&app->tabs[i]);
    }
    free(app);
    aui_close(&win);
    return 0;
}
