/*
 * main.c — Arctian masaüstü kabuğunun Linux host çalıştırıcısı.
 *
 * SDL2 software yüzeyi üzerine LVGL framebuffer'ını sunar; girdiyi SDL'den
 * ASI input sözleşmesine (kod noktası kuyruğu + kısayollar) çevirir.
 *
 * Kullanım:
 *   arctian-desktop                     → pencere açar
 *   SDL_VIDEODRIVER=dummy ... --frames 240 --shot out.bmp
 *                                       → ekran görüntüsü kanıtı (ekransız)
 *   --click x,y                         → kare 60'ta sentetik tık
 */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

#include "asi.h"
#include "lvgl.h"
#include "lv_port.h"

/* LVGL LV_KEY_* (lv_hal_indev.h ile aynı değerler) */
#define HK_LV_UP    17u
#define HK_LV_DOWN  18u
#define HK_LV_RIGHT 19u
#define HK_LV_LEFT  20u
#define HK_LV_DEL   4u

asi_t *asi_linux_create(int width, int height);
static void pump_throttled(void);
void   asi_linux_set_root(const char *dir);
void   asi_linux_install_crash_handler(void);

/* kmsout.c — EGL'siz DRM dumb-buffer çıkışı */
int  kmsout_open(int *w, int *h);
void kmsout_blit(const uint32_t *src, int sw, int sh, int x, int y, int w, int h,
		 int mx, int my);
void kmsout_close(void);
int  kms_w(void);
int  kms_h(void);
/* evinput.c — /dev/input (evdev) girdi okuyucusu */
int  evinput_start(int scr_w, int scr_h);
const uint8_t *evinput_keystate(void);
void evinput_stop(void);
void evinput_set_key_hook(void (*fn)(int code, int down));
/* wayland compositor (wayland_srv.c + wl_shell.c) */
int  wlserver_start(const char *sock_dir);
void wl_shell_pump(int mx, int my, uint32_t buttons);
void wl_shell_key(int code, int down);

/* ---- durum ---- */
static int   G_W = 1280, G_H = 720;
static int   G_W_SET, G_H_SET;       /* kullanıcı --w/--h verdi mi */
static uint32_t *G_FB;
static int   G_HEADLESS;
static long  G_MAX_FRAMES = -1;      /* -1 = sonsuz */
static long  G_FRAME;
static char  G_SHOT[512];
static long  G_SHOT_AFTER = -1;
static int   G_CLICK_X = -1, G_CLICK_Y = -1;
static long  G_CLICK_FRAME = 60;
static long  G_TERM_AT = -1;          /* kare N'de Terminal uygulamasını aç (Ctrl+Alt+T) */
static char  G_TYPE[512];             /* kare G_TYPE_FRAME'de yazılacak metin */
static long  G_TYPE_FRAME = -1;

static SDL_Window   *G_WIN;
static SDL_Surface  *G_SURF;
static int   G_KMS;                  /* DRM dumb-buffer çıkışı etkin */

/* ---- girdi durumu (asi_input_t arka tarafı) ---- */
static int       s_mx, s_my;
static uint32_t  s_btns;             /* bit0 sol, bit1 sağ, bit2 orta */
static uint32_t  s_press_seq;
static int       s_scroll_acc;
static uint32_t  s_keys[256];
static int       s_keys_head, s_keys_tail;
static int       s_hotkeys[32];
static int       s_hot_head, s_hot_tail;
static atomic_int s_quit;
static int       s_kbd_layout_idx;
static uint8_t  *s_keystate;

static void pump(void);
static void frame_tick(void);

/* ---- gfx ---- */
/* asi_linux.c'deki ticks_ms her çağrıda kısılmış pompayı çalıştırır */
void asi_host_tick_hook(void) { pump_throttled(); }

static int g_width(void) { return G_W; }
static int g_height(void) { return G_H; }
static uint32_t *g_framebuffer(void) { return G_FB; }
static uint32_t g_rgb(uint8_t r, uint8_t g2, uint8_t b) {
    return (uint32_t)r << 16 | (uint32_t)g2 << 8 | (uint32_t)b;
}

