/* DOOM (.wlf baslatici) — Arctian OS 1.2 Ring-3 (/doom.elf) baslaticisi */
#include "wolf.h"

static wolf_id g_status;
static wolf_id g_btn;

static void try_launch(wolf_id w, void *user) {
    (void)w;
    (void)user;
    if (!wolf_fs_exists("C:/doom.elf")) {
        wolf_text(g_status, "Hata: C:/doom.elf bulunamadi.");
        wolf_notify("DOOM", "C:/doom.elf diskte bulunamadi");
        return;
    }
    if (!wolf_fs_exists("C:/doom1.wad") &&
        !wolf_fs_exists("C:/doom.wad") &&
        !wolf_fs_exists("C:/freedoom1.wad") &&
        !wolf_fs_exists("C:/doom2.wad")) {
        wolf_text(g_status, "Hata: C:/doom1.wad (IWAD) bulunamadi.");
        wolf_notify("DOOM", "C:/doom1.wad diskte bulunamadi");
        return;
    }

    char out[128];
    out[0] = 0;
    int rc = wolf_exec("elfrun /doom.elf", out, (int)sizeof(out));
    if (rc == 0) {
        wolf_text(g_status, "DOOM Ring-3 baslatildi!");
        wolf_win_close();
    } else {
        wolf_text(g_status, "Terminalde calistirin: elfrun /doom.elf");
    }
}

int wolf_main(const wolf_api_t *api) {
    wolf_bind(api);
    if (!wolf_ready()) return 1;

    wolf_id root = wolf_root();
    wolf_win_title("DOOM (Ring-3)");
    wolf_win_size(520, 340);

    wolf_id bg = wolf_panel(root, 0, 0, 520, 340);
    wolf_style(bg, WOLF_SP_BG_COLOR, 0x121318, 0);
    wolf_style(bg, WOLF_SP_BG_OPA, 100, 0);
    wolf_style(bg, WOLF_SP_RADIUS, 0, 0);

    wolf_id hdr = wolf_panel(bg, 20, 18, 480, 74);
    wolf_style(hdr, WOLF_SP_BG_COLOR, 0x261418, 0);
    wolf_style(hdr, WOLF_SP_BG_OPA, 100, 0);
    wolf_style(hdr, WOLF_SP_BORDER_WIDTH, 1, 0);
    wolf_style(hdr, WOLF_SP_BORDER_COLOR, 0xDC2626, 0);
    wolf_style(hdr, WOLF_SP_RADIUS, 10, 0);

    wolf_id title = wolf_label(hdr, 18, 12, "DOOM - Arctian OS 1.2 Ring-3");
    wolf_style(title, WOLF_SP_TEXT_COLOR, 0xF87171, 0);
    wolf_style(title, WOLF_SP_FONT_PX, 20, 0);

    wolf_id sub = wolf_label(hdr, 18, 42, "doomgeneric (ELF64 statik PIE, 640x400 posix_gfx)");
    wolf_style(sub, WOLF_SP_TEXT_COLOR, 0xC9CED8, 0);
    wolf_style(sub, WOLF_SP_FONT_PX, 12, 0);

    int has_elf = wolf_fs_exists("C:/doom.elf");
    int has_wad = wolf_fs_exists("C:/doom1.wad") || wolf_fs_exists("C:/freedoom1.wad");

    wolf_id card = wolf_panel(bg, 20, 106, 480, 126);
    wolf_style(card, WOLF_SP_BG_COLOR, 0x1A1D24, 0);
    wolf_style(card, WOLF_SP_BG_OPA, 100, 0);
    wolf_style(card, WOLF_SP_RADIUS, 10, 0);

    wolf_id l1 = wolf_label(card, 16, 14, has_elf ? "ELF64: C:/doom.elf [HAZIR]" : "ELF64: C:/doom.elf [YOK]");
    wolf_style(l1, WOLF_SP_TEXT_COLOR, has_elf ? 0x4ADE80 : 0xF87171, 0);

    wolf_id l2 = wolf_label(card, 16, 40, has_wad ? "IWAD : C:/doom1.wad [HAZIR]" : "IWAD : C:/doom1.wad [YOK]");
    wolf_style(l2, WOLF_SP_TEXT_COLOR, has_wad ? 0x4ADE80 : 0xF87171, 0);

    wolf_id l3 = wolf_label(card, 16, 70, "Kontroller: Ok tuslari=Hareket | Enter=Sec | Esc=Menu");
    wolf_style(l3, WOLF_SP_TEXT_COLOR, 0x9CA3AF, 0);
    wolf_id l4 = wolf_label(card, 16, 92, "Ctrl / Sol Tik=Ates | Space=Ac | Shift=Kos | 1-7=Silah");
    wolf_style(l4, WOLF_SP_TEXT_COLOR, 0x9CA3AF, 0);

    g_btn = wolf_button(bg, 20, 250, 170, 44, "DOOM Baslat");
    wolf_style(g_btn, WOLF_SP_BG_COLOR, 0xDC2626, 0);
    wolf_style(g_btn, WOLF_SP_TEXT_COLOR, 0xFFFFFF, 0);
    wolf_on_click(g_btn, try_launch);

    g_status = wolf_label(bg, 206, 262, "Hazir.");
    wolf_style(g_status, WOLF_SP_TEXT_COLOR, 0xE5E7EB, 0);

    return 0;
}
