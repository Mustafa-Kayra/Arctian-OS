/**
 * LVGL -> Arctian port katmani
 * display flush -> backbuffer, indev <- mouse, tick <- yerel sayac.
 */
#include "lvgl.h"
#include "lv_port.h"
#include "asi.h"
#include <stdint.h>
#include <string.h>

static asi_t    *A;
static int       W, H;
static uint32_t *FB;
static uint32_t  s_tick;
static uint32_t  s_last_seq;   /* son gorulen sol tus basma kenari */
static int       s_synth;      /* 0=yok, 1/2=sentetik bas/birak */
/* Kirli dikdortgen (ekran koordinati); baslangicta gecersiz. */
static int       s_dx1 = 1 << 20, s_dy1 = 1 << 20, s_dx2 = -1, s_dy2 = -1;
typedef struct {
    int x1, y1, x2, y2;
} lv_port_box_t;
static lv_port_box_t s_dirty[LV_PORT_MAX_DIRTY];
static int           s_dirty_n = 0;
static int           s_dirty_overflow = 0;
static lv_indev_t *s_indev;
static lv_indev_t *s_keypad;

#define LV_PORT_BUF_ROWS 240
#define LV_PORT_MAX_W    2560
static void    *s_buf;
static uint32_t s_buf_cap;

static uint32_t tick_cb(void) {
    /* Gercek zaman: LVGL zamani kare hizindan bagimsiz ilerler. Cekirdek
     * PIT 1 ms sayaci ASI uzerinden okunur; yoksa yerel sayaca dusulur. */
    if (A && A->time && A->time->ticks_ms) return (uint32_t)A->time->ticks_ms();
    return s_tick;
}

void lv_port_tick_advance(uint32_t ms) { s_tick += ms; }

static void dirty_add_box(int x1, int y1, int x2, int y2) {
    if (W <= 0 || H <= 0) return;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= W) x2 = W - 1;
    if (y2 >= H) y2 = H - 1;
    if (x1 > x2 || y1 > y2) return;
    if (x1 < s_dx1) s_dx1 = x1;
    if (y1 < s_dy1) s_dy1 = y1;
    if (x2 > s_dx2) s_dx2 = x2;
    if (y2 > s_dy2) s_dy2 = y2;
    if (s_dirty_overflow) return;

    int64_t new_area = (int64_t)(x2 - x1 + 1) * (int64_t)(y2 - y1 + 1);

    /* Bitisik, ic ice veya ortusen kutulari alan sismesi olmadan birlestir. */
    for (int i = 0; i < s_dirty_n; i++) {
        lv_port_box_t *b = &s_dirty[i];
        if (x1 >= b->x1 && x2 <= b->x2 && y1 >= b->y1 && y2 <= b->y2)
            return;
        if (b->x1 >= x1 && b->x2 <= x2 && b->y1 >= y1 && b->y2 <= y2) {
            b->x1 = x1; b->y1 = y1; b->x2 = x2; b->y2 = y2;
            return;
        }
        if (b->x1 == x1 && b->x2 == x2 &&
            y1 <= b->y2 + 1 && y2 + 1 >= b->y1) {
            if (y1 < b->y1) b->y1 = y1;
            if (y2 > b->y2) b->y2 = y2;
            return;
        }
        if (b->y1 == y1 && b->y2 == y2 &&
            x1 <= b->x2 + 1 && x2 + 1 >= b->x1) {
            if (x1 < b->x1) b->x1 = x1;
            if (x2 > b->x2) b->x2 = x2;
            return;
        }
        /* Ortuşen veya bitisik dikdortgenlerde birlesim fazla buyumuyorsa birlestir */
        if (x1 <= b->x2 + 1 && x2 + 1 >= b->x1 &&
            y1 <= b->y2 + 1 && y2 + 1 >= b->y1) {
            int ux1 = (x1 < b->x1) ? x1 : b->x1;
            int uy1 = (y1 < b->y1) ? y1 : b->y1;
            int ux2 = (x2 > b->x2) ? x2 : b->x2;
            int uy2 = (y2 > b->y2) ? y2 : b->y2;
            int64_t u_area = (int64_t)(ux2 - ux1 + 1) * (int64_t)(uy2 - uy1 + 1);
            int64_t b_area = (int64_t)(b->x2 - b->x1 + 1) * (int64_t)(b->y2 - b->y1 + 1);
            if (u_area <= b_area + new_area) {
                b->x1 = ux1; b->y1 = uy1; b->x2 = ux2; b->y2 = uy2;
                return;
            }
        }
    }

    if (s_dirty_n < LV_PORT_MAX_DIRTY) {
        s_dirty[s_dirty_n].x1 = x1;
        s_dirty[s_dirty_n].y1 = y1;
        s_dirty[s_dirty_n].x2 = x2;
        s_dirty[s_dirty_n].y2 = y2;
        s_dirty_n++;
    } else {
        s_dirty_overflow = 1;
    }
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
    int w = (int)(area->x2 - area->x1 + 1);
    int h = (int)(area->y2 - area->y1 + 1);
    const uint32_t *src = (const uint32_t *)px;
    if (w > 0 && h > 0) {
        if (area->x1 == 0 && w == W && (((uint32_t)W * 4u) % 16u) == 0u) {
            memcpy(FB + (size_t)(uint32_t)area->y1 * (size_t)(uint32_t)W,
                   src, (size_t)w * (size_t)h * 4u);
        } else {
            size_t row_bytes = (size_t)w * 4u;
            /* LV_DRAW_BUF_STRIDE_ALIGN=16: kaynak satir adimi w*4'ten buyuk olabilir
             * (w%4!=0 ise). Eski "src += w" burada kayma/gurultu uretiyordu. */
            size_t src_stride_px = (size_t)lv_draw_buf_width_to_stride((uint32_t)w,
                                        lv_display_get_color_format(disp)) / 4u;
            uint32_t *dst = FB + (size_t)(uint32_t)area->y1 * (size_t)(uint32_t)W + (size_t)(uint32_t)area->x1;
            for (int y = 0; y < h; y++) {
                memcpy(dst, src, row_bytes);
                dst += W;
                src += src_stride_px;
            }
        }
    }
    /* Kirli bolgeler (performans): ayrik dikdortgenler veya birlesim. */
    dirty_add_box(area->x1, area->y1, area->x2, area->y2);
    lv_display_flush_ready(disp);
}

