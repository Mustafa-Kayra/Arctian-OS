#define _GNU_SOURCE

#include <SDL2/SDL.h>
#include <arctian/gfx.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* ---- OSS /dev/dsp ioctl numbers (matches kernel_plus/posix/posix_fd.c) ---- */
#define ASDL_OSS_SNDCTL_DSP_RESET     0x00005000u
#define ASDL_OSS_SNDCTL_DSP_SYNC      0x00005001u
#define ASDL_OSS_SNDCTL_DSP_SPEED     0xC0045002u
#define ASDL_OSS_SNDCTL_DSP_STEREO    0xC0045003u
#define ASDL_OSS_SNDCTL_DSP_GETBLK    0xC0045004u
#define ASDL_OSS_SNDCTL_DSP_SETFMT    0xC0045005u
#define ASDL_OSS_SNDCTL_DSP_CHANNELS  0xC0045006u
#define ASDL_OSS_SNDCTL_DSP_GETFMTS   0x8004500Bu
#define ASDL_OSS_SNDCTL_DSP_GETOSPACE 0x8010500Cu
#define ASDL_OSS_SNDCTL_DSP_GETODELAY 0x80045017u

#define ASDL_OSS_AFMT_U8              0x00000008
#define ASDL_OSS_AFMT_S16_LE          0x00000010

typedef struct {
    int fragments;
    int fragstotal;
    int fragsize;
    int bytes;
} asdl_oss_buf_info_t;

/* ---- Internal Limits & Structures ---- */
#define ASDL_MAX_WINDOWS 16
#define ASDL_EVQ_CAP     256
#define ASDL_AUDIO_RING  (256u * 1024u)

struct SDL_Window {
    Uint32        id;
    int           fd;
    uint32_t     *fb;
    uint32_t      w;
    uint32_t      h;
    Uint32        sdl_flags;
    uint32_t      gfx_flags;
    char          title[128];
    SDL_Surface  *surface;
    SDL_Renderer *renderer;
};

struct SDL_Renderer {
    SDL_Window   *window;
    Uint32        flags;
    Uint8         draw_r;
    Uint8         draw_g;
    Uint8         draw_b;
    Uint8         draw_a;
    SDL_BlendMode draw_blend;
    int           has_clip;
    SDL_Rect      clip;
    int           has_viewport;
    SDL_Rect      viewport;
    int           logical_w;
    int           logical_h;
};

struct SDL_Texture {
    SDL_Renderer *renderer;
    Uint32        format;
    int           access;
    int           w;
    int           h;
    uint32_t     *argb;      /* Internal ARGB8888 pixel store */
    void         *lock_buf;  /* Optional raw format buffer for LockTexture */
    SDL_Rect      lock_rect;
    int           locked;
    SDL_BlendMode blend;
    Uint8         alpha_mod;
    Uint8         color_r;
    Uint8         color_g;
    Uint8         color_b;
};

typedef struct {
    int               open;
    int               dsp_fd;
    int               paused;
    int               freq;
    SDL_AudioFormat   req_format;
    SDL_AudioFormat   hw_format;
    Uint8             channels;
    Uint16            samples;
    SDL_AudioCallback callback;
    void             *userdata;
    uint8_t          *ring;
    uint32_t          ring_cap;
    uint32_t          ring_rd;
    uint32_t          ring_wr;
    uint32_t          ring_cnt;
    uint8_t          *cb_tmp;
    uint32_t          cb_tmp_sz;
} asdl_audio_t;

static struct {
    Uint32       inited;
    uint64_t     start_ns;
    char         error[256];
    SDL_Window  *windows[ASDL_MAX_WINDOWS];
    Uint32       next_win_id;
    SDL_Event    evq[ASDL_EVQ_CAP];
    uint32_t     ev_rd;
    uint32_t     ev_wr;
    uint32_t     ev_cnt;
    uint8_t      keystate[SDL_NUM_SCANCODES];
    SDL_Keymod   modstate;
    int          text_input;
    int          mouse_x;
    int          mouse_y;
    Uint32       mouse_btns;
    int          mouse_seen;
    int          rel_mouse;
    int          rel_dx;
    int          rel_dy;
    int          cursor_shown;
    asdl_audio_t audio;
} s_sdl = {
    .next_win_id  = 1u,
    .text_input   = 1,
    .cursor_shown = 1
};

/* ---- Helpers ---- */
static uint64_t asdl_mono_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void asdl_ensure_clock(void) {
    if (s_sdl.start_ns == 0) {
        s_sdl.start_ns = asdl_mono_ns();
        if (s_sdl.start_ns == 0) s_sdl.start_ns = 1;
    }
}

static SDL_PixelFormat *asdl_alloc_pixelformat(Uint32 format) {
    SDL_PixelFormat *pf = (SDL_PixelFormat *)calloc(1, sizeof(SDL_PixelFormat));
    if (!pf) return NULL;
    pf->format = format;
    pf->refcount = 1;

    switch (format) {
        case SDL_PIXELFORMAT_RGB565:
            pf->BitsPerPixel = 16; pf->BytesPerPixel = 2;
            pf->Rmask = 0xF800u; pf->Gmask = 0x07E0u; pf->Bmask = 0x001Fu; pf->Amask = 0u;
            pf->Rshift = 11; pf->Gshift = 5; pf->Bshift = 0; pf->Ashift = 0;
            pf->Rloss = 3; pf->Gloss = 2; pf->Bloss = 3; pf->Aloss = 8;
            break;
        case SDL_PIXELFORMAT_RGBA8888:
            pf->BitsPerPixel = 32; pf->BytesPerPixel = 4;
            pf->Rmask = 0xFF000000u; pf->Gmask = 0x00FF0000u;
            pf->Bmask = 0x0000FF00u; pf->Amask = 0x000000FFu;
            pf->Rshift = 24; pf->Gshift = 16; pf->Bshift = 8; pf->Ashift = 0;
            break;
        case SDL_PIXELFORMAT_ABGR8888:
            pf->BitsPerPixel = 32; pf->BytesPerPixel = 4;
            pf->Rmask = 0x000000FFu; pf->Gmask = 0x0000FF00u;
            pf->Bmask = 0x00FF0000u; pf->Amask = 0xFF000000u;
            pf->Rshift = 0; pf->Gshift = 8; pf->Bshift = 16; pf->Ashift = 24;
            break;
        case SDL_PIXELFORMAT_BGRA8888:
            pf->BitsPerPixel = 32; pf->BytesPerPixel = 4;
            pf->Rmask = 0x0000FF00u; pf->Gmask = 0x00FF0000u;
            pf->Bmask = 0xFF000000u; pf->Amask = 0x000000FFu;
            pf->Rshift = 8; pf->Gshift = 16; pf->Bshift = 24; pf->Ashift = 0;
            break;
        case SDL_PIXELFORMAT_BGR888:
            pf->BitsPerPixel = 32; pf->BytesPerPixel = 4;
            pf->Rmask = 0x000000FFu; pf->Gmask = 0x0000FF00u;
            pf->Bmask = 0x00FF0000u; pf->Amask = 0x00000000u;
            pf->Rshift = 0; pf->Gshift = 8; pf->Bshift = 16; pf->Ashift = 0;
            pf->Aloss = 8;
            break;
        case SDL_PIXELFORMAT_RGB888:
            pf->BitsPerPixel = 32; pf->BytesPerPixel = 4;
            pf->Rmask = 0x00FF0000u; pf->Gmask = 0x0000FF00u;
            pf->Bmask = 0x000000FFu; pf->Amask = 0x00000000u;
            pf->Rshift = 16; pf->Gshift = 8; pf->Bshift = 0; pf->Ashift = 0;
            pf->Aloss = 8;
            break;
        case SDL_PIXELFORMAT_RGB24:
            pf->BitsPerPixel = 24; pf->BytesPerPixel = 3;
            pf->Rmask = 0x0000FFu; pf->Gmask = 0x00FF00u; pf->Bmask = 0xFF0000u;
            pf->Rshift = 0; pf->Gshift = 8; pf->Bshift = 16; pf->Aloss = 8;
            break;
        case SDL_PIXELFORMAT_BGR24:
            pf->BitsPerPixel = 24; pf->BytesPerPixel = 3;
            pf->Rmask = 0xFF0000u; pf->Gmask = 0x00FF00u; pf->Bmask = 0x0000FFu;
            pf->Rshift = 16; pf->Gshift = 8; pf->Bshift = 0; pf->Aloss = 8;
            break;
        case SDL_PIXELFORMAT_ARGB8888:
        default:
            pf->format = SDL_PIXELFORMAT_ARGB8888;
            pf->BitsPerPixel = 32; pf->BytesPerPixel = 4;
            pf->Rmask = 0x00FF0000u; pf->Gmask = 0x0000FF00u;
            pf->Bmask = 0x000000FFu; pf->Amask = 0xFF000000u;
            pf->Rshift = 16; pf->Gshift = 8; pf->Bshift = 0; pf->Ashift = 24;
            break;
    }
    return pf;
}

static Uint32 asdl_format_from_masks(int depth, Uint32 rmask, Uint32 gmask, Uint32 bmask, Uint32 amask) {
    if (depth == 16) return SDL_PIXELFORMAT_RGB565;
    if (depth == 24) return (rmask == 0xFF0000u) ? SDL_PIXELFORMAT_BGR24 : SDL_PIXELFORMAT_RGB24;
    if (rmask == 0xFF000000u && gmask == 0x00FF0000u && bmask == 0x0000FF00u)
        return SDL_PIXELFORMAT_RGBA8888;
    if (rmask == 0x000000FFu && gmask == 0x0000FF00u && bmask == 0x00FF0000u)
        return amask ? SDL_PIXELFORMAT_ABGR8888 : SDL_PIXELFORMAT_BGR888;
    if (rmask == 0x0000FF00u && gmask == 0x00FF0000u && bmask == 0xFF000000u)
        return SDL_PIXELFORMAT_BGRA8888;
    return amask ? SDL_PIXELFORMAT_ARGB8888 : SDL_PIXELFORMAT_XRGB8888;
}

