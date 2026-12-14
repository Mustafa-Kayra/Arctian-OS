/* Arctian native shell variant. See docs/ai/POND.md for design provenance.
 * LVGL owns the widgets; window records, workspaces, settings, app
 * permissions, controls and notifications stay in the existing services. */
#include "dsk.h"
#include "typography.h"

#define GAP    ui_unit(UI_GAP)
#define MARGIN ui_unit(10)
#define WIDE   ui_unit(152)
#define SLIM   ui_unit(54)
#define ROW    ui_unit(44)
#define RADIUS ui_unit(UI_RADIUS)
#define PAD    ui_unit(UI_INSET)
#define ICON   ui_unit(UI_ICON)
#define STROKE 1
enum { INK = 0xFAF8F0, MUTED = 0xD3D0C8, LIME = 0xC1FF60, GRAPHITE = 0x202020 };
static lv_obj_t *rail, *edge_hint, *clock_face, *date_face, *map, *rows[4], *drag_ring;
static lv_obj_t *launcher, *body, *query, *tiles, *tips, *audio, *network, *charge;
static int grid_y, footer, max_rows;
static lv_font_t *display, *serif;
static int display_px, tile_h, tile_gap, bar_w;
static lv_group_t *search_group, *rail_keys;
static int compact, redraw, state, first_app, pending, battery;
static int scroll[4];
static int rail_w, tile_w, ncols, drag_ws;
static uint64_t last_tick;
static uint32_t last_layout;
static int sw(void) { return g_asi->gfx->width(); }
static int sh(void) { return g_asi->gfx->height(); }
int pond_active(void) { return rail != 0; }
int pond_status(void) { return state; }
int pond_launcher_open(void) { return launcher != 0; }
int pond_rail_edge(void) { return MARGIN + rail_w; }
lv_group_t *pond_desktop_keys(void) { return rail_keys ? rail_keys : g_desktop_group; }

/* A fixed-size key fits set_kv_t even for long UTF-8 names. Existing
 * settings are not migrated; only a deliberate selection writes a key.
 * A name discriminator avoids carrying themes between reused UIDs. */
static int user_key(char key[24], int index) {
    uint32_t uid = index < 0 ? arctian_auth_current_uid() : arctian_auth_user_uid(index);
    const char *name = index < 0 ? arctian_auth_current() : arctian_auth_user_name(index);
    if (!uid || !name || !*name) return 0;
    uint32_t hash = 2166136261u;
    while (*name) hash = (hash ^ (unsigned char)*name++) * 16777619u;
    lv_snprintf(key, 24, "theme_%08x_%08x", (unsigned)uid, (unsigned)hash);
    return 1;
}

int pond_for_user(int index) {
    char key[24];
    return user_key(key, index) && s_eq(kv_get(key, ""), "pond");
}

static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, int r, uint32_t col, int opa) {
    lv_obj_t *o = lv_obj_create(p);
    if (!o) return 0;
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    return o;
}

static void border(lv_obj_t *o, uint32_t color, int opacity) {
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_border_opa(o, opacity, 0);
    lv_obj_set_style_border_post(o, true, 0);
}

static lv_obj_t *text(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color) {
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_clickable(l, false);
    lv_obj_set_style_text_font(l, font ? font : adl_font(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, s);
    ui_center(l);
    return l;
}

static void symbol(lv_obj_t *p, const char *svg, int size) {
    lv_obj_t *ic = make_icon(p, svg, size);
    if (ic) {
        lv_obj_set_clickable(ic, false);
        lv_obj_center(ic);
    }
}

static void interactive(lv_obj_t *o, lv_event_cb_t cb, intptr_t data) {
    lv_obj_set_clickable(o, true);
    lv_obj_set_style_bg_color(o, lv_color_hex(INK), LV_STATE_HOVERED);
    lv_obj_set_style_bg_opa(o, 40, LV_STATE_HOVERED);
    lv_obj_set_style_bg_color(o, lv_color_hex(INK), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, 64, LV_STATE_PRESSED);
    ui_key_focus(o, LIME);
    lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, (void *)data);
}

static void frost(lv_obj_t *o) {
    lv_obj_set_style_radius(o, ui_unit(17), 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(GRAPHITE), 0);
    lv_obj_set_style_bg_opa(o, adl_contrast() ? 255 : 224, 0);
    border(o, INK, adl_contrast() ? 200 : 38);
}

void pond_panel(lv_obj_t *p) {
    if (rail && !adl_light() && !adl_contrast()) frost(p);
}

/* The launcher is a view over the same registry and predicate as Start.
 * Launch/close on the next shell tick, never from a widget being deleted. */
enum { WAIT = -2, CLOSE = -1 };
static void dismiss(void) {
    if (!launcher) return;
    lv_indev_t *kp = lv_port_get_keypad();
    if (kp && lv_indev_get_group(kp) == search_group) {
        winrec_t *r = winrec_top();
        if (lv_indev_get_state(kp) == LV_INDEV_STATE_PRESSED) lv_indev_wait_release(kp);
        lv_indev_reset(kp, 0);
        lv_indev_set_group(kp, (r && r->fgroup && lv_group_get_obj_count(r->fgroup))
                               ? r->fgroup : pond_desktop_keys());
    }
    lv_obj_delete(launcher);
    lv_group_delete(search_group);
    search_group = 0;
    launcher = body = tiles = query = tips = 0;
    pending = WAIT;
}

