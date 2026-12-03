/* Metin Düzenleyici (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h.
 */
#include "arctian_ui.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOOLBAR_H   38
#define STATUSBAR_H 26
#define GUTTER_W    56
#define SCROLLBAR_W 10
#define PAD_X       8
#define PAD_Y       6
#define LINE_H      18
#define CLIP_CAP    4096

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} line_t;

typedef struct {
    line_t *lines;
    size_t  count;
    size_t  cap;
    size_t  cur_line;
    size_t  cur_byte;
    int     sel_active;
    size_t  sel_line;
    size_t  sel_byte;
    int     dirty;
    char    path[256];
} doc_t;

typedef struct {
    doc_t    doc;
    size_t   scroll_y;
    size_t   scroll_x;
    int      dragging;
    int      path_edit;
    char     path_buf[256];
    size_t   path_len;
    char     toast[128];
    uint32_t toast_col;
    uint64_t toast_until_ms;
    uint64_t blink_epoch_ms;
} editor_t;

/* ---- UTF-8 Helpers ---- */
static size_t utf8_prev_byte(const char *s, size_t len, size_t pos) {
    if (pos == 0 || len == 0) return 0;
    if (pos > len) pos = len;
    size_t i = pos - 1;
    while (i > 0 && (((unsigned char)s[i]) & 0xC0u) == 0x80u) {
        i--;
    }
    return i;
}