/* Biriken kirli dikdortgeni alir ve sifirlar. 1 = gecerli alan var. */
int lv_port_take_dirty(int *x, int *y, int *w, int *h) {
    if (s_dx1 > s_dx2 || s_dy1 > s_dy2) return 0;
    if (x) *x = s_dx1;
    if (y) *y = s_dy1;
    if (w) *w = s_dx2 - s_dx1 + 1;
    if (h) *h = s_dy2 - s_dy1 + 1;
    s_dx1 = s_dy1 = 1 << 20;
    s_dx2 = s_dy2 = -1;
    s_dirty_n = 0;
    s_dirty_overflow = 0;
    return 1;
}

int lv_port_has_dirty(void) {
    return (s_dx1 <= s_dx2 && s_dy1 <= s_dy2) ? 1 : 0;
}

int lv_port_take_dirty_list(lv_port_rect_t *out, int max_rects) {
    if (s_dx1 > s_dx2 || s_dy1 > s_dy2) return 0;
    int count = 0;
    if (out && max_rects > 0) {
        if (s_dirty_overflow || s_dirty_n > max_rects || s_dirty_n <= 0) {
            out[0].x = s_dx1;
            out[0].y = s_dy1;
            out[0].w = s_dx2 - s_dx1 + 1;
            out[0].h = s_dy2 - s_dy1 + 1;
            count = 1;
        } else {
            for (int i = 0; i < s_dirty_n; i++) {
                out[i].x = s_dirty[i].x1;
                out[i].y = s_dirty[i].y1;
                out[i].w = s_dirty[i].x2 - s_dirty[i].x1 + 1;
                out[i].h = s_dirty[i].y2 - s_dirty[i].y1 + 1;
            }
            count = s_dirty_n;
        }
    }
    s_dx1 = s_dy1 = 1 << 20;
    s_dx2 = s_dy2 = -1;
    s_dirty_n = 0;
    s_dirty_overflow = 0;
    return count;
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point.x = A->input->mouse_x();
    data->point.y = A->input->mouse_y();

    /* Basma kenari telafisi: yavas kare hizinda (TCG) bas+birak ayni
     * yoklama arasina dusup LVGL'e hic PRESSED ulasmiyordu. Cekirdek sol tus
     * kenarlarini sayar; kacirilan her kenar icin burada sentetik bir
     * PRESSED + RELEASED cifti uretiriz. */
    uint32_t seq = (A->input->mouse_press_seq) ? A->input->mouse_press_seq() : 0;
    int down = (A->input->mouse_buttons() & 1) ? 1 : 0;

    if (s_synth == 1) {              /* sentetik basili tut (1 yoklama) */
        s_synth = 2;
        data->state = LV_INDEV_STATE_PRESSED;
        return;
    }
    if (s_synth == 2) {              /* sentetik birak */
        s_synth = 0;
        s_last_seq = seq;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    if (!down && seq != s_last_seq) {
        s_last_seq = seq;
        s_synth = 2;                 /* bu yoklamada bas, hemen ardindan birak */
        data->state = LV_INDEV_STATE_PRESSED;
        data->continue_reading = true;
        return;
    }
    s_last_seq = seq;
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void keypad_read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    static int s_held;
    (void)indev;
    if (s_held) {
        s_held = 0;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    int c = A->input->key_pop();
    if (c >= 0) {
        s_held = 1;
        if (c == '\n' || c == '\r')      data->key = LV_KEY_ENTER;
        else if (c == '\b')              data->key = LV_KEY_BACKSPACE;
        else if (c == '\t')              data->key = LV_KEY_NEXT;
        else if (c == 0x1b)              data->key = LV_KEY_ESC;
        else                             data->key = (uint32_t)c;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void lv_port_init(asi_t *asi) {
    A = asi;
    W = asi->gfx->width();
    H = asi->gfx->height();
    FB = asi->gfx->framebuffer();

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = lv_display_create(W, H);
    s_buf_cap = (uint32_t)LV_PORT_MAX_W * LV_PORT_BUF_ROWS * 4u;
    s_buf = asi->mem->alloc(s_buf_cap);
    if (!s_buf) return;
    uint32_t buf_bytes = (uint32_t)W * LV_PORT_BUF_ROWS * 4u;
    if (buf_bytes > s_buf_cap) buf_bytes = s_buf_cap;
    lv_display_set_buffers(disp, s_buf, NULL, buf_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_flush_cb(disp, flush_cb);

    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, read_cb);
    /* LVGL zamani artik gercek PIT sayacindan geliyor; cift tik
     * penceresi gercek degerine cekildi. */
    lv_indev_set_double_click_time(s_indev, 400);

    s_keypad = lv_indev_create();
    lv_indev_set_type(s_keypad, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_keypad, keypad_read_cb);
}

lv_indev_t *lv_port_get_indev(void) {
    return s_indev;
}

lv_indev_t *lv_port_get_keypad(void) {
    return s_keypad;
}

void lv_port_set_resolution(int w, int h) {
    if (w < 1 || h < 1) return;
    lv_display_t *disp = lv_display_get_default();
    if (!disp) return;

    W = w;
    H = h;
    if (A && A->gfx && A->gfx->framebuffer) FB = A->gfx->framebuffer();

    /* Eski cozunurlukten kalan sinir disi kirli dikdortgenleri temizle. */
    s_dx1 = s_dy1 = 1 << 20;
    s_dx2 = s_dy2 = -1;
    s_dirty_n = 0;
    s_dirty_overflow = 0;

    lv_display_set_resolution(disp, w, h);

    uint32_t buf_bytes = (uint32_t)w * LV_PORT_BUF_ROWS * 4u;
    if (buf_bytes > s_buf_cap) buf_bytes = s_buf_cap;
    if (s_buf)
        lv_display_set_buffers(disp, s_buf, NULL, buf_bytes,
                               LV_DISPLAY_RENDER_MODE_PARTIAL);
}
