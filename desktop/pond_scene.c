/* Pond / Arctian. All geometry and pixels here are drawn locally, not
 * exported Pond artwork. See docs/ai/POND.md for sources and notices. */
#include "dsk.h"
#include "typography.h"

static lv_obj_t *scene;

/* Fixed-point ramps and value noise: no libm, image decoder, or animation
 * on the idle desktop. */
static uint32_t ramp(uint32_t a, uint32_t b, int t) {
    if (t <= 0) return a;
    if (t >= 256) return b;
    uint32_t rb = (a & 0xff00ff) * (256-t) + (b & 0xff00ff) * t;
    uint32_t g  = (a & 0x00ff00) * (256-t) + (b & 0x00ff00) * t;
    return ((rb >> 8) & 0xff00ff) | ((g >> 8) & 0x00ff00);
}

static int noise(unsigned x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return (x ^ (x >> 16)) & 255;
}

static int ridge(unsigned x, int period, int seed) {
    int u = x / period, t = (x % period) * 256 / period;
    t = t * t * (768 - 2*t) >> 16;
    return (noise(seed + u) * (256-t) + noise(seed + u + 1) * t) >> 8;
}

static int relief(unsigned x, int seed) {
    return (ridge(x, 256, seed) * 8 + ridge(x, 80, seed+19) * 4 +
            ridge(x, 24, seed+50) * 2 + ridge(x, 7, seed+160) +
            ridge(x, 4, seed+400)) / 16;
}

static void landscape(uint32_t *pixels, int w, int h) {
    asi_datetime_t time;
    int hour = 12;
    if (g_asi->time && g_asi->time->now && g_asi->time->now(&time)) hour = time.hour;
    int glow = hour <= 12 ? (hour-5)*64 : (21-hour)*64;
    uint32_t high = ramp(0x171836, 0x477AB0, glow);
    uint32_t edge = ramp(0xECA6A1, 0xFFE1C3, glow);
    uint32_t lake = ramp(0x282445, 0x32566B, glow);
    int line = h * 7 / 10, cx = w * 7 / 10, cy = h * 39 / 100, rad = h / 19;
    for (int x = 0; x < w; x++) {
        int u = x * 1024 / w;
        int slope = u < 620 ? 620-u : u-620;
        int far = line - h * (124 + relief(u,42) + slope/9) / 1350;
        int mid = line - h * (55 + relief(u,193) + slope/6) / 1650;
        int front = line - h * (relief(u,912) + slope/3) / 2980;
        for (int y = 0; y < h; y++) {
            int grain = noise(y*w+x), j = (grain-128) / 48;
            int water = y >= line, depth = y-line;
            int ripple = noise(y*811+x/32)-128;
            int z = water ? line - depth + ripple*(depth+10)/(h*7) : y;
            int dx = x-cx, dy = z-cy;
            int64_t dist = (int64_t)dx*dx + (int64_t)dy*dy;
            uint32_t c = ramp(high, edge, z * 256 / line + j);
            c = ramp(c, 0xFFF6CB, 62 - dist * 32 / (h*h/30));
            if (dist <= rad*rad) c = 0xFFFAE2;
            else if (glow <= 0 && z < cy && noise(y*w+x+170) == 1 && grain < 26)
                c = ramp(c, 0xFFFCEA, 130);
            if (z >= far) c = ramp(0x7D739C, 0xEFBCAB, (z-line)*440/h + 157 + j);
            if (z >= mid) c = ramp(0x474D75, 0xBE9DAB, (z-line)*600/h + 130 + j);
            if (z >= front) c = ramp(0x1B3247, 0x4B6066, (z-line)*830/h + 95 + j);
            if (water) {
                c = ramp(c, lake, 90 + depth * 430 / h + ripple / 8);
                if (ripple > 103) c = ramp(c, edge, grain/7);
            }
            pixels[y*w+x] = 0xff000000u | c;
        }
    }
}

/* Small, page-owned snapshots. Render the same landscape as the desktop
 * or sample the actual wallpaper; an explicit .wp applies to both shells.
 * Never resize the live canvas or read back open windows for a preview. */
void pond_theme_preview(lv_obj_t *parent, int pond) {
    enum { W = 320, H = 180 };
    if (!g_asi->mem || !g_asi->mem->alloc || !g_asi->mem->free) return;
    uint32_t *buf = 0;
    if (pond && !g_wall_active[0]) {
        buf = g_asi->mem->alloc(W * H * sizeof(*buf));
        if (buf) landscape(buf, W, H);
    } else if (g_wallpaper) {
        const lv_draw_buf_t *wall = lv_canvas_get_draw_buf(g_wallpaper);
        if (wall && wall->data && wall->header.cf == LV_COLOR_FORMAT_XRGB8888 &&
            wall->header.w && wall->header.h && wall->header.stride == 4u * wall->header.w)
            buf = scale_hq((const uint32_t *)wall->data, wall->header.w, wall->header.h, W, H);
    }
    if (!buf) return; /* Keep the panel silhouettes and selection usable. */
    lv_obj_t *canvas = lv_canvas_create(parent);
    if (!canvas) { g_asi->mem->free(buf); return; }
    lv_obj_remove_style_all(canvas);
    lv_obj_set_clickable(canvas, false);
    lv_canvas_set_buffer(canvas, buf, W, H, LV_COLOR_FORMAT_XRGB8888);
    lv_obj_add_event_cb(canvas, canvas_buf_free_cb, LV_EVENT_DELETE, buf);
    lv_obj_set_size(canvas, LV_PCT(100), LV_PCT(100));
    lv_image_set_inner_align(canvas, LV_IMAGE_ALIGN_COVER);
}

