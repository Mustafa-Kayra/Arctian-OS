#include "doomkeys.h"
#include "doomgeneric.h"
#include "d_event.h"

#include <arctian/gfx.h>

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define KBD_KEY_HOME  2u
#define KBD_KEY_END   3u
#define KBD_KEY_UP    17u
#define KBD_KEY_DOWN  18u
#define KBD_KEY_RIGHT 19u
#define KBD_KEY_LEFT  20u
#define KBD_KEY_DEL   127u

#define KEYQUEUE_SIZE 64u

static int       s_wfd = -1;
static uint32_t *s_fb  = NULL;
static uint32_t  s_win_w = DOOMGENERIC_RESX;
static uint32_t  s_win_h = DOOMGENERIC_RESY;
static uint16_t  s_scale_xlut[2560];
static uint32_t  s_lut_win_w = 0;
static uint32_t  s_lut_dst_w = 0;
static int       s_mouse_btn = 0;
static uint64_t  s_start_ms = 0;
static uint32_t  s_frame_count = 0;

static void fill_black_fb(uint32_t *fb, uint32_t w, uint32_t h) {
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) fb[i] = 0xFF000000u;
}

static void handle_resize(uint32_t nw, uint32_t nh) {
    if (nw < 160u) nw = 160u;
    if (nh < 120u) nh = 120u;
    if (nw > 2560u) nw = 2560u;
    if (nh > 1440u) nh = 1440u;
    if (nw == s_win_w && nh == s_win_h) return;

    if (s_fb && s_win_w > 0 && s_win_h > 0) {
        munmap(s_fb, (size_t)s_win_w * (size_t)s_win_h * 4u);
        s_fb = NULL;
    }
    if (arctian_gfx_resize(s_wfd, nw, nh) < 0) return;
    uint32_t *nfb = arctian_gfx_mmap(s_wfd, nw, nh);
    if (!nfb) return;

    s_fb = nfb;
    s_win_w = nw;
    s_win_h = nh;
    s_lut_win_w = 0;
    fill_black_fb(s_fb, s_win_w, s_win_h);
    arctian_gfx_present(s_wfd, 0, 0, (int32_t)s_win_w, (int32_t)s_win_h);
    printf("[doom] resized framebuffer -> %ux%u\n", s_win_w, s_win_h);
    fflush(stdout);
}

static unsigned short s_key_queue[KEYQUEUE_SIZE];
static unsigned int   s_key_wr = 0;
static unsigned int   s_key_rd = 0;

static void queue_key(int pressed, unsigned char doom_key) {
    if (doom_key == 0) return;
    unsigned int next = (s_key_wr + 1u) % KEYQUEUE_SIZE;
    if (next == s_key_rd) return;
    s_key_queue[s_key_wr] = (unsigned short)(((pressed ? 1u : 0u) << 8) | doom_key);
    s_key_wr = next;
}

static unsigned char arctian_key_to_doom(uint32_t key) {
    switch (key) {
        case '\n':
        case '\r':
            return KEY_ENTER;
        case 27u:
            return KEY_ESCAPE;
        case '\t':
            return KEY_TAB;
        case '\b':
            return KEY_BACKSPACE;
        case KBD_KEY_DEL:
            return KEY_DEL;
        case KBD_KEY_HOME:
            return KEY_HOME;
        case KBD_KEY_END:
            return KEY_END;
        case KBD_KEY_LEFT:
            return KEY_LEFTARROW;
        case KBD_KEY_RIGHT:
            return KEY_RIGHTARROW;
        case KBD_KEY_UP:
            return KEY_UPARROW;
        case KBD_KEY_DOWN:
            return KEY_DOWNARROW;
        case 'w':
        case 'W':
            return KEY_UPARROW;
        case 's':
        case 'S':
            return KEY_DOWNARROW;
        case 'a':
        case 'A':
            return KEY_STRAFE_L;
        case 'd':
        case 'D':
            return KEY_STRAFE_R;
        case 'e':
        case 'E':
            return KEY_USE;
        case 'z':
        case 'Z':
            return 0;
        case ' ':
            return KEY_USE;
        case '=':
        case '+':
            return KEY_EQUALS;
        case '-':
        case '_':
            return KEY_MINUS;
        default:
            if (key >= 0x20u && key <= 0x7Eu) {
                return (unsigned char)tolower((int)key);
            }
            return 0;
    }
}

