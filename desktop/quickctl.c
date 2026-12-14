/**
 * quickctl.c - Hizli Ayarlar + OSD + bildirim merkezi + perdeler
 *
 * Gorev cubugundaki zil (bildirim) ve ayarlar (hizli ayarlar) dugmelerine
 * baglidir.  - Hizli Ayarlar: ses, parlaklik, Wi-Fi, ucak modu, gece modu,
 * ekran goruntusu  - Ses/parlaklik degisince 1.5 sn OSD gostergesi  -
 * Bildirim merkezi: arctian_notify ile gelen son 10 bildirim + Temizle  -
 * Yazilimsal parlaklik karartmasi ve gece (amber) perdesi: tiklanamaz,
 * en ustte; pencere/gorev cubugu uzerinde gorunur.
 * Kalicilik: settings.cfg kv — bright, night, airplane, wifi_on.
 */
#include "dsk.h"
#include "typography.h"

#define QC_N      10        /* bildirim yiginı kapasitesi */
#define QC_ROW_MAX 4        /* satir basina kopya siniri */

/* ---- Bildirim yiginı (en yeni 0. sira) ---- */
static char s_nt[QC_N][24];
static char s_nm[QC_N][80];
static int  s_n = 0;
static int  s_unread = 0;

/* ---- Nesneler ---- */
static lv_obj_t *s_qs;          /* hizli ayarlar paneli */
static lv_obj_t *s_nc;          /* bildirim merkezi */
static lv_obj_t *s_nc_list;     /* bildirim listesi govdesi */
static lv_obj_t *s_nc_badge;    /* bildirim sayisi rozeti */
static lv_obj_t *s_osd;         /* OSD kutusu */
static lv_obj_t *s_osd_lbl;
static lv_obj_t *s_osd_bar;
static lv_timer_t *s_osd_t;
static lv_obj_t *s_dim;         /* parlaklik karartma perdesi */
static lv_obj_t *s_night;       /* gece (amber) perdesi */

/* Panel ici etiketler ve dugme haplari */
static lv_obj_t *s_wifi_lbl, *s_air_lbl, *s_night_lbl, *s_ses_lbl, *s_par_lbl;
static lv_obj_t *s_wifi_pill, *s_wifi_knob;
static lv_obj_t *s_air_pill, *s_air_knob;
static lv_obj_t *s_night_pill, *s_night_knob;
static lv_obj_t *s_ses_sl, *s_par_sl;
static int       s_qs_from_top = -1;
static int       s_nc_from_top = -1;

static uint32_t qc_col(uint32_t dark_hex, uint32_t theme_val) {
    return (adl_light() || adl_contrast()) ? theme_val : dark_hex;
}

#define QC_PANEL_BG   qc_col(0x111520u, ADL_SURFACE)
#define QC_CARD_BG    qc_col(0x1B2233u, ADL_SURFACE_2)
#define QC_CARD_HOV   qc_col(0x252F46u, ADL_BORDER)
#define QC_CARD_PRS   qc_col(0x2D3852u, ADL_BORDER)
#define QC_BORDER     qc_col(0xFFFFFFu, ADL_BORDER)
#define QC_BORDER_HOV qc_col(0xFFFFFFu, ADL_ACCENT)
#define QC_TEXT       qc_col(0xEEF0F6u, ADL_TEXT)
#define QC_MUTED      qc_col(0x94A3B8u, ADL_TEXT_DIM)
#define QC_PILL_OFF   qc_col(0x2A3244u, ADL_BORDER)

static const char SVG_QC_VOL[] =
    "<svg viewBox=\"0 0 24 24\">"
    "<g fill=\"none\" stroke=\"#EEF0F6\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\">"
    "<path d=\"M4 9L8 9L13 5L13 19L8 15L4 15Z\"/>"
    "<path d=\"M16.5 8.8Q19 12 16.5 15.2\"/>"
    "<path d=\"M19 6.2Q22.5 12 19 17.8\"/>"
    "</g></svg>";

static const char SVG_QC_SUN[] =
    "<svg viewBox=\"0 0 24 24\">"
    "<g fill=\"none\" stroke=\"#EEF0F6\" stroke-width=\"1.7\" stroke-linecap=\"round\">"
    "<circle cx=\"12\" cy=\"12\" r=\"4.2\"/>"
    "<path d=\"M12 2.5L12 5M12 19L12 21.5M2.5 12L5 12M19 12L21.5 12\"/>"
    "<path d=\"M5.3 5.3L7.1 7.1M16.9 16.9L18.7 18.7M18.7 5.3L16.9 7.1M7.1 16.9L5.3 18.7\"/>"
    "</g></svg>";

static const char SVG_QC_AIR[] =
    "<svg viewBox=\"0 0 24 24\">"
    "<g fill=\"none\" stroke=\"#EEF0F6\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\">"
    "<path d=\"M12 3L14.2 9.5L21 12.5L21 14.5L14.2 13L14 18.2L16.8 20L16.8 21.5L12 20.2L7.2 21.5L7.2 20L10 18.2L9.8 13L3 14.5L3 12.5L9.8 9.5Z\"/>"
    "</g></svg>";

static const char SVG_QC_MOON[] =
    "<svg viewBox=\"0 0 24 24\">"
    "<path d=\"M19.5 14.5Q16 16.2 12.6 13.4Q9.4 10.6 10.6 5.2Q5.4 6.2 4.5 11.4Q3.8 16.8 8.8 19.4Q14.8 21.6 19.5 14.5Z\" "
    "fill=\"none\" stroke=\"#EEF0F6\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>"
    "</svg>";

static const char SVG_QC_CAM[] =
    "<svg viewBox=\"0 0 24 24\">"
    "<g fill=\"none\" stroke=\"#EEF0F6\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\">"
    "<rect x=\"3\" y=\"6.5\" width=\"18\" height=\"13\" rx=\"3\"/>"
    "<path d=\"M8 6.5L9.5 4L14.5 4L16 6.5\"/>"
    "<circle cx=\"12\" cy=\"13\" r=\"3.2\"/>"
    "</g></svg>";

