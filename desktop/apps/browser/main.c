/* Arctian Browser — WPE WebKit (C:/webkit.elf) baslatici stub. */
#include "app.h"
#include "adl_wolf.h"

static int webkit_present(asi_t *asi) {
    if (!asi || !asi->fs) return 0;
    asi_stat_t wst;
    if (asi->fs->stat && asi->fs->stat("C:/webkit.elf", &wst) == 0 &&
        !wst.is_dir && wst.size >= 64u)
        return 1;
    if (asi->fs->find && asi->fs->find(0, "C:/webkit.elf") != 0)
        return 1;
    return 0;
}

void app_entry(lv_obj_t *win, asi_t *asi) {
    if (asi && asi->posix && asi->posix->spawn_elf_path && webkit_present(asi)) {
        char *wk_argv[2] = { "/webkit.elf", 0 };
        if (asi->posix->spawn_elf_path("/webkit.elf", wk_argv, 1) >= 0) {
            lv_obj_t *ok = lv_label_create(win);
            lv_label_set_text(ok, "Arctian Web Tarayıcısı başlatılıyor...");
            lv_obj_set_style_text_color(ok, lv_color_hex(ADL_TEXT), 0);
            lv_obj_set_style_text_font(ok, adl_font(), 0);
            lv_obj_center(ok);
            return;
        }
    }

    lv_obj_t *card = lv_obj_create(win);
    lv_obj_set_size(card, 480, 140);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(ADL_SURFACE), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(ADL_BORDER), 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *msg = lv_label_create(card);
    lv_label_set_text(msg, "Arctian Web Tarayıcısı (C:/webkit.elf) bulunamadı.");
    lv_label_set_long_mode(msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(msg, 430);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(msg, lv_color_hex(ADL_TEXT), 0);
    lv_obj_set_style_text_font(msg, adl_font(), 0);
    lv_obj_center(msg);
}