static size_t utf8_next_byte(const char *s, size_t len, size_t pos) {
    if (pos >= len) return len;
    size_t i = pos + 1;
    while (i < len && (((unsigned char)s[i]) & 0xC0u) == 0x80u) {
        i++;
    }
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

static size_t utf8_col_to_byte(const char *s, size_t len, size_t target_col) {
    size_t col = 0;
    size_t i = 0;
    while (i < len && col < target_col) {
        i = utf8_next_byte(s, len, i);
        col++;
    }
    return i;
}

/* ---- Line & Document Operations ---- */
static int line_reserve(line_t *ln, size_t need) {
    if (need + 1 <= ln->cap) return 0;
    size_t ncap = ln->cap ? ln->cap : 32;
    while (ncap < need + 1) ncap *= 2;
    char *nb = (char *)realloc(ln->buf, ncap);
    if (!nb) return -1;
    ln->buf = nb;
    ln->cap = ncap;
    return 0;
}

static int line_init_str(line_t *ln, const char *s, size_t len) {
    ln->buf = NULL;
    ln->len = 0;
    ln->cap = 0;
    if (line_reserve(ln, len) < 0) return -1;
    if (len > 0 && s) memcpy(ln->buf, s, len);
    ln->len = len;
    ln->buf[len] = '\0';
    return 0;
}

static int line_insert_bytes(line_t *ln, size_t pos, const char *data, size_t dlen) {
    if (pos > ln->len) pos = ln->len;
    if (line_reserve(ln, ln->len + dlen) < 0) return -1;
    if (pos < ln->len) {
        memmove(ln->buf + pos + dlen, ln->buf + pos, ln->len - pos);
    }
    if (dlen > 0) memcpy(ln->buf + pos, data, dlen);
    ln->len += dlen;
    ln->buf[ln->len] = '\0';
    return 0;
}

static void line_erase_bytes(line_t *ln, size_t pos, size_t dlen) {
    if (pos >= ln->len || dlen == 0) return;
    if (pos + dlen > ln->len) dlen = ln->len - pos;
    memmove(ln->buf + pos, ln->buf + pos + dlen, ln->len - (pos + dlen));
    ln->len -= dlen;
    ln->buf[ln->len] = '\0';
}

static void doc_free(doc_t *doc) {
    if (doc->lines) {
        for (size_t i = 0; i < doc->count; i++) {
            free(doc->lines[i].buf);
        }
        free(doc->lines);
    }
    doc->lines = NULL;
    doc->count = 0;
    doc->cap = 0;
}

static int doc_reserve_lines(doc_t *doc, size_t need) {
    if (need <= doc->cap) return 0;
    size_t ncap = doc->cap ? doc->cap : 16;
    while (ncap < need) ncap *= 2;
    line_t *nl = (line_t *)realloc(doc->lines, ncap * sizeof(line_t));
    if (!nl) return -1;
    doc->lines = nl;
    doc->cap = ncap;
    return 0;
}

static void doc_reset_empty(doc_t *doc, const char *path) {
    char saved_path[256];
    snprintf(saved_path, sizeof(saved_path), "%s", (path && path[0]) ? path : "not.txt");
    doc_free(doc);
    memset(doc, 0, sizeof(*doc));
    snprintf(doc->path, sizeof(doc->path), "%s", saved_path);
    if (doc_reserve_lines(doc, 4) == 0) {
        line_init_str(&doc->lines[0], "", 0);
        doc->count = 1;
    }
}

static int doc_insert_line_at(doc_t *doc, size_t idx, const char *s, size_t len) {
    if (idx > doc->count) idx = doc->count;
    if (doc_reserve_lines(doc, doc->count + 1) < 0) return -1;
    if (idx < doc->count) {
        memmove(&doc->lines[idx + 1], &doc->lines[idx], (doc->count - idx) * sizeof(line_t));
    }
    if (line_init_str(&doc->lines[idx], s, len) < 0) return -1;
    doc->count++;
    return 0;
}

static void doc_remove_line_at(doc_t *doc, size_t idx) {
    if (idx >= doc->count || doc->count <= 1) return;
    free(doc->lines[idx].buf);
    if (idx + 1 < doc->count) {
        memmove(&doc->lines[idx], &doc->lines[idx + 1], (doc->count - idx - 1) * sizeof(line_t));
    }
    doc->count--;
}

static int doc_has_sel(const doc_t *doc) {
    return doc->sel_active && (doc->sel_line != doc->cur_line || doc->sel_byte != doc->cur_byte);
}

static void doc_sel_bounds(const doc_t *doc, size_t *sl, size_t *sb, size_t *el, size_t *eb) {
    if (doc->sel_line < doc->cur_line ||
        (doc->sel_line == doc->cur_line && doc->sel_byte <= doc->cur_byte)) {
        *sl = doc->sel_line;
        *sb = doc->sel_byte;
        *el = doc->cur_line;
        *eb = doc->cur_byte;
    } else {
        *sl = doc->cur_line;
        *sb = doc->cur_byte;
        *el = doc->sel_line;
        *eb = doc->sel_byte;
    }
}

static void doc_delete_sel(doc_t *doc) {
    if (!doc_has_sel(doc)) {
        doc->sel_active = 0;
        return;
    }
    size_t sl, sb, el, eb;
    doc_sel_bounds(doc, &sl, &sb, &el, &eb);
    if (sl == el) {
        line_erase_bytes(&doc->lines[sl], sb, eb - sb);
    } else {
        line_t *first = &doc->lines[sl];
        line_t *last = &doc->lines[el];
        first->len = sb;
        first->buf[sb] = '\0';
        if (eb < last->len) {
            line_insert_bytes(first, sb, last->buf + eb, last->len - eb);
        }
        for (size_t i = el; i > sl; i--) {
            doc_remove_line_at(doc, i);
        }
    }
    doc->cur_line = sl;
    doc->cur_byte = sb;
    doc->sel_active = 0;
    doc->dirty = 1;
}

static void doc_insert_text(doc_t *doc, const char *text, size_t len) {
    if (!text || len == 0) return;
    if (doc_has_sel(doc)) {
        doc_delete_sel(doc);
    } else {
        doc->sel_active = 0;
    }

    size_t seg_start = 0;
    for (size_t i = 0; i <= len; i++) {
        int is_nl = (i < len && text[i] == '\n');
        int is_end = (i == len);
        if (!is_nl && !is_end) continue;

        size_t seg_len = i - seg_start;
        if (seg_len > 0 && text[seg_start + seg_len - 1] == '\r') {
            seg_len--;
        }
        if (seg_len > 0) {
            line_insert_bytes(&doc->lines[doc->cur_line], doc->cur_byte, text + seg_start, seg_len);
            doc->cur_byte += seg_len;
        }
        if (is_nl) {
            line_t *cur = &doc->lines[doc->cur_line];
            size_t tail_len = cur->len - doc->cur_byte;
            doc_insert_line_at(doc, doc->cur_line + 1, cur->buf + doc->cur_byte, tail_len);
            cur = &doc->lines[doc->cur_line];
            cur->len = doc->cur_byte;
            cur->buf[cur->len] = '\0';
            doc->cur_line++;
            doc->cur_byte = 0;
        }
        seg_start = i + 1;
    }
    doc->dirty = 1;
}

static size_t doc_total_bytes(const doc_t *doc) {
    size_t sum = 0;
    for (size_t i = 0; i < doc->count; i++) {
        sum += doc->lines[i].len;
        if (i + 1 < doc->count) sum += 1;
    }
    return sum;
}

static void set_toast(editor_t *ed, const char *msg, uint32_t col, uint64_t duration_ms) {
    snprintf(ed->toast, sizeof(ed->toast), "%s", msg ? msg : "");
    ed->toast_col = col;
    ed->toast_until_ms = aui_now_ms() + duration_ms;
}

static void doc_load_file(editor_t *ed, const char *path) {
    doc_reset_empty(&ed->doc, path);
    ed->scroll_x = 0;
    ed->scroll_y = 0;
    FILE *fp = fopen(ed->doc.path, "rb");
    if (!fp) {
        if (errno == ENOENT) {
            set_toast(ed, "Yeni dosya olu\xc5\x9fturuldu", AUI_COL_ACCENT_HI, 3000);
        } else {
            char msg[128];
            snprintf(msg, sizeof(msg), "Dosya a\xc3\xa7\xc4\xb1lamad\xc4\xb1: %s", strerror(errno));
            set_toast(ed, msg, AUI_COL_RED, 4000);
        }
        return;
    }

    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsz < 0) fsz = 0;
    if (fsz > 4 * 1024 * 1024) fsz = 4 * 1024 * 1024;

    if (fsz > 0) {
        char *raw = (char *)malloc((size_t)fsz + 1);
        if (raw) {
            size_t rd = fread(raw, 1, (size_t)fsz, fp);
            raw[rd] = '\0';
            doc_insert_text(&ed->doc, raw, rd);
            ed->doc.cur_line = 0;
            ed->doc.cur_byte = 0;
            ed->doc.dirty = 0;
            free(raw);
        }
    }
    fclose(fp);
    char msg[128];
    snprintf(msg, sizeof(msg), "Y\xc3\xbcklendi (%zu bayt)", doc_total_bytes(&ed->doc));
    set_toast(ed, msg, AUI_COL_GREEN, 2500);
}