static inline uint32_t asdl_pack_argb(Uint8 a, Uint8 r, Uint8 g, Uint8 b) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static void asdl_convert_row_to_argb(Uint32 format, const void *src, uint32_t *dst, int count) {
    if (count <= 0) return;
    switch (format) {
        case SDL_PIXELFORMAT_ARGB8888:
            memcpy(dst, src, (size_t)count * 4u);
            break;
        case SDL_PIXELFORMAT_XRGB8888: {
            const uint32_t *s = (const uint32_t *)src;
            for (int i = 0; i < count; i++) dst[i] = 0xFF000000u | s[i];
            break;
        }
        case SDL_PIXELFORMAT_RGBA8888: {
            const uint32_t *s = (const uint32_t *)src;
            for (int i = 0; i < count; i++) {
                uint32_t p = s[i];
                dst[i] = (p >> 8) | (p << 24);
            }
            break;
        }
        case SDL_PIXELFORMAT_ABGR8888: {
            const uint32_t *s = (const uint32_t *)src;
            for (int i = 0; i < count; i++) {
                uint32_t p = s[i];
                dst[i] = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
            }
            break;
        }
        case SDL_PIXELFORMAT_BGR888: {
            const uint32_t *s = (const uint32_t *)src;
            for (int i = 0; i < count; i++) {
                uint32_t p = s[i];
                dst[i] = 0xFF000000u | (p & 0x0000FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
            }
            break;
        }
        case SDL_PIXELFORMAT_BGRA8888: {
            const uint32_t *s = (const uint32_t *)src;
            for (int i = 0; i < count; i++) {
                uint32_t p = s[i];
                dst[i] = ((p & 0xFFu) << 24) | ((p & 0xFF00u) << 8) |
                         ((p >> 8) & 0xFF00u) | ((p >> 24) & 0xFFu);
            }
            break;
        }
        case SDL_PIXELFORMAT_RGB565: {
            const uint16_t *s = (const uint16_t *)src;
            for (int i = 0; i < count; i++) {
                uint16_t p = s[i];
                uint32_t r = (uint32_t)((p >> 11) & 0x1Fu);
                uint32_t g = (uint32_t)((p >> 5) & 0x3Fu);
                uint32_t b = (uint32_t)(p & 0x1Fu);
                r = (r << 3) | (r >> 2);
                g = (g << 2) | (g >> 4);
                b = (b << 3) | (b >> 2);
                dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
            break;
        }
        case SDL_PIXELFORMAT_RGB24: {
            const uint8_t *s = (const uint8_t *)src;
            for (int i = 0; i < count; i++) {
                dst[i] = 0xFF000000u | ((uint32_t)s[i * 3] << 16) |
                         ((uint32_t)s[i * 3 + 1] << 8) | (uint32_t)s[i * 3 + 2];
            }
            break;
        }
        case SDL_PIXELFORMAT_BGR24: {
            const uint8_t *s = (const uint8_t *)src;
            for (int i = 0; i < count; i++) {
                dst[i] = 0xFF000000u | ((uint32_t)s[i * 3 + 2] << 16) |
                         ((uint32_t)s[i * 3 + 1] << 8) | (uint32_t)s[i * 3];
            }
            break;
        }
        default:
            memcpy(dst, src, (size_t)count * 4u);
            break;
    }
}

static inline uint32_t asdl_blend_argb(uint32_t dst, uint32_t src, SDL_BlendMode mode) {
    if (mode == SDL_BLENDMODE_NONE) return src | 0xFF000000u;
    uint32_t sa = (src >> 24) & 0xFFu;
    if (mode == SDL_BLENDMODE_BLEND) {
        if (sa == 0) return dst;
        if (sa == 255) return src | 0xFF000000u;
        uint32_t inv = 255u - sa;
        uint32_t r = (((src >> 16) & 0xFFu) * sa + ((dst >> 16) & 0xFFu) * inv) / 255u;
        uint32_t g = (((src >> 8) & 0xFFu) * sa + ((dst >> 8) & 0xFFu) * inv) / 255u;
        uint32_t b = ((src & 0xFFu) * sa + (dst & 0xFFu) * inv) / 255u;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    if (mode == SDL_BLENDMODE_ADD) {
        uint32_t r = ((dst >> 16) & 0xFFu) + (((src >> 16) & 0xFFu) * sa) / 255u;
        uint32_t g = ((dst >> 8) & 0xFFu) + (((src >> 8) & 0xFFu) * sa) / 255u;
        uint32_t b = (dst & 0xFFu) + ((src & 0xFFu) * sa) / 255u;
        if (r > 255u) r = 255u;
        if (g > 255u) g = 255u;
        if (b > 255u) b = 255u;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    if (mode == SDL_BLENDMODE_MOD) {
        uint32_t r = (((dst >> 16) & 0xFFu) * ((src >> 16) & 0xFFu)) / 255u;
        uint32_t g = (((dst >> 8) & 0xFFu) * ((src >> 8) & 0xFFu)) / 255u;
        uint32_t b = ((dst & 0xFFu) * (src & 0xFFu)) / 255u;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    return src | 0xFF000000u;
}

static void asdl_audio_pump(void);

/* ---- Init / Error / Version ---- */
int SDL_Init(Uint32 flags) {
    asdl_ensure_clock();
    return SDL_InitSubSystem(flags);
}

int SDL_InitSubSystem(Uint32 flags) {
    asdl_ensure_clock();
    s_sdl.inited |= (flags & ~SDL_INIT_NOPARACHUTE);
    return 0;
}

void SDL_QuitSubSystem(Uint32 flags) {
    s_sdl.inited &= ~flags;
}

Uint32 SDL_WasInit(Uint32 flags) {
    if (flags == 0) return s_sdl.inited;
    return s_sdl.inited & flags;
}

void SDL_Quit(void) {
    if (s_sdl.audio.open) {
        SDL_CloseAudioDevice(1);
    }
    for (int i = 0; i < ASDL_MAX_WINDOWS; i++) {
        if (s_sdl.windows[i]) {
            SDL_DestroyWindow(s_sdl.windows[i]);
        }
    }
    s_sdl.ev_rd = s_sdl.ev_wr = s_sdl.ev_cnt = 0;
    memset(s_sdl.keystate, 0, sizeof(s_sdl.keystate));
    s_sdl.modstate = KMOD_NONE;
    s_sdl.inited = 0;
}

void SDL_GetVersion(SDL_version *ver) {
    if (ver) {
        ver->major = SDL_MAJOR_VERSION;
        ver->minor = SDL_MINOR_VERSION;
        ver->patch = SDL_PATCHLEVEL;
    }
}

const char *SDL_GetRevision(void) {
    return "Arctian-SDL2-compat";
}

const char *SDL_GetPlatform(void) {
    return "Arctian OS";
}

const char *SDL_GetError(void) {
    return s_sdl.error;
}

int SDL_SetError(const char *fmt, ...) {
    if (!fmt) {
        s_sdl.error[0] = '\0';
        return -1;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_sdl.error, sizeof(s_sdl.error), fmt, ap);
    va_end(ap);
    return -1;
}

void SDL_ClearError(void) {
    s_sdl.error[0] = '\0';
}

void SDL_Log(const char *fmt, ...) {
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void SDL_LogInfo(int category, const char *fmt, ...) {
    (void)category;
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void SDL_LogWarn(int category, const char *fmt, ...) {
    (void)category;
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void SDL_LogError(int category, const char *fmt, ...) {
    (void)category;
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* ---- Timer ---- */
Uint64 SDL_GetTicks64(void) {
    asdl_ensure_clock();
    uint64_t now = asdl_mono_ns();
    return (now >= s_sdl.start_ns) ? ((now - s_sdl.start_ns) / 1000000ull) : 0ull;
}

Uint32 SDL_GetTicks(void) {
    return (Uint32)SDL_GetTicks64();
}

Uint64 SDL_GetPerformanceCounter(void) {
    return asdl_mono_ns();
}

Uint64 SDL_GetPerformanceFrequency(void) {
    return 1000000000ull;
}

void SDL_Delay(Uint32 ms) {
    asdl_audio_pump();
    if (ms == 0) return;
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000u);
    req.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        /* retry remaining sleep */
    }
    asdl_audio_pump();
}

/* ---- Rect Helpers ---- */
SDL_bool SDL_HasIntersection(const SDL_Rect *A, const SDL_Rect *B) {
    if (!A || !B || A->w <= 0 || A->h <= 0 || B->w <= 0 || B->h <= 0) return SDL_FALSE;
    int ax2 = A->x + A->w, ay2 = A->y + A->h;
    int bx2 = B->x + B->w, by2 = B->y + B->h;
    return (A->x < bx2 && ax2 > B->x && A->y < by2 && ay2 > B->y) ? SDL_TRUE : SDL_FALSE;
}

SDL_bool SDL_IntersectRect(const SDL_Rect *A, const SDL_Rect *B, SDL_Rect *result) {
    if (!A || !B || !result) return SDL_FALSE;
    int x1 = SDL_max(A->x, B->x);
    int y1 = SDL_max(A->y, B->y);
    int x2 = SDL_min(A->x + A->w, B->x + B->w);
    int y2 = SDL_min(A->y + A->h, B->y + B->h);
    if (x2 <= x1 || y2 <= y1) {
        result->x = result->y = result->w = result->h = 0;
        return SDL_FALSE;
    }
    result->x = x1;
    result->y = y1;
    result->w = x2 - x1;
    result->h = y2 - y1;
    return SDL_TRUE;
}

/* ---- Window Management ---- */
static SDL_Window *asdl_find_window_by_id(Uint32 id) {
    for (int i = 0; i < ASDL_MAX_WINDOWS; i++) {
        if (s_sdl.windows[i] && s_sdl.windows[i]->id == id) return s_sdl.windows[i];
    }
    return NULL;
}

static SDL_Window *asdl_primary_window(void) {
    for (int i = 0; i < ASDL_MAX_WINDOWS; i++) {
        if (s_sdl.windows[i]) return s_sdl.windows[i];
    }
    return NULL;
}

static int asdl_resize_win_fb(SDL_Window *win, uint32_t nw, uint32_t nh) {
    if (!win || win->fd < 0) return -1;
    if (nw < 160u) nw = 160u;
    if (nh < 120u) nh = 120u;
    if (nw > 2560u) nw = 2560u;
    if (nh > 1440u) nh = 1440u;
    if (nw == win->w && nh == win->h && win->fb != NULL) return 0;

    if (win->fb && win->w > 0 && win->h > 0) {
        munmap(win->fb, (size_t)win->w * (size_t)win->h * 4u);
        win->fb = NULL;
    }
    if (arctian_gfx_resize(win->fd, nw, nh) < 0) {
        SDL_SetError("arctian_gfx_resize(%ux%u) failed", nw, nh);
        return -1;
    }
    uint32_t *nfb = arctian_gfx_mmap(win->fd, nw, nh);
    if (!nfb) {
        SDL_SetError("arctian_gfx_mmap(%ux%u) failed", nw, nh);
        return -1;
    }
    win->fb = nfb;
    win->w = nw;
    win->h = nh;
    if (win->surface) {
        win->surface->pixels = nfb;
        win->surface->w = (int)nw;
        win->surface->h = (int)nh;
        win->surface->pitch = (int)(nw * 4u);
        win->surface->clip_rect.x = 0;
        win->surface->clip_rect.y = 0;
        win->surface->clip_rect.w = (int)nw;
        win->surface->clip_rect.h = (int)nh;
    }
    return 0;
}

SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags) {
    (void)x;
    (void)y;
    asdl_ensure_clock();

    int slot = -1;
    for (int i = 0; i < ASDL_MAX_WINDOWS; i++) {
        if (!s_sdl.windows[i]) { slot = i; break; }
    }
    if (slot < 0) {
        SDL_SetError("Too many open windows");
        return NULL;
    }

    if (w <= 0) w = 640;
    if (h <= 0) h = 480;
    uint32_t uw = (uint32_t)SDL_clamp(w, 1, 2560);
    uint32_t uh = (uint32_t)SDL_clamp(h, 1, 1440);

    uint32_t gflags = 0;
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))
        gflags |= ARCTIAN_GFX_FLAG_MAXIMIZED;
    if (flags & SDL_WINDOW_MOUSE_GRABBED)
        gflags |= ARCTIAN_GFX_FLAG_MOUSE_GRAB;

    const char *use_title = (title && title[0]) ? title : "Arctian SDL2";
    int fd = arctian_gfx_create(use_title, uw, uh, gflags);
    if (fd < 0) {
        SDL_SetError("arctian_gfx_create failed (%d)", fd);
        return NULL;
    }

    uint32_t *fb = arctian_gfx_mmap(fd, uw, uh);
    if (!fb) {
        arctian_gfx_destroy(fd);
        SDL_SetError("arctian_gfx_mmap failed");
        return NULL;
    }

    size_t total = (size_t)uw * (size_t)uh;
    for (size_t i = 0; i < total; i++) fb[i] = 0xFF000000u;
    arctian_gfx_present(fd, 0, 0, (int32_t)uw, (int32_t)uh);

    SDL_Window *win = (SDL_Window *)calloc(1, sizeof(SDL_Window));
    if (!win) {
        munmap(fb, total * 4u);
        arctian_gfx_destroy(fd);
        SDL_SetError("Out of memory");
        return NULL;
    }

    win->id = s_sdl.next_win_id++;
    win->fd = fd;
    win->fb = fb;
    win->w = uw;
    win->h = uh;
    win->sdl_flags = flags | SDL_WINDOW_SHOWN | SDL_WINDOW_INPUT_FOCUS;
    win->gfx_flags = gflags;
    snprintf(win->title, sizeof(win->title), "%s", use_title);

    s_sdl.windows[slot] = win;
    if (gflags & ARCTIAN_GFX_FLAG_MOUSE_GRAB) {
        s_sdl.rel_mouse = 1;
        s_sdl.rel_dx = 0;
        s_sdl.rel_dy = 0;
    }
    return win;
}

void SDL_DestroyWindow(SDL_Window *window) {
    if (!window) return;
    for (int i = 0; i < ASDL_MAX_WINDOWS; i++) {
        if (s_sdl.windows[i] == window) {
            s_sdl.windows[i] = NULL;
            break;
        }
    }
    if (window->renderer) {
        window->renderer->window = NULL;
    }
    if (window->surface) {
        window->surface->pixels = NULL;
        SDL_FreeSurface(window->surface);
        window->surface = NULL;
    }
    if (window->fb && window->w > 0 && window->h > 0) {
        munmap(window->fb, (size_t)window->w * (size_t)window->h * 4u);
        window->fb = NULL;
    }
    if (window->fd >= 0) {
        arctian_gfx_destroy(window->fd);
        window->fd = -1;
    }
    if (!asdl_primary_window()) {
        s_sdl.rel_mouse = 0;
    }
    free(window);
}

void SDL_SetWindowTitle(SDL_Window *window, const char *title) {
    if (!window || !title) return;
    snprintf(window->title, sizeof(window->title), "%s", title);
}

const char *SDL_GetWindowTitle(SDL_Window *window) {
    return window ? window->title : "";
}

void SDL_GetWindowSize(SDL_Window *window, int *w, int *h) {
    if (!window) {
        if (w) *w = 0;
        if (h) *h = 0;
        return;
    }
    if (w) *w = (int)window->w;
    if (h) *h = (int)window->h;
}

void SDL_SetWindowSize(SDL_Window *window, int w, int h) {
    if (!window || w <= 0 || h <= 0) return;
    asdl_resize_win_fb(window, (uint32_t)w, (uint32_t)h);
}

int SDL_SetWindowFullscreen(SDL_Window *window, Uint32 flags) {
    if (!window || window->fd < 0) return SDL_SetError("Invalid window");
    int fs = (flags & SDL_WINDOW_FULLSCREEN) != 0;
    if (fs) {
        window->gfx_flags |= ARCTIAN_GFX_FLAG_MAXIMIZED;
        window->sdl_flags |= (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) ? SDL_WINDOW_FULLSCREEN_DESKTOP : SDL_WINDOW_FULLSCREEN;
    } else {
        window->gfx_flags &= ~ARCTIAN_GFX_FLAG_MAXIMIZED;
        window->sdl_flags &= ~(SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_MAXIMIZED);
    }
    if (arctian_gfx_set_flags(window->fd, window->gfx_flags) < 0) {
        return SDL_SetError("arctian_gfx_set_flags failed");
    }
    return 0;
}

void SDL_SetWindowGrab(SDL_Window *window, SDL_bool grabbed) {
    if (!window || window->fd < 0) return;
    if (grabbed) {
        window->gfx_flags |= ARCTIAN_GFX_FLAG_MOUSE_GRAB;
        window->sdl_flags |= SDL_WINDOW_MOUSE_GRABBED;
    } else {
        window->gfx_flags &= ~ARCTIAN_GFX_FLAG_MOUSE_GRAB;
        window->sdl_flags &= ~SDL_WINDOW_MOUSE_GRABBED;
    }
    arctian_gfx_set_flags(window->fd, window->gfx_flags);
}

SDL_bool SDL_GetWindowGrab(SDL_Window *window) {
    if (!window) return SDL_FALSE;
    return (window->gfx_flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB) ? SDL_TRUE : SDL_FALSE;
}

Uint32 SDL_GetWindowID(SDL_Window *window) {
    return window ? window->id : 0u;
}

SDL_Window *SDL_GetWindowFromID(Uint32 id) {
    return asdl_find_window_by_id(id);
}

Uint32 SDL_GetWindowFlags(SDL_Window *window) {
    return window ? window->sdl_flags : 0u;
}

void SDL_ShowWindow(SDL_Window *window) {
    if (window) {
        window->sdl_flags = (window->sdl_flags & ~SDL_WINDOW_HIDDEN) | SDL_WINDOW_SHOWN;
    }
}

void SDL_HideWindow(SDL_Window *window) {
    if (window) {
        window->sdl_flags = (window->sdl_flags & ~SDL_WINDOW_SHOWN) | SDL_WINDOW_HIDDEN;
    }
}

void SDL_RaiseWindow(SDL_Window *window) {
    (void)window;
}

void SDL_SetWindowIcon(SDL_Window *window, SDL_Surface *icon) {
    (void)window;
    (void)icon;
}

SDL_Surface *SDL_GetWindowSurface(SDL_Window *window) {
    if (!window) {
        SDL_SetError("Invalid window");
        return NULL;
    }
    if (!window->surface) {
        SDL_Surface *s = (SDL_Surface *)calloc(1, sizeof(SDL_Surface));
        if (!s) {
            SDL_SetError("Out of memory");
            return NULL;
        }
        s->format = asdl_alloc_pixelformat(SDL_PIXELFORMAT_ARGB8888);
        if (!s->format) {
            free(s);
            SDL_SetError("Out of memory");
            return NULL;
        }
        s->flags = 0x1u; /* non-owning pixels */
        s->w = (int)window->w;
        s->h = (int)window->h;
        s->pitch = (int)(window->w * 4u);
        s->pixels = window->fb;
        s->clip_rect.x = 0;
        s->clip_rect.y = 0;
        s->clip_rect.w = (int)window->w;
        s->clip_rect.h = (int)window->h;
        s->refcount = 1;
        window->surface = s;
    }
    return window->surface;
}

int SDL_UpdateWindowSurface(SDL_Window *window) {
    if (!window || window->fd < 0) return SDL_SetError("Invalid window");
    asdl_audio_pump();
    if (arctian_gfx_present(window->fd, 0, 0, (int32_t)window->w, (int32_t)window->h) < 0) {
        return SDL_SetError("arctian_gfx_present failed");
    }
    return 0;
}

int SDL_UpdateWindowSurfaceRects(SDL_Window *window, const SDL_Rect *rects, int numrects) {
    if (!window || window->fd < 0) return SDL_SetError("Invalid window");
    if (!rects || numrects <= 0) return SDL_UpdateWindowSurface(window);
    asdl_audio_pump();
    for (int i = 0; i < numrects; i++) {
        arctian_gfx_present(window->fd, rects[i].x, rects[i].y, rects[i].w, rects[i].h);
    }
    return 0;
}

int SDL_GetNumVideoDisplays(void) {
    return 1;
}

int SDL_GetDisplayBounds(int displayIndex, SDL_Rect *rect) {
    if (displayIndex != 0 || !rect) return SDL_SetError("Invalid display index");
    rect->x = 0;
    rect->y = 0;
    rect->w = 1280;
    rect->h = 720;
    return 0;
}

int SDL_GetCurrentDisplayMode(int displayIndex, SDL_DisplayMode *mode) {
    if (displayIndex != 0 || !mode) return SDL_SetError("Invalid display index");
    mode->format = SDL_PIXELFORMAT_ARGB8888;
    mode->w = 1280;
    mode->h = 720;
    mode->refresh_rate = 60;
    mode->driverdata = NULL;
    return 0;
}

int SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode) {
    return SDL_GetCurrentDisplayMode(displayIndex, mode);
}

/* ---- Surfaces ---- */
SDL_Surface *SDL_CreateRGBSurfaceWithFormat(Uint32 flags, int width, int height, int depth, Uint32 format) {
    (void)flags;
    (void)depth;
    if (width <= 0 || height <= 0) {
        SDL_SetError("Invalid surface dimensions");
        return NULL;
    }
    SDL_Surface *s = (SDL_Surface *)calloc(1, sizeof(SDL_Surface));
    SDL_PixelFormat *pf = asdl_alloc_pixelformat(format);
    if (!s || !pf) {
        free(s);
        free(pf);
        SDL_SetError("Out of memory");
        return NULL;
    }
    int pitch = width * pf->BytesPerPixel;
    void *pixels = calloc((size_t)height, (size_t)pitch);
    if (!pixels) {
        free(pf);
        free(s);
        SDL_SetError("Out of memory");
        return NULL;
    }
    s->format = pf;
    s->w = width;
    s->h = height;
    s->pitch = pitch;
    s->pixels = pixels;
    s->clip_rect.x = 0;
    s->clip_rect.y = 0;
    s->clip_rect.w = width;
    s->clip_rect.h = height;
    s->refcount = 1;
    return s;
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask) {
    Uint32 fmt = asdl_format_from_masks(depth, Rmask, Gmask, Bmask, Amask);
    return SDL_CreateRGBSurfaceWithFormat(flags, width, height, depth, fmt);
}

SDL_Surface *SDL_CreateRGBSurfaceFrom(void *pixels, int width, int height, int depth, int pitch,
                                      Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask) {
    if (!pixels || width <= 0 || height <= 0) {
        SDL_SetError("Invalid parameters");
        return NULL;
    }
    Uint32 fmt = asdl_format_from_masks(depth, Rmask, Gmask, Bmask, Amask);
    SDL_Surface *s = (SDL_Surface *)calloc(1, sizeof(SDL_Surface));
    SDL_PixelFormat *pf = asdl_alloc_pixelformat(fmt);
    if (!s || !pf) {
        free(s);
        free(pf);
        SDL_SetError("Out of memory");
        return NULL;
    }
    s->flags = 0x1u; /* external pixel pointer */
    s->format = pf;
    s->w = width;
    s->h = height;
    s->pitch = pitch;
    s->pixels = pixels;
    s->clip_rect.x = 0;
    s->clip_rect.y = 0;
    s->clip_rect.w = width;
    s->clip_rect.h = height;
    s->refcount = 1;
    return s;
}

void SDL_FreeSurface(SDL_Surface *surface) {
    if (!surface) return;
    if (--surface->refcount > 0) return;
    if (!(surface->flags & 0x1u) && surface->pixels) {
        free(surface->pixels);
    }
    free(surface->format);
    free(surface);
}

int SDL_LockSurface(SDL_Surface *surface) {
    if (surface) surface->locked++;
    return 0;
}

void SDL_UnlockSurface(SDL_Surface *surface) {
    if (surface && surface->locked > 0) surface->locked--;
}

int SDL_FillRect(SDL_Surface *dst, const SDL_Rect *rect, Uint32 color) {
    if (!dst || !dst->pixels || !dst->format) return SDL_SetError("Invalid surface");
    SDL_Rect r = { 0, 0, dst->w, dst->h };
    if (rect) {
        if (!SDL_IntersectRect(&dst->clip_rect, rect, &r)) return 0;
    } else {
        if (!SDL_IntersectRect(&dst->clip_rect, &r, &r)) return 0;
    }
    int bpp = dst->format->BytesPerPixel;
    for (int y = 0; y < r.h; y++) {
        uint8_t *row = (uint8_t *)dst->pixels + (size_t)(r.y + y) * (size_t)dst->pitch + (size_t)r.x * (size_t)bpp;
        if (bpp == 4) {
            uint32_t *p = (uint32_t *)row;
            for (int x = 0; x < r.w; x++) p[x] = color;
        } else if (bpp == 2) {
            uint16_t *p = (uint16_t *)row;
            uint16_t c16 = (uint16_t)color;
            for (int x = 0; x < r.w; x++) p[x] = c16;
        }
    }
    return 0;
}

int SDL_FillRects(SDL_Surface *dst, const SDL_Rect *rects, int count, Uint32 color) {
    if (!rects || count <= 0) return 0;
    for (int i = 0; i < count; i++) {
        if (SDL_FillRect(dst, &rects[i], color) < 0) return -1;
    }
    return 0;
}

int SDL_BlitSurface(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect) {
    if (!src || !dst || !src->pixels || !dst->pixels || !src->format || !dst->format)
        return SDL_SetError("Invalid surface");

    SDL_Rect sr = { 0, 0, src->w, src->h };
    if (srcrect) {
        SDL_Rect full = sr;
        if (!SDL_IntersectRect(&full, srcrect, &sr)) return 0;
    }
    int dx = dstrect ? dstrect->x : 0;
    int dy = dstrect ? dstrect->y : 0;

    SDL_Rect dr = { dx, dy, sr.w, sr.h };
    SDL_Rect clipped;
    if (!SDL_IntersectRect(&dst->clip_rect, &dr, &clipped)) {
        if (dstrect) { dstrect->w = 0; dstrect->h = 0; }
        return 0;
    }
    sr.x += (clipped.x - dr.x);
    sr.y += (clipped.y - dr.y);
    sr.w = clipped.w;
    sr.h = clipped.h;

    if (dstrect) *dstrect = clipped;

    if (src->format->format == dst->format->format) {
        size_t row_bytes = (size_t)sr.w * (size_t)dst->format->BytesPerPixel;
        int bpp = dst->format->BytesPerPixel;
        for (int y = 0; y < sr.h; y++) {
            const uint8_t *sp = (const uint8_t *)src->pixels +
                                (size_t)(sr.y + y) * (size_t)src->pitch + (size_t)sr.x * (size_t)bpp;
            uint8_t *dp = (uint8_t *)dst->pixels +
                          (size_t)(clipped.y + y) * (size_t)dst->pitch + (size_t)clipped.x * (size_t)bpp;
            memcpy(dp, sp, row_bytes);
        }
    } else if (dst->format->BytesPerPixel == 4) {
        int sbpp = src->format->BytesPerPixel;
        for (int y = 0; y < sr.h; y++) {
            const uint8_t *sp = (const uint8_t *)src->pixels +
                                (size_t)(sr.y + y) * (size_t)src->pitch + (size_t)sr.x * (size_t)sbpp;
            uint32_t *dp = (uint32_t *)((uint8_t *)dst->pixels +
                                        (size_t)(clipped.y + y) * (size_t)dst->pitch) + clipped.x;
            asdl_convert_row_to_argb(src->format->format, sp, dp, sr.w);
        }
    }
    return 0;
}

int SDL_BlitScaled(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect) {
    if (!src || !dst || !src->pixels || !dst->pixels || !src->format || !dst->format)
        return SDL_SetError("Invalid surface");
    if (dst->format->BytesPerPixel != 4) return SDL_BlitSurface(src, srcrect, dst, dstrect);

    SDL_Rect sr = { 0, 0, src->w, src->h };
    if (srcrect) sr = *srcrect;
    SDL_Rect dr = { 0, 0, dst->w, dst->h };
    if (dstrect) dr = *dstrect;
    if (sr.w <= 0 || sr.h <= 0 || dr.w <= 0 || dr.h <= 0) return 0;

    uint32_t *tmp = (uint32_t *)malloc((size_t)sr.w * 4u);
    if (!tmp) return SDL_SetError("Out of memory");
    int sbpp = src->format->BytesPerPixel;

    for (int y = 0; y < dr.h; y++) {
        int ty = dr.y + y;
        if (ty < dst->clip_rect.y || ty >= dst->clip_rect.y + dst->clip_rect.h) continue;
        int sy = sr.y + (int)(((int64_t)y * sr.h) / dr.h);
        if (sy < 0 || sy >= src->h) continue;
        const uint8_t *srow = (const uint8_t *)src->pixels + (size_t)sy * (size_t)src->pitch + (size_t)sr.x * (size_t)sbpp;
        asdl_convert_row_to_argb(src->format->format, srow, tmp, sr.w);
        uint32_t *drow = (uint32_t *)((uint8_t *)dst->pixels + (size_t)ty * (size_t)dst->pitch);
        for (int x = 0; x < dr.w; x++) {
            int tx = dr.x + x;
            if (tx < dst->clip_rect.x || tx >= dst->clip_rect.x + dst->clip_rect.w) continue;
            int sx = (int)(((int64_t)x * sr.w) / dr.w);
            drow[tx] = tmp[sx];
        }
    }
    free(tmp);
    return 0;
}

int SDL_SetSurfaceBlendMode(SDL_Surface *surface, SDL_BlendMode blendMode) {
    (void)surface;
    (void)blendMode;
    return 0;
}

int SDL_SetColorKey(SDL_Surface *surface, int flag, Uint32 key) {
    (void)surface;
    (void)flag;
    (void)key;
    return 0;
}

Uint32 SDL_MapRGB(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b) {
    return SDL_MapRGBA(format, r, g, b, 255u);
}

Uint32 SDL_MapRGBA(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    Uint32 fmt = format ? format->format : SDL_PIXELFORMAT_ARGB8888;
    switch (fmt) {
        case SDL_PIXELFORMAT_RGB565:
            return (Uint32)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        case SDL_PIXELFORMAT_RGBA8888:
            return ((Uint32)r << 24) | ((Uint32)g << 16) | ((Uint32)b << 8) | (Uint32)a;
        case SDL_PIXELFORMAT_ABGR8888:
            return ((Uint32)a << 24) | ((Uint32)b << 16) | ((Uint32)g << 8) | (Uint32)r;
        case SDL_PIXELFORMAT_BGRA8888:
            return ((Uint32)b << 24) | ((Uint32)g << 16) | ((Uint32)r << 8) | (Uint32)a;
        case SDL_PIXELFORMAT_XRGB8888:
            return 0xFF000000u | ((Uint32)r << 16) | ((Uint32)g << 8) | (Uint32)b;
        case SDL_PIXELFORMAT_ARGB8888:
        default:
            return ((Uint32)a << 24) | ((Uint32)r << 16) | ((Uint32)g << 8) | (Uint32)b;
    }
}

void SDL_GetRGB(Uint32 pixel, const SDL_PixelFormat *format, Uint8 *r, Uint8 *g, Uint8 *b) {
    Uint8 a = 0;
    SDL_GetRGBA(pixel, format, r, g, b, &a);
}

void SDL_GetRGBA(Uint32 pixel, const SDL_PixelFormat *format, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a) {
    Uint32 fmt = format ? format->format : SDL_PIXELFORMAT_ARGB8888;
    Uint8 rr = 0, gg = 0, bb = 0, aa = 255;
    switch (fmt) {
        case SDL_PIXELFORMAT_RGB565:
            rr = (Uint8)(((pixel >> 11) & 0x1Fu) << 3);
            gg = (Uint8)(((pixel >> 5) & 0x3Fu) << 2);
            bb = (Uint8)((pixel & 0x1Fu) << 3);
            break;
        case SDL_PIXELFORMAT_RGBA8888:
            rr = (Uint8)(pixel >> 24); gg = (Uint8)(pixel >> 16);
            bb = (Uint8)(pixel >> 8);  aa = (Uint8)pixel;
            break;
        case SDL_PIXELFORMAT_ABGR8888:
            aa = (Uint8)(pixel >> 24); bb = (Uint8)(pixel >> 16);
            gg = (Uint8)(pixel >> 8);  rr = (Uint8)pixel;
            break;
        case SDL_PIXELFORMAT_BGRA8888:
            bb = (Uint8)(pixel >> 24); gg = (Uint8)(pixel >> 16);
            rr = (Uint8)(pixel >> 8);  aa = (Uint8)pixel;
            break;
        case SDL_PIXELFORMAT_ARGB8888:
        default:
            aa = (Uint8)(pixel >> 24); rr = (Uint8)(pixel >> 16);
            gg = (Uint8)(pixel >> 8);  bb = (Uint8)pixel;
            break;
    }
    if (r) *r = rr;
    if (g) *g = gg;
    if (b) *b = bb;
    if (a) *a = aa;
}

/* ---- Renderer & Texture ---- */
static void asdl_get_bounds(SDL_Renderer *ren, SDL_Rect *out) {
    SDL_Window *w = ren->window;
    SDL_Rect full = { 0, 0, (int)w->w, (int)w->h };
    if (ren->has_viewport) {
        SDL_IntersectRect(&full, &ren->viewport, &full);
    }
    if (ren->has_clip) {
        SDL_IntersectRect(&full, &ren->clip, &full);
    }
    *out = full;
}

static void asdl_map_rect(SDL_Renderer *ren, const SDL_Rect *in, SDL_Rect *out) {
    SDL_Window *w = ren->window;
    if (ren->logical_w <= 0 || ren->logical_h <= 0) {
        *out = *in;
        if (ren->has_viewport) {
            out->x += ren->viewport.x;
            out->y += ren->viewport.y;
        }
        return;
    }
    int win_w = (int)w->w;
    int win_h = (int)w->h;
    int dst_w = win_w;
    int dst_h = (int)(((int64_t)win_w * ren->logical_h) / ren->logical_w);
    if (dst_h > win_h) {
        dst_h = win_h;
        dst_w = (int)(((int64_t)win_h * ren->logical_w) / ren->logical_h);
    }
    int off_x = (win_w - dst_w) / 2;
    int off_y = (win_h - dst_h) / 2;
    int x0 = off_x + (int)(((int64_t)in->x * dst_w) / ren->logical_w);
    int y0 = off_y + (int)(((int64_t)in->y * dst_h) / ren->logical_h);
    int x1 = off_x + (int)(((int64_t)(in->x + in->w) * dst_w) / ren->logical_w);
    int y1 = off_y + (int)(((int64_t)(in->y + in->h) * dst_h) / ren->logical_h);
    out->x = x0;
    out->y = y0;
    out->w = x1 - x0;
    out->h = y1 - y0;
}

static void asdl_plot_pixel(SDL_Renderer *ren, const SDL_Rect *bounds, int x, int y, uint32_t col) {
    if (x < bounds->x || x >= bounds->x + bounds->w ||
        y < bounds->y || y >= bounds->y + bounds->h) {
        return;
    }
    uint32_t *fb = ren->window->fb;
    size_t idx = (size_t)y * ren->window->w + (size_t)x;
    fb[idx] = asdl_blend_argb(fb[idx], col, ren->draw_blend);
}

SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, int index, Uint32 flags) {
    (void)index;
    if (!window) {
        SDL_SetError("Invalid window");
        return NULL;
    }
    SDL_Renderer *ren = (SDL_Renderer *)calloc(1, sizeof(SDL_Renderer));
    if (!ren) {
        SDL_SetError("Out of memory");
        return NULL;
    }
    ren->window = window;
    ren->flags = flags ? flags : SDL_RENDERER_SOFTWARE;
    ren->draw_a = 255u;
    ren->draw_blend = SDL_BLENDMODE_NONE;
    window->renderer = ren;
    return ren;
}

void SDL_DestroyRenderer(SDL_Renderer *renderer) {
    if (!renderer) return;
    if (renderer->window && renderer->window->renderer == renderer) {
        renderer->window->renderer = NULL;
    }
    free(renderer);
}

int SDL_GetRendererInfo(SDL_Renderer *renderer, SDL_RendererInfo *info) {
    if (!renderer || !info) return SDL_SetError("Invalid argument");
    memset(info, 0, sizeof(*info));
    info->name = "arctian_software";
    info->flags = SDL_RENDERER_SOFTWARE | SDL_RENDERER_ACCELERATED;
    info->num_texture_formats = 5;
    info->texture_formats[0] = SDL_PIXELFORMAT_ARGB8888;
    info->texture_formats[1] = SDL_PIXELFORMAT_RGBA8888;
    info->texture_formats[2] = SDL_PIXELFORMAT_ABGR8888;
    info->texture_formats[3] = SDL_PIXELFORMAT_BGRA8888;
    info->texture_formats[4] = SDL_PIXELFORMAT_RGB565;
    info->max_texture_width = 2560;
    info->max_texture_height = 1440;
    return 0;
}

int SDL_GetRendererOutputSize(SDL_Renderer *renderer, int *w, int *h) {
    if (!renderer || !renderer->window) return SDL_SetError("Invalid renderer");
    SDL_GetWindowSize(renderer->window, w, h);
    return 0;
}

int SDL_RenderSetLogicalSize(SDL_Renderer *renderer, int w, int h) {
    if (!renderer) return SDL_SetError("Invalid renderer");
    renderer->logical_w = (w > 0) ? w : 0;
    renderer->logical_h = (h > 0) ? h : 0;
    return 0;
}

void SDL_RenderGetLogicalSize(SDL_Renderer *renderer, int *w, int *h) {
    if (w) *w = renderer ? renderer->logical_w : 0;
    if (h) *h = renderer ? renderer->logical_h : 0;
}

int SDL_RenderSetClipRect(SDL_Renderer *renderer, const SDL_Rect *rect) {
    if (!renderer) return SDL_SetError("Invalid renderer");
    if (rect) {
        renderer->has_clip = 1;
        renderer->clip = *rect;
    } else {
        renderer->has_clip = 0;
    }
    return 0;
}

void SDL_RenderGetClipRect(SDL_Renderer *renderer, SDL_Rect *rect) {
    if (!renderer || !rect) return;
    if (renderer->has_clip) *rect = renderer->clip;
    else memset(rect, 0, sizeof(*rect));
}

int SDL_RenderSetViewport(SDL_Renderer *renderer, const SDL_Rect *rect) {
    if (!renderer) return SDL_SetError("Invalid renderer");
    if (rect) {
        renderer->has_viewport = 1;
        renderer->viewport = *rect;
    } else {
        renderer->has_viewport = 0;
    }
    return 0;
}

void SDL_RenderGetViewport(SDL_Renderer *renderer, SDL_Rect *rect) {
    if (!renderer || !rect || !renderer->window) return;
    if (renderer->has_viewport) *rect = renderer->viewport;
    else {
        rect->x = 0; rect->y = 0;
        rect->w = (int)renderer->window->w;
        rect->h = (int)renderer->window->h;
    }
}

int SDL_SetRenderDrawColor(SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    if (!renderer) return SDL_SetError("Invalid renderer");
    renderer->draw_r = r;
    renderer->draw_g = g;
    renderer->draw_b = b;
    renderer->draw_a = a;
    return 0;
}

int SDL_GetRenderDrawColor(SDL_Renderer *renderer, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a) {
    if (!renderer) return SDL_SetError("Invalid renderer");
    if (r) *r = renderer->draw_r;
    if (g) *g = renderer->draw_g;
    if (b) *b = renderer->draw_b;
    if (a) *a = renderer->draw_a;
    return 0;
}

int SDL_SetRenderDrawBlendMode(SDL_Renderer *renderer, SDL_BlendMode blendMode) {
    if (!renderer) return SDL_SetError("Invalid renderer");
    renderer->draw_blend = blendMode;
    return 0;
}

int SDL_GetRenderDrawBlendMode(SDL_Renderer *renderer, SDL_BlendMode *blendMode) {
    if (!renderer || !blendMode) return SDL_SetError("Invalid argument");
    *blendMode = renderer->draw_blend;
    return 0;
}

int SDL_RenderClear(SDL_Renderer *renderer) {
    if (!renderer || !renderer->window || !renderer->window->fb)
        return SDL_SetError("Invalid renderer");
    SDL_Window *win = renderer->window;
    uint32_t col = asdl_pack_argb(0xFFu, renderer->draw_r, renderer->draw_g, renderer->draw_b);
    SDL_Rect bounds;
    asdl_get_bounds(renderer, &bounds);
    uint32_t *fb = win->fb;

    if (bounds.x == 0 && bounds.y == 0 && bounds.w == (int)win->w && bounds.h == (int)win->h) {
        size_t total = (size_t)win->w * (size_t)win->h;
        for (size_t i = 0; i < total; i++) fb[i] = col;
    } else {
        for (int y = bounds.y; y < bounds.y + bounds.h; y++) {
            uint32_t *row = fb + (size_t)y * win->w + bounds.x;
            for (int x = 0; x < bounds.w; x++) row[x] = col;
        }
    }
    return 0;
}

int SDL_RenderDrawPoint(SDL_Renderer *renderer, int x, int y) {
    if (!renderer || !renderer->window || !renderer->window->fb)
        return SDL_SetError("Invalid renderer");
    SDL_Rect r = { x, y, 1, 1 };
    SDL_Rect mr;
    asdl_map_rect(renderer, &r, &mr);
    SDL_Rect bounds;
    asdl_get_bounds(renderer, &bounds);
    uint32_t col = asdl_pack_argb(renderer->draw_a, renderer->draw_r, renderer->draw_g, renderer->draw_b);
    asdl_plot_pixel(renderer, &bounds, mr.x, mr.y, col);
    return 0;
}

int SDL_RenderDrawPoints(SDL_Renderer *renderer, const SDL_Point *points, int count) {
    if (!renderer || !points || count <= 0) return 0;
    for (int i = 0; i < count; i++) {
        SDL_RenderDrawPoint(renderer, points[i].x, points[i].y);
    }
    return 0;
}

int SDL_RenderDrawLine(SDL_Renderer *renderer, int x1, int y1, int x2, int y2) {
    if (!renderer || !renderer->window || !renderer->window->fb)
        return SDL_SetError("Invalid renderer");

    SDL_Rect p1 = { x1, y1, 0, 0 }, p2 = { x2, y2, 0, 0 };
    SDL_Rect mp1, mp2;
    asdl_map_rect(renderer, &p1, &mp1);
    asdl_map_rect(renderer, &p2, &mp2);
    x1 = mp1.x; y1 = mp1.y;
    x2 = mp2.x; y2 = mp2.y;

    SDL_Rect bounds;
    asdl_get_bounds(renderer, &bounds);
    uint32_t col = asdl_pack_argb(renderer->draw_a, renderer->draw_r, renderer->draw_g, renderer->draw_b);

    int dx = (x2 >= x1) ? (x2 - x1) : (x1 - x2);
    int sx = (x1 < x2) ? 1 : -1;
    int dy = (y2 >= y1) ? -(y2 - y1) : -(y1 - y2);
    int sy = (y1 < y2) ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        asdl_plot_pixel(renderer, &bounds, x1, y1, col);
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x1 += sx; }
        if (e2 <= dx) { err += dx; y1 += sy; }
    }
    return 0;
}