static lv_font_t *qc_sub_font(void) {
    lv_font_t *f = adl_font_get(12);
    return f ? f : adl_font();
}

static void scpy24(char *d, int cap, const char *s) {
    int i = 0;
    if (!s) { d[0] = 0; return; }
    for (; s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}

static void qc_nc_fill(void);   /* ileri bildirim (liste doldurma) */


/* ------------------------------------------------------------------ */
/* Bildirim yiginı                                                     */
/* ------------------------------------------------------------------ */
void qc_notify_add(const char *title, const char *msg) {
    /* kaydir, en yeni 0. sira */
    for (int i = QC_N - 1; i > 0; i--) {
        scpy24(s_nt[i], sizeof(s_nt[i]), s_nt[i - 1]);
        scpy24(s_nm[i], sizeof(s_nm[i]), s_nm[i - 1]);
    }
    scpy24(s_nt[0], sizeof(s_nt[0]), title ? title : "Bildirim");
    scpy24(s_nm[0], sizeof(s_nm[0]), msg ? msg : "");
    if (s_n < QC_N) s_n++;
    /* Okunmamis sayaci: zil uzerinde rozet gosterilir.      */
    s_unread++;
    tb_refresh_bell_badge();

    /* merkez aciksa listeyi tazele */
    if (s_nc && !lv_obj_has_flag(s_nc, LV_OBJ_FLAG_HIDDEN)) qc_nc_fill();
}

const char *qc_latest_title(void) { return s_n ? s_nt[0] : 0; }
int qc_unread_count(void) { return s_unread; }
void qc_unread_clear(void) { s_unread = 0; tb_refresh_bell_badge(); }


/* ------------------------------------------------------------------ */
/* Perdeler: parlaklik karartmasi + gece modu                          */
/* ------------------------------------------------------------------ */
static void qc_apply_overlays_bright(int bright) {
    int night = kv_get_int("night", 0);
    if (bright < 30) bright = 30;
    if (bright > 100) bright = 100;

    int hw_ok = 0;
    if (g_asi && g_asi->power && g_asi->power->brightness_set)
        hw_ok = (g_asi->power->brightness_set(bright) == 0);

    int W = (g_asi && g_asi->gfx && g_asi->gfx->width) ? g_asi->gfx->width() : 1920;
    int H = (g_asi && g_asi->gfx && g_asi->gfx->height) ? g_asi->gfx->height() : 1080;

    if (s_dim) {
        lv_obj_set_size(s_dim, W, H);
        lv_obj_set_pos(s_dim, 0, 0);
        /* karartma: donanim parlakligi desteklenmiyorsa yazilimsal perde */
        int opa = hw_ok ? 0 : (((100 - bright) * 255) / 100);
        lv_obj_set_style_bg_opa(s_dim, opa, 0);
        if (opa > 0) lv_obj_clear_flag(s_dim, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_dim, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_night) {
        lv_obj_set_size(s_night, W, H);
        lv_obj_set_pos(s_night, 0, 0);
        lv_obj_set_style_bg_opa(s_night, night ? 52 : 0, 0);
        if (night) lv_obj_clear_flag(s_night, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_night, LV_OBJ_FLAG_HIDDEN);
    }

    if (s_night && night) lv_obj_move_foreground(s_night);
    if (s_dim && !hw_ok && bright < 100) lv_obj_move_foreground(s_dim);
    if (s_osd && !lv_obj_has_flag(s_osd, LV_OBJ_FLAG_HIDDEN))
        lv_obj_move_foreground(s_osd);
}

void qc_apply_overlays(void) {
    qc_apply_overlays_bright(kv_get_int("bright", 100));
}


/* ------------------------------------------------------------------ */
/* OSD (1.5 sn)                                                        */
/* ------------------------------------------------------------------ */
static void qc_osd_hide_cb(lv_timer_t *t) {
    if (s_osd) lv_obj_add_flag(s_osd, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(t);            /* gizlenince dur (yeniden kullanilabilir) */
}


void qc_osd(const char *label, int pct) {
    if (!s_osd || !s_osd_lbl || !s_osd_bar) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    char b[48];
    int i = 0;
    const char *s = label ? label : "";
    while (s[i] && i < 30) { b[i] = s[i]; i++; }
    b[i++] = ' ';
    b[i++] = '%';
    int v = pct, k = 0;
    char tmp[4];
    if (v == 0) tmp[k++] = '0';
    while (v > 0 && k < 3) { tmp[k++] = (char)('0' + (v % 10)); v /= 10; }
    while (k > 0 && i < 46) b[i++] = tmp[--k];
    b[i] = 0;
    lv_label_set_text(s_osd_lbl, b);
    lv_slider_set_value(s_osd_bar, pct, LV_ANIM_OFF);
    lv_obj_clear_flag(s_osd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_osd);
    if (!s_osd_t) {
        s_osd_t = lv_timer_create(qc_osd_hide_cb, 1500, 0);
        lv_timer_pause(s_osd_t);        /* gosterilince tekrar calisir */
    }
    lv_timer_reset(s_osd_t);            /* sayaci sifirla */
    lv_timer_resume(s_osd_t);
}


/* ------------------------------------------------------------------ */
/* Ekran goruntusu (PNG -> C:/ekran_XX.png, foto ile uyumlu)          */
/* ------------------------------------------------------------------ */
typedef struct {
    void     *fh;
    uint32_t *snap;          /* w*h piksellik framebuffer kopyasi */
    int       w, h;
    int       ok;
    char      name[24];
} qc_shot_t;
static qc_shot_t s_shot;
static int       s_shot_busy;

static void png_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static uint32_t png_crc32(const uint8_t *buf, uint32_t len) {
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        c ^= buf[i];
        for (int b = 0; b < 8; b++)
            c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}

static void qc_shot_work(void *u) {
    qc_shot_t *s = (qc_shot_t *)u;
    s->ok = 0;
    if (!g_asi || !g_asi->mem || !g_asi->mem->alloc || !g_asi->fs || !g_asi->fs->write) return;

    uint32_t w = (uint32_t)s->w;
    uint32_t h = (uint32_t)s->h;
    uint32_t row_bytes = 1u + w * 3u;
    uint32_t raw_size = h * row_bytes;
    uint32_t nblocks = (raw_size + 65534u) / 65535u;
    if (nblocks == 0) nblocks = 1;
    uint32_t zlib_size = 2u + nblocks * 5u + raw_size + 4u;
    uint32_t total_size = 8u + 25u + (12u + zlib_size) + 12u;

    uint8_t *png = (uint8_t *)g_asi->mem->alloc(total_size);
    if (!png) return;

    uint8_t *p = png;
    /* PNG imza */
    static const uint8_t sig[8] = { 137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u };
    for (int i = 0; i < 8; i++) *p++ = sig[i];

    /* IHDR (13 bayt, 8-bit RGB non-interlaced) */
    png_be32(p, 13u); p += 4;
    uint8_t *ihdr_type = p;
    *p++ = 'I'; *p++ = 'H'; *p++ = 'D'; *p++ = 'R';
    png_be32(p, w); p += 4;
    png_be32(p, h); p += 4;
    *p++ = 8u; /* bit depth */
    *p++ = 2u; /* color type: RGB */
    *p++ = 0u; /* compression */
    *p++ = 0u; /* filter */
    *p++ = 0u; /* interlace */
    png_be32(p, png_crc32(ihdr_type, 17u)); p += 4;

    /* IDAT (zlib + DEFLATE stored bloklar) */
    png_be32(p, zlib_size); p += 4;
    uint8_t *idat_type = p;
    *p++ = 'I'; *p++ = 'D'; *p++ = 'A'; *p++ = 'T';
    *p++ = 0x78u; /* CMF: deflate, 32K pencere */
    *p++ = 0x01u; /* FLG: 0x7801 % 31 == 0 */

    uint32_t raw_rem = raw_size;
    uint32_t blk_rem = 0;
    uint32_t s1 = 1u, s2 = 0u;

    for (uint32_t y = 0; y < h; y++) {
        const uint32_t *src = s->snap + y * w;
        for (uint32_t col = 0; col <= w; col++) {
            uint8_t bytes[3];
            uint32_t cnt;
            if (col == 0) {
                bytes[0] = 0u; /* filter: None */
                cnt = 1u;
            } else {
                uint32_t px = src[col - 1u];
                bytes[0] = (uint8_t)((px >> 16) & 0xFFu);
                bytes[1] = (uint8_t)((px >> 8) & 0xFFu);
                bytes[2] = (uint8_t)(px & 0xFFu);
                cnt = 3u;
            }
            for (uint32_t bi = 0; bi < cnt; bi++) {
                if (blk_rem == 0) {
                    uint32_t chunk = (raw_rem > 65535u) ? 65535u : raw_rem;
                    uint16_t nlen = (uint16_t)(chunk ^ 0xFFFFu);
                    *p++ = (chunk == raw_rem) ? 0x01u : 0x00u;
                    *p++ = (uint8_t)(chunk & 0xFFu);
                    *p++ = (uint8_t)((chunk >> 8) & 0xFFu);
                    *p++ = (uint8_t)(nlen & 0xFFu);
                    *p++ = (uint8_t)((nlen >> 8) & 0xFFu);
                    blk_rem = chunk;
                }
                uint8_t b = bytes[bi];
                *p++ = b;
                s1 += b; if (s1 >= 65521u) s1 -= 65521u;
                s2 += s1; if (s2 >= 65521u) s2 -= 65521u;
                blk_rem--;
                raw_rem--;
            }
        }
    }
    png_be32(p, (s2 << 16) | s1); p += 4;
    png_be32(p, png_crc32(idat_type, 4u + zlib_size)); p += 4;

    /* IEND */
    png_be32(p, 0u); p += 4;
    *p++ = 'I'; *p++ = 'E'; *p++ = 'N'; *p++ = 'D';
    png_be32(p, 0xAE426082u); p += 4;

    if (g_asi->fs->write(s->fh, png, total_size) == 0) s->ok = 1;
    if (g_asi->mem->free) g_asi->mem->free(png);
}

static void qc_shot_done(int status, void *u) {
    (void)status;
    qc_shot_t *s = (qc_shot_t *)u;
    if (s->snap && g_asi->mem && g_asi->mem->free) g_asi->mem->free(s->snap);
    s->snap = 0;
    s_shot_busy = 0;
    if (s->ok) {
        qc_osd("Ekran görüntüsü", 100);
        arctian_notify("Ekran görüntüsü", s->name);
    } else {
        qc_osd("Ekran görüntüsü", 0);
    }
}

static void qc_screenshot(void) {
    if (!g_asi || !g_asi->gfx || !g_asi->fs || !g_asi->fs->create) return;
    if (s_shot_busy) { qc_osd("Görüntü hazırlanıyor", 0); return; }
    uint32_t *fb = g_asi->gfx->framebuffer();
    int w = g_asi->gfx->width(), h = g_asi->gfx->height();
    if (!fb || w < 1 || h < 1 || w > 3840 || h > 2160) return;

    char name[24];
    void *fh = 0;
    for (int i = 1; i < 100 && !fh; i++) {
        int k = 0;
        const char *pre = "C:/ekran_";
        while (*pre) name[k++] = *pre++;
        name[k++] = (char)('0' + (i / 10));
        name[k++] = (char)('0' + (i % 10));
        name[k++] = '.'; name[k++] = 'p'; name[k++] = 'n'; name[k++] = 'g';
        name[k] = 0;
        int exists = 0;
        if (g_asi->fs->find && g_asi->fs->find(0, name) != 0) exists = 1;
        else if (g_asi->fs->stat) {
            asi_stat_t st;
            if (g_asi->fs->stat(name, &st) == 0) exists = 1;
        }
        if (!exists) fh = g_asi->fs->create(0, name, 0);
    }
    if (!fh) { qc_osd("Ekran görüntüsü", 0); return; }

    uint32_t npix = (uint32_t)w * (uint32_t)h;
    uint32_t *snap = 0;
    if (g_asi->mem && g_asi->mem->alloc)
        snap = (uint32_t *)g_asi->mem->alloc(npix * 4u);
    if (!snap) { qc_osd("Ekran görüntüsü", 0); return; }
    for (uint32_t i = 0; i < npix; i++) snap[i] = fb[i];

    s_shot.fh = fh;
    s_shot.snap = snap;
    s_shot.w = w;
    s_shot.h = h;
    s_shot.ok = 0;
    int l = 0;
    while (name[l] && l < (int)sizeof(s_shot.name) - 1) { s_shot.name[l] = name[l]; l++; }
    s_shot.name[l] = 0;

    if (g_asi->net && g_asi->net->submit &&
        !(g_asi->net->busy && g_asi->net->busy()) &&
        g_asi->net->submit(qc_shot_work, qc_shot_done, &s_shot) == 0) {
        s_shot_busy = 1;
        return;
    }
    qc_shot_work(&s_shot);
    qc_shot_done(0, &s_shot);
}


/* ------------------------------------------------------------------ */
/* Hizli Ayarlar paneli                                                */
/* ------------------------------------------------------------------ */
static void qc_qs_refresh(void);   /* ileri bildirim */

static void qc_set_pct_label(lv_obj_t *lbl, int v) {
    if (!lbl) return;
    char b[8]; int k = 0, t = v;
    if (t == 0) b[k++] = '0';
    while (t > 0 && k < 4) { b[k++] = (char)('0' + (t % 10)); t /= 10; }
    char r[8]; int m = 0; r[m++] = '%';
    while (k > 0 && m < 7) r[m++] = b[--k];
    r[m] = 0;
    lv_label_set_text(lbl, r);
}

static void ses_cb(lv_event_t *e) {
    lv_obj_t *sl = lv_event_get_target(e);
    int v = lv_slider_get_value(sl);
    if (g_asi && g_asi->audio && g_asi->audio->set_volume) g_asi->audio->set_volume(v);
    qc_set_pct_label(s_ses_lbl, v);
    qc_osd("Ses", v);
}


static void ses_end_cb(lv_event_t *e) {
    (void)e;
    /* surme bitince kaliciga yaz (her adimda yazma yapmamak icin) */
    int v = s_ses_sl ? lv_slider_get_value(s_ses_sl) : 50;
    if (g_asi && g_asi->audio && g_asi->audio->set_volume) g_asi->audio->set_volume(v);
    char b[8]; itoa_buf(v, b, sizeof(b));
    kv_set("volume", b);
    if (kv_find("vol") >= 0) kv_set("vol", b);
}


static void parlak_cb(lv_event_t *e) {
    lv_obj_t *sl = lv_event_get_target(e);
    int v = lv_slider_get_value(sl);
    qc_set_pct_label(s_par_lbl, v);
    qc_apply_overlays_bright(v);       /* aninda karart */
    qc_osd("Parlaklık", v);
}


static void parlak_end_cb(lv_event_t *e) {
    (void)e;
    int v = s_par_sl ? lv_slider_get_value(s_par_sl) : 100;
    char b[8]; itoa_buf(v, b, sizeof(b));
    kv_set("bright", b);
    qc_apply_overlays();
}


static void wifi_cb(lv_event_t *e) {
    (void)e;
    if (kv_get_int("airplane", 0)) {
        qc_osd("Uçak modu açık", 0);
        return;
    }
    int on = kv_get_int("wifi_on", 1) ? 0 : 1;      /* tersine cevir */
    kv_set("wifi_on", on ? "1" : "0");
    if (!on && g_asi && g_asi->net && g_asi->net->wifi_disconnect)
        g_asi->net->wifi_disconnect();
    qc_qs_refresh();
}


static void air_cb(lv_event_t *e) {
    (void)e;
    int on = kv_get_int("airplane", 0) ? 0 : 1;
    kv_set("airplane", on ? "1" : "0");
    if (on) {
        kv_set("wifi_on", "0");
        if (g_asi && g_asi->net && g_asi->net->wifi_disconnect)
            g_asi->net->wifi_disconnect();
    }
    qc_qs_refresh();
}


static void night_cb(lv_event_t *e) {
    (void)e;
    int on = kv_get_int("night", 0) ? 0 : 1;
    kv_set("night", on ? "1" : "0");
    qc_apply_overlays();
    qc_qs_refresh();
}


static void shot_cb(lv_event_t *e) { (void)e; qc_screenshot(); }

static lv_obj_t *qc_make_card(lv_obj_t *p, int h, int radius, int clickable) {
    int light_ui = adl_light() || adl_contrast();
    lv_obj_t *c = lv_obj_create(p);
    lv_obj_remove_style_all(c);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(c, LV_PCT(100), h);
    lv_obj_set_style_radius(c, radius, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(QC_CARD_BG), 0);
    lv_obj_set_style_bg_opa(c, light_ui ? LV_OPA_COVER : 210, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(QC_BORDER), 0);
    lv_obj_set_style_border_opa(c, light_ui ? 120 : 18, 0);
    if (clickable) {
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, lv_color_hex(QC_CARD_HOV), LV_STATE_HOVERED);
        lv_obj_set_style_border_color(c, lv_color_hex(QC_BORDER_HOV), LV_STATE_HOVERED);
        lv_obj_set_style_border_opa(c, light_ui ? LV_OPA_COVER : 48, LV_STATE_HOVERED);
        lv_obj_set_style_bg_color(c, lv_color_hex(QC_CARD_PRS), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(c, lv_color_hex(ADL_ACCENT), LV_STATE_PRESSED);
        lv_obj_set_style_border_opa(c, LV_OPA_COVER, LV_STATE_PRESSED);
    }
    return c;
}

static void qc_style_slider(lv_obj_t *sl) {
    lv_obj_set_style_bg_color(sl, lv_color_hex(QC_PILL_OFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(sl, 3, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, lv_color_hex(ADL_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(sl, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_border_width(sl, 2, LV_PART_KNOB);
    lv_obj_set_style_border_color(sl, lv_color_hex(ADL_ACCENT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 4, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(sl, 0, LV_PART_KNOB);
}

static lv_obj_t *qc_slider_card(lv_obj_t *p, const char *svg, const char *title,
                                int minv, int maxv, lv_obj_t **lbl_out,
                                lv_event_cb_t chg_cb, lv_event_cb_t end_cb) {
    lv_obj_t *card = qc_make_card(p, 56, dk_s(13), 0);
    lv_obj_t *ic = make_icon(card, svg, 16);
    if (ic) {
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(ic, 12, 10);
    }
    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, lv_color_hex(QC_TEXT), 0);
    lv_obj_set_pos(t, 36, 9);

    lv_obj_t *val = lv_label_create(card);
    lv_label_set_text(val, "%100");
    lv_obj_set_style_text_color(val, lv_color_hex(ADL_ACCENT), 0);
    lv_obj_set_style_text_font(val, qc_sub_font(), 0);
    lv_obj_align(val, LV_ALIGN_TOP_RIGHT, -12, 10);
    if (lbl_out) *lbl_out = val;

    lv_obj_t *sl = lv_slider_create(card);
    lv_obj_set_size(sl, 268, 6);
    lv_obj_set_pos(sl, 12, 37);
    lv_slider_set_range(sl, minv, maxv);
    qc_style_slider(sl);
    lv_obj_add_event_cb(sl, chg_cb, LV_EVENT_VALUE_CHANGED, 0);
    lv_obj_add_event_cb(sl, end_cb, LV_EVENT_RELEASED, 0);
    return sl;
}

static lv_obj_t *qc_toggle_card(lv_obj_t *p, const char *svg, const char *title,
                                lv_obj_t **sub_out, lv_obj_t **pill_out,
                                lv_obj_t **knob_out, lv_event_cb_t cb) {
    lv_obj_t *card = qc_make_card(p, 44, dk_s(13), 1);
    lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, 0);

    lv_obj_t *ic = make_icon(card, svg, 18);
    if (ic) {
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 12, 0);
    }

    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, lv_color_hex(QC_TEXT), 0);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 40, -7);

    lv_obj_t *st = lv_label_create(card);
    lv_label_set_text(st, "");
    lv_obj_set_style_text_color(st, lv_color_hex(QC_MUTED), 0);
    lv_obj_set_style_text_font(st, qc_sub_font(), 0);
    lv_obj_align(st, LV_ALIGN_LEFT_MID, 40, 9);
    if (sub_out) *sub_out = st;

    lv_obj_t *pill = lv_obj_create(card);
    lv_obj_remove_style_all(pill);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(pill, 38, 20);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -12, 0);

    lv_obj_t *knob = lv_obj_create(pill);
    lv_obj_remove_style_all(knob);
    lv_obj_remove_flag(knob, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(knob, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(knob, 14, 14);
    lv_obj_set_style_radius(knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(knob, LV_OPA_COVER, 0);

    if (pill_out) *pill_out = pill;
    if (knob_out) *knob_out = knob;
    return card;
}

static void qc_set_pill(lv_obj_t *pill, lv_obj_t *knob, int on) {
    if (!pill || !knob) return;
    lv_obj_set_style_bg_color(pill, lv_color_hex(on ? ADL_ACCENT : QC_PILL_OFF), 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(on ? ADL_ACCENT : QC_BORDER_HOV), 0);
    lv_obj_set_style_bg_color(knob, lv_color_hex(on ? 0xFFFFFFu : 0xCBD5E1u), 0);
    lv_obj_align(knob, on ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, on ? -3 : 3, 0);
}


static void qc_qs_refresh(void) {
    if (!s_qs) return;
    int wifi = kv_get_int("wifi_on", 1);
    int air = kv_get_int("airplane", 0);
    int night = kv_get_int("night", 0);
    if (air) wifi = 0;

    if (s_wifi_lbl)
        lv_label_set_text(s_wifi_lbl, air ? "Uçak modu" : (wifi ? "Açık" : "Kapalı"));
    if (s_air_lbl)
        lv_label_set_text(s_air_lbl, air ? "Açık" : "Kapalı");
    if (s_night_lbl)
        lv_label_set_text(s_night_lbl, night ? "Açık" : "Kapalı");

    qc_set_pill(s_wifi_pill, s_wifi_knob, wifi);
    qc_set_pill(s_air_pill, s_air_knob, air);
    qc_set_pill(s_night_pill, s_night_knob, night);

    if (s_ses_sl) {
        int v = (g_asi && g_asi->audio && g_asi->audio->volume)
                ? g_asi->audio->volume() : kv_get_int("volume", kv_get_int("vol", 50));
        lv_slider_set_value(s_ses_sl, v, LV_ANIM_OFF);
        qc_set_pct_label(s_ses_lbl, v);
    }
    if (s_par_sl) {
        int v = kv_get_int("bright", 100);
        lv_slider_set_value(s_par_sl, v, LV_ANIM_OFF);
        qc_set_pct_label(s_par_lbl, v);
    }
}

static void qc_anim_y_cb(void *var, int32_t v) {
    lv_obj_set_y((lv_obj_t *)var, v);
}

static void qc_anim_opa_cb(void *var, int32_t v) {
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void qc_animate_open(lv_obj_t *panel, int from_top, int target_y) {
    if (!panel) return;
    lv_anim_delete(panel, NULL);
    if (g_reduce_motion) {
        lv_obj_set_y(panel, target_y);
        lv_obj_set_style_opa(panel, LV_OPA_COVER, 0);
        return;
    }
    int dy = dk_s(18);
    int start_y = from_top ? (target_y - dy) : (target_y + dy);
    lv_obj_set_y(panel, start_y);
    lv_obj_set_style_opa(panel, LV_OPA_TRANSP, 0);

    lv_anim_t ay;
    lv_anim_init(&ay);
    lv_anim_set_var(&ay, panel);
    lv_anim_set_values(&ay, start_y, target_y);
    lv_anim_set_duration(&ay, 210);
    lv_anim_set_path_cb(&ay, lv_anim_path_overshoot);
    lv_anim_set_exec_cb(&ay, qc_anim_y_cb);
    lv_anim_start(&ay);

    lv_anim_t ao;
    lv_anim_init(&ao);
    lv_anim_set_var(&ao, panel);
    lv_anim_set_values(&ao, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&ao, 140);
    lv_anim_set_path_cb(&ao, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&ao, qc_anim_opa_cb);
    lv_anim_start(&ao);
}

static void qc_hide_panel(lv_obj_t *panel) {
    if (!panel) return;
    lv_anim_delete(panel, NULL);
    lv_obj_set_style_opa(panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

static int qc_anchor_panel(lv_obj_t *panel, int from_top) {
    if (!panel) return dk_s(6);
    lv_obj_update_layout(panel);
    int sw = (g_asi && g_asi->gfx && g_asi->gfx->width) ? g_asi->gfx->width() : 1280;
    int sh = (g_asi && g_asi->gfx && g_asi->gfx->height) ? g_asi->gfx->height() : 720;
    int pw = lv_obj_get_width(panel);
    int ph = lv_obj_get_height(panel);
    if (pw <= 0) pw = 320;
    if (ph <= 0) ph = 360;
    int x = sw - pw - 14;
    int y = from_top ? (tb_topbar_height() + dk_s(6)) : (sh - TB_BH - TB_Y_OFF - ph - dk_s(10));
    if (pond_active()) {
        x = pond_rail_edge() + 8;
        if (x + pw > sw - 6) x = sw - pw - 6;
        y = sh - ph - 10;
    }
    if (x < 6) x = 6;
    if (y < 6) y = 6;
    lv_obj_set_align(panel, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(panel, x, y);
    return y;
}

static void qc_style_panel_shell(lv_obj_t *p, int w, int h, int pad, int row_gap) {
    int light_ui = adl_light() || adl_contrast();
    lv_obj_remove_style_all(p);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(p, w, h);
    lv_obj_set_style_radius(p, dk_s(20), 0);
    lv_obj_set_style_bg_color(p, lv_color_hex(QC_PANEL_BG), 0);
    lv_obj_set_style_bg_opa(p, light_ui ? 236 : 228, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, lv_color_hex(QC_BORDER), 0);
    lv_obj_set_style_border_opa(p, light_ui ? 160 : 34, 0);
    lv_obj_set_style_shadow_width(p, dk_s(22), 0);
    lv_obj_set_style_shadow_color(p, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(p, 68, 0);
    lv_obj_set_style_shadow_ofs_y(p, dk_s(6), 0);
    lv_obj_set_style_pad_all(p, pad, 0);
    lv_obj_set_style_pad_row(p, row_gap, 0);
    pond_panel(p);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
}


static void qc_build_qs(void) {
    int W = 320, H = 382;
    s_qs = lv_obj_create(lv_screen_active());
    qc_style_panel_shell(s_qs, W, H, 14, 8);
    qc_anchor_panel(s_qs, 0);
    lv_obj_add_flag(s_qs, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = lv_obj_create(s_qs);
    lv_obj_remove_style_all(hdr);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(hdr, LV_PCT(100), 22);
    lv_obj_t *hd = lv_label_create(hdr);
    lv_label_set_text(hd, "Hızlı Ayarlar");
    lv_obj_set_style_text_color(hd, lv_color_hex(QC_TEXT), 0);
    lv_font_t *heading = ui_reader(UI_MEDIUM, LV_MIN(19, ui_unit(20)));
    lv_obj_set_style_text_font(hd, heading, 0);
    lv_obj_align(hd, LV_ALIGN_LEFT_MID, 0, ui_optical_mid(heading));

    s_ses_sl = qc_slider_card(s_qs, SVG_QC_VOL, "Ses", 0, 100,
                              &s_ses_lbl, ses_cb, ses_end_cb);
    s_par_sl = qc_slider_card(s_qs, SVG_QC_SUN, "Parlaklık", 30, 100,
                              &s_par_lbl, parlak_cb, parlak_end_cb);

    qc_toggle_card(s_qs, SVG_DK_WIFI, "Wi-Fi",
                   &s_wifi_lbl, &s_wifi_pill, &s_wifi_knob, wifi_cb);
    qc_toggle_card(s_qs, SVG_QC_AIR, "Uçak modu",
                   &s_air_lbl, &s_air_pill, &s_air_knob, air_cb);
    qc_toggle_card(s_qs, SVG_QC_MOON, "Gece modu",
                   &s_night_lbl, &s_night_pill, &s_night_knob, night_cb);

    /* Ekran goruntusu */
    lv_obj_t *rs = qc_make_card(s_qs, 40, dk_s(13), 1);
    lv_obj_add_event_cb(rs, shot_cb, LV_EVENT_CLICKED, 0);
    lv_obj_t *cam = make_icon(rs, SVG_QC_CAM, 18);
    if (cam) {
        lv_obj_remove_flag(cam, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(cam, LV_ALIGN_LEFT_MID, 12, 0);
    }
    lv_obj_t *sl2 = lv_label_create(rs);
    lv_label_set_text(sl2, "Ekran görüntüsü al");
    lv_obj_set_style_text_color(sl2, lv_color_hex(QC_TEXT), 0);
    lv_obj_align(sl2, LV_ALIGN_LEFT_MID, 40, 0);

    qc_qs_refresh();
}


/* ------------------------------------------------------------------ */
/* Bildirim merkezi                                                    */
/* ------------------------------------------------------------------ */
void qc_nc_fill(void) {
    if (!s_nc_list) return;
    lv_obj_clean(s_nc_list);
    if (s_nc_badge) {
        if (s_n > 0) {
            char nb[8]; itoa_buf(s_n, nb, sizeof(nb));
            lv_label_set_text(s_nc_badge, nb);
            lv_obj_clear_flag(lv_obj_get_parent(s_nc_badge), LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(lv_obj_get_parent(s_nc_badge), LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_n == 0) {
        lv_obj_t *empty = lv_obj_create(s_nc_list);
        lv_obj_remove_style_all(empty);
        lv_obj_remove_flag(empty, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(empty, LV_PCT(100), 180);
        lv_obj_t *bi = make_icon(empty, SVG_DK_BELL, 26);
        if (bi) lv_obj_align(bi, LV_ALIGN_CENTER, 0, -14);
        lv_obj_t *e = lv_label_create(empty);
        lv_label_set_text(e, "Yeni bildirim yok");
        lv_obj_set_style_text_color(e, lv_color_hex(QC_MUTED), 0);
        lv_obj_align(e, LV_ALIGN_CENTER, 0, 18);
        return;
    }
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *c = qc_make_card(s_nc_list, 56, dk_s(13), 0);

        lv_obj_t *bar = lv_obj_create(c);
        lv_obj_remove_style_all(bar);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(bar, 3, 32);
        lv_obj_set_style_radius(bar, 2, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(ADL_ACCENT), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_align(bar, LV_ALIGN_LEFT_MID, 10, 0);

        lv_obj_t *t = lv_label_create(c);
        lv_label_set_text(t, s_nt[i]);
        lv_obj_set_style_text_color(t, lv_color_hex(QC_TEXT), 0);
        lv_obj_set_pos(t, 22, 8);
        lv_obj_set_width(t, 256);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);

        lv_obj_t *m = lv_label_create(c);
        lv_label_set_text(m, s_nm[i]);
        lv_obj_set_style_text_color(m, lv_color_hex(QC_MUTED), 0);
        lv_obj_set_style_text_font(m, qc_sub_font(), 0);
        lv_obj_set_pos(m, 22, 31);
        lv_obj_set_width(m, 256);
        lv_label_set_long_mode(m, LV_LABEL_LONG_DOT);
    }
}


static void qc_nc_clear_cb(lv_event_t *e) {
    (void)e;
    s_n = 0;
    qc_nc_fill();
}


static void qc_build_nc(void) {
    int W = 320, H = 340;
    s_nc = lv_obj_create(lv_screen_active());
    qc_style_panel_shell(s_nc, W, H, 14, 8);
    qc_anchor_panel(s_nc, 0);
    lv_obj_add_flag(s_nc, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = lv_obj_create(s_nc);
    lv_obj_remove_style_all(hdr);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(hdr, LV_PCT(100), 24);
    lv_obj_t *hd = lv_label_create(hdr);
    lv_label_set_text(hd, "Bildirimler");
    lv_obj_set_style_text_color(hd, lv_color_hex(QC_TEXT), 0);
    lv_font_t *heading = ui_reader(UI_MEDIUM, LV_MIN(19, ui_unit(20)));
    lv_obj_set_style_text_font(hd, heading, 0);
    lv_obj_align(hd, LV_ALIGN_LEFT_MID, 0, ui_optical_mid(heading));

    lv_obj_t *bpill = lv_obj_create(hdr);
    lv_obj_remove_style_all(bpill);
    lv_obj_remove_flag(bpill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(bpill, 24, 18);
    lv_obj_set_style_radius(bpill, 9, 0);
    lv_obj_set_style_bg_color(bpill, lv_color_hex(ADL_ACCENT), 0);
    lv_obj_set_style_bg_opa(bpill, LV_OPA_COVER, 0);
    lv_obj_align(bpill, LV_ALIGN_RIGHT_MID, -2, 0);
    s_nc_badge = lv_label_create(bpill);
    lv_label_set_text(s_nc_badge, "0");
    lv_obj_set_style_text_color(s_nc_badge, lv_color_hex(ui_ink(ADL_ACCENT)), 0);
    lv_obj_set_style_text_font(s_nc_badge, qc_sub_font(), 0);
    ui_center(s_nc_badge);

    s_nc_list = lv_obj_create(s_nc);
    lv_obj_remove_style_all(s_nc_list);
    lv_obj_set_size(s_nc_list, LV_PCT(100), 236);
    lv_obj_remove_flag(s_nc_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_row(s_nc_list, 6, 0);
    lv_obj_set_flex_flow(s_nc_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_nc_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_nc_list, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_t *clr = qc_make_card(s_nc, 36, dk_s(13), 1);
    lv_obj_t *cl = lv_label_create(clr);
    lv_label_set_text(cl, "Tümünü temizle");
    lv_obj_set_style_text_color(cl, lv_color_hex(QC_TEXT), 0);
    lv_obj_center(cl);
    lv_obj_add_event_cb(clr, qc_nc_clear_cb, LV_EVENT_CLICKED, 0);

    qc_nc_fill();
}


/* ------------------------------------------------------------------ */
/* Ac/kapa                                                             */
/* ------------------------------------------------------------------ */
static void qc_toggle_panel(lv_obj_t *panel, lv_obj_t *other,
                            int *panel_from_top, int *other_from_top,
                            int from_top, void (*refresh_fn)(void)) {
    if (!panel) return;
    from_top = from_top ? 1 : 0;
    if (lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN) || *panel_from_top != from_top) {
        net_panel_close();
        if (refresh_fn) refresh_fn();
        lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
        int target_y = qc_anchor_panel(panel, from_top);
        *panel_from_top = from_top;
        qc_hide_panel(other);   /* ayni anda tek */
        if (other_from_top) *other_from_top = -1;
        lv_obj_move_foreground(panel);
        qc_animate_open(panel, from_top, target_y);
    } else {
        qc_hide_panel(panel);
        *panel_from_top = -1;
    }
}

void qc_show_quick_at(int from_top) {
    qc_toggle_panel(s_qs, s_nc, &s_qs_from_top, &s_nc_from_top, from_top, qc_qs_refresh);
}

void qc_show_quick(void) {
    qc_show_quick_at(0);
}


void qc_show_notif_at(int from_top) {
    qc_toggle_panel(s_nc, s_qs, &s_nc_from_top, &s_qs_from_top, from_top, qc_nc_fill);
}

void qc_show_notif(void) {
    qc_show_notif_at(0);
}


/* ------------------------------------------------------------------ */
/* Kurulum (boot + kabuk yeniden kurulumu)                             */
/* ------------------------------------------------------------------ */
static lv_obj_t *mk_perde(uint32_t color) {
    lv_obj_t *o = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);      /* tiklamalar altina gecer */
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, 0, 0);
    return o;
}


void qc_close_panels(void) {
    qc_hide_panel(s_qs);
    qc_hide_panel(s_nc);
    s_qs_from_top = -1;
    s_nc_from_top = -1;
}

void qc_destroy(void) {
    if (s_osd_t) { lv_timer_delete(s_osd_t); s_osd_t = 0; }
    if (s_qs)    { lv_anim_delete(s_qs, NULL); lv_obj_delete(s_qs); s_qs = 0; }
    if (s_nc)    { lv_anim_delete(s_nc, NULL); lv_obj_delete(s_nc); s_nc = 0; }
    if (s_osd)   { lv_obj_delete(s_osd); s_osd = 0; }
    if (s_dim)   { lv_obj_delete(s_dim); s_dim = 0; }
    if (s_night) { lv_obj_delete(s_night); s_night = 0; }
    s_nc_list = 0; s_nc_badge = 0;
    s_osd_lbl = 0; s_osd_bar = 0;
    s_wifi_lbl = 0; s_air_lbl = 0; s_night_lbl = 0;
    s_wifi_pill = 0; s_wifi_knob = 0;
    s_air_pill = 0; s_air_knob = 0;
    s_night_pill = 0; s_night_knob = 0;
    s_ses_lbl = 0; s_par_lbl = 0; s_ses_sl = 0; s_par_sl = 0;
    s_qs_from_top = -1; s_nc_from_top = -1;
}

void qc_reinit(void) {
    /* eski nesneler kabuk yeniden kurulumunda silinmis olabilir; zamanlayici
     * ekranda degil, o yuzden elle temizlenir */
    if (s_osd_t) { lv_timer_delete(s_osd_t); s_osd_t = 0; }
    s_qs = 0; s_nc = 0; s_nc_list = 0; s_nc_badge = 0;
    s_osd = 0; s_osd_lbl = 0; s_osd_bar = 0;
    s_wifi_lbl = 0; s_air_lbl = 0; s_night_lbl = 0;
    s_wifi_pill = 0; s_wifi_knob = 0;
    s_air_pill = 0; s_air_knob = 0;
    s_night_pill = 0; s_night_knob = 0;
    s_ses_lbl = 0; s_par_lbl = 0; s_ses_sl = 0; s_par_sl = 0;
    s_qs_from_top = -1; s_nc_from_top = -1;

    lv_obj_t *scr = lv_screen_active();

    /* perdeler en alta (diğer her sey uzerine gelir) */
    s_dim = mk_perde(0x000000);
    s_night = mk_perde(0xFF9A3C);      /* amber — gece modu */
    lv_obj_move_background(s_dim);
    lv_obj_move_background(s_night);
    qc_apply_overlays();

    /* OSD */
    int light_ui = adl_light() || adl_contrast();
    s_osd = lv_obj_create(scr);
    lv_obj_remove_style_all(s_osd);
    lv_obj_set_size(s_osd, 280, 62);
    lv_obj_set_style_radius(s_osd, dk_s(20), 0);
    lv_obj_set_style_bg_color(s_osd, lv_color_hex(QC_PANEL_BG), 0);
    lv_obj_set_style_bg_opa(s_osd, light_ui ? 236 : 228, 0);
    lv_obj_set_style_border_width(s_osd, 1, 0);
    lv_obj_set_style_border_color(s_osd, lv_color_hex(QC_BORDER), 0);
    lv_obj_set_style_border_opa(s_osd, light_ui ? 160 : 34, 0);
    lv_obj_set_style_shadow_width(s_osd, dk_s(22), 0);
    lv_obj_set_style_shadow_color(s_osd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(s_osd, 68, 0);
    lv_obj_set_style_shadow_ofs_y(s_osd, dk_s(6), 0);
    lv_obj_align(s_osd, LV_ALIGN_BOTTOM_MID, 0, -(TB_BH + TB_Y_OFF + 20));
    lv_obj_add_flag(s_osd, LV_OBJ_FLAG_HIDDEN);
    s_osd_lbl = lv_label_create(s_osd);
    lv_label_set_text(s_osd_lbl, "Ses %0");
    lv_obj_set_style_text_color(s_osd_lbl, lv_color_hex(QC_TEXT), 0);
    lv_obj_set_pos(s_osd_lbl, 14, 12);
    s_osd_bar = lv_slider_create(s_osd);
    lv_obj_set_size(s_osd_bar, 252, 6);
    lv_obj_set_pos(s_osd_bar, 14, 38);
    lv_slider_set_range(s_osd_bar, 0, 100);
    qc_style_slider(s_osd_bar);
    lv_obj_set_style_pad_all(s_osd_bar, 0, LV_PART_KNOB);
    lv_obj_set_style_border_width(s_osd_bar, 0, LV_PART_KNOB);
    lv_obj_clear_flag(s_osd_bar, LV_OBJ_FLAG_CLICKABLE);   /* yalnizca gosterge */

    qc_build_qs();
    qc_build_nc();
}


void qc_init(void) {
    qc_reinit();
}