static void doc_save_file(editor_t *ed) {
    if (!ed->doc.path[0]) {
        snprintf(ed->doc.path, sizeof(ed->doc.path), "not.txt");
    }
    FILE *fp = fopen(ed->doc.path, "wb");
    if (!fp) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Kaydetme hatas\xc4\xb1: %s", strerror(errno));
        set_toast(ed, msg, AUI_COL_RED, 4000);
        return;
    }
    size_t written = 0;
    for (size_t i = 0; i < ed->doc.count; i++) {
        if (ed->doc.lines[i].len > 0) {
            written += fwrite(ed->doc.lines[i].buf, 1, ed->doc.lines[i].len, fp);
        }
        if (i + 1 < ed->doc.count) {
            if (fputc('\n', fp) != EOF) written++;
        }
    }
    fclose(fp);
    ed->doc.dirty = 0;
    char msg[128];
    snprintf(msg, sizeof(msg), "Kaydedildi: %.64s (%zu bayt)", ed->doc.path, written);
    set_toast(ed, msg, AUI_COL_GREEN, 2800);
}

static void editor_copy_sel(editor_t *ed) {
    doc_t *doc = &ed->doc;
    char *tmp = (char *)malloc(CLIP_CAP);
    if (!tmp) return;
    size_t pos = 0;

    if (doc_has_sel(doc)) {
        size_t sl, sb, el, eb;
        doc_sel_bounds(doc, &sl, &sb, &el, &eb);
        for (size_t l = sl; l <= el && pos + 1 < CLIP_CAP; l++) {
            size_t a = (l == sl) ? sb : 0;
            size_t b = (l == el) ? eb : doc->lines[l].len;
            if (b > a) {
                size_t chunk = b - a;
                if (chunk > CLIP_CAP - 1 - pos) chunk = CLIP_CAP - 1 - pos;
                memcpy(tmp + pos, doc->lines[l].buf + a, chunk);
                pos += chunk;
            }
            if (l < el && pos + 1 < CLIP_CAP) {
                tmp[pos++] = '\n';
            }
        }
    } else {
        line_t *ln = &doc->lines[doc->cur_line];
        size_t chunk = ln->len < (CLIP_CAP - 2) ? ln->len : (CLIP_CAP - 2);
        if (chunk > 0) {
            memcpy(tmp, ln->buf, chunk);
            pos = chunk;
        }
        tmp[pos++] = '\n';
    }
    tmp[pos] = '\0';
    aui_clip_set(tmp, pos);
    free(tmp);
    set_toast(ed, "Panoya kopyaland\xc4\xb1", AUI_COL_ACCENT_HI, 1800);
}

static void editor_paste(editor_t *ed) {
    char *tmp = (char *)malloc(CLIP_CAP);
    if (!tmp) return;
    int n = aui_clip_get(tmp, CLIP_CAP);
    if (n > 0) {
        doc_insert_text(&ed->doc, tmp, (size_t)n);
        set_toast(ed, "Yap\xc4\xb1\xc5\x9ft\xc4\xb1r\xc4\xb1ld\xc4\xb1", AUI_COL_ACCENT_HI, 1500);
    }
    free(tmp);
}

/* ---- Layout & Viewport Helpers ---- */
typedef struct {
    aui_rect_t btn_new;
    aui_rect_t btn_save;
    aui_rect_t btn_copy;
    aui_rect_t btn_cut;
    aui_rect_t btn_paste;
    aui_rect_t path_pill;
    aui_rect_t editor_area;
    int32_t    vis_lines;
    int32_t    vis_cols;
} layout_t;

