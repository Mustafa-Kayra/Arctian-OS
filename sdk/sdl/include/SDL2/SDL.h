#ifndef ARCTIAN_SDL2_H
#define ARCTIAN_SDL2_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Version ---- */
#define SDL_MAJOR_VERSION 2
#define SDL_MINOR_VERSION 28
#define SDL_PATCHLEVEL    0

typedef struct SDL_version {
    uint8_t major;
    uint8_t minor;
    uint8_t patch;
} SDL_version;

#define SDL_VERSION(x) do { \
    (x)->major = SDL_MAJOR_VERSION; \
    (x)->minor = SDL_MINOR_VERSION; \
    (x)->patch = SDL_PATCHLEVEL; \
} while (0)

#define SDL_COMPILEDVERSION \
    (((SDL_MAJOR_VERSION) * 1000) + ((SDL_MINOR_VERSION) * 100) + (SDL_PATCHLEVEL))

/* ---- Primitive Types ---- */
typedef int8_t   Sint8;
typedef uint8_t  Uint8;
typedef int16_t  Sint16;
typedef uint16_t Uint16;
typedef int32_t  Sint32;
typedef uint32_t Uint32;
typedef int64_t  Sint64;
typedef uint64_t Uint64;

typedef enum {
    SDL_FALSE = 0,
    SDL_TRUE  = 1
} SDL_bool;

#define SDL_arraysize(array) (sizeof(array) / sizeof((array)[0]))
#define SDL_min(x, y) (((x) < (y)) ? (x) : (y))
#define SDL_max(x, y) (((x) > (y)) ? (x) : (y))
#define SDL_clamp(x, a, b) (((x) < (a)) ? (a) : (((x) > (b)) ? (b) : (x)))
#define SDL_zero(x) memset(&(x), 0, sizeof(x))
#define SDL_zerop(x) memset((x), 0, sizeof(*(x)))

#define SDL_malloc   malloc
#define SDL_calloc   calloc
#define SDL_realloc  realloc
#define SDL_free     free
#define SDL_memcpy   memcpy
#define SDL_memmove  memmove
#define SDL_memset   memset
#define SDL_memcmp   memcmp
#define SDL_strlen   strlen
#define SDL_strcmp   strcmp
#define SDL_strncmp  strncmp
#define SDL_snprintf snprintf
#define SDL_vsnprintf vsnprintf

#define SDL_MUSTLOCK(S) (0)
#define SDL_MAIN_HANDLED 1

/* ---- Init Flags ---- */
#define SDL_INIT_TIMER          0x00000001u
#define SDL_INIT_AUDIO          0x00000010u
#define SDL_INIT_VIDEO          0x00000020u
#define SDL_INIT_JOYSTICK       0x00000200u
#define SDL_INIT_HAPTIC         0x00001000u
#define SDL_INIT_GAMECONTROLLER 0x00002000u
#define SDL_INIT_EVENTS         0x00004000u
#define SDL_INIT_SENSOR         0x00008000u
#define SDL_INIT_NOPARACHUTE    0x00100000u
#define SDL_INIT_EVERYTHING     (SDL_INIT_TIMER | SDL_INIT_AUDIO | SDL_INIT_VIDEO | \
                                 SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC | \
                                 SDL_INIT_GAMECONTROLLER | SDL_INIT_SENSOR)

int    SDL_Init(Uint32 flags);
int    SDL_InitSubSystem(Uint32 flags);
void   SDL_QuitSubSystem(Uint32 flags);
Uint32 SDL_WasInit(Uint32 flags);
void   SDL_Quit(void);
void   SDL_GetVersion(SDL_version *ver);
const char *SDL_GetRevision(void);
const char *SDL_GetPlatform(void);

/* ---- Error & Logging ---- */
const char *SDL_GetError(void);
int         SDL_SetError(const char *fmt, ...);
void        SDL_ClearError(void);
void        SDL_Log(const char *fmt, ...);
void        SDL_LogInfo(int category, const char *fmt, ...);
void        SDL_LogWarn(int category, const char *fmt, ...);
void        SDL_LogError(int category, const char *fmt, ...);

enum {
    SDL_LOG_CATEGORY_APPLICATION = 0,
    SDL_LOG_CATEGORY_ERROR,
    SDL_LOG_CATEGORY_ASSERT,
    SDL_LOG_CATEGORY_SYSTEM,
    SDL_LOG_CATEGORY_AUDIO,
    SDL_LOG_CATEGORY_VIDEO,
    SDL_LOG_CATEGORY_RENDER,
    SDL_LOG_CATEGORY_INPUT
};

/* ---- Timer ---- */
Uint32 SDL_GetTicks(void);
Uint64 SDL_GetTicks64(void);
Uint64 SDL_GetPerformanceCounter(void);
Uint64 SDL_GetPerformanceFrequency(void);
void   SDL_Delay(Uint32 ms);

#define SDL_TICKS_PASSED(A, B) ((Sint32)((B) - (A)) <= 0)

/* ---- Geometry & Pixels ---- */
typedef struct SDL_Point {
    int x;
    int y;
} SDL_Point;

typedef struct SDL_FPoint {
    float x;
    float y;
} SDL_FPoint;