int SDL_RenderDrawLines(SDL_Renderer *renderer, const SDL_Point *points, int count) {
    if (!renderer || !points || count < 2) return 0;
    for (int i = 0; i < count - 1; i++) {
        SDL_RenderDrawLine(renderer, points[i].x, points[i].y, points[i + 1].x, points[i + 1].y);
    }
    return 0;
}

int SDL_RenderFillRect(SDL_Renderer *renderer, const SDL_Rect *rect) {
    if (!renderer || !renderer->window || !renderer->window->fb)
        return SDL_SetError("Invalid renderer");
    SDL_Rect src = rect ? *rect : (SDL_Rect){
        0, 0,
        renderer->logical_w > 0 ? renderer->logical_w : (int)renderer->window->w,
        renderer->logical_h > 0 ? renderer->logical_h : (int)renderer->window->h
    };
    if (src.w <= 0 || src.h <= 0) return 0;

    SDL_Rect mr;
    asdl_map_rect(renderer, &src, &mr);
    SDL_Rect bounds, clipped;
    asdl_get_bounds(renderer, &bounds);
    if (!SDL_IntersectRect(&bounds, &mr, &clipped)) return 0;

    uint32_t col = asdl_pack_argb(renderer->draw_a, renderer->draw_r, renderer->draw_g, renderer->draw_b);
    uint32_t *fb = renderer->window->fb;
    uint32_t pitch_w = renderer->window->w;

    if (renderer->draw_blend == SDL_BLENDMODE_NONE || (renderer->draw_blend == SDL_BLENDMODE_BLEND && renderer->draw_a == 255u)) {
        uint32_t solid = col | 0xFF000000u;
        for (int y = clipped.y; y < clipped.y + clipped.h; y++) {
            uint32_t *row = fb + (size_t)y * pitch_w + clipped.x;
            for (int x = 0; x < clipped.w; x++) row[x] = solid;
        }
    } else {
        for (int y = clipped.y; y < clipped.y + clipped.h; y++) {
            uint32_t *row = fb + (size_t)y * pitch_w + clipped.x;
            for (int x = 0; x < clipped.w; x++) row[x] = asdl_blend_argb(row[x], col, renderer->draw_blend);
        }
    }
    return 0;
}