static layout_t compute_layout(const aui_win_t *win) {
    layout_t L;
    memset(&L, 0, sizeof(L));
    int32_t x = 8;
    int32_t y = 6;
    int32_t bh = 26;

    L.btn_new   = (aui_rect_t){ x, y, 52, bh };  x += 58;
    L.btn_save  = (aui_rect_t){ x, y, 74, bh };  x += 80;
    L.btn_copy  = (aui_rect_t){ x, y, 76, bh };  x += 82;
    L.btn_cut   = (aui_rect_t){ x, y, 52, bh };  x += 58;
    L.btn_paste = (aui_rect_t){ x, y, 82, bh };  x += 90;

    int32_t pw = (int32_t)win->w - x - 10;
    if (pw < 80) pw = 80;
    L.path_pill = (aui_rect_t){ x, y, pw, bh };

    int32_t eh = (int32_t)win->h - TOOLBAR_H - STATUSBAR_H;
    if (eh < LINE_H) eh = LINE_H;
    L.editor_area = (aui_rect_t){ GUTTER_W, TOOLBAR_H,
                                  (int32_t)win->w - GUTTER_W - SCROLLBAR_W, eh };
    if (L.editor_area.w < 40) L.editor_area.w = 40;

    L.vis_lines = (eh - PAD_Y * 2) / LINE_H;
    if (L.vis_lines < 1) L.vis_lines = 1;
    L.vis_cols = (L.editor_area.w - PAD_X * 2) / AUI_FONT_W;
    if (L.vis_cols < 8) L.vis_cols = 8;
    return L;
}

static void ensure_cursor_visible(editor_t *ed, const layout_t *L) {
    doc_t *doc = &ed->doc;
    if (doc->cur_line < ed->scroll_y) {
        ed->scroll_y = doc->cur_line;
    } else if (doc->cur_line >= ed->scroll_y + (size_t)L->vis_lines) {
        ed->scroll_y = doc->cur_line - (size_t)L->vis_lines + 1;
    }

    size_t col = utf8_byte_to_col(doc->lines[doc->cur_line].buf,
                                  doc->lines[doc->cur_line].len,
                                  doc->cur_byte);
    if (col < ed->scroll_x) {
        ed->scroll_x = col;
    } else if (col >= ed->scroll_x + (size_t)L->vis_cols) {
        ed->scroll_x = col - (size_t)L->vis_cols + 1;
    }
}

static void move_cursor_to_xy(editor_t *ed, const layout_t *L, int32_t mx, int32_t my, int extend_sel) {
    doc_t *doc = &ed->doc;
    if (extend_sel && !doc->sel_active) {
        doc->sel_active = 1;
        doc->sel_line = doc->cur_line;
        doc->sel_byte = doc->cur_byte;
    } else if (!extend_sel) {
        doc->sel_active = 0;
    }

    int32_t rel_y = my - (TOOLBAR_H + PAD_Y);
    size_t target_line = ed->scroll_y;
    if (rel_y > 0) {
        target_line += (size_t)(rel_y / LINE_H);
    }
    if (target_line >= doc->count) target_line = doc->count - 1;

    int32_t rel_x = mx - (L->editor_area.x + PAD_X);
    size_t target_col = ed->scroll_x;
    if (rel_x > 0) {
        target_col += (size_t)((rel_x + AUI_FONT_W / 2) / AUI_FONT_W);
    }

    doc->cur_line = target_line;
    doc->cur_byte = utf8_col_to_byte(doc->lines[target_line].buf,
                                     doc->lines[target_line].len,
                                     target_col);
    if (extend_sel) {
        doc->sel_active = 1;
    }
}

static void start_selection_if_needed(doc_t *doc, int shift) {
    if (shift) {
        if (!doc->sel_active) {
            doc->sel_active = 1;
            doc->sel_line = doc->cur_line;
            doc->sel_byte = doc->cur_byte;
        }
    } else {
        doc->sel_active = 0;
    }
}