static void tile_clicked(lv_event_t *e) {
    pending = (int)(intptr_t)lv_event_get_user_data(e);
}

static void escape_key(lv_event_t *e) {
    if (lv_event_get_key(e) == LV_KEY_ESC) pending = CLOSE;
}

static void results(lv_event_t *e) {
    (void)e;
    const char *q = lv_textarea_get_text(query);
    lv_obj_clean(tiles);
    lv_obj_scroll_to_y(tiles, 0, LV_ANIM_OFF);
    first_app = -1;
    int count = 0;
    for (int i = 0; i < app_total(); i++) {
        const arctian_app_t *a = app_get(i);
        if (!a || (a->flags & ARCTIAN_APP_NO_DESKTOP)) continue;
        if (*q && !sm_ci_has(a->title, q) && !sm_ci_has(a->name, q) &&
            !sm_ci_has(a->category, q)) continue;
        if (first_app < 0) first_app = i;
        int x = (count % ncols) * (tile_w + tile_gap);
        int y = count / ncols * (tile_h + tile_gap);
        lv_obj_t *tile = box(tiles, x, y, tile_w, tile_h, RADIUS, INK, 19);
        border(tile, INK, adl_contrast() ? 154 : 18);
        interactive(tile, tile_clicked, i);
        lv_obj_add_event_cb(tile, escape_key, LV_EVENT_KEY, 0);
        lv_obj_set_scroll_on_focus(tile, true);
        lv_group_add_obj(search_group, tile);
        lv_obj_t *ic = make_app_icon(tile, a, ICON);
        ui_tile_icon(ic, ICON, PAD, false);
        lv_obj_t *t = text(tile, a->title, serif, INK);
        ui_caption(t, serif, tile_w - 2 * (PAD + STROKE), PAD + ICON + GAP, LV_TEXT_ALIGN_LEFT);
        count++;
    }
    if (!count) text(tiles, "Eşleşen uygulama yok", serif, MUTED);
    /* Tab and Enter have no targets until a match appears. */
    lv_obj_set_hidden(tips, !count);
    /* Collapse unused rows without moving the input under the pointer. */
    int used = LV_CLAMP(1, (count + ncols - 1) / ncols, max_rows);
    int content = used * (tile_h + tile_gap) - tile_gap;
    lv_obj_set_height(tiles, content);
    lv_obj_set_y(tips, grid_y + content);
    lv_obj_set_height(body, grid_y + content + (count ? footer : GAP) + 2 * STROKE);
}

static void accept(lv_event_t *e) {
    (void)e;
    if (first_app >= 0) pending = first_app;
}