static void blit_rect(int x, int y, int w, int h) {
    static int s_dbg_blit;
    if (!G_SURF || !G_FB) return;
    if (G_KMS && !s_dbg_blit) {
        s_dbg_blit = 1;
        fprintf(stderr, "[host] blit başlıyor: fb %dx%d surf %dx%d mod %dx%d\n",
                G_W, G_H, G_SURF->w, G_SURF->h, kms_w(), kms_h());
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > G_W) w = G_W - x;
    if (y + h > G_H) h = G_H - y;
    if (w <= 0 || h <= 0) return;
    if (G_SURF->w != G_W || G_SURF->h != G_H) return;
    if (SDL_MUSTLOCK(G_SURF)) SDL_LockSurface(G_SURF);
    uint32_t *dst = (uint32_t *)((uint8_t *)G_SURF->pixels + (size_t)y * G_SURF->pitch);
    const uint32_t *src = G_FB + (size_t)y * G_W + x;
    int xend = x + w;
    for (int ry = 0; ry < h; ry++) {
        uint32_t *d = dst + x;
        const uint32_t *s = src + ry * G_W;
        for (int c = x; c < xend; c++) {
            uint32_t px = *s++;                    /* XRGB8888 */
            *d++ = 0xFF000000u | (px & 0xFFFFFFu); /* ARGB8888 */
        }
        dst = (uint32_t *)((uint8_t *)dst + G_SURF->pitch);
    }
    if (SDL_MUSTLOCK(G_SURF)) SDL_UnlockSurface(G_SURF);
    SDL_Rect r = { x, y, w, h };
    SDL_UpdateWindowSurfaceRects(G_WIN, &r, 1);
    if (G_KMS) kmsout_blit(G_FB, G_W, G_H, x, y, w, h, s_mx, s_my);
}

static void g_present(void) {
    pump();
    blit_rect(0, 0, G_W, G_H);
    frame_tick();
}

static void g_present_rect(int x, int y, int w, int h) {
    pump();
    blit_rect(x, y, w, h);
    frame_tick();
}

static int g_set_mode(int w, int h) {
    static int s_dbg_mode;
    if (G_KMS && !s_dbg_mode) {
        s_dbg_mode = 1;
        fprintf(stderr, "[host] set_mode(%dx%d) çağrıldı (mod %dx%d)\n", w, h, kms_w(), kms_h());
    }
    /* KMS'te dumb buffer fiziksel moda bağlı: masaüstü her zaman ekran
     * çözünürlüğünde çalışır; kayıtlı çözünürlük isteği reddedilir. */
    if (G_KMS && (w != kms_w() || h != kms_h())) {
        fprintf(stderr, "[host] KMS fiziksel modu %dx%d kilitli; %dx%d uygulanmadı\n",
                kms_w(), kms_h(), w, h);
        return -1;
    }
    if (w < 320 || h < 240 || w > 3840 || h > 2160) return -1;
    SDL_Surface *ns = 0;
    int resized = 0;
    if (G_WIN && !G_HEADLESS) {
        SDL_SetWindowSize(G_WIN, w, h);
        resized = 1;
        SDL_PumpEvents();  /* boyut değişiminin yüzeye yansımasını bekle */
        ns = SDL_GetWindowSurface(G_WIN);
        if (!ns || ns->w != w || ns->h != h) {
            /* Eski yüzey SDL tarafından serbest bırakılmış olabilir: önce
             * G_SURF'i güvenli hâle çek, sonra eski moda döndürüp tazele. */
            G_SURF = 0;
            SDL_SetWindowSize(G_WIN, G_W, G_H);
            SDL_PumpEvents();
            SDL_Surface *old = SDL_GetWindowSurface(G_WIN);
            if (old && old->w == G_W && old->h == G_H) G_SURF = old;
            return -1;
        }
    }
    uint32_t *fb = realloc(G_FB, (size_t)w * h * 4);
    if (!fb) {
        if (resized && G_WIN && !G_HEADLESS) {
            G_SURF = 0;
            SDL_SetWindowSize(G_WIN, G_W, G_H);
            SDL_PumpEvents();
            SDL_Surface *old = SDL_GetWindowSurface(G_WIN);
            if (old && old->w == G_W && old->h == G_H) G_SURF = old;
        }
        return -1;
    }
    G_FB = fb;
    G_W = w;
    G_H = h;
    if (ns) G_SURF = ns;
    return 0;
}

static int g_native_mode(int *w, int *h) {
    if (!G_KMS) return -1;
    if (w) *w = kms_w();
    if (h) *h = kms_h();
    return 0;
}