/* ---- Rendering ---- */
static void render_editor(aui_win_t *win, editor_t *ed) {
    const layout_t L = compute_layout(win);
    doc_t *doc = &ed->doc;

    aui_clear(win, AUI_COL_BG);

    /* Top Toolbar */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, TOOLBAR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, TOOLBAR_H - 1, (int32_t)win->w, AUI_COL_BORDER);

    aui_draw_button(win, L.btn_new,   "Yeni",
                    0, aui_rect_contains(L.btn_new, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_save,  "Kaydet",
                    doc->dirty, aui_rect_contains(L.btn_save, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_copy,  "Kopyala",
                    0, aui_rect_contains(L.btn_copy, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_cut,   "Kes",
                    0, aui_rect_contains(L.btn_cut, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_paste, "Yap\xc4\xb1\xc5\x9ft\xc4\xb1r",
                    0, aui_rect_contains(L.btn_paste, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    /* File Path Pill */
    uint32_t pill_bg = ed->path_edit ? AUI_COL_BG : AUI_COL_SURFACE2;
    uint32_t pill_bd = ed->path_edit ? AUI_COL_ACCENT : AUI_COL_BORDER;
    aui_fill_round_rect(win, L.path_pill.x, L.path_pill.y, L.path_pill.w, L.path_pill.h, 5, pill_bg);
    aui_draw_round_rect(win, L.path_pill.x, L.path_pill.y, L.path_pill.w, L.path_pill.h, 5, pill_bd);

    if (ed->path_edit) {
        char prompt[280];
        snprintf(prompt, sizeof(prompt), "Yol: %s_", ed->path_buf);
        aui_draw_text_clipped(win, L.path_pill.x + 8, L.path_pill.y + 5,
                              L.path_pill.w - 16, prompt, AUI_COL_ACCENT_HI);
    } else {
        char label[280];
        snprintf(label, sizeof(label), "%s%s", doc->path, doc->dirty ? " *" : "");
        aui_draw_text_clipped(win, L.path_pill.x + 8, L.path_pill.y + 5,
                              L.path_pill.w - 16, label,
                              doc->dirty ? AUI_COL_YELLOW : AUI_COL_TEXT);
    }

    /* Gutter */
    int32_t body_h = (int32_t)win->h - TOOLBAR_H - STATUSBAR_H;
    aui_fill_rect(win, 0, TOOLBAR_H, GUTTER_W, body_h, AUI_COL_SURFACE);
    aui_draw_vline(win, GUTTER_W - 1, TOOLBAR_H, body_h, AUI_COL_BORDER);

    size_t sl = 0, sb = 0, el = 0, eb = 0;
    int has_sel = doc_has_sel(doc);
    if (has_sel) doc_sel_bounds(doc, &sl, &sb, &el, &eb);

    /* Lines */
    for (int32_t row = 0; row < L.vis_lines; row++) {
        size_t li = ed->scroll_y + (size_t)row;
        if (li >= doc->count) break;
        int32_t py = TOOLBAR_H + PAD_Y + row * LINE_H;

        /* Active line highlight */
        if (li == doc->cur_line) {
            aui_fill_rect(win, GUTTER_W, py - 1,
                          (int32_t)win->w - GUTTER_W - SCROLLBAR_W, LINE_H, AUI_COL_SURFACE2);
            aui_fill_rect(win, 0, py - 1, GUTTER_W - 1, LINE_H, AUI_COL_SURFACE2);
        }

        /* Line number */
        char lnum[32];
        snprintf(lnum, sizeof(lnum), "%5zu", li + 1);
        aui_draw_text(win, 6, py, lnum,
                      (li == doc->cur_line) ? AUI_COL_ACCENT_HI : AUI_COL_TEXT_MUTED);

        /* Selection highlight on this line */
        const line_t *ln = &doc->lines[li];
        if (has_sel && li >= sl && li <= el) {
            size_t b0 = (li == sl) ? sb : 0;
            size_t b1 = (li == el) ? eb : ln->len;
            size_t c0 = utf8_byte_to_col(ln->buf, ln->len, b0);
            size_t c1 = utf8_byte_to_col(ln->buf, ln->len, b1);
            if (li < el && b1 == ln->len) c1++; /* show newline selection */
            if (c1 > ed->scroll_x) {
                size_t vc0 = (c0 > ed->scroll_x) ? (c0 - ed->scroll_x) : 0;
                size_t vc1 = c1 - ed->scroll_x;
                if (vc1 > (size_t)L.vis_cols) vc1 = (size_t)L.vis_cols;
                if (vc1 > vc0) {
                    int32_t sx = L.editor_area.x + PAD_X + (int32_t)(vc0 * AUI_FONT_W);
                    int32_t sw = (int32_t)((vc1 - vc0) * AUI_FONT_W);
                    aui_fill_rect(win, sx, py - 1, sw, LINE_H, AUI_COL_ACCENT_BG);
                }
            }
        }

        /* Line text starting from scroll_x */
        size_t byte_start = utf8_col_to_byte(ln->buf, ln->len, ed->scroll_x);
        if (byte_start < ln->len) {
            aui_draw_text_clipped(win, L.editor_area.x + PAD_X, py,
                                  L.vis_cols * AUI_FONT_W, ln->buf + byte_start, AUI_COL_TEXT);
        }

        /* Cursor */
        if (li == doc->cur_line && !ed->path_edit) {
            uint64_t elapsed = aui_now_ms() - ed->blink_epoch_ms;
            if (((elapsed / 500ull) & 1ull) == 0) {
                size_t ccol = utf8_byte_to_col(ln->buf, ln->len, doc->cur_byte);
                if (ccol >= ed->scroll_x && ccol <= ed->scroll_x + (size_t)L.vis_cols) {
                    int32_t cx = L.editor_area.x + PAD_X + (int32_t)((ccol - ed->scroll_x) * AUI_FONT_W);
                    aui_fill_rect(win, cx, py, 2, AUI_FONT_H, AUI_COL_ACCENT_HI);
                }
            }
        }
    }

    /* Scrollbar */
    int32_t sb_x = (int32_t)win->w - SCROLLBAR_W;
    aui_fill_rect(win, sb_x, TOOLBAR_H, SCROLLBAR_W, body_h, AUI_COL_SURFACE);
    if (doc->count > (size_t)L.vis_lines) {
        int32_t track_h = body_h - 4;
        int32_t thumb_h = (int32_t)((int64_t)track_h * L.vis_lines / (int64_t)doc->count);
        if (thumb_h < 20) thumb_h = 20;
        size_t max_scroll = doc->count - (size_t)L.vis_lines;
        int32_t thumb_y = TOOLBAR_H + 2 +
            (int32_t)((int64_t)(track_h - thumb_h) * (int64_t)ed->scroll_y / (int64_t)max_scroll);
        aui_fill_round_rect(win, sb_x + 2, thumb_y, SCROLLBAR_W - 4, thumb_h, 3, AUI_COL_BORDER);
    }

    /* Status Bar */
    int32_t sy = (int32_t)win->h - STATUSBAR_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUSBAR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, AUI_COL_BORDER);

    size_t cur_col = utf8_byte_to_col(doc->lines[doc->cur_line].buf,
                                      doc->lines[doc->cur_line].len,
                                      doc->cur_byte);
    char left_info[192];
    if (ed->toast[0] && aui_now_ms() < ed->toast_until_ms) {
        snprintf(left_info, sizeof(left_info), "%s", ed->toast);
        aui_draw_text_clipped(win, 10, sy + 5, (int32_t)win->w - 260, left_info, ed->toast_col);
    } else {
        snprintf(left_info, sizeof(left_info),
                 "Sat\xc4\xb1r %zu/%zu, S\xc3\xbctun %zu  |  %zu bayt  |  ^S Kaydet  ^O A\xc3\xa7",
                 doc->cur_line + 1, doc->count, cur_col + 1, doc_total_bytes(doc));
        aui_draw_text_clipped(win, 10, sy + 5, (int32_t)win->w - 260, left_info, AUI_COL_TEXT_DIM);
    }

    const char *right_info = doc->dirty
        ? "De\xc4\x9fi\xc5\x9ftirildi | UTF-8 | Ring-3"
        : "Kaydedildi    | UTF-8 | Ring-3";
    int32_t rw = (int32_t)aui_utf8_cols(right_info) * AUI_FONT_W;
    aui_draw_text_clipped(win, (int32_t)win->w - rw - 10, sy + 5, rw + 4, right_info,
                          doc->dirty ? AUI_COL_YELLOW : AUI_COL_GREEN);
}

/* ---- Input Handling ---- */
static void handle_path_key(editor_t *ed, uint32_t key, uint32_t mods) {
    (void)mods;
    if (key == AUI_KEY_ESC) {
        ed->path_edit = 0;
        return;
    }
    if (key == AUI_KEY_ENTER || key == AUI_KEY_CR) {
        ed->path_edit = 0;
        if (ed->path_len > 0) {
            doc_load_file(ed, ed->path_buf);
        }
        return;
    }
    if (key == AUI_KEY_BACKSPACE) {
        if (ed->path_len > 0) {
            ed->path_len = utf8_prev_byte(ed->path_buf, ed->path_len, ed->path_len);
            ed->path_buf[ed->path_len] = '\0';
        }
        return;
    }
    if ((key >= 0x20u && key <= 0x7Eu) || (key >= 0x80u && key <= 0x10FFFFu)) {
        char u8[5];
        size_t ulen = aui_utf8_encode(key, u8);
        if (ed->path_len + ulen < sizeof(ed->path_buf)) {
            memcpy(ed->path_buf + ed->path_len, u8, ulen);
            ed->path_len += ulen;
            ed->path_buf[ed->path_len] = '\0';
        }
    }
}

static void handle_editor_key(editor_t *ed, aui_win_t *win, uint32_t key, uint32_t mods) {
    ed->blink_epoch_ms = aui_now_ms();
    if (ed->path_edit) {
        handle_path_key(ed, key, mods);
        return;
    }

    doc_t *doc = &ed->doc;
    int ctrl  = (mods & ARCTIAN_MOD_CTRL) != 0;
    int shift = (mods & ARCTIAN_MOD_SHIFT) != 0;
    layout_t L = compute_layout(win);

    if (ctrl) {
        uint32_t low = (key >= 'A' && key <= 'Z') ? (key + 32u) : key;
        if (low == 's' || low == 19u) {
            doc_save_file(ed);
            return;
        }
        if (low == 'o' || low == 15u) {
            ed->path_edit = 1;
            snprintf(ed->path_buf, sizeof(ed->path_buf), "%s", doc->path);
            ed->path_len = strlen(ed->path_buf);
            return;
        }
        if (low == 'n' || low == 14u) {
            doc_reset_empty(doc, "not.txt");
            ed->scroll_x = 0;
            ed->scroll_y = 0;
            set_toast(ed, "Yeni belge", AUI_COL_ACCENT_HI, 1500);
            return;
        }
        if (low == 'a' || low == 1u) {
            doc->sel_active = 1;
            doc->sel_line = 0;
            doc->sel_byte = 0;
            doc->cur_line = doc->count - 1;
            doc->cur_byte = doc->lines[doc->cur_line].len;
            ensure_cursor_visible(ed, &L);
            return;
        }
        if (low == 'c' || low == 3u) {
            editor_copy_sel(ed);
            return;
        }
        if (low == 'x' || low == 24u) {
            editor_copy_sel(ed);
            if (doc_has_sel(doc)) {
                doc_delete_sel(doc);
            } else if (doc->count > 1) {
                doc_remove_line_at(doc, doc->cur_line);
                if (doc->cur_line >= doc->count) doc->cur_line = doc->count - 1;
                doc->cur_byte = 0;
                doc->dirty = 1;
            } else {
                doc->lines[0].len = 0;
                doc->lines[0].buf[0] = '\0';
                doc->cur_byte = 0;
                doc->dirty = 1;
            }
            ensure_cursor_visible(ed, &L);
            return;
        }
        if (low == 'v' || low == 22u) {
            editor_paste(ed);
            ensure_cursor_visible(ed, &L);
            return;
        }
        return;
    }

    switch (key) {
        case AUI_KEY_LEFT:
            start_selection_if_needed(doc, shift);
            if (doc->cur_byte > 0) {
                doc->cur_byte = utf8_prev_byte(doc->lines[doc->cur_line].buf,
                                               doc->lines[doc->cur_line].len,
                                               doc->cur_byte);
            } else if (doc->cur_line > 0) {
                doc->cur_line--;
                doc->cur_byte = doc->lines[doc->cur_line].len;
            }
            break;

        case AUI_KEY_RIGHT:
            start_selection_if_needed(doc, shift);
            if (doc->cur_byte < doc->lines[doc->cur_line].len) {
                doc->cur_byte = utf8_next_byte(doc->lines[doc->cur_line].buf,
                                               doc->lines[doc->cur_line].len,
                                               doc->cur_byte);
            } else if (doc->cur_line + 1 < doc->count) {
                doc->cur_line++;
                doc->cur_byte = 0;
            }
            break;

        case AUI_KEY_UP: {
            start_selection_if_needed(doc, shift);
            if (doc->cur_line > 0) {
                size_t col = utf8_byte_to_col(doc->lines[doc->cur_line].buf,
                                              doc->lines[doc->cur_line].len,
                                              doc->cur_byte);
                doc->cur_line--;
                doc->cur_byte = utf8_col_to_byte(doc->lines[doc->cur_line].buf,
                                                 doc->lines[doc->cur_line].len, col);
            }
            break;
        }

        case AUI_KEY_DOWN: {
            start_selection_if_needed(doc, shift);
            if (doc->cur_line + 1 < doc->count) {
                size_t col = utf8_byte_to_col(doc->lines[doc->cur_line].buf,
                                              doc->lines[doc->cur_line].len,
                                              doc->cur_byte);
                doc->cur_line++;
                doc->cur_byte = utf8_col_to_byte(doc->lines[doc->cur_line].buf,
                                                 doc->lines[doc->cur_line].len, col);
            }
            break;
        }

        case AUI_KEY_HOME:
            start_selection_if_needed(doc, shift);
            doc->cur_byte = 0;
            break;

        case AUI_KEY_END:
            start_selection_if_needed(doc, shift);
            doc->cur_byte = doc->lines[doc->cur_line].len;
            break;

        case AUI_KEY_BACKSPACE:
            if (doc_has_sel(doc)) {
                doc_delete_sel(doc);
            } else if (doc->cur_byte > 0) {
                size_t prev = utf8_prev_byte(doc->lines[doc->cur_line].buf,
                                             doc->lines[doc->cur_line].len,
                                             doc->cur_byte);
                line_erase_bytes(&doc->lines[doc->cur_line], prev, doc->cur_byte - prev);
                doc->cur_byte = prev;
                doc->dirty = 1;
            } else if (doc->cur_line > 0) {
                size_t prev_line = doc->cur_line - 1;
                size_t join_byte = doc->lines[prev_line].len;
                line_insert_bytes(&doc->lines[prev_line], join_byte,
                                  doc->lines[doc->cur_line].buf,
                                  doc->lines[doc->cur_line].len);
                doc_remove_line_at(doc, doc->cur_line);
                doc->cur_line = prev_line;
                doc->cur_byte = join_byte;
                doc->dirty = 1;
            }
            break;

        case AUI_KEY_DEL:
            if (doc_has_sel(doc)) {
                doc_delete_sel(doc);
            } else if (doc->cur_byte < doc->lines[doc->cur_line].len) {
                size_t next = utf8_next_byte(doc->lines[doc->cur_line].buf,
                                             doc->lines[doc->cur_line].len,
                                             doc->cur_byte);
                line_erase_bytes(&doc->lines[doc->cur_line], doc->cur_byte, next - doc->cur_byte);
                doc->dirty = 1;
            } else if (doc->cur_line + 1 < doc->count) {
                line_insert_bytes(&doc->lines[doc->cur_line], doc->lines[doc->cur_line].len,
                                  doc->lines[doc->cur_line + 1].buf,
                                  doc->lines[doc->cur_line + 1].len);
                doc_remove_line_at(doc, doc->cur_line + 1);
                doc->dirty = 1;
            }
            break;

        case AUI_KEY_ENTER:
        case AUI_KEY_CR:
            doc_insert_text(doc, "\n", 1);
            break;

        case AUI_KEY_TAB:
            doc_insert_text(doc, "    ", 4);
            break;

        default:
            if ((key >= 0x20u && key <= 0x7Eu) || (key >= 0x80u && key <= 0x10FFFFu)) {
                char u8[5];
                size_t ulen = aui_utf8_encode(key, u8);
                doc_insert_text(doc, u8, ulen);
            }
            break;
    }

    ensure_cursor_visible(ed, &L);
}

int main(int argc, char **argv) {
    aui_win_t win;
    if (aui_open(&win, "Metin D\xc3\xbczenleyici (Ring-3)", 880, 580) < 0) {
        fprintf(stderr, "[metin_r3] aui_open failed\n");
        return 1;
    }

    editor_t ed;
    memset(&ed, 0, sizeof(ed));
    ed.blink_epoch_ms = aui_now_ms();

    if (argc > 1 && argv[1] && argv[1][0]) {
        doc_load_file(&ed, argv[1]);
    } else {
        doc_reset_empty(&ed.doc, "not.txt");
        set_toast(&ed, "Haz\xc4\xb1r (Ring-3 izole CR3)", AUI_COL_ACCENT_HI, 2500);
    }

    render_editor(&win, &ed);
    aui_present(&win);

    uint64_t last_blink = aui_now_ms();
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
                        if (ed.dragging) {
                            layout_t L = compute_layout(&win);
                            move_cursor_to_xy(&ed, &L, ev.x, ev.y, 1);
                            ensure_cursor_visible(&ed, &L);
                            need_redraw = 1;
                        } else if (ev.y < TOOLBAR_H) {
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            layout_t L = compute_layout(&win);
                            if (aui_rect_contains(L.btn_new, ev.x, ev.y)) {
                                doc_reset_empty(&ed.doc, "not.txt");
                                ed.scroll_x = 0;
                                ed.scroll_y = 0;
                                ed.path_edit = 0;
                                set_toast(&ed, "Yeni belge", AUI_COL_ACCENT_HI, 1500);
                            } else if (aui_rect_contains(L.btn_save, ev.x, ev.y)) {
                                ed.path_edit = 0;
                                doc_save_file(&ed);
                            } else if (aui_rect_contains(L.btn_copy, ev.x, ev.y)) {
                                editor_copy_sel(&ed);
                            } else if (aui_rect_contains(L.btn_cut, ev.x, ev.y)) {
                                editor_copy_sel(&ed);
                                if (doc_has_sel(&ed.doc)) doc_delete_sel(&ed.doc);
                            } else if (aui_rect_contains(L.btn_paste, ev.x, ev.y)) {
                                editor_paste(&ed);
                                ensure_cursor_visible(&ed, &L);
                            } else if (aui_rect_contains(L.path_pill, ev.x, ev.y)) {
                                ed.path_edit = 1;
                                snprintf(ed.path_buf, sizeof(ed.path_buf), "%s", ed.doc.path);
                                ed.path_len = strlen(ed.path_buf);
                            } else if (ev.y >= TOOLBAR_H && ev.y < (int32_t)win.h - STATUSBAR_H) {
                                ed.path_edit = 0;
                                ed.dragging = 1;
                                move_cursor_to_xy(&ed, &L, ev.x, ev.y,
                                                  (ev.mods & ARCTIAN_MOD_SHIFT) != 0);
                                ed.blink_epoch_ms = aui_now_ms();
                            }
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_UP:
                        if (ev.delta == 1) ed.dragging = 0;
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL: {
                        layout_t L = compute_layout(&win);
                        if (ev.delta > 0) {
                            ed.scroll_y = (ed.scroll_y > 3) ? (ed.scroll_y - 3) : 0;
                        } else if (ev.delta < 0 && ed.doc.count > (size_t)L.vis_lines) {
                            size_t max_s = ed.doc.count - (size_t)L.vis_lines;
                            ed.scroll_y += 3;
                            if (ed.scroll_y > max_s) ed.scroll_y = max_s;
                        }
                        need_redraw = 1;
                        break;
                    }

                    case ARCTIAN_EV_KEY_DOWN:
                        handle_editor_key(&ed, &win, ev.key, ev.mods);
                        need_redraw = 1;
                        break;

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        uint64_t now = aui_now_ms();
        if (now - last_blink >= 500ull) {
            last_blink = now;
            need_redraw = 1;
        }

        if (win.open && need_redraw) {
            render_editor(&win, &ed);
            aui_present(&win);
        }
    }

    aui_close(&win);
    doc_free(&ed.doc);
    return 0;
}