void pond_toggle_launcher(void) {
    if (!rail) return;
    if (launcher) { dismiss(); return; }
    if (g_modal || g_launch_overlay) return;
    if (g_cal_overlay) { lv_obj_delete(g_cal_overlay); g_cal_overlay = 0; }
    net_panel_close();
    bat_panel_close();
    qc_close_panels();
    pending = WAIT;
    search_group = lv_group_create();
    if (!search_group) return;
    launcher = box(lv_screen_active(), 0, 0, sw(), sh(), 0, 0x11131C, 84);
    if (!launcher) { lv_group_delete(search_group); search_group = 0; return; }
    lv_obj_set_clickable(launcher, true);
    lv_obj_add_event_cb(launcher, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)CLOSE);
    /* Fit whole rows. Never expose a sliver of the next row beneath the
     * shortcut bar; changing the search text leaves the input stationary. */
    int w = LV_MIN(sw() - 2 * MARGIN, ui_unit(704));
    int inset = ui_unit(22);
    lv_font_t *search_font = ui_reader(UI_REGULAR, ui_unit(28));
    lv_font_t *hint_font = adl_font_get(ui_unit(14));
    int header = lv_font_get_line_height(search_font) + ui_unit(40);
    footer = lv_font_get_line_height(hint_font) + ui_unit(28);
    grid_y = header + ui_unit(16);
    int line = lv_font_get_line_height(serif);
    tile_gap = ui_unit(12);
    tile_h = 2 * (PAD + STROKE) + ICON + GAP + 2 * line + (line + 7) / 12;
    int nr = (sh() - 2 * MARGIN - grid_y - footer + tile_gap) / (tile_h + tile_gap);
    max_rows = LV_CLAMP(1, nr, 3);
    int grid_h = max_rows * (tile_h + tile_gap) - tile_gap;
    int h = grid_y + grid_h + footer + 2 * STROKE;
    int inner = w - 2 * (inset + STROKE);
    ncols = inner < ui_unit(512) ? 2 : 3;
    tile_w = (inner + tile_gap) / ncols - tile_gap;
    inner = ncols * (tile_w + tile_gap) - tile_gap;
    body = box(launcher, (sw()-w)/2, (sh()-h)/2, w, h, ui_unit(24),
                         GRAPHITE, adl_contrast() ? 255 : 240);
    lv_obj_set_clickable(body, true);
    border(body, INK, adl_contrast() ? 180 : 42);
    lv_obj_t *field = box(body, inset, 0, inner, header, 0, 0, 0);
    int lens_size = ui_unit(24);
    lv_obj_t *lens = make_icon(field, SVG_DK_SEARCH, lens_size);
    if (lens) lv_obj_align(lens, LV_ALIGN_RIGHT_MID, 0, 0);
    query = lv_textarea_create(field);
    lv_obj_remove_style_all(query);
    lv_textarea_set_one_line(query, true);
    lv_textarea_set_max_length(query, 64);
    lv_obj_set_style_text_font(query, search_font, 0);
    lv_obj_set_style_text_font(query, search_font, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_color(query, lv_color_hex(INK), 0);
    lv_obj_set_style_text_color(query, lv_color_hex(MUTED), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_color(query, lv_color_hex(LIME), LV_PART_CURSOR);
    lv_obj_set_style_border_side(query, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_width(query, ui_unit(2), LV_PART_CURSOR);
    lv_obj_set_size(query, inner - lens_size - PAD, LV_SIZE_CONTENT);
    lv_obj_align(query, LV_ALIGN_LEFT_MID, 0, ui_optical_mid(search_font));
    lv_textarea_set_placeholder_text(query, "Uygulama ara");
    lv_group_add_obj(search_group, query);
    lv_obj_add_event_cb(query, results, LV_EVENT_VALUE_CHANGED, 0);
    lv_obj_add_event_cb(query, accept, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(query, escape_key, LV_EVENT_KEY, 0);
    box(body, inset, header, inner, STROKE, 0, INK, 42);
    tiles = box(body, inset, grid_y, inner, grid_h, 0, 0, 0);
    lv_obj_set_scrollable(tiles, true);
    lv_obj_set_scroll_dir(tiles, LV_DIR_VER);
    tips = box(body, inset, grid_y + grid_h, inner, footer, 0, 0, 0);
    const char *keys[] = { "Tab", "Enter", "Esc" };
    const char *verbs[] = { "Seç", "Aç", "Kapat" };
    int x = 0;
    for (int i = 0; i < 3; i++) {
        int kw = ui_text_width(hint_font, keys[i]) + PAD;
        lv_obj_t *key = box(tips, 0, 0, kw, hint_font->line_height + GAP, GAP, INK, 27);
        lv_obj_align(key, LV_ALIGN_LEFT_MID, x, 0);
        text(key, keys[i], hint_font, INK);
        x += kw + GAP;
        lv_obj_t *verb = text(tips, verbs[i], hint_font, MUTED);
        lv_obj_align(verb, LV_ALIGN_LEFT_MID, x, ui_optical_mid(hint_font));
        x += ui_text_width(hint_font, verbs[i]) + 2 * GAP;
    }
    results(0);
    lv_group_focus_obj(query);
    lv_indev_t *kp = lv_port_get_keypad();
    if (kp) lv_indev_set_group(kp, search_group);
    if (!g_reduce_motion) lv_obj_fade_in(body, 150, 0);
}

/* Three real windows per page. Empty slots launch on that workspace.
 * A pointer capture pins the map until release, even if a window exits. */
typedef struct {
    winrec_t *record;
    lv_obj_t *win;
    int pid;
} slot_t;
static slot_t slots[4][3];
static slot_t *pressed;
static lv_point_t origin;

static int valid_slot(slot_t *slot) {
    winrec_t *r = slot->record;
    return winrec_alive(r) && r->win == slot->win && r->pid == slot->pid;
}

static void go(lv_event_t *e) {
    int ws = (int)(intptr_t)lv_event_get_user_data(e);
    workspace_switch(ws-g_ws);
}

static void page(lv_event_t *e) {
    int ws = (int)(intptr_t)lv_event_get_user_data(e);
    scroll[ws] += 3;
    redraw = 1;
}

static void new_app(lv_event_t *e) {
    go(e);
    pond_toggle_launcher();
}

static void drag_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    slot_t *s = lv_event_get_user_data(e);
    if (code == LV_EVENT_PRESSED) {
        pressed = s;
        drag_ws = -1;
        lv_indev_get_point(lv_indev_active(), &origin);
        return;
    }
    if (pressed != s) return;
    if (code == LV_EVENT_PRESSING && valid_slot(s)) {
        lv_point_t at;
        lv_indev_get_point(lv_indev_active(), &at);
        if (!drag_ring && at.x-origin.x > -6 && at.x-origin.x < 6 &&
            at.y-origin.y > -6 && at.y-origin.y < 6) return;
        if (!drag_ring) {
            drag_ring = box(rail, 0, 0, ICON, ICON, LV_RADIUS_CIRCLE, LIME, 50);
            border(drag_ring, LIME, 240);
        }
        lv_obj_set_pos(drag_ring, at.x-MARGIN-ICON/2, at.y-MARGIN-ICON/2);
        drag_ws = -1;
        for (int i = 0; i < workspace_count() && rows[i]; i++) {
            lv_area_t a;
            lv_obj_get_coords(rows[i], &a);
            int hit = at.x >= a.x1 && at.x <= a.x2 && at.y >= a.y1 && at.y <= a.y2;
            if (hit) drag_ws = i;
            lv_obj_set_style_bg_opa(rows[i], hit ? 94 : (i == g_ws ? 36 : 0), 0);
        }
    }
    if (code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    int moved = drag_ring != 0;
    if (drag_ring) { lv_obj_delete(drag_ring); drag_ring = 0; }
    pressed = 0;
    redraw = 1;
    if (code != LV_EVENT_RELEASED || !valid_slot(s)) return;
    winrec_t *r = s->record;
    if (moved) {
        if (drag_ws >= 0 && drag_ws < workspace_count() && r->ws != drag_ws) {
            r->ws = drag_ws;
            workspace_apply();
            tb_ws_refresh();
        }
    } else {
        workspace_switch(r->ws - g_ws);
        r->ws_hidden = 0;
        lv_obj_set_hidden(r->win, false);
        lv_obj_move_foreground(r->win);
        win_refresh_style();
        update_app_indicators();
    }
}

static void map_rows(winrec_t *top) {
    for (int i = 0; i < 4; i++) rows[i] = 0;
    for (int i = 0; i < workspace_count(); i++) {
        int inset = GAP / 2;
        int rw = rail_w - 2 * (inset + STROKE);
        int rh = ROW - inset;
        lv_obj_t *row = rows[i] = box(map, inset, inset+i*ROW, rw, rh, RADIUS,
                                      INK, i == g_ws ? 36 : 0);
        interactive(row, go, i);
        lv_group_add_obj(rail_keys, row);
        lv_obj_set_style_bg_opa(row, i == g_ws ? 54 : 32, LV_STATE_HOVERED);
        char number[] = { (char)('1'+i), 0 };
        int badge = compact ? rh - GAP : ui_unit(20);
        lv_obj_t *key = box(row, 0, 0, badge, badge, LV_RADIUS_CIRCLE, LIME, i == g_ws ? 255 : 0);
        lv_obj_align(key, compact ? LV_ALIGN_CENTER : LV_ALIGN_LEFT_MID, compact ? 0 : inset, 0);
        text(key, number, adl_font_get(ui_unit(compact ? 17 : 13)), i == g_ws ? GRAPHITE : MUTED);
        if (compact) continue;
        winrec_t *wins[MAX_WINS];
        int count = 0;
        for (int j = 0; j < MAX_WINS; j++) {
            winrec_t *r = g_recs[j];
            if (r && r->win && r->ws == i) wins[count++] = r;
        }
        if (scroll[i] >= count) scroll[i] = 0;
        int offset = badge + 2 * inset;
        int pager = count > 3 ? ui_unit(17) : 0;
        int pitch = (rw - offset - pager) / 3;
        int diameter = LV_MIN(rh - inset, pitch - STROKE);
        for (int j = 0; j < 3; j++) {
            int n = scroll[i]+j;
            lv_obj_t *dot = box(row, 0, 0, diameter, diameter, LV_RADIUS_CIRCLE,
                                 GRAPHITE, n < count ? 175 : 0);
            lv_obj_align(dot, LV_ALIGN_LEFT_MID, offset + j*pitch + (pitch-diameter)/2, 0);
            if (n >= count) {
                interactive(dot, new_app, i);
                int ds = ui_unit(5);
                lv_obj_t *d = box(dot, 0, 0, ds, ds, LV_RADIUS_CIRCLE, INK, 112);
                lv_obj_center(d);
                continue;
            }
            winrec_t *r = wins[n];
            slot_t *s = &slots[i][j];
            *s = (slot_t){r, r->win, r->pid};
            lv_obj_set_clickable(dot, true);
            lv_obj_set_press_lock(dot, true);
            lv_obj_add_event_cb(dot, drag_event, LV_EVENT_ALL, s);
            lv_obj_set_style_bg_color(dot, lv_color_hex(0x666360), LV_STATE_HOVERED);
            lv_obj_set_style_bg_color(dot, lv_color_hex(0x787673), LV_STATE_PRESSED);
            border(dot, r == top ? LIME : INK, r == top ? 255 : 52);
            if (!r->ws_hidden && lv_obj_is_hidden(r->win))
                lv_obj_set_style_opa(dot, 130, 0);
            int idx = app_idx_by_title(r->title);
            const arctian_app_t *app = idx >= 0 ? app_get(idx) : 0;
            lv_obj_t *ic = app ? make_app_icon(dot, app, LV_MIN(diameter-GAP, ui_unit(22))) : 0;
            if (ic) {
                lv_obj_set_clickable(ic, false);
                lv_obj_center(ic);
            } else {
                lv_obj_t *t = text(dot, r->title, adl_font_get(ui_unit(13)), INK);
                lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_CLIP);
                lv_obj_set_size(t, ui_unit(13), ui_unit(17));
            }
        }
        if (count > 3) {
            lv_obj_t *next = box(row, 0, 0, pager, rh - GAP, GAP, INK, 12);
            lv_obj_align(next, LV_ALIGN_RIGHT_MID, 0, 0);
            interactive(next, page, i);
            text(next, "›", adl_font_get(ui_unit(19)), INK);
        }
    }
}

enum { START, COLLAPSE, WIFI, VOLUME, SETTINGS, NOTIFY, LOCK, POWER, MIN, MAXIMIZE, CLOSE_WIN };

static void invoke(lv_event_t *e) {
    int action = (int)(intptr_t)lv_event_get_user_data(e);
    if (action != NOTIFY && action != VOLUME) qc_close_panels();
    switch (action) {
        case START: pond_toggle_launcher(); break;
        case COLLAPSE: compact = !compact; redraw = 2; break;
        case WIFI: open_network_panel(); break;
        case VOLUME: qc_show_quick(); break;
        case SETTINGS: arctian_shell_launch("settings"); break;
        case NOTIFY: qc_unread_clear(); qc_show_notif(); break;
        case LOCK: g_lock_request = 1; break;
        case POWER: open_power_dialog(); break;
        case MIN: win_active_minimize(); break;
        case MAXIMIZE: win_active_toggle_max(); break;
        case CLOSE_WIN: win_active_close(); break;
    }
}

static lv_obj_t *card(int y, int h) {
    lv_obj_t *p = box(rail, 0, y, rail_w, h, 16, GRAPHITE, 224);
    frost(p);
    lv_obj_set_clickable(p, true);
    return p;
}

static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, int action, const char *svg) {
    lv_obj_t *o = box(p, x, y, w, h, RADIUS, INK, 0);
    interactive(o, invoke, action);
    if (rail_keys) {
        lv_group_add_obj(rail_keys, o);
        adl_focus_ring_attach(o);
    }
    if (svg) symbol(o, svg, ui_unit(UI_SYMBOL));
    return o;
}

static void refresh(void) {
    if (clock_face && g_clock_label && g_clock_last_sec >= 0) {
        const char *s = lv_label_get_text(g_clock_label);
        char brief[6];
        if (compact) { bin_copy(brief, sizeof(brief), s); s = brief; }
        if (!s_eq(s, lv_label_get_text(clock_face))) lv_label_set_text(clock_face, s);
    }
    if (date_face && g_asi->time && g_asi->time->now) {
        asi_datetime_t dt;
        if (g_asi->time->now(&dt) && dt.month >= 1 && dt.month <= 12 && dt.day > 0) {
            int day = (cal_first_wday(dt.year, dt.month)+dt.day-1)%7;
            char tmp[48];
            lv_snprintf(tmp, sizeof(tmp), "%s\n%02d.%02d", g_wday_tr[day], dt.day, dt.month);
            if (!s_eq(tmp, lv_label_get_text(date_face))) lv_label_set_text(date_face, tmp);
        }
    }
    if (network) {
        int up = g_asi->net && g_asi->net->link_up && g_asi->net->link_up();
        int opacity = up ? 255 : 65;
        if (lv_obj_get_style_bg_opa(network, 0) != opacity)
            lv_obj_set_style_bg_opa(network, opacity, 0);
    }
    if (audio && g_asi->audio && g_asi->audio->volume) {
        int level = g_asi->audio->volume();
        if (level >= 0 && level <= 100 && lv_obj_get_width(audio) != bar_w*level/100)
            lv_obj_set_width(audio, bar_w*level/100);
    }
    int present = g_asi->power && g_asi->power->present && g_asi->power->present();
    if (battery != present) { battery = present; redraw = 1; }
    if (charge && present && g_asi->power->percent) {
        int pct = g_asi->power->percent();
        if (pct >= 0 && pct <= 100) lv_label_set_text_fmt(charge, "%d%%", pct);
    }
}

/* Equal hit targets use exact subdivisions: remainder pixels are distributed
 * across the row rather than squeezed into the last control. */
static lv_obj_t *control(lv_obj_t *parent, int y, int height, int index, int total,
                         int action, const char *svg) {
    int inset = GAP/2;
    int room = rail_w - 2 * (inset + STROKE);
    int start = room * index / total;
    int end = room * (index + 1) / total;
    return button(parent, inset + start, y, end - start, height, action, svg);
}

static void clock_card(int h) {
    lv_obj_t *p = card(0, h);
    lv_obj_add_event_cb(p, clock_btn_cb, LV_EVENT_CLICKED, 0);
    if (compact) {
        clock_face = text(p, "", adl_font_get(ui_unit(13)), INK);
        return;
    }
    lv_font_t *calendar = adl_font_get(ui_unit(13));
    int date_w = ui_text_width(calendar, "00.00") + GAP;
    int width = rail_w - date_w - 3 * GAP - 2 * STROKE;
    int px = ui_unit(g_opt_clock24 ? 34 : 22);
    const char *sample = g_opt_clock24 ? "00:00" : "00:00 AM";
    if (!display) display = lv_tiny_ttf_create_data_ex(font_plex, font_plex_len, px,
                                                       LV_FONT_KERNING_NORMAL, 24);
    if (display && display_px != px) {
        lv_tiny_ttf_set_size(display, px);
        int needed = ui_text_width(display, sample);
        if (needed > width) lv_tiny_ttf_set_size(display, px * width / needed);
        display_px = px;
    }
    lv_obj_t *digits = box(p, 0, 0, width, h - 2 * STROKE, 0, 0, 0);
    lv_obj_align(digits, LV_ALIGN_LEFT_MID, GAP, 0);
    clock_face = text(digits, "", display, INK);
    lv_obj_t *date = box(p, 0, 0, date_w, h - 2 * (GAP + STROKE), GAP, INK, 25);
    lv_obj_align(date, LV_ALIGN_RIGHT_MID, -GAP, 0);
    date_face = text(date, "", calendar, INK);
    lv_obj_set_style_text_line_space(date_face, 0, 0);
}

static void build_rail(winrec_t *top) {
    int animate = redraw == 2;
    if (animate) qc_close_panels();
    lv_obj_clean(rail);
    audio = network = clock_face = date_face = charge = 0;
    rail_w = compact ? SLIM : WIDE;
    /* Keep the grip inside the LVGL parent bounds: a fully offscreen
     * parent can be culled before its children are drawn. */
    lv_obj_set_width(rail, rail_w + GAP + 4);
    /* Show just one small handle instead of a slice of every card. */
    int grip_h = ui_unit(56);
    edge_hint = box(rail, rail_w + GAP, (sh()-2*MARGIN-grip_h)/2,
                    4, grip_h, 2, GRAPHITE, 220);
    if (edge_hint) lv_obj_set_hidden(edge_hint, true);
    int y = 0, bottom = sh()-2*MARGIN, count = qc_unread_count();
    int inset = GAP/2;
    int key_h = ui_unit(40);
    int short_screen = sh() < ui_unit(610);
    if (g_opt_clockshow && !(compact && short_screen)) {
        int h = compact ? key_h + GAP : ui_unit(62);
        clock_card(h);
        y += h+GAP;
    }
    int mh = workspace_count()*ROW + GAP + 2 * STROKE;
    map = card(y, mh);
    map_rows(top);
    y += mh+GAP;
    int search_h = key_h + GAP + 2 * STROKE;
    lv_obj_t *search = card(y, search_h);
    lv_obj_add_event_cb(search, invoke, LV_EVENT_CLICKED, (void *)(intptr_t)START);
    lv_obj_set_style_border_opa(search, 110, LV_STATE_HOVERED);
    lv_obj_set_style_border_opa(search, 210, LV_STATE_PRESSED);
    lv_obj_t *ic = make_icon(search, SVG_DK_SEARCH, ui_unit(UI_SYMBOL));
    if (ic) {
        lv_obj_set_clickable(ic, false);
        lv_obj_align(ic, compact ? LV_ALIGN_CENTER : LV_ALIGN_LEFT_MID, compact ? 0 : PAD, 0);
    }
    lv_group_add_obj(rail_keys, search);
    ui_key_focus(search, LIME);
    if (!compact) {
        lv_obj_t *t = text(search, "Ara", serif, INK);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, PAD + ui_unit(UI_SYMBOL) + GAP, ui_optical_mid(serif));
        lv_font_t *key = adl_font_get(ui_unit(13));
        lv_obj_t *tip = box(search, 0, 0, ui_text_width(key, "Win") + PAD,
                            key->line_height + GAP, GAP, INK, 28);
        lv_obj_align(tip, LV_ALIGN_RIGHT_MID, -PAD, 0);
        text(tip, "Win", key, MUTED);
    }
    y += search_h+GAP;
    int dock_h = (compact ? 4 : 1)*key_h + GAP + 2*STROKE;
    int info_h = (compact && !short_screen ? 2 : 1)*key_h + GAP + 2*STROKE;
    bottom -= dock_h;
    lv_obj_t *dock = card(bottom, dock_h);
    for (int i = 0; i < 4; i++) {
        static const int ids[] = {WIFI, VOLUME, SETTINGS, COLLAPSE};
        const char *icons[] = {SVG_DK_WIFI, SVG_DK_SLIDERS, SVG_SETTINGS, 0};
        lv_obj_t *o = control(dock, inset + (compact ? i * key_h : 0), key_h,
                              compact ? 0 : i, compact ? 1 : 4, ids[i], icons[i]);
        if (i == 0) {
            int ds = ui_unit(6);
            network = box(o, 0, 0, ds, ds, LV_RADIUS_CIRCLE, LIME, 0);
            lv_obj_align(network, LV_ALIGN_TOP_RIGHT, -inset, inset);
        }
        if (i == 1) {
            bar_w = ui_unit(UI_SYMBOL);
            lv_obj_t *track = box(o, 0, 0, bar_w, ui_unit(2), GAP, INK, 60);
            lv_obj_align(track, LV_ALIGN_BOTTOM_MID, 0, -inset);
            audio = box(track, 0, 0, 0, ui_unit(2), GAP, LIME, 255);
        }
        if (i == 3) text(o, compact ? "›" : "‹", adl_font_get(ui_unit(25)), INK);
    }
    bottom -= info_h+GAP;
    lv_obj_t *info = card(bottom, info_h);
    lv_obj_t *bell = control(info, inset, key_h, 0, compact ? 1 : 3, NOTIFY, SVG_DK_BELL);
    if (count) {
        int ds = ui_unit(7);
        lv_obj_t *mark = box(bell, 0, 0, ds, ds, LV_RADIUS_CIRCLE, LIME, 255);
        lv_obj_align(mark, LV_ALIGN_TOP_RIGHT, -inset, inset);
    }
    if (!compact || !short_screen) {
        static const char padlock[] =
            "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#E9E6DD\" stroke-width=\"1.8\">"
            "<rect x=\"5\" y=\"10\" width=\"14\" height=\"11\" rx=\"3\"/>"
            "<path d=\"M8 10V7a4 4 0 0 1 8 0v3M12 14v3\"/></svg>";
        control(info, inset + (compact ? key_h : 0), key_h,
                compact ? 0 : 1, compact ? 1 : 3, LOCK, padlock);
    }
    if (!compact) control(info, inset, key_h, 2, 3, POWER, SVG_POWER);
    lv_font_t *caption = adl_font_get(ui_unit(15));
    int title_h = caption->line_height;
    int ctrl_h = title_h + key_h + 2 * GAP + 2 * STROKE;
    if (!compact && top && y+ctrl_h+GAP <= bottom) {
        lv_obj_t *ctrl = card(y, ctrl_h);
        lv_obj_t *name = text(ctrl, top->title, caption, INK);
        lv_obj_set_size(name, rail_w - 2*PAD, title_h);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(name, LV_ALIGN_TOP_MID, 0, GAP);
        int buttons_y = GAP + title_h + inset;
        control(ctrl, buttons_y, key_h, 0, 3, MIN, SVG_MIN);
        control(ctrl, buttons_y, key_h, 1, 3, MAXIMIZE, SVG_MAX);
        control(ctrl, buttons_y, key_h, 2, 3, CLOSE_WIN, SVG_CLOSE);
        y += ctrl_h + GAP;
    }
    lv_font_t *meta = adl_font_get(ui_unit(13));
    int notice_h = 3*GAP + meta->line_height + title_h + 2*STROKE;
    if (!compact && count && bottom-y >= notice_h+GAP && qc_latest_title()) {
        lv_obj_t *notice = card(y, notice_h);
        lv_obj_add_event_cb(notice, invoke, LV_EVENT_CLICKED, (void *)(intptr_t)NOTIFY);
        lv_obj_t *t = text(notice, "", meta, LIME);
        lv_label_set_text_fmt(t, "Bildirimler · %d", count);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, PAD, GAP);
        t = text(notice, qc_latest_title(), caption, INK);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_set_size(t, rail_w-2*PAD, title_h);
        lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(t, LV_ALIGN_BOTTOM_LEFT, PAD, -GAP);
        y += notice_h + GAP;
    }
    if (!compact && battery && bottom-y >= search_h+GAP) {
        lv_obj_t *power = card(bottom-search_h-GAP, search_h);
        lv_obj_add_event_cb(power, battery_btn_cb, LV_EVENT_CLICKED, 0);
        lv_obj_t *bat = make_icon(power, SVG_TB_BATTERY_D, ui_unit(UI_SYMBOL));
        if (bat) lv_obj_align(bat, LV_ALIGN_LEFT_MID, PAD, 0);
        charge = text(power, "Pil", caption, INK);
        lv_obj_align(charge, LV_ALIGN_RIGHT_MID, -PAD, ui_optical_mid(caption));
    }
    /* Adding the first item during an Enter key event can mark it as
     * keyboard-focused even while Settings owns the keypad. */
    lv_indev_t *kp = lv_port_get_keypad();
    lv_obj_t *focused = lv_group_get_focused(rail_keys);
    if (focused && kp && lv_indev_get_group(kp) != rail_keys)
        lv_obj_set_focus_key(focused, false);
    redraw = 0;
    refresh();
    if (animate && !g_reduce_motion) lv_obj_fade_in(rail, 150, 0);
}