static void g_flip(void) { g_present(); }

static asi_gfx_t s_gfx = {
    .width = g_width, .height = g_height, .framebuffer = g_framebuffer,
    .rgb = g_rgb, .present = g_present, .set_mode = g_set_mode,
    .present_rect = g_present_rect, .flip = g_flip,
    .native_mode = g_native_mode,
};

/* ---- input ---- */
static void key_push(uint32_t cp) {
    int next = (s_keys_tail + 1) % (int)(sizeof(s_keys) / sizeof(s_keys[0]));
    if (next == s_keys_head) return;
    s_keys[s_keys_tail] = cp;
    s_keys_tail = next;
}

static int i_mouse_x(void) { return s_mx; }
static int i_mouse_y(void) { return s_my; }
static int i_mouse_buttons(void) { return (int)s_btns; }
static int i_key_avail(void) { return s_keys_head != s_keys_tail; }
static int i_key_pop(void) {
    if (s_keys_head == s_keys_tail) return -1;
    uint32_t cp = s_keys[s_keys_head];
    s_keys_head = (s_keys_head + 1) % (int)(sizeof(s_keys) / sizeof(s_keys[0]));
    return (int)cp;
}
static int i_mouse_scroll(void) { int v = s_scroll_acc; s_scroll_acc = 0; return v; }
static void hot_push(int hk) {
    int next = (s_hot_tail + 1) % (int)(sizeof(s_hotkeys) / sizeof(s_hotkeys[0]));
    if (next == s_hot_head) return;  /* dolu: yoksay */
    s_hotkeys[s_hot_tail] = hk;
    s_hot_tail = next;
}
static int i_hotkey_pop(void) {
    if (s_hot_head == s_hot_tail) return 0;
    int hk = s_hotkeys[s_hot_head];
    s_hot_head = (s_hot_head + 1) % (int)(sizeof(s_hotkeys) / sizeof(s_hotkeys[0]));
    return hk;
}
static void i_kbd_layout(int l) { s_kbd_layout_idx = l; (void)l; }
static const uint8_t *keystate(void) {
    /* SDL_PushEvent SDL'in kendi klavye durumunu güncellemez; evdev
     * yolunda durum bizim tablomuzdan okunur. */
    if (G_KMS) return evinput_keystate();
    return SDL_GetKeyboardState(0);
}
static int mod_down(int code) {
    const uint8_t *ks = keystate();
    return (ks && ks[code]) ? ks[code] : 0;
}
static int i_ctrl_down(void) {
    const uint8_t *ks = keystate();
    return (ks && (ks[SDL_SCANCODE_LCTRL] || ks[SDL_SCANCODE_RCTRL])) ? 1 : 0;
}
static int i_shift_down(void) {
    const uint8_t *ks = keystate();
    return (ks && (ks[SDL_SCANCODE_LSHIFT] || ks[SDL_SCANCODE_RSHIFT])) ? 1 : 0;
}
static uint32_t i_press_seq(void) { return s_press_seq; }
static uint32_t i_key_pop_cp(void) {
    int v = i_key_pop();
    return v > 0 ? (uint32_t)v : 0u;
}
static int i_key_pop_utf8(char out[5]) {
    uint32_t cp = i_key_pop_cp();
    if (!cp) { out[0] = 0; return 0; }
    if (cp < 0x80u) { out[0] = (char)cp; out[1] = 0; return 1; }
    int n = 0;
    if (cp < 0x800u) n = 2;
    else if (cp < 0x10000u) n = 3;
    else { out[0] = (char)(0xF0u | (cp >> 18)); n = 4; }
    static const uint8_t tail[3] = { 0x80u, 0x40u, 0x20u };
    (void)tail;
    if (n >= 2) { out[1] = (char)(0x80u | (cp & 0x3F)); cp >>= 6; }
    if (n >= 3) { out[2] = (char)(0x80u | (cp & 0x3F)); cp >>= 6; }
    if (n >= 4) { out[3] = (char)(0x80u | (cp & 0x3F)); }
    out[0] = (char)(n == 2 ? (0xC0u | cp) : n == 3 ? (0xE0u | cp) : out[0]);
    out[n] = 0;
    return n;
}
static void i_mouse_delta(int *dx, int *dy) { if (dx) *dx = 0; if (dy) *dy = 0; }
static int i_alt_down(void) {
    const uint8_t *ks = keystate();
    return (ks && (ks[SDL_SCANCODE_LALT] || ks[SDL_SCANCODE_RALT])) ? 1 : 0;
}
static int i_win_down(void) {
    const uint8_t *ks = keystate();
    return (ks && (ks[SDL_SCANCODE_LGUI] || ks[SDL_SCANCODE_RGUI])) ? 1 : 0;
}