int SDL_RenderFillRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count) {
    if (!rects || count <= 0) return 0;
    for (int i = 0; i < count; i++) {
        if (SDL_RenderFillRect(renderer, &rects[i]) < 0) return -1;
    }
    return 0;
}

int SDL_RenderDrawRect(SDL_Renderer *renderer, const SDL_Rect *rect) {
    if (!renderer || !renderer->window || !renderer->window->fb)
        return SDL_SetError("Invalid renderer");
    SDL_Rect r = rect ? *rect : (SDL_Rect){
        0, 0,
        renderer->logical_w > 0 ? renderer->logical_w : (int)renderer->window->w,
        renderer->logical_h > 0 ? renderer->logical_h : (int)renderer->window->h
    };
    if (r.w <= 0 || r.h <= 0) return 0;
    SDL_Rect top    = { r.x, r.y, r.w, 1 };
    SDL_Rect bottom = { r.x, r.y + r.h - 1, r.w, 1 };
    SDL_Rect left   = { r.x, r.y, 1, r.h };
    SDL_Rect right  = { r.x + r.w - 1, r.y, 1, r.h };
    SDL_RenderFillRect(renderer, &top);
    if (r.h > 1) SDL_RenderFillRect(renderer, &bottom);
    SDL_RenderFillRect(renderer, &left);
    if (r.w > 1) SDL_RenderFillRect(renderer, &right);
    return 0;
}