/* Never replace the user's wallpaper file, or the original LVGL canvas.
 * Release our canvas via the same delete callback used by wallpaper.c. */
int pond_scene(int visible) {
    if (scene) { lv_obj_delete(scene); scene = 0; }
    if (!visible || g_wall_active[0]) return 1;
    int w = g_asi->gfx->width(), h = g_asi->gfx->height();
    if (w < 320 || h < 240 || w > 8192 || h > 8192 ||
        !g_asi->mem || !g_asi->mem->alloc || !g_asi->mem->free) return 0;
    uint32_t *buf = g_asi->mem->alloc((size_t)w * h * 4u);
    if (!buf) return 0;
    scene = lv_canvas_create(lv_screen_active());
    if (!scene) { g_asi->mem->free(buf); return 0; }
    lv_obj_remove_style_all(scene);
    lv_obj_set_clickable(scene, false);
    landscape(buf, w, h);
    lv_canvas_set_buffer(scene, buf, w, h, LV_COLOR_FORMAT_XRGB8888);
    lv_obj_add_event_cb(scene, canvas_buf_free_cb, LV_EVENT_DELETE, buf);
    lv_obj_move_to_index(scene, g_wallpaper ? lv_obj_get_index(g_wallpaper) + 1 : 0);
    return 1;
}

static lv_obj_t *shape(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int a) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, a, 0);
    return o;
}

static void constellation(lv_obj_t *root, int x, int y, int unit) {
    for (int j = -2; j <= 2; j++) {
        for (int i = -2; i <= 2; i++) {
            int r = (i<0 ? -i:i) + (j<0 ? -j:j);
            if (r > 2) continue;
            lv_obj_t *s = shape(root, x+i*unit-unit/2, y+j*unit-unit/2,
                                unit+1, unit+1, 0xFAF8F0, 0);
            lv_obj_set_style_border_width(s, 1, 0);
            lv_obj_set_style_border_color(s, lv_color_hex(0xF8EEFF), 0);
            lv_obj_set_style_border_opa(s, 170, 0);
            if (r == 1) {
                lv_obj_t *dot = shape(s, unit/4, unit/4, unit/2, unit/2, 0xD8CAFA, 255);
                lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            }
        }
    }
}

static lv_obj_t *sky(lv_obj_t *root) {
    int w = g_asi->gfx->width(), h = g_asi->gfx->height();
    lv_obj_t *bg = shape(root, 0, 0, w, h, 0x1D1936, 255);
    lv_obj_set_style_bg_grad_color(bg, lv_color_hex(0xA16D89), 0);
    lv_obj_set_style_bg_grad_dir(bg, LV_GRAD_DIR_VER, 0);
    lv_obj_t *orb = shape(bg, (w-h)/2, h*81/100, h, h, 0xF4ECCF, 255);
    lv_obj_set_style_radius(orb, LV_RADIUS_CIRCLE, 0);
    return bg;
}

void pond_lock_face(lv_obj_t *root) {
    lv_obj_t *bg = sky(root);
    constellation(bg, g_asi->gfx->width()/2, g_asi->gfx->height()/6, dk_s(17));
}

/* Late, once per boot; the identity store and the user's key already
 * exist here. This decorative layer never accepts input or delays login. */
void pond_intro(lv_obj_t *parent) {
    static int played;
    if (played || g_reduce_motion) return;
    played = 1;
    lv_obj_t *bg = sky(parent);
    int w = g_asi->gfx->width(), h = g_asi->gfx->height();
    constellation(bg, w/2, h*43/100, dk_s(23));
    lv_obj_t *name = lv_label_create(bg);
    lv_obj_set_style_text_color(name, lv_color_hex(0xFAF8F0), 0);
    lv_font_t *font = ui_reader(UI_SEMIBOLD, ui_unit(30));
    if (font) lv_obj_set_style_text_font(name, font, 0);
    lv_obj_set_style_text_letter_space(name, 0, 0);
    lv_label_set_text(name, "Arctian OS");
    lv_obj_align(name, LV_ALIGN_CENTER, 0, dk_s(65));
    lv_obj_fade_out(bg, 300, 430);
    lv_obj_delete_delayed(bg, 740);
}