static asi_input_t s_input = {
    .mouse_x = i_mouse_x, .mouse_y = i_mouse_y, .mouse_buttons = i_mouse_buttons,
    .key_avail = i_key_avail, .key_pop = i_key_pop, .mouse_scroll = i_mouse_scroll,
    .hotkey_pop = i_hotkey_pop, .kbd_layout = i_kbd_layout, .ctrl_down = i_ctrl_down,
    .shift_down = i_shift_down, .mouse_press_seq = i_press_seq,
    .key_pop_cp = i_key_pop_cp, .key_pop_utf8 = i_key_pop_utf8,
    .mouse_delta = i_mouse_delta, .alt_down = i_alt_down, .win_down = i_win_down,
};

/* ---- SDL olayları → ASI girdi ---- */
static uint32_t special_cp(SDL_Keycode k) {
    switch (k) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return '\n';
    case SDLK_BACKSPACE: return '\b';
    case SDLK_TAB: return '\t';
    case SDLK_ESCAPE: return 0x1B;
    case SDLK_DELETE: return HK_LV_DEL;
    case SDLK_UP: return HK_LV_UP;
    case SDLK_DOWN: return HK_LV_DOWN;
    case SDLK_LEFT: return HK_LV_LEFT;
    case SDLK_RIGHT: return HK_LV_RIGHT;
    default: return 0;
    }
}

static void handle_hotkey(const SDL_Keysym *ks) {
    int ctrl = (ks->mod & KMOD_CTRL) != 0;
    int alt = (ks->mod & KMOD_ALT) != 0;
    if (!ctrl && alt && ks->sym == SDLK_TAB) { hot_push(1); return; }
    if (!ctrl) return;
    if (alt) {
        switch (ks->sym) {
        case SDLK_t: hot_push(2); return;
        case SDLK_h: hot_push(9); return;
        case SDLK_COMMA: hot_push(ks->mod & KMOD_SHIFT ? 15 : 10); return;
        case SDLK_PERIOD: hot_push(ks->mod & KMOD_SHIFT ? 16 : 11); return;
        case SDLK_a: hot_push(12); return;
        case SDLK_f: hot_push(13); return;
        case SDLK_UP: hot_push(20); return;
        case SDLK_DOWN: hot_push(21); return;
        case SDLK_LEFT: hot_push(22); return;
        case SDLK_RIGHT: hot_push(23); return;
        }
        return;
    }
    switch (ks->sym) {
    case SDLK_c: hot_push(3); return;
    case SDLK_x: hot_push(4); return;
    case SDLK_v: hot_push(5); return;
    case SDLK_a: hot_push(6); return;
    case SDLK_z: hot_push(7); return;
    case SDLK_y: hot_push(8); return;
    }
}

static uint64_t s_last_pump_ms;
static void pump_throttled(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
    if (now - s_last_pump_ms < 2) return;
    s_last_pump_ms = now;
    pump();
}