int SDL_RenderDrawRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count) {
    if (!rects || count <= 0) return 0;
    for (int i = 0; i < count; i++) {
        if (SDL_RenderDrawRect(renderer, &rects[i]) < 0) return -1;
    }
    return 0;
}

int SDL_RenderCopyEx(SDL_Renderer *renderer, SDL_Texture *texture,
                     const SDL_Rect *srcrect, const SDL_Rect *dstrect,
                     const double angle, const SDL_Point *center,
                     const SDL_RendererFlip flip) {
    (void)angle;
    (void)center;
    if (!renderer || !renderer->window || !renderer->window->fb || !texture || !texture->argb)
        return SDL_SetError("Invalid renderer or texture");

    SDL_Rect sr = { 0, 0, texture->w, texture->h };
    if (srcrect) {
        SDL_Rect full = sr;
        if (!SDL_IntersectRect(&full, srcrect, &sr)) return 0;
    }

    SDL_Rect dr;
    if (dstrect) {
        dr = *dstrect;
    } else {
        dr.x = 0; dr.y = 0;
        dr.w = (renderer->logical_w > 0) ? renderer->logical_w : (int)renderer->window->w;
        dr.h = (renderer->logical_h > 0) ? renderer->logical_h : (int)renderer->window->h;
    }
    if (sr.w <= 0 || sr.h <= 0 || dr.w <= 0 || dr.h <= 0) return 0;

    SDL_Rect mapped;
    asdl_map_rect(renderer, &dr, &mapped);
    if (mapped.w <= 0 || mapped.h <= 0) return 0;

    SDL_Rect bounds, clipped;
    asdl_get_bounds(renderer, &bounds);
    if (!SDL_IntersectRect(&bounds, &mapped, &clipped)) return 0;

    uint32_t *fb = renderer->window->fb;
    uint32_t pitch_w = renderer->window->w;
    int fast_mod = (texture->alpha_mod == 255u && texture->color_r == 255u &&
                    texture->color_g == 255u && texture->color_b == 255u);

    if (texture->blend == SDL_BLENDMODE_NONE && fast_mod && flip == SDL_FLIP_NONE &&
        sr.w == mapped.w && sr.h == mapped.h) {
        int off_x = clipped.x - mapped.x;
        int off_y = clipped.y - mapped.y;
        for (int y = 0; y < clipped.h; y++) {
            const uint32_t *srow = texture->argb + (size_t)(sr.y + off_y + y) * (size_t)texture->w + (sr.x + off_x);
            uint32_t *drow = fb + (size_t)(clipped.y + y) * pitch_w + clipped.x;
            memcpy(drow, srow, (size_t)clipped.w * 4u);
        }
        return 0;
    }

    int *xlut = (int *)malloc((size_t)clipped.w * sizeof(int));
    if (!xlut) return SDL_SetError("Out of memory");

    for (int dx = 0; dx < clipped.w; dx++) {
        int mx = (clipped.x - mapped.x) + dx;
        int sx = (int)(((int64_t)mx * sr.w) / mapped.w);
        if (flip & SDL_FLIP_HORIZONTAL) sx = (sr.w - 1) - sx;
        xlut[dx] = sr.x + SDL_clamp(sx, 0, sr.w - 1);
    }

    for (int dy = 0; dy < clipped.h; dy++) {
        int my = (clipped.y - mapped.y) + dy;
        int sy = (int)(((int64_t)my * sr.h) / mapped.h);
        if (flip & SDL_FLIP_VERTICAL) sy = (sr.h - 1) - sy;
        sy = sr.y + SDL_clamp(sy, 0, sr.h - 1);

        const uint32_t *srow = texture->argb + (size_t)sy * (size_t)texture->w;
        uint32_t *drow = fb + (size_t)(clipped.y + dy) * pitch_w + clipped.x;

        if (texture->blend == SDL_BLENDMODE_NONE && fast_mod) {
            for (int dx = 0; dx < clipped.w; dx++) {
                drow[dx] = srow[xlut[dx]] | 0xFF000000u;
            }
        } else {
            for (int dx = 0; dx < clipped.w; dx++) {
                uint32_t sp = srow[xlut[dx]];
                if (!fast_mod) {
                    uint32_t a = (((sp >> 24) & 0xFFu) * texture->alpha_mod) / 255u;
                    uint32_t r = (((sp >> 16) & 0xFFu) * texture->color_r) / 255u;
                    uint32_t g = (((sp >> 8) & 0xFFu) * texture->color_g) / 255u;
                    uint32_t b = ((sp & 0xFFu) * texture->color_b) / 255u;
                    sp = (a << 24) | (r << 16) | (g << 8) | b;
                }
                drow[dx] = asdl_blend_argb(drow[dx], sp, texture->blend);
            }
        }
    }

    free(xlut);
    return 0;
}

int SDL_RenderCopy(SDL_Renderer *renderer, SDL_Texture *texture,
                   const SDL_Rect *srcrect, const SDL_Rect *dstrect) {
    return SDL_RenderCopyEx(renderer, texture, srcrect, dstrect, 0.0, NULL, SDL_FLIP_NONE);
}

void SDL_RenderPresent(SDL_Renderer *renderer) {
    asdl_audio_pump();
    if (!renderer || !renderer->window || renderer->window->fd < 0) return;
    SDL_Window *win = renderer->window;
    arctian_gfx_present(win->fd, 0, 0, (int32_t)win->w, (int32_t)win->h);
}

int SDL_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture) {
    (void)renderer;
    (void)texture;
    return 0;
}

/* ---- Textures ---- */
SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, Uint32 format, int access, int w, int h) {
    if (!renderer || w <= 0 || h <= 0) {
        SDL_SetError("Invalid texture parameters");
        return NULL;
    }
    SDL_Texture *tex = (SDL_Texture *)calloc(1, sizeof(SDL_Texture));
    if (!tex) {
        SDL_SetError("Out of memory");
        return NULL;
    }
    tex->argb = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!tex->argb) {
        free(tex);
        SDL_SetError("Out of memory");
        return NULL;
    }
    tex->renderer = renderer;
    tex->format = format;
    tex->access = access;
    tex->w = w;
    tex->h = h;
    tex->blend = SDL_BLENDMODE_NONE;
    tex->alpha_mod = 255u;
    tex->color_r = 255u;
    tex->color_g = 255u;
    tex->color_b = 255u;
    return tex;
}

SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *renderer, SDL_Surface *surface) {
    if (!renderer || !surface || !surface->format) {
        SDL_SetError("Invalid surface or renderer");
        return NULL;
    }
    SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STATIC, surface->w, surface->h);
    if (!tex) return NULL;
    int sbpp = surface->format->BytesPerPixel;
    for (int y = 0; y < surface->h; y++) {
        const uint8_t *srow = (const uint8_t *)surface->pixels + (size_t)y * (size_t)surface->pitch;
        (void)sbpp;
        asdl_convert_row_to_argb(surface->format->format, srow, tex->argb + (size_t)y * (size_t)tex->w, tex->w);
    }
    return tex;
}

int SDL_QueryTexture(SDL_Texture *texture, Uint32 *format, int *access, int *w, int *h) {
    if (!texture) return SDL_SetError("Invalid texture");
    if (format) *format = texture->format;
    if (access) *access = texture->access;
    if (w) *w = texture->w;
    if (h) *h = texture->h;
    return 0;
}

int SDL_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch) {
    if (!texture || !texture->argb || !pixels || pitch <= 0)
        return SDL_SetError("Invalid texture update");

    SDL_Rect r = { 0, 0, texture->w, texture->h };
    if (rect) {
        SDL_Rect full = r;
        if (!SDL_IntersectRect(&full, rect, &r)) return 0;
    }

    const uint8_t *src = (const uint8_t *)pixels;
    for (int y = 0; y < r.h; y++) {
        uint32_t *dst = texture->argb + (size_t)(r.y + y) * (size_t)texture->w + r.x;
        asdl_convert_row_to_argb(texture->format, src + (size_t)y * (size_t)pitch, dst, r.w);
    }
    return 0;
}

int SDL_LockTexture(SDL_Texture *texture, const SDL_Rect *rect, void **pixels, int *pitch) {
    if (!texture || !pixels || !pitch) return SDL_SetError("Invalid texture lock");
    SDL_Rect r = { 0, 0, texture->w, texture->h };
    if (rect) {
        SDL_Rect full = r;
        if (!SDL_IntersectRect(&full, rect, &r)) return SDL_SetError("Empty lock rect");
    }
    texture->lock_rect = r;
    texture->locked = 1;
    if (texture->format == SDL_PIXELFORMAT_ARGB8888) {
        *pixels = texture->argb + (size_t)r.y * (size_t)texture->w + r.x;
        *pitch = texture->w * 4;
        return 0;
    }
    int bpp = SDL_BYTESPERPIXEL(texture->format);
    int lp = r.w * bpp;
    free(texture->lock_buf);
    texture->lock_buf = calloc((size_t)r.h, (size_t)lp);
    if (!texture->lock_buf) {
        texture->locked = 0;
        return SDL_SetError("Out of memory");
    }
    *pixels = texture->lock_buf;
    *pitch = lp;
    return 0;
}

void SDL_UnlockTexture(SDL_Texture *texture) {
    if (!texture || !texture->locked) return;
    if (texture->lock_buf) {
        int bpp = SDL_BYTESPERPIXEL(texture->format);
        SDL_UpdateTexture(texture, &texture->lock_rect, texture->lock_buf, texture->lock_rect.w * bpp);
        free(texture->lock_buf);
        texture->lock_buf = NULL;
    }
    texture->locked = 0;
}

int SDL_SetTextureBlendMode(SDL_Texture *texture, SDL_BlendMode blendMode) {
    if (!texture) return SDL_SetError("Invalid texture");
    texture->blend = blendMode;
    return 0;
}

int SDL_GetTextureBlendMode(SDL_Texture *texture, SDL_BlendMode *blendMode) {
    if (!texture || !blendMode) return SDL_SetError("Invalid argument");
    *blendMode = texture->blend;
    return 0;
}

int SDL_SetTextureAlphaMod(SDL_Texture *texture, Uint8 alpha) {
    if (!texture) return SDL_SetError("Invalid texture");
    texture->alpha_mod = alpha;
    return 0;
}

int SDL_SetTextureColorMod(SDL_Texture *texture, Uint8 r, Uint8 g, Uint8 b) {
    if (!texture) return SDL_SetError("Invalid texture");
    texture->color_r = r;
    texture->color_g = g;
    texture->color_b = b;
    return 0;
}

void SDL_DestroyTexture(SDL_Texture *texture) {
    if (!texture) return;
    free(texture->lock_buf);
    free(texture->argb);
    free(texture);
}

/* ---- Key Translation & Event Queue ---- */
static void asdl_translate_key(uint32_t k, SDL_Scancode *sc_out, SDL_Keycode *sym_out) {
    SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
    SDL_Keycode sym = SDLK_UNKNOWN;

    switch (k) {
        case 2u:   sc = SDL_SCANCODE_HOME;      sym = SDLK_HOME; break;
        case 3u:   sc = SDL_SCANCODE_END;       sym = SDLK_END; break;
        case 8u:   sc = SDL_SCANCODE_BACKSPACE; sym = SDLK_BACKSPACE; break;
        case 9u:   sc = SDL_SCANCODE_TAB;       sym = SDLK_TAB; break;
        case 10u:
        case 13u:  sc = SDL_SCANCODE_RETURN;    sym = SDLK_RETURN; break;
        case 17u:  sc = SDL_SCANCODE_UP;        sym = SDLK_UP; break;
        case 18u:  sc = SDL_SCANCODE_DOWN;      sym = SDLK_DOWN; break;
        case 19u:  sc = SDL_SCANCODE_RIGHT;     sym = SDLK_RIGHT; break;
        case 20u:  sc = SDL_SCANCODE_LEFT;      sym = SDLK_LEFT; break;
        case 27u:  sc = SDL_SCANCODE_ESCAPE;    sym = SDLK_ESCAPE; break;
        case 127u: sc = SDL_SCANCODE_DELETE;    sym = SDLK_DELETE; break;
        case ' ':  sc = SDL_SCANCODE_SPACE;     sym = SDLK_SPACE; break;
        case '0':  sc = SDL_SCANCODE_0;         sym = '0'; break;
        case '-':  sc = SDL_SCANCODE_MINUS;     sym = '-'; break;
        case '_':  sc = SDL_SCANCODE_MINUS;     sym = '_'; break;
        case '=':  sc = SDL_SCANCODE_EQUALS;    sym = '='; break;
        case '+':  sc = SDL_SCANCODE_EQUALS;    sym = '+'; break;
        case '[':  sc = SDL_SCANCODE_LEFTBRACKET;  sym = '['; break;
        case '{':  sc = SDL_SCANCODE_LEFTBRACKET;  sym = '{'; break;
        case ']':  sc = SDL_SCANCODE_RIGHTBRACKET; sym = ']'; break;
        case '}':  sc = SDL_SCANCODE_RIGHTBRACKET; sym = '}'; break;
        case '\\': sc = SDL_SCANCODE_BACKSLASH;    sym = '\\'; break;
        case '|':  sc = SDL_SCANCODE_BACKSLASH;    sym = '|'; break;
        case ';':  sc = SDL_SCANCODE_SEMICOLON;    sym = ';'; break;
        case ':':  sc = SDL_SCANCODE_SEMICOLON;    sym = ':'; break;
        case '\'': sc = SDL_SCANCODE_APOSTROPHE;   sym = '\''; break;
        case '"':  sc = SDL_SCANCODE_APOSTROPHE;   sym = '"'; break;
        case '`':  sc = SDL_SCANCODE_GRAVE;        sym = '`'; break;
        case '~':  sc = SDL_SCANCODE_GRAVE;        sym = '~'; break;
        case ',':  sc = SDL_SCANCODE_COMMA;        sym = ','; break;
        case '<':  sc = SDL_SCANCODE_COMMA;        sym = '<'; break;
        case '.':  sc = SDL_SCANCODE_PERIOD;       sym = '.'; break;
        case '>':  sc = SDL_SCANCODE_PERIOD;       sym = '>'; break;
        case '/':  sc = SDL_SCANCODE_SLASH;        sym = '/'; break;
        case '?':  sc = SDL_SCANCODE_SLASH;        sym = '?'; break;
        case '!':  sc = SDL_SCANCODE_1;            sym = '!'; break;
        case '@':  sc = SDL_SCANCODE_2;            sym = '@'; break;
        case '#':  sc = SDL_SCANCODE_3;            sym = '#'; break;
        case '$':  sc = SDL_SCANCODE_4;            sym = '$'; break;
        case '%':  sc = SDL_SCANCODE_5;            sym = '%'; break;
        case '^':  sc = SDL_SCANCODE_6;            sym = '^'; break;
        case '&':  sc = SDL_SCANCODE_7;            sym = '&'; break;
        case '*':  sc = SDL_SCANCODE_8;            sym = '*'; break;
        case '(':  sc = SDL_SCANCODE_9;            sym = '('; break;
        case ')':  sc = SDL_SCANCODE_0;            sym = ')'; break;
        default:
            if (k >= 'a' && k <= 'z') {
                sc = (SDL_Scancode)(SDL_SCANCODE_A + (k - 'a'));
                sym = (SDL_Keycode)k;
            } else if (k >= 'A' && k <= 'Z') {
                sc = (SDL_Scancode)(SDL_SCANCODE_A + (k - 'A'));
                sym = (SDL_Keycode)(k - 'A' + 'a');
            } else if (k >= '1' && k <= '9') {
                sc = (SDL_Scancode)(SDL_SCANCODE_1 + (k - '1'));
                sym = (SDL_Keycode)k;
            } else if (k >= 0x20u && k <= 0x7Eu) {
                sym = (SDL_Keycode)k;
            }
            break;
    }

    *sc_out = sc;
    *sym_out = sym;
}

static Uint16 asdl_mods_to_sdl(uint32_t mods) {
    Uint16 m = KMOD_NONE;
    if (mods & ARCTIAN_MOD_SHIFT) m |= KMOD_LSHIFT;
    if (mods & ARCTIAN_MOD_CTRL)  m |= KMOD_LCTRL;
    if (mods & ARCTIAN_MOD_ALT)   m |= KMOD_LALT;
    return m;
}

static void asdl_update_mods(uint32_t mods) {
    s_sdl.modstate = (SDL_Keymod)asdl_mods_to_sdl(mods);
    s_sdl.keystate[SDL_SCANCODE_LSHIFT] = (mods & ARCTIAN_MOD_SHIFT) ? 1u : 0u;
    s_sdl.keystate[SDL_SCANCODE_LCTRL]  = (mods & ARCTIAN_MOD_CTRL)  ? 1u : 0u;
    s_sdl.keystate[SDL_SCANCODE_LALT]   = (mods & ARCTIAN_MOD_ALT)   ? 1u : 0u;
}

static Uint32 asdl_btn_mask_from_arctian(int32_t amask) {
    Uint32 m = 0;
    if (amask & 1) m |= SDL_BUTTON_LMASK;
    if (amask & 2) m |= SDL_BUTTON_RMASK;
    if (amask & 4) m |= SDL_BUTTON_MMASK;
    return m;
}

static Uint8 asdl_btn_from_arctian(int32_t abtn) {
    switch (abtn) {
        case 1: return SDL_BUTTON_LEFT;
        case 2: return SDL_BUTTON_RIGHT;
        case 3: return SDL_BUTTON_MIDDLE;
        default: return 0;
    }
}

static int asdl_encode_utf8(uint32_t cp, char out[8]) {
    if (cp == 0 || cp > 0x10FFFFu) return 0;
    if (cp < 0x80u) {
        out[0] = (char)cp; out[1] = '\0'; return 1;
    } else if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        out[2] = '\0'; return 2;
    } else if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        out[3] = '\0'; return 3;
    } else {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        out[4] = '\0'; return 4;
    }
}

static int asdl_q_push(const SDL_Event *ev) {
    if (s_sdl.ev_cnt >= ASDL_EVQ_CAP) return -1;
    s_sdl.evq[s_sdl.ev_wr] = *ev;
    s_sdl.ev_wr = (s_sdl.ev_wr + 1u) % ASDL_EVQ_CAP;
    s_sdl.ev_cnt++;
    return 0;
}