static void poll_arctian_events(void) {
    if (s_wfd < 0) return;
    arctian_gfx_event_t ev;
    int32_t mouse_dx = 0;
    int32_t mouse_dy = 0;
    int mouse_dirty = 0;

    for (int i = 0; i < 64; i++) {
        memset(&ev, 0, sizeof(ev));
        int rc = arctian_gfx_poll(s_wfd, &ev, 0);
        if (rc <= 0 || ev.type == ARCTIAN_EV_NONE) break;

        switch (ev.type) {
            case ARCTIAN_EV_CLOSE:
                printf("[doom] window closed by user\n");
                fflush(stdout);
                if (s_fb) {
                    munmap(s_fb, (size_t)s_win_w * (size_t)s_win_h * 4u);
                    s_fb = NULL;
                }
                arctian_gfx_destroy(s_wfd);
                s_wfd = -1;
                exit(0);
                break;

            case ARCTIAN_EV_RESIZE:
                if (ev.x > 0 && ev.y > 0) {
                    handle_resize((uint32_t)ev.x, (uint32_t)ev.y);
                }
                break;

            case ARCTIAN_EV_KEY_DOWN: {
                if (ev.mods & ARCTIAN_MOD_CTRL) queue_key(1, KEY_FIRE);
                if (ev.mods & ARCTIAN_MOD_SHIFT) queue_key(1, KEY_RSHIFT);
                if (ev.mods & ARCTIAN_MOD_ALT) queue_key(1, KEY_LALT);
                unsigned char dk = arctian_key_to_doom(ev.key);
                if (dk) queue_key(1, dk);
                break;
            }

            case ARCTIAN_EV_KEY_UP: {
                unsigned char dk = arctian_key_to_doom(ev.key);
                if (dk) queue_key(0, dk);
                if (ev.mods & ARCTIAN_MOD_CTRL) queue_key(0, KEY_FIRE);
                if (ev.mods & ARCTIAN_MOD_SHIFT) queue_key(0, KEY_RSHIFT);
                if (ev.mods & ARCTIAN_MOD_ALT) queue_key(0, KEY_LALT);
                break;
            }

            case ARCTIAN_EV_MOUSE_MOVE:
                mouse_dx += ev.x;
                mouse_dy += ev.y;
                s_mouse_btn = ev.delta & 7;
                mouse_dirty = 1;
                break;

            case ARCTIAN_EV_MOUSE_DOWN:
                if (ev.delta >= 1 && ev.delta <= 3) {
                    s_mouse_btn |= (1 << (ev.delta - 1));
                    mouse_dirty = 1;
                }
                if (ev.delta == 1) queue_key(1, KEY_FIRE);
                else if (ev.delta == 2) queue_key(1, KEY_USE);
                break;

            case ARCTIAN_EV_MOUSE_UP:
                if (ev.delta >= 1 && ev.delta <= 3) {
                    s_mouse_btn &= ~(1 << (ev.delta - 1));
                    mouse_dirty = 1;
                }
                if (ev.delta == 1) queue_key(0, KEY_FIRE);
                else if (ev.delta == 2) queue_key(0, KEY_USE);
                break;

            default:
                break;
        }
    }

    if (mouse_dirty) {
        event_t mev;
        memset(&mev, 0, sizeof(mev));
        mev.type = ev_mouse;
        mev.data1 = s_mouse_btn;
        mev.data2 = (int)mouse_dx * 2;
        mev.data3 = -(int)mouse_dy;
        D_PostEvent(&mev);
    }
}

void DG_Init(void) {
    memset(s_key_queue, 0, sizeof(s_key_queue));
    s_key_wr = 0;
    s_key_rd = 0;
    s_win_w = DOOMGENERIC_RESX;
    s_win_h = DOOMGENERIC_RESY;
    s_lut_win_w = 0;
    s_lut_dst_w = 0;
    s_mouse_btn = 0;

    s_wfd = arctian_gfx_create("DOOM (Ring-3)", s_win_w, s_win_h, 0);
    if (s_wfd < 0) {
        fprintf(stderr, "[doom] arctian_gfx_create failed: %d\n", s_wfd);
        exit(1);
    }

    if (arctian_gfx_set_flags(s_wfd, ARCTIAN_GFX_FLAG_MAXIMIZED | ARCTIAN_GFX_FLAG_MOUSE_GRAB) < 0) {
        fprintf(stderr, "[doom] warning: arctian_gfx_set_flags failed\n");
    }

    s_fb = arctian_gfx_mmap(s_wfd, s_win_w, s_win_h);
    if (!s_fb) {
        fprintf(stderr, "[doom] arctian_gfx_mmap failed\n");
        arctian_gfx_destroy(s_wfd);
        s_wfd = -1;
        exit(1);
    }

    fill_black_fb(s_fb, s_win_w, s_win_h);
    arctian_gfx_present(s_wfd, 0, 0, (int32_t)s_win_w, (int32_t)s_win_h);

    printf("[doom] Ring-3 GFX_READY %ux%u wfd=%d\n",
           s_win_w, s_win_h, s_wfd);
    fflush(stdout);
}