static void pump(void) {
    if (G_TERM_AT >= 0 && G_FRAME == G_TERM_AT) hot_push(2);
    if (G_TYPE_FRAME >= 0 && G_FRAME == G_TYPE_FRAME && G_TYPE[0]) {
        /* '~' ENTER sayılır; metin 64'lik dilimlerle karelere bölünür
         * (256 girdilik kuyruk taşmasın). */
        const char *p = G_TYPE;
        uint32_t pushed = 0;
        while (*p && pushed < 64) {
            key_push(*p == '~' ? (uint32_t)'\n' : (uint32_t)(uint8_t)*p);
            p++;
            pushed++;
        }
        if (*p) {
            memmove(G_TYPE, p, strlen(p) + 1);
            G_TYPE_FRAME = G_FRAME + 1;
        } else {
            G_TYPE_FRAME = -1;
        }
    }
    if (G_CLICK_X >= 0 && G_FRAME == G_CLICK_FRAME) {
        /* sentetik tık: bas + birkaç kare sonra bırak */
        static int phase;
        if (phase == 0) {
            s_mx = G_CLICK_X; s_my = G_CLICK_Y;
            s_btns |= 1; s_press_seq++; phase = 1;
            G_CLICK_FRAME += 3;
        } else {
            s_btns &= ~1u; s_press_seq++; phase = 2;
            G_CLICK_X = -1;
        }
    }
    wl_shell_pump(s_mx, s_my, s_btns);
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_QUIT:
            exit(0);
        case SDL_MOUSEMOTION:
            s_mx = ev.motion.x; s_my = ev.motion.y;
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            int down = ev.type == SDL_MOUSEBUTTONDOWN;
            uint32_t bit = 0;
            if (ev.button.button == SDL_BUTTON_LEFT) bit = 1;
            else if (ev.button.button == SDL_BUTTON_RIGHT) bit = 2;
            else if (ev.button.button == SDL_BUTTON_MIDDLE) bit = 4;
            if (down) { s_btns |= bit; s_press_seq++; }
            else s_btns &= ~bit;
            break;
        }
        case SDL_MOUSEWHEEL:
            s_scroll_acc += ev.wheel.y > 0 ? -1 : 1;
            break;
        case SDL_KEYDOWN:
            s_keystate = SDL_GetKeyboardState(0);
            if (!ev.key.repeat) {
                handle_hotkey(&ev.key.keysym);
                uint32_t cp = special_cp(ev.key.keysym.sym);
                if (cp) key_push(cp);
            }
            break;
        case SDL_KEYUP:
            s_keystate = SDL_GetKeyboardState(0);
            break;
        case SDL_TEXTINPUT: {
            const char *p = ev.text.text;
            while (*p) {
                uint32_t cp = (uint8_t)*p;
                if ((cp & 0xE0u) == 0xC0u && p[1]) {
                    cp = ((cp & 0x1Fu) << 6) | ((uint8_t)p[1] & 0x3F);
                    p += 2;
                } else if ((cp & 0xF0u) == 0xE0u && p[1] && p[2]) {
                    cp = ((cp & 0x0Fu) << 12) | (((uint8_t)p[1] & 0x3F) << 6)
                         | ((uint8_t)p[2] & 0x3F);
                    p += 3;
                } else if ((cp & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) {
                    cp = ((cp & 0x07u) << 18) | (((uint8_t)p[1] & 0x3F) << 12)
                         | (((uint8_t)p[2] & 0x3F) << 6) | ((uint8_t)p[3] & 0x3F);
                    p += 4;
                } else {
                    p++;
                }
                key_push(cp);
            }
            break;
        }
        }
    }
}

/* ---- screenshot ---- */
static char G_SHOT_PATH[256];

static void on_shot_signal(int sig) {
    (void)sig;
    if (!G_SHOT_PATH[0] || !G_SURF) return;
    SDL_SaveBMP(G_SURF, G_SHOT_PATH);
    fprintf(stderr, "[host] sinyal ile ekran görüntüsü: %s\n", G_SHOT_PATH);
}

static void save_shot(void) {
    if (!G_SHOT[0] || !G_SURF) return;
    SDL_SaveBMP(G_SURF, G_SHOT);
    printf("[host] ekran görüntüsü: %s\n", G_SHOT);
    G_SHOT[0] = 0;
}

/* ---- kare sayacı + kanıt çıktısı ----
 * Masaüstünün kendi döngüsü present_rect/present üzerinden akar; kare
 * sınırlarına ulaşınca ekran görüntüsünü kaydedip çıkar (headless test). */
void frame_tick(void) {
    G_FRAME++;
    if (getenv("ARCTIAN_DEBUG") && (G_FRAME % 60) == 0)
        fprintf(stderr, "[host] kare %ld\n", G_FRAME);
    if (G_SHOT_AFTER >= 0 && G_FRAME >= G_SHOT_AFTER) {
        save_shot();
        fflush(stdout);
        _exit(0);
    }
    if (G_MAX_FRAMES >= 0 && G_FRAME >= G_MAX_FRAMES) {
        fflush(stdout);
        _exit(0);
    }
}

