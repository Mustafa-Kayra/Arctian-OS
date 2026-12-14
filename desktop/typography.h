/* Shared desktop type & layout primitives. These are not part of ASI. */
#pragma once
#include "lvgl.h"

enum ui_weight { UI_REGULAR, UI_MEDIUM, UI_SEMIBOLD, UI_BOLD };
enum { UI_GAP = 8, UI_INSET = 12, UI_ICON = 32, UI_SYMBOL = 20, UI_RADIUS = 12 };
int ui_unit(int design);
lv_font_t *ui_reader(enum ui_weight weight, int px);
int ui_text_width(const lv_font_t *font, const char *s);
int ui_optical_mid(const lv_font_t *font);
void ui_center(lv_obj_t *label);
void ui_tile_icon(lv_obj_t *icon, int slot, int inset, bool centered);
void ui_caption(lv_obj_t *label, lv_font_t *font, int width, int y, lv_text_align_t align);
void ui_key_focus(lv_obj_t *item, uint32_t color);
uint32_t ui_ink(uint32_t fill);
extern const unsigned char font_reader_notice[];
extern const unsigned int font_reader_notice_len;