typedef struct SDL_Rect {
    int x, y;
    int w, h;
} SDL_Rect;

typedef struct SDL_FRect {
    float x, y;
    float w, h;
} SDL_FRect;

typedef struct SDL_Color {
    Uint8 r;
    Uint8 g;
    Uint8 b;
    Uint8 a;
} SDL_Color;
typedef SDL_Color SDL_Colour;

static inline SDL_bool SDL_PointInRect(const SDL_Point *p, const SDL_Rect *r) {
    return (p && r && p->x >= r->x && p->x < (r->x + r->w) &&
            p->y >= r->y && p->y < (r->y + r->h)) ? SDL_TRUE : SDL_FALSE;
}

static inline SDL_bool SDL_RectEmpty(const SDL_Rect *r) {
    return (!r || r->w <= 0 || r->h <= 0) ? SDL_TRUE : SDL_FALSE;
}

static inline SDL_bool SDL_RectEquals(const SDL_Rect *a, const SDL_Rect *b) {
    return (a && b && a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h)
           ? SDL_TRUE : SDL_FALSE;
}

SDL_bool SDL_HasIntersection(const SDL_Rect *A, const SDL_Rect *B);
SDL_bool SDL_IntersectRect(const SDL_Rect *A, const SDL_Rect *B, SDL_Rect *result);

/* Packed pixel format enums (matching SDL2 native-endian conventions on x86_64) */
enum {
    SDL_PIXELFORMAT_UNKNOWN   = 0x00000000u,
    SDL_PIXELFORMAT_RGB565    = 0x15151002u,
    SDL_PIXELFORMAT_RGB888    = 0x16161804u,
    SDL_PIXELFORMAT_XRGB8888  = 0x16161804u,
    SDL_PIXELFORMAT_BGR888    = 0x16561804u,
    SDL_PIXELFORMAT_XBGR8888  = 0x16561804u,
    SDL_PIXELFORMAT_ARGB8888  = 0x16362004u,
    SDL_PIXELFORMAT_RGBA8888  = 0x16462004u,
    SDL_PIXELFORMAT_ABGR8888  = 0x16762004u,
    SDL_PIXELFORMAT_BGRA8888  = 0x16862004u,
    SDL_PIXELFORMAT_RGB24     = 0x17101803u,
    SDL_PIXELFORMAT_BGR24     = 0x17401803u
};

#define SDL_BYTESPERPIXEL(format) \
    (((format) == SDL_PIXELFORMAT_RGB565) ? 2 : \
     (((format) == SDL_PIXELFORMAT_RGB24 || (format) == SDL_PIXELFORMAT_BGR24) ? 3 : 4))

#define SDL_BITSPERPIXEL(format) (SDL_BYTESPERPIXEL(format) * 8)

typedef struct SDL_Palette {
    int        ncolors;
    SDL_Color *colors;
    Uint32     version;
    int        refcount;
} SDL_Palette;

typedef struct SDL_PixelFormat {
    Uint32       format;
    SDL_Palette *palette;
    Uint8        BitsPerPixel;
    Uint8        BytesPerPixel;
    Uint8        padding[2];
    Uint32       Rmask;
    Uint32       Gmask;
    Uint32       Bmask;
    Uint32       Amask;
    Uint8        Rloss, Gloss, Bloss, Aloss;
    Uint8        Rshift, Gshift, Bshift, Ashift;
    int          refcount;
    struct SDL_PixelFormat *next;
} SDL_PixelFormat;

typedef struct SDL_Surface {
    Uint32           flags;
    SDL_PixelFormat *format;
    int              w;
    int              h;
    int              pitch;
    void            *pixels;
    void            *userdata;
    int              locked;
    void            *list_blitmap;
    SDL_Rect         clip_rect;
    void            *map;
    int              refcount;
} SDL_Surface;

typedef enum {
    SDL_BLENDMODE_NONE  = 0x00000000,
    SDL_BLENDMODE_BLEND = 0x00000001,
    SDL_BLENDMODE_ADD   = 0x00000002,
    SDL_BLENDMODE_MOD   = 0x00000004
} SDL_BlendMode;

typedef enum {
    SDL_TEXTUREACCESS_STATIC    = 0,
    SDL_TEXTUREACCESS_STREAMING = 1,
    SDL_TEXTUREACCESS_TARGET    = 2
} SDL_TextureAccess;

typedef enum {
    SDL_FLIP_NONE       = 0x00000000,
    SDL_FLIP_HORIZONTAL = 0x00000001,
    SDL_FLIP_VERTICAL   = 0x00000002
} SDL_RendererFlip;

/* ---- Window & Display ---- */
#define SDL_WINDOWPOS_UNDEFINED_MASK 0x1FFF0000u
#define SDL_WINDOWPOS_UNDEFINED      0x1FFF0000u
#define SDL_WINDOWPOS_CENTERED_MASK  0x2FFF0000u
#define SDL_WINDOWPOS_CENTERED       0x2FFF0000u