int main(int argc, char **argv) {
    const char *root = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) G_HEADLESS = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) G_MAX_FRAMES = atol(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            snprintf(G_SHOT, sizeof(G_SHOT), "%s", argv[++i]);
            G_SHOT_AFTER = G_MAX_FRAMES > 0 ? G_MAX_FRAMES : 200;
        } else if (!strcmp(argv[i], "--shot-after") && i + 1 < argc) G_SHOT_AFTER = atol(argv[++i]);
        else if (!strcmp(argv[i], "--click") && i + 1 < argc) {
            sscanf(argv[++i], "%d,%d", &G_CLICK_X, &G_CLICK_Y);

        } else if (!strcmp(argv[i], "--open-terminal") && i + 1 < argc) G_TERM_AT = atol(argv[++i]);
        else if (!strcmp(argv[i], "--type") && i + 1 < argc) {
            /* biçim: FRAME,METİN — '~' ENTER sayılır */
            char *sep = strchr(argv[++i], ',');
            if (sep) { *sep = 0; G_TYPE_FRAME = atol(argv[i]); snprintf(G_TYPE, sizeof(G_TYPE), "%s", sep + 1); }
        }
        else if (!strcmp(argv[i], "--home") && i + 1 < argc) root = argv[++i];
        else if (!strcmp(argv[i], "--w") && i + 1 < argc) { G_W = atoi(argv[++i]); G_W_SET = 1; }
        else if (!strcmp(argv[i], "--h") && i + 1 < argc) { G_H = atoi(argv[++i]); G_H_SET = 1; }
    }

    {
        const char *sp = getenv("ARCTIAN_SHOT_PATH");
        if (sp) {
            snprintf(G_SHOT_PATH, sizeof G_SHOT_PATH, "%s", sp);
            signal(SIGUSR1, on_shot_signal);
        }
    }
    if (G_HEADLESS) setenv("SDL_VIDEODRIVER", "dummy", 0);
    if (!G_HEADLESS) {
        /* KMS çıkışı varsa EGL'siz yolu kullan: SDL'i dummy sürücüye al,
         * pencere boyutunu ekran moduna eşitle. */
        int kw = 0, kh = 0;
        if (kmsout_open(&kw, &kh) == 0) {
            G_KMS = 1;
            if (!G_W_SET) G_W = kw;
            if (!G_H_SET) G_H = kh;
            setenv("SDL_VIDEODRIVER", "dummy", 1);
        }
    }
    SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_StartTextInput();

    G_WIN = SDL_CreateWindow("Arctian OS", SDL_WINDOWPOS_CENTERED,
                             SDL_WINDOWPOS_CENTERED, G_W, G_H,
                             G_HEADLESS ? 0 : SDL_WINDOW_RESIZABLE);
    if (!G_WIN) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    G_SURF = SDL_GetWindowSurface(G_WIN);
    if (!G_SURF) {
        fprintf(stderr, "SDL_GetWindowSurface: %s\n", SDL_GetError());
        return 1;
    }
    fprintf(stderr, "[host] pencere yüzeyi: %dx%d (%s)\n",
            G_SURF->w, G_SURF->h, SDL_GetPixelFormatName(G_SURF->format->format));
    G_FB = calloc((size_t)G_W * G_H, 4);
    if (!G_FB) return 1;
    if (G_KMS) {
        if (evinput_start(G_W, G_H))
            fprintf(stderr, "[host] evdev girdi başlatılamadı\n");
        printf("[host] KMS dumb-buffer çıkışı: %dx%d\n", G_W, G_H);
        /* Hazırlık kanıtı: çekirdek günlüğüne yaz (seri konsola da düşer). */
        FILE *k = fopen("/dev/kmsg", "w");
        if (k) {
            fprintf(k, "<6>arctian-desktop: KMS aktif %dx%d, girdi evdev\n",
                    G_W, G_H);
            fclose(k);
        }
    }

    if (wlserver_start(getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR")
                                                 : "/tmp/arctian-wayland") == 0)
        evinput_set_key_hook(wl_shell_key);
    asi_linux_install_crash_handler();
    if (root) asi_linux_set_root(root);
    asi_t *asi = asi_linux_create(G_W, G_H);
    asi->gfx = &s_gfx;
    asi->input = &s_input;

    printf("[host] Arctian masaüstü host'u başlıyor: %dx%d%s\n",
           G_W, G_H, G_HEADLESS ? " (headless)" : "");
    desktop_main(asi);   /* kabuğun kendi sonsuz döngüsü */
    return 0;
}