void DG_DrawFrame(void) {
    poll_arctian_events();
    if (s_fb && DG_ScreenBuffer && s_wfd >= 0) {
        const uint32_t *src = (const uint32_t *)DG_ScreenBuffer;
        if (s_win_w == DOOMGENERIC_RESX && s_win_h == DOOMGENERIC_RESY) {
            const size_t total = (size_t)DOOMGENERIC_RESX * (size_t)DOOMGENERIC_RESY;
            uint32_t *dst = s_fb;
            for (size_t i = 0; i < total; i++) {
                dst[i] = 0xFF000000u | src[i];
            }
            arctian_gfx_present(s_wfd, 0, 0, (int32_t)s_win_w, (int32_t)s_win_h);
        } else {
            uint32_t dst_w = s_win_w;
            uint32_t dst_h = (uint32_t)(((uint64_t)s_win_w * DOOMGENERIC_RESY) / DOOMGENERIC_RESX);
            if (dst_h > s_win_h) {
                dst_h = s_win_h;
                dst_w = (uint32_t)(((uint64_t)s_win_h * DOOMGENERIC_RESX) / DOOMGENERIC_RESY);
            }
            if (dst_w == 0) dst_w = 1;
            if (dst_h == 0) dst_h = 1;
            if (dst_w > 2560u) dst_w = 2560u;
            uint32_t off_x = (s_win_w - dst_w) / 2u;
            uint32_t off_y = (s_win_h - dst_h) / 2u;

            if (s_lut_win_w != s_win_w || s_lut_dst_w != dst_w) {
                for (uint32_t dx = 0; dx < dst_w; dx++) {
                    s_scale_xlut[dx] = (uint16_t)(((uint64_t)dx * DOOMGENERIC_RESX) / dst_w);
                }
                s_lut_win_w = s_win_w;
                s_lut_dst_w = dst_w;
            }

            for (uint32_t dy = 0; dy < dst_h; dy++) {
                uint32_t sy = (uint32_t)(((uint64_t)dy * DOOMGENERIC_RESY) / dst_h);
                const uint32_t *srow = src + (size_t)sy * DOOMGENERIC_RESX;
                uint32_t *drow = s_fb + (size_t)(off_y + dy) * s_win_w + off_x;
                for (uint32_t dx = 0; dx < dst_w; dx++) {
                    drow[dx] = 0xFF000000u | srow[s_scale_xlut[dx]];
                }
            }
            arctian_gfx_present(s_wfd, (int32_t)off_x, (int32_t)off_y,
                                (int32_t)dst_w, (int32_t)dst_h);
        }
        s_frame_count++;
        if (s_frame_count == 1) {
            printf("[doom] FIRST_FRAME_PRESENTED\n");
            fflush(stdout);
        }
    }
}

void DG_SleepMs(uint32_t ms) {
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000u);
    req.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&req, NULL);
}

uint32_t DG_GetTicksMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
    if (s_start_ms == 0) s_start_ms = ms;
    return (uint32_t)(ms - s_start_ms);
}

int DG_GetKey(int *pressed, unsigned char *doomKey) {
    if (s_key_rd == s_key_wr) {
        poll_arctian_events();
    }
    if (s_key_rd == s_key_wr) {
        return 0;
    }
    unsigned short kd = s_key_queue[s_key_rd];
    s_key_rd = (s_key_rd + 1u) % KEYQUEUE_SIZE;
    *pressed = (kd >> 8) & 1;
    *doomKey = (unsigned char)(kd & 0xFFu);
    return 1;
}

void DG_SetWindowTitle(const char *title) {
    if (title) {
        printf("[doom] title: %s\n", title);
        fflush(stdout);
    }
}

static const char *find_default_iwad(void) {
    static const char *const kPaths[] = {
        "/doom1.wad",
        "C:/doom1.wad",
        "/doom.wad",
        "C:/doom.wad",
        "/freedoom1.wad",
        "C:/freedoom1.wad",
        "/doom2.wad",
        "C:/doom2.wad",
        "doom1.wad",
        "freedoom1.wad",
    };
    for (size_t i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]); i++) {
        FILE *f = fopen(kPaths[i], "rb");
        if (f) {
            fclose(f);
            return kPaths[i];
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    printf("[doom] Arctian OS Ring-3 DOOM starting (argc=%d)\n", argc);
    fflush(stdout);

    int has_iwad = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i] && strcmp(argv[i], "-iwad") == 0) {
            has_iwad = 1;
            break;
        }
    }

    char **use_argv = argv;
    int use_argc = argc;
    char *patched_argv[64];

    if (!has_iwad) {
        const char *wad = find_default_iwad();
        if (wad) {
            int n = 0;
            if (argc > 0 && argv && argv[0]) {
                patched_argv[n++] = argv[0];
            } else {
                patched_argv[n++] = "/doom.elf";
            }
            for (int i = 1; i < argc && n < 60; i++) {
                patched_argv[n++] = argv[i];
            }
            patched_argv[n++] = "-iwad";
            patched_argv[n++] = (char *)wad;
            patched_argv[n] = NULL;
            use_argv = patched_argv;
            use_argc = n;
            printf("[doom] auto-iwad: %s\n", wad);
            fflush(stdout);
        }
    }

    doomgeneric_Create(use_argc, use_argv);

    for (;;) {
        doomgeneric_Tick();
    }

    return 0;
}