typedef enum {
    SDL_WINDOW_FULLSCREEN         = 0x00000001,
    SDL_WINDOW_OPENGL             = 0x00000002,
    SDL_WINDOW_SHOWN              = 0x00000004,
    SDL_WINDOW_HIDDEN             = 0x00000008,
    SDL_WINDOW_BORDERLESS         = 0x00000010,
    SDL_WINDOW_RESIZABLE          = 0x00000020,
    SDL_WINDOW_MINIMIZED          = 0x00000040,
    SDL_WINDOW_MAXIMIZED          = 0x00000080,
    SDL_WINDOW_MOUSE_GRABBED      = 0x00000100,
    SDL_WINDOW_INPUT_FOCUS        = 0x00000200,
    SDL_WINDOW_MOUSE_FOCUS        = 0x00000400,
    SDL_WINDOW_FULLSCREEN_DESKTOP = 0x00001001,
    SDL_WINDOW_ALLOW_HIGHDPI      = 0x00002000,
    SDL_WINDOW_MOUSE_CAPTURE      = 0x00004000,
    SDL_WINDOW_INPUT_GRABBED      = SDL_WINDOW_MOUSE_GRABBED
} SDL_WindowFlags;

typedef enum {
    SDL_RENDERER_SOFTWARE      = 0x00000001,
    SDL_RENDERER_ACCELERATED   = 0x00000002,
    SDL_RENDERER_PRESENTVSYNC  = 0x00000004,
    SDL_RENDERER_TARGETTEXTURE = 0x00000008
} SDL_RendererFlags;

typedef struct SDL_DisplayMode {
    Uint32 format;
    int    w;
    int    h;
    int    refresh_rate;
    void  *driverdata;
} SDL_DisplayMode;

typedef struct SDL_RendererInfo {
    const char *name;
    Uint32      flags;
    Uint32      num_texture_formats;
    Uint32      texture_formats[16];
    int         max_texture_width;
    int         max_texture_height;
} SDL_RendererInfo;

typedef struct SDL_Window   SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture  SDL_Texture;

SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags);
void        SDL_DestroyWindow(SDL_Window *window);
void        SDL_SetWindowTitle(SDL_Window *window, const char *title);
const char *SDL_GetWindowTitle(SDL_Window *window);
void        SDL_GetWindowSize(SDL_Window *window, int *w, int *h);
void        SDL_SetWindowSize(SDL_Window *window, int w, int h);
int         SDL_SetWindowFullscreen(SDL_Window *window, Uint32 flags);
void        SDL_SetWindowGrab(SDL_Window *window, SDL_bool grabbed);
SDL_bool    SDL_GetWindowGrab(SDL_Window *window);
Uint32      SDL_GetWindowID(SDL_Window *window);
SDL_Window *SDL_GetWindowFromID(Uint32 id);
Uint32      SDL_GetWindowFlags(SDL_Window *window);
void        SDL_ShowWindow(SDL_Window *window);
void        SDL_HideWindow(SDL_Window *window);
void        SDL_RaiseWindow(SDL_Window *window);
void        SDL_SetWindowIcon(SDL_Window *window, SDL_Surface *icon);
SDL_Surface *SDL_GetWindowSurface(SDL_Window *window);
int         SDL_UpdateWindowSurface(SDL_Window *window);
int         SDL_UpdateWindowSurfaceRects(SDL_Window *window, const SDL_Rect *rects, int numrects);
int         SDL_GetNumVideoDisplays(void);
int         SDL_GetDisplayBounds(int displayIndex, SDL_Rect *rect);
int         SDL_GetCurrentDisplayMode(int displayIndex, SDL_DisplayMode *mode);
int         SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode);

/* ---- Surfaces ---- */
SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask);
SDL_Surface *SDL_CreateRGBSurfaceWithFormat(Uint32 flags, int width, int height, int depth, Uint32 format);
SDL_Surface *SDL_CreateRGBSurfaceFrom(void *pixels, int width, int height, int depth, int pitch,
                                      Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask);