/* Use the compositor order, not a shadow list of windows. An open modal
 * must stay above the rail; raise it only when the top window overtakes it. */
static uint32_t layout(winrec_t *top) {
    uint32_t sig = (uint32_t)(uintptr_t)top ^ (uint32_t)g_ws;
    sig = sig*31 + workspace_count();
    sig = sig*31 + g_opt_clockshow + 2*g_opt_clock24;
    sig = sig*31 + qc_unread_count();
    for (int i = 0; i < MAX_WINS; i++) {
        winrec_t *r = g_recs[i];
        if (!r || !r->win) continue;
        sig = sig*31 + (uint32_t)(uintptr_t)r->win;
        sig = sig*31 + r->ws*4 + 2*r->ws_hidden + lv_obj_is_hidden(r->win);
        for (const char *p = r->title; *p; p++) sig = sig*31 + (unsigned char)*p;
    }
    return sig;
}

int pond_over_rail(void) {
    if (!rail) return 0;
    if (pressed) return 1;
    int x = g_asi->input->mouse_x(), y = g_asi->input->mouse_y();
    if (lv_obj_get_x(rail) < 0) return x <= 4;
    if (x < MARGIN || x > pond_rail_edge()) return 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(rail); i++) {
        lv_obj_t *p = lv_obj_get_child(rail, i);
        if (p == edge_hint) continue;
        if (y >= MARGIN+lv_obj_get_y(p) && y < MARGIN+lv_obj_get_y(p)+lv_obj_get_height(p))
            return 1;
    }
    return 0;
}

