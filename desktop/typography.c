#include "dsk.h"
#include "typography.h"

/* Reader is the adapted, upright Newsreader cut. The four static weights
 * replace the old single bold serif in the image. No runtime font parsing
 * beyond LVGL's TinyTTF, no synthetic weight or runtime variation engine. */
#define FACE(n) extern const unsigned char font_reader_##n[]; \
                extern const unsigned int font_reader_##n##_len
FACE(400);
FACE(500);
FACE(600);
FACE(700);
#undef FACE

/* Fluid type and shell spacing: use the dock's DPI policy once, soften
 * the extremes so HD remains legible and QHD still has room for content. */
int ui_unit(int design) {
    int pct = (100 + dk_s(100)) / 2;
    if (pct < 82) pct = 82;
    if (pct > 150) pct = 150;
    return (design * pct + 50) / 100;
}

lv_font_t *ui_reader(enum ui_weight weight, int px) {
    enum { MIN_PX = 14, MAX_PX = 42 };
    static lv_font_t *faces[4][MAX_PX - MIN_PX + 1];
    static const unsigned char *const bytes[] = {
        font_reader_400, font_reader_500, font_reader_600, font_reader_700
    };
    static const unsigned int *const sizes[] = {
        &font_reader_400_len, &font_reader_500_len, &font_reader_600_len, &font_reader_700_len
    };
    if ((unsigned)weight > UI_BOLD) return adl_font();
    if (px < MIN_PX) px = MIN_PX;
    if (px > MAX_PX) px = MAX_PX;
    lv_font_t **slot = &faces[weight][px - MIN_PX];
    if (!*slot) {
        *slot = lv_tiny_ttf_create_data_ex(bytes[weight], *sizes[weight], px,
                                            LV_FONT_KERNING_NORMAL, 64);
        if (!*slot) return adl_font_get(px);
        (*slot)->fallback = adl_font_get(px);
    }
    return *slot;
}

int ui_text_width(const lv_font_t *font, const char *s) {
    lv_point_t size;
    lv_text_get_size(&size, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

/* TinyTTF does not fill cap_height. Measure the cap box rather than
 * cropping the line box: accents on İ/Ğ and descenders on ç/ş stay intact. */
int ui_optical_mid(const lv_font_t *font) {
    lv_font_glyph_dsc_t cap;
    if (!font || !lv_font_get_glyph_dsc(font, &cap, 'H', 0)) return 0;
    int ascent = font->line_height - font->base_line;
    return ((int)cap.box_h + cap.ofs_y + font->base_line - ascent) / 2;
}

void ui_center(lv_obj_t *label) {
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, ui_optical_mid(lv_obj_get_style_text_font(label, 0)));
}

/* SVG viewboxes and PNGs include different amounts of transparent space.
 * Match their ink centres once, without mutating the shared icon cache.
 * Only shrink full-bleed icons; never enlarge a low-resolution image. */
void ui_tile_icon(lv_obj_t *icon, int slot, int inset, bool centered) {
    if (!icon) return;
    lv_obj_set_clickable(icon, false);
    int x = centered ? 0 : inset, y = inset;
    lv_draw_buf_t *buf = lv_obj_check_type(icon, &lv_canvas_class) ?
                         lv_canvas_get_draw_buf(icon) : NULL;
    if (buf && buf->header.cf == LV_COLOR_FORMAT_ARGB8888 &&
        buf->header.w <= slot && buf->header.h <= slot) {
        int w = buf->header.w, h = buf->header.h;
        int left = w, right = -1, top = h, bottom = -1;
        for (int row = 0; row < h; row++) {
            const lv_color32_t *px = lv_draw_buf_goto_xy(buf, 0, row);
            if (!px) break;
            for (int col = 0; col < w; col++) {
                if (px[col].alpha < LV_OPA_20) continue;
                left = LV_MIN(left, col);
                right = LV_MAX(right, col);
                top = LV_MIN(top, row);
                bottom = row;
            }
        }
        if (right >= left) {
            int extent = LV_MAX(right - left, bottom - top) + 1;
            int target = slot - ui_unit(UI_GAP) / 2;
            int scale = LV_MIN(LV_SCALE_NONE, target * LV_SCALE_NONE / extent);
            if (scale != LV_SCALE_NONE) lv_image_set_scale(icon, scale);
            x += (w - 1 - left - right) * scale / (2 * LV_SCALE_NONE);
            y += (h - 1 - top - bottom) * scale / (2 * LV_SCALE_NONE);
        }
        if (!centered) x += (slot - w) / 2;
        y += (slot - h) / 2;
    }
    lv_obj_align(icon, centered ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT, x, y);
}

/* Center the actual one- or two-line block in the same reserved track.
 * Use exactly the wrap width, spacing and kerning that LVGL will draw. */
void ui_caption(lv_obj_t *label, lv_font_t *font, int width, int y, lv_text_align_t align) {
    int line = lv_font_get_line_height(font);
    int gap = (line + 7) / 12;
    int track = 2 * line + gap;
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(label), font, 0, gap, width, LV_TEXT_FLAG_NONE);
    int height = size.y > track ? track : size.y;
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    lv_obj_set_style_text_line_space(label, gap, 0);
    lv_obj_set_style_text_align(label, align, 0);
    lv_obj_set_size(label, width, height);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y + (track - height) / 2);
}

void ui_key_focus(lv_obj_t *item, uint32_t color) {
    int stroke = ui_unit(2);
    lv_obj_set_style_outline_color(item, lv_color_hex(color), LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_width(item, stroke, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_pad(item, -2 * stroke, LV_STATE_FOCUS_KEY);
}

/* Keep text legible on arbitrary user accent swatches, not only blue. */
uint32_t ui_ink(uint32_t fill) {
    unsigned r = fill >> 16 & 255, g = fill >> 8 & 255, b = fill & 255;
    /* Integer luma approximation. LVGL's brightness weights blue highest. */
    unsigned luma = 21 * r * r + 72 * g * g + 7 * b * b;
    return luma > 100 * 119 * 119 ? 0x0B0C0F : 0xFFFFFF;
}