void   SDL_FreeSurface(SDL_Surface *surface);
int    SDL_LockSurface(SDL_Surface *surface);
void   SDL_UnlockSurface(SDL_Surface *surface);
int    SDL_FillRect(SDL_Surface *dst, const SDL_Rect *rect, Uint32 color);
int    SDL_FillRects(SDL_Surface *dst, const SDL_Rect *rects, int count, Uint32 color);
int    SDL_BlitSurface(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect);
#define SDL_UpperBlit SDL_BlitSurface
int    SDL_BlitScaled(SDL_Surface *src, const SDL_Rect *srcrect, SDL_Surface *dst, SDL_Rect *dstrect);
int    SDL_SetSurfaceBlendMode(SDL_Surface *surface, SDL_BlendMode blendMode);
int    SDL_SetColorKey(SDL_Surface *surface, int flag, Uint32 key);
Uint32 SDL_MapRGB(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b);
Uint32 SDL_MapRGBA(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
void   SDL_GetRGB(Uint32 pixel, const SDL_PixelFormat *format, Uint8 *r, Uint8 *g, Uint8 *b);
void   SDL_GetRGBA(Uint32 pixel, const SDL_PixelFormat *format, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a);

/* ---- Renderer & Texture ---- */
SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, int index, Uint32 flags);
void          SDL_DestroyRenderer(SDL_Renderer *renderer);
int           SDL_GetRendererInfo(SDL_Renderer *renderer, SDL_RendererInfo *info);
int           SDL_GetRendererOutputSize(SDL_Renderer *renderer, int *w, int *h);
int           SDL_RenderSetLogicalSize(SDL_Renderer *renderer, int w, int h);
void          SDL_RenderGetLogicalSize(SDL_Renderer *renderer, int *w, int *h);
int           SDL_RenderSetClipRect(SDL_Renderer *renderer, const SDL_Rect *rect);
void          SDL_RenderGetClipRect(SDL_Renderer *renderer, SDL_Rect *rect);
int           SDL_RenderSetViewport(SDL_Renderer *renderer, const SDL_Rect *rect);
void          SDL_RenderGetViewport(SDL_Renderer *renderer, SDL_Rect *rect);
int           SDL_SetRenderDrawColor(SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
int           SDL_GetRenderDrawColor(SDL_Renderer *renderer, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a);
int           SDL_SetRenderDrawBlendMode(SDL_Renderer *renderer, SDL_BlendMode blendMode);
int           SDL_GetRenderDrawBlendMode(SDL_Renderer *renderer, SDL_BlendMode *blendMode);
int           SDL_RenderClear(SDL_Renderer *renderer);
int           SDL_RenderDrawPoint(SDL_Renderer *renderer, int x, int y);
int           SDL_RenderDrawPoints(SDL_Renderer *renderer, const SDL_Point *points, int count);
int           SDL_RenderDrawLine(SDL_Renderer *renderer, int x1, int y1, int x2, int y2);
int           SDL_RenderDrawLines(SDL_Renderer *renderer, const SDL_Point *points, int count);
int           SDL_RenderDrawRect(SDL_Renderer *renderer, const SDL_Rect *rect);
int           SDL_RenderDrawRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count);
int           SDL_RenderFillRect(SDL_Renderer *renderer, const SDL_Rect *rect);
int           SDL_RenderFillRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count);
int           SDL_RenderCopy(SDL_Renderer *renderer, SDL_Texture *texture,
                             const SDL_Rect *srcrect, const SDL_Rect *dstrect);
int           SDL_RenderCopyEx(SDL_Renderer *renderer, SDL_Texture *texture,
                               const SDL_Rect *srcrect, const SDL_Rect *dstrect,
                               const double angle, const SDL_Point *center,
                               const SDL_RendererFlip flip);
void          SDL_RenderPresent(SDL_Renderer *renderer);
int           SDL_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture);

SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, Uint32 format, int access, int w, int h);
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *renderer, SDL_Surface *surface);
int          SDL_QueryTexture(SDL_Texture *texture, Uint32 *format, int *access, int *w, int *h);
int          SDL_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect, const void *pixels, int pitch);
int          SDL_LockTexture(SDL_Texture *texture, const SDL_Rect *rect, void **pixels, int *pitch);
void         SDL_UnlockTexture(SDL_Texture *texture);
int          SDL_SetTextureBlendMode(SDL_Texture *texture, SDL_BlendMode blendMode);
int          SDL_GetTextureBlendMode(SDL_Texture *texture, SDL_BlendMode *blendMode);
int          SDL_SetTextureAlphaMod(SDL_Texture *texture, Uint8 alpha);
int          SDL_SetTextureColorMod(SDL_Texture *texture, Uint8 r, Uint8 g, Uint8 b);
void         SDL_DestroyTexture(SDL_Texture *texture);

