#ifndef ARCTIAN_POND_H
#define ARCTIAN_POND_H
#include "lvgl.h"

/* Optional LVGL shell, not a second desktop or a new ASI surface. */
lv_group_t *pond_desktop_keys(void);
int  pond_active(void);
int  pond_for_user(int index);   /* -1 = authenticated user */
void pond_start(void);
void pond_stop(void);
void pond_tick(uint64_t now);
int  pond_rail_edge(void);
int  pond_over_rail(void);
void pond_panel(lv_obj_t *panel);
void pond_lock_face(lv_obj_t *root);
void pond_intro(lv_obj_t *parent);
void pond_toggle_launcher(void);
int  pond_launcher_open(void);
int  pond_status(void);          /* 0 = ok, 1 = session only, 2 = fallback */
void pond_choose(int theme);
int  pond_store(const char *key, const char *value);
int  pond_scene(int visible);
void pond_theme_preview(lv_obj_t *parent, int pond);
void pond_wallpaper_changed(void);
#endif