void pond_tick(uint64_t now) {
    if (launcher && pending != WAIT) {
        int app = pending;
        dismiss();
        if (app >= 0 && app < app_total()) open_registry_app(app);
    }
    if (!rail || launcher || pressed) return;
    winrec_t *top = winrec_top();
    uint32_t sig = layout(top);
    if (redraw || sig != last_layout) {
        last_layout = sig;
        build_rail(top);
    }
    /* Do not shift or save over a user's window geometry. When it
     * intersects the sidebar, reveal controls from the left edge. */
    int mouse_x = g_asi->input->mouse_x();
    int overlap = top && lv_obj_get_x(top->win) < pond_rail_edge();
    int reveal = mouse_x <= 4 || (lv_obj_get_x(rail) >= 0 && mouse_x < pond_rail_edge()+5);
    int left = overlap && !reveal ? -rail_w-GAP : MARGIN;
    if (edge_hint) lv_obj_set_hidden(edge_hint, left >= 0);
    if (left != lv_obj_get_x(rail)) lv_obj_set_x(rail, left);
    if (top && lv_obj_get_index(top->win) > lv_obj_get_index(rail))
        lv_obj_move_to_index(rail, lv_obj_get_index(top->win));
    if (!last_tick || now - last_tick >= 1000) {
        refresh();
        last_tick = now;
    }
}