/* ---- Keyboard Scancodes & Keycodes ---- */
typedef enum SDL_Scancode {
    SDL_SCANCODE_UNKNOWN = 0,

    SDL_SCANCODE_A = 4,
    SDL_SCANCODE_B = 5,
    SDL_SCANCODE_C = 6,
    SDL_SCANCODE_D = 7,
    SDL_SCANCODE_E = 8,
    SDL_SCANCODE_F = 9,
    SDL_SCANCODE_G = 10,
    SDL_SCANCODE_H = 11,
    SDL_SCANCODE_I = 12,
    SDL_SCANCODE_J = 13,
    SDL_SCANCODE_K = 14,
    SDL_SCANCODE_L = 15,
    SDL_SCANCODE_M = 16,
    SDL_SCANCODE_N = 17,
    SDL_SCANCODE_O = 18,
    SDL_SCANCODE_P = 19,
    SDL_SCANCODE_Q = 20,
    SDL_SCANCODE_R = 21,
    SDL_SCANCODE_S = 22,
    SDL_SCANCODE_T = 23,
    SDL_SCANCODE_U = 24,
    SDL_SCANCODE_V = 25,
    SDL_SCANCODE_W = 26,
    SDL_SCANCODE_X = 27,
    SDL_SCANCODE_Y = 28,
    SDL_SCANCODE_Z = 29,

    SDL_SCANCODE_1 = 30,
    SDL_SCANCODE_2 = 31,
    SDL_SCANCODE_3 = 32,
    SDL_SCANCODE_4 = 33,
    SDL_SCANCODE_5 = 34,
    SDL_SCANCODE_6 = 35,
    SDL_SCANCODE_7 = 36,
    SDL_SCANCODE_8 = 37,
    SDL_SCANCODE_9 = 38,
    SDL_SCANCODE_0 = 39,

    SDL_SCANCODE_RETURN       = 40,
    SDL_SCANCODE_ESCAPE       = 41,
    SDL_SCANCODE_BACKSPACE    = 42,
    SDL_SCANCODE_TAB          = 43,
    SDL_SCANCODE_SPACE        = 44,
    SDL_SCANCODE_MINUS        = 45,
    SDL_SCANCODE_EQUALS       = 46,
    SDL_SCANCODE_LEFTBRACKET  = 47,
    SDL_SCANCODE_RIGHTBRACKET = 48,
    SDL_SCANCODE_BACKSLASH    = 49,
    SDL_SCANCODE_NONUSHASH    = 50,
    SDL_SCANCODE_SEMICOLON    = 51,
    SDL_SCANCODE_APOSTROPHE   = 52,
    SDL_SCANCODE_GRAVE        = 53,
    SDL_SCANCODE_COMMA        = 54,
    SDL_SCANCODE_PERIOD       = 55,
    SDL_SCANCODE_SLASH        = 56,
    SDL_SCANCODE_CAPSLOCK     = 57,

    SDL_SCANCODE_F1  = 58,
    SDL_SCANCODE_F2  = 59,
    SDL_SCANCODE_F3  = 60,
    SDL_SCANCODE_F4  = 61,
    SDL_SCANCODE_F5  = 62,
    SDL_SCANCODE_F6  = 63,
    SDL_SCANCODE_F7  = 64,
    SDL_SCANCODE_F8  = 65,
    SDL_SCANCODE_F9  = 66,
    SDL_SCANCODE_F10 = 67,
    SDL_SCANCODE_F11 = 68,
    SDL_SCANCODE_F12 = 69,

    SDL_SCANCODE_PRINTSCREEN = 70,
    SDL_SCANCODE_SCROLLLOCK  = 71,
    SDL_SCANCODE_PAUSE       = 72,
    SDL_SCANCODE_INSERT      = 73,
    SDL_SCANCODE_HOME        = 74,
    SDL_SCANCODE_PAGEUP      = 75,
    SDL_SCANCODE_DELETE      = 76,
    SDL_SCANCODE_END         = 77,
    SDL_SCANCODE_PAGEDOWN    = 78,
    SDL_SCANCODE_RIGHT       = 79,
    SDL_SCANCODE_LEFT        = 80,
    SDL_SCANCODE_DOWN        = 81,
    SDL_SCANCODE_UP          = 82,

    SDL_SCANCODE_NUMLOCKCLEAR = 83,
    SDL_SCANCODE_KP_DIVIDE    = 84,
    SDL_SCANCODE_KP_MULTIPLY  = 85,
    SDL_SCANCODE_KP_MINUS     = 86,
    SDL_SCANCODE_KP_PLUS      = 87,
    SDL_SCANCODE_KP_ENTER     = 88,
    SDL_SCANCODE_KP_1         = 89,
    SDL_SCANCODE_KP_2         = 90,
    SDL_SCANCODE_KP_3         = 91,
    SDL_SCANCODE_KP_4         = 92,
    SDL_SCANCODE_KP_5         = 93,
    SDL_SCANCODE_KP_6         = 94,
    SDL_SCANCODE_KP_7         = 95,
    SDL_SCANCODE_KP_8         = 96,
    SDL_SCANCODE_KP_9         = 97,
    SDL_SCANCODE_KP_0         = 98,
    SDL_SCANCODE_KP_PERIOD    = 99,

    SDL_SCANCODE_LCTRL  = 224,
    SDL_SCANCODE_LSHIFT = 225,
    SDL_SCANCODE_LALT   = 226,
    SDL_SCANCODE_LGUI   = 227,
    SDL_SCANCODE_RCTRL  = 228,
    SDL_SCANCODE_RSHIFT = 229,
    SDL_SCANCODE_RALT   = 230,
    SDL_SCANCODE_RGUI   = 231,

    SDL_NUM_SCANCODES = 512
} SDL_Scancode;

typedef Sint32 SDL_Keycode;

#define SDLK_SCANCODE_MASK (1 << 30)
#define SDL_SCANCODE_TO_KEYCODE(X) ((X) | SDLK_SCANCODE_MASK)