static void asdl_apply_event_state(const SDL_Event *ev) {
    if (ev->type == SDL_KEYDOWN) {
        if (ev->key.keysym.scancode > 0 && ev->key.keysym.scancode < SDL_NUM_SCANCODES)
            s_sdl.keystate[ev->key.keysym.scancode] = 1u;
    } else if (ev->type == SDL_KEYUP) {
        if (ev->key.keysym.scancode > 0 && ev->key.keysym.scancode < SDL_NUM_SCANCODES)
            s_sdl.keystate[ev->key.keysym.scancode] = 0u;
    }
}

void SDL_PumpEvents(void) {
    asdl_audio_pump();
    Uint32 ts = SDL_GetTicks();

    for (int wi = 0; wi < ASDL_MAX_WINDOWS; wi++) {
        SDL_Window *win = s_sdl.windows[wi];
        if (!win || win->fd < 0) continue;

        for (int n = 0; n < 128; n++) {
            arctian_gfx_event_t aev;
            memset(&aev, 0, sizeof(aev));
            int rc = arctian_gfx_poll(win->fd, &aev, 0);
            if (rc <= 0 || aev.type == ARCTIAN_EV_NONE) break;

            SDL_Event sev;
            memset(&sev, 0, sizeof(sev));

            switch (aev.type) {
                case ARCTIAN_EV_CLOSE:
                    sev.type = SDL_WINDOWEVENT;
                    sev.window.timestamp = ts;
                    sev.window.windowID = win->id;
                    sev.window.event = SDL_WINDOWEVENT_CLOSE;
                    asdl_q_push(&sev);

                    memset(&sev, 0, sizeof(sev));
                    sev.type = SDL_QUIT;
                    sev.quit.timestamp = ts;
                    asdl_q_push(&sev);
                    break;

                case ARCTIAN_EV_RESIZE:
                    if (aev.x > 0 && aev.y > 0) {
                        asdl_resize_win_fb(win, (uint32_t)aev.x, (uint32_t)aev.y);
                        sev.type = SDL_WINDOWEVENT;
                        sev.window.timestamp = ts;
                        sev.window.windowID = win->id;
                        sev.window.event = SDL_WINDOWEVENT_RESIZED;
                        sev.window.data1 = (Sint32)win->w;
                        sev.window.data2 = (Sint32)win->h;
                        asdl_q_push(&sev);
                        sev.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
                        asdl_q_push(&sev);
                    }
                    break;

                case ARCTIAN_EV_KEY_DOWN:
                case ARCTIAN_EV_KEY_UP: {
                    int down = (aev.type == ARCTIAN_EV_KEY_DOWN);
                    asdl_update_mods(aev.mods);
                    SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
                    SDL_Keycode sym = SDLK_UNKNOWN;
                    asdl_translate_key(aev.key, &sc, &sym);

                    sev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
                    sev.key.timestamp = ts;
                    sev.key.windowID = win->id;
                    sev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
                    sev.key.keysym.scancode = sc;
                    sev.key.keysym.sym = sym;
                    sev.key.keysym.mod = asdl_mods_to_sdl(aev.mods);
                    asdl_q_push(&sev);

                    if (down && s_sdl.text_input && aev.cp >= 0x20u && aev.cp != 127u) {
                        SDL_Event tev;
                        memset(&tev, 0, sizeof(tev));
                        char u8[8];
                        if (asdl_encode_utf8(aev.cp, u8) > 0) {
                            tev.type = SDL_TEXTINPUT;
                            tev.text.timestamp = ts;
                            tev.text.windowID = win->id;
                            snprintf(tev.text.text, sizeof(tev.text.text), "%s", u8);
                            asdl_q_push(&tev);
                        }
                    }
                    break;
                }

                case ARCTIAN_EV_MOUSE_MOVE: {
                    asdl_update_mods(aev.mods);
                    s_sdl.mouse_btns = asdl_btn_mask_from_arctian(aev.delta);
                    int grabbed = (win->gfx_flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB) != 0;
                    Sint32 xrel = 0, yrel = 0;

                    if (grabbed || s_sdl.rel_mouse) {
                        xrel = aev.x;
                        yrel = aev.y;
                        s_sdl.rel_dx += xrel;
                        s_sdl.rel_dy += yrel;
                        s_sdl.mouse_x = (int)(win->w / 2u);
                        s_sdl.mouse_y = (int)(win->h / 2u);
                    } else {
                        if (s_sdl.mouse_seen) {
                            xrel = aev.x - s_sdl.mouse_x;
                            yrel = aev.y - s_sdl.mouse_y;
                        }
                        s_sdl.mouse_x = aev.x;
                        s_sdl.mouse_y = aev.y;
                        s_sdl.rel_dx += xrel;
                        s_sdl.rel_dy += yrel;
                        s_sdl.mouse_seen = 1;
                    }

                    sev.type = SDL_MOUSEMOTION;
                    sev.motion.timestamp = ts;
                    sev.motion.windowID = win->id;
                    sev.motion.state = s_sdl.mouse_btns;
                    sev.motion.x = s_sdl.mouse_x;
                    sev.motion.y = s_sdl.mouse_y;
                    sev.motion.xrel = xrel;
                    sev.motion.yrel = yrel;
                    asdl_q_push(&sev);
                    break;
                }

                case ARCTIAN_EV_MOUSE_DOWN:
                case ARCTIAN_EV_MOUSE_UP: {
                    int down = (aev.type == ARCTIAN_EV_MOUSE_DOWN);
                    asdl_update_mods(aev.mods);
                    Uint8 btn = asdl_btn_from_arctian(aev.delta);
                    if (btn == 0) break;
                    if (down) s_sdl.mouse_btns |= SDL_BUTTON(btn);
                    else      s_sdl.mouse_btns &= ~SDL_BUTTON(btn);

                    if (!(win->gfx_flags & ARCTIAN_GFX_FLAG_MOUSE_GRAB)) {
                        s_sdl.mouse_x = aev.x;
                        s_sdl.mouse_y = aev.y;
                        s_sdl.mouse_seen = 1;
                    }

                    sev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
                    sev.button.timestamp = ts;
                    sev.button.windowID = win->id;
                    sev.button.button = btn;
                    sev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
                    sev.button.clicks = 1;
                    sev.button.x = s_sdl.mouse_x;
                    sev.button.y = s_sdl.mouse_y;
                    asdl_q_push(&sev);
                    break;
                }

                case ARCTIAN_EV_MOUSE_WHEEL:
                    asdl_update_mods(aev.mods);
                    sev.type = SDL_MOUSEWHEEL;
                    sev.wheel.timestamp = ts;
                    sev.wheel.windowID = win->id;
                    sev.wheel.y = aev.delta;
                    sev.wheel.preciseY = (float)aev.delta;
                    asdl_q_push(&sev);
                    break;

                default:
                    break;
            }
        }
    }
}

int SDL_PollEvent(SDL_Event *event) {
    if (s_sdl.ev_cnt == 0) {
        SDL_PumpEvents();
    }
    if (s_sdl.ev_cnt == 0) return 0;
    SDL_Event ev = s_sdl.evq[s_sdl.ev_rd];
    s_sdl.ev_rd = (s_sdl.ev_rd + 1u) % ASDL_EVQ_CAP;
    s_sdl.ev_cnt--;
    asdl_apply_event_state(&ev);
    if (event) *event = ev;
    return 1;
}

int SDL_WaitEvent(SDL_Event *event) {
    return SDL_WaitEventTimeout(event, -1);
}

int SDL_WaitEventTimeout(SDL_Event *event, int timeout) {
    Uint64 deadline = (timeout > 0) ? (SDL_GetTicks64() + (Uint64)timeout) : 0ull;
    for (;;) {
        if (SDL_PollEvent(event)) return 1;
        if (timeout == 0) return 0;
        if (timeout > 0 && SDL_GetTicks64() >= deadline) return 0;
        SDL_Delay(2);
    }
}

int SDL_PushEvent(SDL_Event *event) {
    if (!event) return -1;
    if (event->common.timestamp == 0) event->common.timestamp = SDL_GetTicks();
    return (asdl_q_push(event) == 0) ? 1 : 0;
}

int SDL_PeepEvents(SDL_Event *events, int numevents, SDL_eventaction action,
                   Uint32 minType, Uint32 maxType) {
    if (!events || numevents <= 0) return 0;
    if (action == SDL_ADDEVENT) {
        int added = 0;
        for (int i = 0; i < numevents; i++) {
            if (asdl_q_push(&events[i]) == 0) added++;
        }
        return added;
    }

    int matched = 0;
    uint32_t keep = 0;
    uint32_t total = s_sdl.ev_cnt;
    for (uint32_t i = 0; i < total; i++) {
        uint32_t idx = (s_sdl.ev_rd + i) % ASDL_EVQ_CAP;
        SDL_Event ev = s_sdl.evq[idx];
        if (matched < numevents && ev.type >= minType && ev.type <= maxType) {
            events[matched++] = ev;
            if (action == SDL_GETEVENT) {
                asdl_apply_event_state(&ev);
                continue;
            }
        }
        if (action == SDL_GETEVENT) {
            uint32_t widx = (s_sdl.ev_rd + keep) % ASDL_EVQ_CAP;
            s_sdl.evq[widx] = ev;
            keep++;
        }
    }
    if (action == SDL_GETEVENT) {
        s_sdl.ev_cnt = keep;
        s_sdl.ev_wr = (s_sdl.ev_rd + keep) % ASDL_EVQ_CAP;
    }
    return matched;
}

void SDL_FlushEvent(Uint32 type) {
    SDL_FlushEvents(type, type);
}

void SDL_FlushEvents(Uint32 minType, Uint32 maxType) {
    uint32_t keep = 0;
    for (uint32_t i = 0; i < s_sdl.ev_cnt; i++) {
        uint32_t idx = (s_sdl.ev_rd + i) % ASDL_EVQ_CAP;
        SDL_Event ev = s_sdl.evq[idx];
        if (ev.type >= minType && ev.type <= maxType) continue;
        s_sdl.evq[(s_sdl.ev_rd + keep) % ASDL_EVQ_CAP] = ev;
        keep++;
    }
    s_sdl.ev_cnt = keep;
    s_sdl.ev_wr = (s_sdl.ev_rd + keep) % ASDL_EVQ_CAP;
}

const Uint8 *SDL_GetKeyboardState(int *numkeys) {
    if (numkeys) *numkeys = SDL_NUM_SCANCODES;
    return s_sdl.keystate;
}

SDL_Keymod SDL_GetModState(void) {
    return s_sdl.modstate;
}

void SDL_SetModState(SDL_Keymod modstate) {
    s_sdl.modstate = modstate;
}

SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode scancode) {
    if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z)
        return (SDL_Keycode)('a' + (scancode - SDL_SCANCODE_A));
    if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_9)
        return (SDL_Keycode)('1' + (scancode - SDL_SCANCODE_1));
    switch (scancode) {
        case SDL_SCANCODE_0: return '0';
        case SDL_SCANCODE_RETURN: return SDLK_RETURN;
        case SDL_SCANCODE_ESCAPE: return SDLK_ESCAPE;
        case SDL_SCANCODE_BACKSPACE: return SDLK_BACKSPACE;
        case SDL_SCANCODE_TAB: return SDLK_TAB;
        case SDL_SCANCODE_SPACE: return SDLK_SPACE;
        case SDL_SCANCODE_MINUS: return '-';
        case SDL_SCANCODE_EQUALS: return '=';
        case SDL_SCANCODE_LEFTBRACKET: return '[';
        case SDL_SCANCODE_RIGHTBRACKET: return ']';
        case SDL_SCANCODE_BACKSLASH: return '\\';
        case SDL_SCANCODE_SEMICOLON: return ';';
        case SDL_SCANCODE_APOSTROPHE: return '\'';
        case SDL_SCANCODE_GRAVE: return '`';
        case SDL_SCANCODE_COMMA: return ',';
        case SDL_SCANCODE_PERIOD: return '.';
        case SDL_SCANCODE_SLASH: return '/';
        case SDL_SCANCODE_DELETE: return SDLK_DELETE;
        default: return SDL_SCANCODE_TO_KEYCODE(scancode);
    }
}

SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode key) {
    if (key & SDLK_SCANCODE_MASK) {
        return (SDL_Scancode)(key & ~SDLK_SCANCODE_MASK);
    }
    SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
    SDL_Keycode dummy = SDLK_UNKNOWN;
    asdl_translate_key((uint32_t)key, &sc, &dummy);
    return sc;
}

