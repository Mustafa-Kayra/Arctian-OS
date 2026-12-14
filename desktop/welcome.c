#include "dsk.h"
#include "version.h"        /* sürüm: version.json -> ARCTIAN_VERSION */
#include "oobe.h"

/* The first-run wizard owns keyboard focus until Skip or Finish.
 * Track its live shell generation, not the on-disk completion flag:
 * preview boots skip setup even when no preferences can be saved. */
int welcome_setup_active(void) {
    return s_oobe_gen == g_shell_gen && s_oobe_root != 0;
}

void build_welcome_window(void) {
    if (!kv_get_int("oobe_done", 0)) {
        oobe_show();
        return;
    }

    lv_obj_t *w = create_window("Arctian'a Hoş Geldiniz", 560, 300);
    lv_obj_t *body = label(w,
        "Arctian OS " ARCTIAN_VERSION "\n\n"
        "Uygulama aramak için Win tuşuna basın.\n"
        "Masaüstü düzeni: Ayarlar › Kişiselleştirme › Temalar.",
        ADL_TEXT_DIM);
    lv_obj_align(body, LV_ALIGN_TOP_LEFT, 20, 56);
}