enum {
    SDLK_UNKNOWN      = 0,
    SDLK_RETURN       = '\r',
    SDLK_ESCAPE       = '\x1B',
    SDLK_BACKSPACE    = '\b',
    SDLK_TAB          = '\t',
    SDLK_SPACE        = ' ',
    SDLK_EXCLAIM      = '!',
    SDLK_QUOTEDBL     = '"',
    SDLK_HASH         = '#',
    SDLK_PERCENT      = '%',
    SDLK_DOLLAR       = '$',
    SDLK_AMPERSAND    = '&',
    SDLK_QUOTE        = '\'',
    SDLK_LEFTPAREN    = '(',
    SDLK_RIGHTPAREN   = ')',
    SDLK_ASTERISK     = '*',
    SDLK_PLUS         = '+',
    SDLK_COMMA        = ',',
    SDLK_MINUS        = '-',
    SDLK_PERIOD       = '.',
    SDLK_SLASH        = '/',
    SDLK_0            = '0',
    SDLK_1            = '1',
    SDLK_2            = '2',
    SDLK_3            = '3',
    SDLK_4            = '4',
    SDLK_5            = '5',
    SDLK_6            = '6',
    SDLK_7            = '7',
    SDLK_8            = '8',
    SDLK_9            = '9',
    SDLK_COLON        = ':',
    SDLK_SEMICOLON    = ';',
    SDLK_LESS         = '<',
    SDLK_EQUALS       = '=',
    SDLK_GREATER      = '>',
    SDLK_QUESTION     = '?',
    SDLK_AT           = '@',
    SDLK_LEFTBRACKET  = '[',
    SDLK_BACKSLASH    = '\\',
    SDLK_RIGHTBRACKET = ']',
    SDLK_CARET        = '^',
    SDLK_UNDERSCORE   = '_',
    SDLK_BACKQUOTE    = '`',
    SDLK_a            = 'a',
    SDLK_b            = 'b',
    SDLK_c            = 'c',
    SDLK_d            = 'd',
    SDLK_e            = 'e',
    SDLK_f            = 'f',
    SDLK_g            = 'g',
    SDLK_h            = 'h',
    SDLK_i            = 'i',
    SDLK_j            = 'j',
    SDLK_k            = 'k',
    SDLK_l            = 'l',
    SDLK_m            = 'm',
    SDLK_n            = 'n',
    SDLK_o            = 'o',
    SDLK_p            = 'p',
    SDLK_q            = 'q',
    SDLK_r            = 'r',
    SDLK_s            = 's',
    SDLK_t            = 't',
    SDLK_u            = 'u',
    SDLK_v            = 'v',
    SDLK_w            = 'w',
    SDLK_x            = 'x',
    SDLK_y            = 'y',
    SDLK_z            = 'z',

    SDLK_CAPSLOCK     = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_CAPSLOCK),
    SDLK_F1           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F1),
    SDLK_F2           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F2),
    SDLK_F3           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F3),
    SDLK_F4           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F4),
    SDLK_F5           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F5),
    SDLK_F6           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F6),
    SDLK_F7           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F7),
    SDLK_F8           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F8),
    SDLK_F9           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F9),
    SDLK_F10          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F10),
    SDLK_F11          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F11),
    SDLK_F12          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_F12),
    SDLK_PRINTSCREEN  = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PRINTSCREEN),
    SDLK_SCROLLLOCK   = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_SCROLLLOCK),
    SDLK_PAUSE        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAUSE),
    SDLK_INSERT       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_INSERT),
    SDLK_HOME         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_HOME),
    SDLK_PAGEUP       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAGEUP),
    SDLK_DELETE       = '\x7F',
    SDLK_END          = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_END),
    SDLK_PAGEDOWN     = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_PAGEDOWN),
    SDLK_RIGHT        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RIGHT),
    SDLK_LEFT         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LEFT),
    SDLK_DOWN         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_DOWN),
    SDLK_UP           = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_UP),
    SDLK_NUMLOCKCLEAR = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_NUMLOCKCLEAR),
    SDLK_KP_DIVIDE    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_DIVIDE),
    SDLK_KP_MULTIPLY  = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_MULTIPLY),
    SDLK_KP_MINUS     = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_MINUS),
    SDLK_KP_PLUS      = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_PLUS),
    SDLK_KP_ENTER     = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_ENTER),
    SDLK_KP_1         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_1),
    SDLK_KP_2         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_2),
    SDLK_KP_3         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_3),
    SDLK_KP_4         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_4),
    SDLK_KP_5         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_5),
    SDLK_KP_6         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_6),
    SDLK_KP_7         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_7),
    SDLK_KP_8         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_8),
    SDLK_KP_9         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_9),
    SDLK_KP_0         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_0),
    SDLK_KP_PERIOD    = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_KP_PERIOD),
    SDLK_LCTRL        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LCTRL),
    SDLK_LSHIFT       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LSHIFT),
    SDLK_LALT         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LALT),
    SDLK_LGUI         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_LGUI),
    SDLK_RCTRL        = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RCTRL),
    SDLK_RSHIFT       = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RSHIFT),
    SDLK_RALT         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RALT),
    SDLK_RGUI         = SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_RGUI)
};

typedef enum {
    KMOD_NONE     = 0x0000,
    KMOD_LSHIFT   = 0x0001,
    KMOD_RSHIFT   = 0x0002,
    KMOD_LCTRL    = 0x0040,
    KMOD_RCTRL    = 0x0080,
    KMOD_LALT     = 0x0100,
    KMOD_RALT     = 0x0200,
    KMOD_LGUI     = 0x0400,
    KMOD_RGUI     = 0x0800,
    KMOD_NUM      = 0x1000,
    KMOD_CAPS     = 0x2000,
    KMOD_MODE     = 0x4000,
    KMOD_CTRL     = KMOD_LCTRL | KMOD_RCTRL,
    KMOD_SHIFT    = KMOD_LSHIFT | KMOD_RSHIFT,
    KMOD_ALT      = KMOD_LALT | KMOD_RALT,
    KMOD_GUI      = KMOD_LGUI | KMOD_RGUI
} SDL_Keymod;