const char *SDL_GetKeyName(SDL_Keycode key) {
    static char buf[16];
    if (key >= 'a' && key <= 'z') {
        buf[0] = (char)(key - 'a' + 'A');
        buf[1] = '\0';
        return buf;
    }
    if (key >= 0x21 && key <= 0x7E) {
        buf[0] = (char)key;
        buf[1] = '\0';
        return buf;
    }
    switch (key) {
        case SDLK_RETURN:    return "Return";
        case SDLK_ESCAPE:    return "Escape";
        case SDLK_BACKSPACE: return "Backspace";
        case SDLK_TAB:       return "Tab";
        case SDLK_SPACE:     return "Space";
        case SDLK_DELETE:    return "Delete";
        case SDLK_UP:        return "Up";
        case SDLK_DOWN:      return "Down";
        case SDLK_LEFT:      return "Left";
        case SDLK_RIGHT:     return "Right";
        case SDLK_HOME:      return "Home";
        case SDLK_END:       return "End";
        default:             return "";
    }
}

void SDL_StartTextInput(void) { s_sdl.text_input = 1; }
void SDL_StopTextInput(void)  { s_sdl.text_input = 0; }
SDL_bool SDL_IsTextInputActive(void) { return s_sdl.text_input ? SDL_TRUE : SDL_FALSE; }

Uint32 SDL_GetMouseState(int *x, int *y) {
    if (x) *x = s_sdl.mouse_x;
    if (y) *y = s_sdl.mouse_y;
    return s_sdl.mouse_btns;
}

Uint32 SDL_GetRelativeMouseState(int *x, int *y) {
    if (x) *x = s_sdl.rel_dx;
    if (y) *y = s_sdl.rel_dy;
    s_sdl.rel_dx = 0;
    s_sdl.rel_dy = 0;
    return s_sdl.mouse_btns;
}

int SDL_SetRelativeMouseMode(SDL_bool enabled) {
    SDL_Window *win = asdl_primary_window();
    if (!win || win->fd < 0) return SDL_SetError("No active window");

    s_sdl.rel_mouse = enabled ? 1 : 0;
    s_sdl.rel_dx = 0;
    s_sdl.rel_dy = 0;
    SDL_SetWindowGrab(win, enabled);
    return 0;
}

SDL_bool SDL_GetRelativeMouseMode(void) {
    return s_sdl.rel_mouse ? SDL_TRUE : SDL_FALSE;
}

void SDL_WarpMouseInWindow(SDL_Window *window, int x, int y) {
    (void)window;
    s_sdl.mouse_x = x;
    s_sdl.mouse_y = y;
}

int SDL_ShowCursor(int toggle) {
    int prev = s_sdl.cursor_shown;
    if (toggle == SDL_ENABLE) s_sdl.cursor_shown = 1;
    else if (toggle == SDL_DISABLE) s_sdl.cursor_shown = 0;
    return prev;
}

/* ---- Clipboard ---- */
int SDL_SetClipboardText(const char *text) {
    if (!text) return SDL_SetError("NULL text");
    return (arctian_clip_set(text, strlen(text)) == 0) ? 0 : SDL_SetError("arctian_clip_set failed");
}

char *SDL_GetClipboardText(void) {
    char *buf = (char *)malloc(4096);
    if (!buf) return NULL;
    int n = arctian_clip_get(buf, 4096);
    if (n < 0) {
        buf[0] = '\0';
    }
    return buf;
}

SDL_bool SDL_HasClipboardText(void) {
    char buf[16];
    int n = arctian_clip_get(buf, sizeof(buf));
    return (n > 0) ? SDL_TRUE : SDL_FALSE;
}

/* ---- Audio (/dev/dsp OSS backend) ---- */
static void asdl_audio_drain_ring(void) {
    asdl_audio_t *au = &s_sdl.audio;
    if (!au->open || au->paused || au->dsp_fd < 0 || au->ring_cnt == 0) return;

    while (au->ring_cnt > 0) {
        uint32_t contig = au->ring_cap - au->ring_rd;
        if (contig > au->ring_cnt) contig = au->ring_cnt;
        ssize_t wr = write(au->dsp_fd, au->ring + au->ring_rd, contig);
        if (wr > 0) {
            au->ring_rd = (au->ring_rd + (uint32_t)wr) % au->ring_cap;
            au->ring_cnt -= (uint32_t)wr;
            if ((uint32_t)wr < contig) break;
        } else {
            break;
        }
    }
}

static void asdl_audio_push_ring(const uint8_t *data, uint32_t len) {
    asdl_audio_t *au = &s_sdl.audio;
    if (!au->ring || len == 0) return;
    uint32_t free_sp = au->ring_cap - au->ring_cnt;
    if (len > free_sp) len = free_sp;
    uint32_t first = au->ring_cap - au->ring_wr;
    if (first > len) first = len;
    memcpy(au->ring + au->ring_wr, data, first);
    if (len > first) {
        memcpy(au->ring, data + first, len - first);
    }
    au->ring_wr = (au->ring_wr + len) % au->ring_cap;
    au->ring_cnt += len;
}

static void asdl_audio_pump(void) {
    asdl_audio_t *au = &s_sdl.audio;
    if (!au->open || au->paused) return;
    asdl_audio_drain_ring();
    if (!au->callback || !au->cb_tmp || au->cb_tmp_sz == 0) return;

    uint32_t target = au->cb_tmp_sz * 2u;
    if (target > au->ring_cap / 2u) target = au->ring_cap / 2u;
    uint32_t queued = SDL_GetQueuedAudioSize(1);
    while (queued < target && (au->ring_cap - au->ring_cnt) >= au->cb_tmp_sz) {
        memset(au->cb_tmp, 0, au->cb_tmp_sz);
        au->callback(au->userdata, au->cb_tmp, (int)au->cb_tmp_sz);
        SDL_QueueAudio(1, au->cb_tmp, au->cb_tmp_sz);
        queued += au->cb_tmp_sz;
    }
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char *device, int iscapture,
                                      const SDL_AudioSpec *desired,
                                      SDL_AudioSpec *obtained,
                                      int allowed_changes) {
    (void)device;
    if (iscapture || !desired) {
        SDL_SetError("Audio capture not supported or invalid spec");
        return 0;
    }
    if (s_sdl.audio.open) {
        SDL_CloseAudioDevice(1);
    }

    asdl_audio_t *au = &s_sdl.audio;
    memset(au, 0, sizeof(*au));
    au->dsp_fd = -1;
    au->paused = 1;
    au->freq = (desired->freq > 0) ? desired->freq : 44100;
    au->channels = (desired->channels >= 2) ? 2 : 1;
    au->samples = (desired->samples > 0) ? desired->samples : 1024;
    au->req_format = desired->format ? desired->format : AUDIO_S16LSB;
    au->hw_format = (au->req_format == AUDIO_U8) ? AUDIO_U8 : AUDIO_S16LSB;
    au->callback = desired->callback;
    au->userdata = desired->userdata;

    au->ring_cap = ASDL_AUDIO_RING;
    au->ring = (uint8_t *)malloc(au->ring_cap);
    if (!au->ring) {
        SDL_SetError("Out of memory");
        return 0;
    }

    int fd = open("/dev/dsp", O_WRONLY | O_NONBLOCK);
    if (fd >= 0) {
        int fmt = (au->hw_format == AUDIO_U8) ? ASDL_OSS_AFMT_U8 : ASDL_OSS_AFMT_S16_LE;
        int ch = (int)au->channels;
        int spd = au->freq;
        if (ioctl(fd, (int)ASDL_OSS_SNDCTL_DSP_SETFMT, &fmt) == 0) {
            au->hw_format = (fmt == ASDL_OSS_AFMT_U8) ? AUDIO_U8 : AUDIO_S16LSB;
        }
        if (ioctl(fd, (int)ASDL_OSS_SNDCTL_DSP_CHANNELS, &ch) == 0 && (allowed_changes & SDL_AUDIO_ALLOW_CHANNELS_CHANGE)) {
            au->channels = (Uint8)ch;
        }
        if (ioctl(fd, (int)ASDL_OSS_SNDCTL_DSP_SPEED, &spd) == 0 && (allowed_changes & SDL_AUDIO_ALLOW_FREQUENCY_CHANGE)) {
            au->freq = spd;
        }
        au->dsp_fd = fd;
    }

    if (allowed_changes & SDL_AUDIO_ALLOW_FORMAT_CHANGE) {
        au->req_format = au->hw_format;
    }

    Uint32 bps = (SDL_AUDIO_BITSIZE(au->req_format) / 8u) * (Uint32)au->channels;
    Uint32 buf_sz = (Uint32)au->samples * (bps ? bps : 2u);
    if (au->callback) {
        au->cb_tmp = (uint8_t *)malloc(buf_sz);
        au->cb_tmp_sz = au->cb_tmp ? buf_sz : 0u;
    }

    if (obtained) {
        *obtained = *desired;
        obtained->freq = au->freq;
        obtained->format = au->req_format;
        obtained->channels = au->channels;
        obtained->samples = au->samples;
        obtained->silence = (au->req_format == AUDIO_U8) ? 0x80u : 0x00u;
        obtained->size = buf_sz;
    }

    au->open = 1;
    return 1u;
}

void SDL_CloseAudioDevice(SDL_AudioDeviceID dev) {
    if (dev != 1u || !s_sdl.audio.open) return;
    asdl_audio_t *au = &s_sdl.audio;
    if (au->dsp_fd >= 0) {
        close(au->dsp_fd);
        au->dsp_fd = -1;
    }
    free(au->ring);
    free(au->cb_tmp);
    memset(au, 0, sizeof(*au));
    au->dsp_fd = -1;
}

void SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on) {
    if (dev != 1u || !s_sdl.audio.open) return;
    s_sdl.audio.paused = pause_on ? 1 : 0;
    if (!s_sdl.audio.paused) {
        asdl_audio_pump();
    }
}

void SDL_LockAudioDevice(SDL_AudioDeviceID dev) { (void)dev; }
void SDL_UnlockAudioDevice(SDL_AudioDeviceID dev) { (void)dev; }

int SDL_QueueAudio(SDL_AudioDeviceID dev, const void *data, Uint32 len) {
    if (dev != 1u || !s_sdl.audio.open) return SDL_SetError("Invalid audio device");
    if (!data || len == 0) return 0;
    asdl_audio_t *au = &s_sdl.audio;
    if (au->dsp_fd < 0) return 0; /* graceful no-op when /dev/dsp is unavailable */

    const uint8_t *src = (const uint8_t *)data;
    if (au->req_format == AUDIO_F32LSB && au->hw_format == AUDIO_S16LSB) {
        uint32_t nsamp = len / 4u;
        int16_t conv[1024];
        const float *fsrc = (const float *)data;
        uint32_t pos = 0;
        while (pos < nsamp) {
            uint32_t ch = nsamp - pos;
            if (ch > 1024u) ch = 1024u;
            for (uint32_t i = 0; i < ch; i++) {
                float v = fsrc[pos + i];
                if (v > 1.0f) v = 1.0f;
                if (v < -1.0f) v = -1.0f;
                conv[i] = (int16_t)(v * 32767.0f);
            }
            asdl_audio_push_ring((const uint8_t *)conv, ch * 2u);
            pos += ch;
        }
    } else {
        asdl_audio_push_ring(src, len);
    }

    if (!au->paused) {
        asdl_audio_drain_ring();
    }
    return 0;
}

Uint32 SDL_GetQueuedAudioSize(SDL_AudioDeviceID dev) {
    if (dev != 1u || !s_sdl.audio.open) return 0u;
    asdl_audio_t *au = &s_sdl.audio;
    if (au->dsp_fd < 0) return 0u;
    asdl_audio_drain_ring();
    int odelay = 0;
    if (ioctl(au->dsp_fd, (int)ASDL_OSS_SNDCTL_DSP_GETODELAY, &odelay) < 0 || odelay < 0) {
        odelay = 0;
    }
    return au->ring_cnt + (Uint32)odelay;
}

void SDL_ClearQueuedAudio(SDL_AudioDeviceID dev) {
    if (dev != 1u || !s_sdl.audio.open) return;
    asdl_audio_t *au = &s_sdl.audio;
    au->ring_rd = 0;
    au->ring_wr = 0;
    au->ring_cnt = 0;
    if (au->dsp_fd >= 0) {
        ioctl(au->dsp_fd, (int)ASDL_OSS_SNDCTL_DSP_RESET, 0);
    }
}

int SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained) {
    SDL_AudioDeviceID id = SDL_OpenAudioDevice(NULL, 0, desired, obtained, 0);
    return (id == 0) ? -1 : 0;
}

void SDL_CloseAudio(void) { SDL_CloseAudioDevice(1u); }
void SDL_PauseAudio(int pause_on) { SDL_PauseAudioDevice(1u, pause_on); }
void SDL_LockAudio(void) {}
void SDL_UnlockAudio(void) {}