static int attach(void) {
    if (rail) return 1;
    if (sw() < 480 || sh() < 480 || !pond_scene(1)) return 0;
    rail = box(lv_screen_active(), MARGIN, MARGIN, WIDE, sh()-2*MARGIN, 0, 0, 0);
    if (!rail) { pond_scene(0); return 0; }
    rail_keys = lv_group_create();
    if (!rail_keys) {
        lv_obj_delete(rail);
        rail = 0;
        pond_scene(0);
        return 0;
    }
    serif = ui_reader(UI_MEDIUM, ui_unit(21));
    compact = 0;
    redraw = 2;
    last_tick = 0;
    for (int i = 0; i < 4; i++) scroll[i] = 0;
    tb_topbar_set_locked(1);
    clock_tick();
    if (g_taskbar) lv_obj_set_hidden(g_taskbar, true);
    if (g_icon_layer) lv_obj_set_hidden(g_icon_layer, true);
    win_refresh_style();
    pond_tick(0);
    lv_indev_t *kp = lv_port_get_keypad();
    if (kp && lv_indev_get_group(kp) == g_desktop_group) lv_indev_set_group(kp, rail_keys);
    return 1;
}

void pond_stop(void) {
    if (!rail) return;
    dismiss();
    pressed = 0;
    drag_ring = 0;
    lv_indev_t *kp = lv_port_get_keypad();
    if (kp && lv_indev_get_group(kp) == rail_keys) lv_indev_set_group(kp, g_desktop_group);
    lv_obj_delete(rail);
    lv_group_delete(rail_keys);
    rail_keys = 0;
    edge_hint = 0;
    rail = 0;
    pond_scene(0);
    if (g_icon_layer) lv_obj_set_hidden(g_icon_layer, false);
    if (g_taskbar) lv_obj_set_hidden(g_taskbar, false);
    tb_topbar_set_locked(0);
    g_tb_dirty = 1;
    win_refresh_style();
}

void pond_wallpaper_changed(void) {
    if (rail && !pond_scene(1)) {
        pond_stop();
        qc_destroy();
        qc_reinit();
        state = 2;
    }
}

void pond_start(void) {
    state = 0;
    if (!pond_for_user(-1)) return;
    if (!attach()) { state = 2; return; }
    /* Enter can submit the login field on key-down. Do not deliver its
     * matching release as an activation of the first sidebar control. */
    lv_indev_t *kp = lv_port_get_keypad();
    if (kp && lv_indev_get_state(kp) == LV_INDEV_STATE_PRESSED)
        lv_indev_wait_release(kp);
}

void pond_choose(int theme) {
    if (theme != 0 && theme != 1) return;
    if (theme != pond_active()) {
        if (g_context_menu) menu_close();
        if (g_cal_overlay) { lv_obj_delete(g_cal_overlay); g_cal_overlay = 0; }
        if (theme && !attach()) { state = 2; return; }
        if (!theme) pond_stop();
        qc_destroy();
        qc_reinit();
    }
    char key[24];
    int saved = user_key(key, -1) && pond_store(key, theme ? "pond" : "arctian");
    state = saved ? 0 : 1;
}