typedef struct SDL_Keysym {
    SDL_Scancode scancode;
    SDL_Keycode  sym;
    Uint16       mod;
    Uint32       unused;
} SDL_Keysym;

/* ---- Events ---- */
#define SDL_RELEASED 0
#define SDL_PRESSED  1

typedef enum {
    SDL_FIRSTEVENT       = 0,
    SDL_QUIT             = 0x100,
    SDL_WINDOWEVENT      = 0x200,
    SDL_SYSWMEVENT       = 0x201,
    SDL_KEYDOWN          = 0x300,
    SDL_KEYUP            = 0x301,
    SDL_TEXTEDITING      = 0x302,
    SDL_TEXTINPUT        = 0x303,
    SDL_MOUSEMOTION      = 0x400,
    SDL_MOUSEBUTTONDOWN  = 0x401,
    SDL_MOUSEBUTTONUP    = 0x402,
    SDL_MOUSEWHEEL       = 0x403,
    SDL_USEREVENT        = 0x8000,
    SDL_LASTEVENT        = 0xFFFF
} SDL_EventType;

typedef enum {
    SDL_WINDOWEVENT_NONE = 0,
    SDL_WINDOWEVENT_SHOWN,
    SDL_WINDOWEVENT_HIDDEN,
    SDL_WINDOWEVENT_EXPOSED,
    SDL_WINDOWEVENT_MOVED,
    SDL_WINDOWEVENT_RESIZED,
    SDL_WINDOWEVENT_SIZE_CHANGED,
    SDL_WINDOWEVENT_MINIMIZED,
    SDL_WINDOWEVENT_MAXIMIZED,
    SDL_WINDOWEVENT_RESTORED,
    SDL_WINDOWEVENT_ENTER,
    SDL_WINDOWEVENT_LEAVE,
    SDL_WINDOWEVENT_FOCUS_GAINED,
    SDL_WINDOWEVENT_FOCUS_LOST,
    SDL_WINDOWEVENT_CLOSE
} SDL_WindowEventID;

typedef struct SDL_CommonEvent {
    Uint32 type;
    Uint32 timestamp;
} SDL_CommonEvent;

typedef struct SDL_WindowEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint8  event;
    Uint8  padding1;
    Uint8  padding2;
    Uint8  padding3;
    Sint32 data1;
    Sint32 data2;
} SDL_WindowEvent;

typedef struct SDL_KeyboardEvent {
    Uint32     type;
    Uint32     timestamp;
    Uint32     windowID;
    Uint8      state;
    Uint8      repeat;
    Uint8      padding2;
    Uint8      padding3;
    SDL_Keysym keysym;
} SDL_KeyboardEvent;

#define SDL_TEXTINPUTEVENT_TEXT_SIZE 32
typedef struct SDL_TextInputEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    char   text[SDL_TEXTINPUTEVENT_TEXT_SIZE];
} SDL_TextInputEvent;

typedef struct SDL_MouseMotionEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint32 state;
    Sint32 x;
    Sint32 y;
    Sint32 xrel;
    Sint32 yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseButtonEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint8  button;
    Uint8  state;
    Uint8  clicks;
    Uint8  padding1;
    Sint32 x;
    Sint32 y;
} SDL_MouseButtonEvent;

typedef struct SDL_MouseWheelEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Sint32 x;
    Sint32 y;
    Uint32 direction;
    float  preciseX;
    float  preciseY;
} SDL_MouseWheelEvent;

typedef struct SDL_QuitEvent {
    Uint32 type;
    Uint32 timestamp;
} SDL_QuitEvent;

typedef struct SDL_UserEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Sint32 code;
    void  *data1;
    void  *data2;
} SDL_UserEvent;

typedef union SDL_Event {
    Uint32               type;
    SDL_CommonEvent      common;
    SDL_WindowEvent      window;
    SDL_KeyboardEvent    key;
    SDL_TextInputEvent   text;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent  wheel;
    SDL_QuitEvent        quit;
    SDL_UserEvent        user;
    Uint8                padding[56];
} SDL_Event;

#define SDL_BUTTON(X)       (1u << ((X) - 1))
#define SDL_BUTTON_LEFT     1
#define SDL_BUTTON_MIDDLE   2
#define SDL_BUTTON_RIGHT    3
#define SDL_BUTTON_X1       4
#define SDL_BUTTON_X2       5
#define SDL_BUTTON_LMASK    SDL_BUTTON(SDL_BUTTON_LEFT)
#define SDL_BUTTON_MMASK    SDL_BUTTON(SDL_BUTTON_MIDDLE)
#define SDL_BUTTON_RMASK    SDL_BUTTON(SDL_BUTTON_RIGHT)
#define SDL_BUTTON_X1MASK   SDL_BUTTON(SDL_BUTTON_X1)
#define SDL_BUTTON_X2MASK   SDL_BUTTON(SDL_BUTTON_X2)

#define SDL_QUERY   -1
#define SDL_DISABLE  0
#define SDL_ENABLE   1

typedef enum {
    SDL_ADDEVENT = 0,
    SDL_PEEKEVENT,
    SDL_GETEVENT
} SDL_eventaction;

void         SDL_PumpEvents(void);
int          SDL_PollEvent(SDL_Event *event);
int          SDL_WaitEvent(SDL_Event *event);
int          SDL_WaitEventTimeout(SDL_Event *event, int timeout);
int          SDL_PushEvent(SDL_Event *event);
int          SDL_PeepEvents(SDL_Event *events, int numevents, SDL_eventaction action,
                            Uint32 minType, Uint32 maxType);
void         SDL_FlushEvent(Uint32 type);
void         SDL_FlushEvents(Uint32 minType, Uint32 maxType);

const Uint8 *SDL_GetKeyboardState(int *numkeys);
SDL_Keymod   SDL_GetModState(void);
void         SDL_SetModState(SDL_Keymod modstate);
SDL_Keycode  SDL_GetKeyFromScancode(SDL_Scancode scancode);
SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode key);
const char  *SDL_GetKeyName(SDL_Keycode key);
void         SDL_StartTextInput(void);
void         SDL_StopTextInput(void);
SDL_bool     SDL_IsTextInputActive(void);

Uint32       SDL_GetMouseState(int *x, int *y);
Uint32       SDL_GetRelativeMouseState(int *x, int *y);
int          SDL_SetRelativeMouseMode(SDL_bool enabled);
SDL_bool     SDL_GetRelativeMouseMode(void);
void         SDL_WarpMouseInWindow(SDL_Window *window, int x, int y);
int          SDL_ShowCursor(int toggle);

/* ---- Clipboard ---- */
int          SDL_SetClipboardText(const char *text);
char        *SDL_GetClipboardText(void);
SDL_bool     SDL_HasClipboardText(void);

/* ---- Audio ---- */
typedef Uint16 SDL_AudioFormat;

#define AUDIO_U8      0x0008u
#define AUDIO_S8      0x8008u
#define AUDIO_U16LSB  0x0010u
#define AUDIO_S16LSB  0x8010u
#define AUDIO_U16MSB  0x1010u
#define AUDIO_S16MSB  0x9010u
#define AUDIO_U16     AUDIO_U16LSB
#define AUDIO_S16     AUDIO_S16LSB
#define AUDIO_U16SYS  AUDIO_U16LSB
#define AUDIO_S16SYS  AUDIO_S16LSB
#define AUDIO_S32LSB  0x8020u
#define AUDIO_S32SYS  AUDIO_S32LSB
#define AUDIO_F32LSB  0x8120u
#define AUDIO_F32     AUDIO_F32LSB
#define AUDIO_F32SYS  AUDIO_F32LSB

#define SDL_AUDIO_MASK_BITSIZE (0xFFu)
#define SDL_AUDIO_BITSIZE(x)   ((x) & SDL_AUDIO_MASK_BITSIZE)

#define SDL_AUDIO_ALLOW_FREQUENCY_CHANGE 0x00000001
#define SDL_AUDIO_ALLOW_FORMAT_CHANGE    0x00000002
#define SDL_AUDIO_ALLOW_CHANNELS_CHANGE  0x00000004
#define SDL_AUDIO_ALLOW_SAMPLES_CHANGE   0x00000008
#define SDL_AUDIO_ALLOW_ANY_CHANGE \
    (SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_FORMAT_CHANGE | \
     SDL_AUDIO_ALLOW_CHANNELS_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE)

typedef void (*SDL_AudioCallback)(void *userdata, Uint8 *stream, int len);

typedef struct SDL_AudioSpec {
    int               freq;
    SDL_AudioFormat   format;
    Uint8             channels;
    Uint8             silence;
    Uint16            samples;
    Uint16            padding;
    Uint32            size;
    SDL_AudioCallback callback;
    void             *userdata;
} SDL_AudioSpec;

typedef Uint32 SDL_AudioDeviceID;

SDL_AudioDeviceID SDL_OpenAudioDevice(const char *device, int iscapture,
                                      const SDL_AudioSpec *desired,
                                      SDL_AudioSpec *obtained,
                                      int allowed_changes);
void   SDL_CloseAudioDevice(SDL_AudioDeviceID dev);
void   SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on);
void   SDL_LockAudioDevice(SDL_AudioDeviceID dev);
void   SDL_UnlockAudioDevice(SDL_AudioDeviceID dev);
int    SDL_QueueAudio(SDL_AudioDeviceID dev, const void *data, Uint32 len);
Uint32 SDL_GetQueuedAudioSize(SDL_AudioDeviceID dev);
void   SDL_ClearQueuedAudio(SDL_AudioDeviceID dev);

int    SDL_OpenAudio(SDL_AudioSpec *desired, SDL_AudioSpec *obtained);
void   SDL_CloseAudio(void);
void   SDL_PauseAudio(int pause_on);
void   SDL_LockAudio(void);
void   SDL_UnlockAudio(void);

#ifdef __cplusplus
}
#endif

#endif /* ARCTIAN_SDL2_H */
