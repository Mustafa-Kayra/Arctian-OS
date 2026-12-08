#ifndef __EGL_H__
#define __EGL_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- EGL 1.4 Types ---- */
typedef int32_t         EGLint;
typedef unsigned int    EGLBoolean;
typedef unsigned int    EGLenum;
typedef void           *EGLConfig;
typedef void           *EGLContext;
typedef void           *EGLDisplay;
typedef void           *EGLSurface;
typedef void           *EGLClientBuffer;
typedef intptr_t        EGLNativeDisplayType;
typedef intptr_t        EGLNativeWindowType;
typedef intptr_t        EGLNativePixmapType;

/* ---- Booleans & Null Handles ---- */
#define EGL_FALSE                       0
#define EGL_TRUE                        1

#define EGL_DEFAULT_DISPLAY             ((EGLNativeDisplayType)0)
#define EGL_NO_CONTEXT                  ((EGLContext)0)
#define EGL_NO_DISPLAY                  ((EGLDisplay)0)
#define EGL_NO_SURFACE                  ((EGLSurface)0)
#define EGL_DONT_CARE                   ((EGLint)-1)

/* ---- Error Codes ---- */
#define EGL_SUCCESS                     0x3000
#define EGL_NOT_INITIALIZED             0x3001
#define EGL_BAD_ACCESS                  0x3002
#define EGL_BAD_ALLOC                   0x3003
#define EGL_BAD_ATTRIBUTE               0x3004
#define EGL_BAD_CONFIG                  0x3005
#define EGL_BAD_CONTEXT                 0x3006
#define EGL_BAD_CURRENT_SURFACE         0x3007
#define EGL_BAD_DISPLAY                 0x3008
#define EGL_BAD_MATCH                   0x3009
#define EGL_BAD_NATIVE_PIXMAP           0x300A
#define EGL_BAD_NATIVE_WINDOW           0x300B
#define EGL_BAD_PARAMETER               0x300C
#define EGL_BAD_SURFACE                 0x300D
#define EGL_CONTEXT_LOST                0x300E

/* ---- Config Attributes ---- */
#define EGL_BUFFER_SIZE                 0x3020
#define EGL_ALPHA_SIZE                  0x3021
#define EGL_BLUE_SIZE                   0x3022
#define EGL_GREEN_SIZE                  0x3023
#define EGL_RED_SIZE                    0x3024
#define EGL_DEPTH_SIZE                  0x3025
#define EGL_STENCIL_SIZE                0x3026
#define EGL_CONFIG_CAVEAT               0x3027
#define EGL_CONFIG_ID                   0x3028
#define EGL_LEVEL                       0x3029
#define EGL_MAX_PBUFFER_HEIGHT          0x302A
#define EGL_MAX_PBUFFER_PIXELS          0x302B
#define EGL_MAX_PBUFFER_WIDTH           0x302C
#define EGL_NATIVE_RENDERABLE           0x302D
#define EGL_NATIVE_VISUAL_ID            0x302E
#define EGL_NATIVE_VISUAL_TYPE          0x302F
#define EGL_SAMPLES                     0x3031
#define EGL_SAMPLE_BUFFERS              0x3032
#define EGL_SURFACE_TYPE                0x3033
#define EGL_TRANSPARENT_TYPE            0x3034
#define EGL_NONE                        0x3038
#define EGL_SLOW_CONFIG                 0x3050
#define EGL_NON_CONFORMANT_CONFIG       0x3051
#define EGL_RENDERABLE_TYPE             0x3040
#define EGL_COLOR_BUFFER_TYPE           0x303F
#define EGL_RGB_BUFFER                  0x308E

/* ---- Surface / Renderable Bits ---- */
#define EGL_PBUFFER_BIT                 0x0001
#define EGL_PIXMAP_BIT                  0x0002
#define EGL_WINDOW_BIT                  0x0004
#define EGL_OPENGL_ES_BIT               0x0001
#define EGL_OPENGL_ES2_BIT              0x0004
#define EGL_OPENGL_BIT                  0x0008

/* ---- Query / Surface Attributes ---- */
#define EGL_VENDOR                      0x3053
#define EGL_VERSION                     0x3054
#define EGL_EXTENSIONS                  0x3055
#define EGL_HEIGHT                      0x3056
#define EGL_WIDTH                       0x3057
#define EGL_LARGEST_PBUFFER             0x3058
#define EGL_DRAW                        0x3059
#define EGL_READ                        0x305A
#define EGL_CLIENT_APIS                 0x308D
#define EGL_RENDER_BUFFER               0x3086
#define EGL_BACK_BUFFER                 0x3084
#define EGL_SINGLE_BUFFER               0x3085
#define EGL_SWAP_BEHAVIOR               0x3093
#define EGL_BUFFER_PRESERVED            0x3094
#define EGL_BUFFER_DESTROYED            0x3095

/* ---- Context & API ---- */
#define EGL_CONTEXT_CLIENT_VERSION      0x3098
#define EGL_OPENGL_ES_API               0x30A0
#define EGL_OPENGL_API                  0x30A2

/* ---- Arctian Native Window Extension Helpers (optional) ---- */
#define EGL_ARCTIAN_WINDOW_MAGIC        0x41474C57u /* "AGLW" */
#define EGL_ARCTIAN_NATIVE_FD           0x3F00
#define EGL_ARCTIAN_SHOULD_CLOSE        0x3F01

typedef struct {
    uint32_t    magic;  /* must be EGL_ARCTIAN_WINDOW_MAGIC */
    const char *title;
    int         width;
    int         height;
    uint32_t    flags;  /* ARCTIAN_GFX_FLAG_* */
    int         fd;     /* initialized to -1; populated by eglCreateWindowSurface */
} ArctianEGLWindow;

typedef struct {
    uint32_t type;      /* matches ARCTIAN_EV_* */
    int32_t  x;
    int32_t  y;
    int32_t  delta;
    uint32_t key;
    uint32_t mods;
} ArctianEGLEvent;

/* ---- EGL 1.4 Functions ---- */
EGLint eglGetError(void);
EGLDisplay eglGetDisplay(EGLNativeDisplayType display_id);
EGLBoolean eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor);
EGLBoolean eglTerminate(EGLDisplay dpy);
const char *eglQueryString(EGLDisplay dpy, EGLint name);

EGLBoolean eglGetConfigs(EGLDisplay dpy, EGLConfig *configs,
                         EGLint config_size, EGLint *num_config);
EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list,
                           EGLConfig *configs, EGLint config_size,
                           EGLint *num_config);
EGLBoolean eglGetConfigAttrib(EGLDisplay dpy, EGLConfig config,
                              EGLint attribute, EGLint *value);

EGLSurface eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config,
                                  EGLNativeWindowType win,
                                  const EGLint *attrib_list);
EGLSurface eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config,
                                   const EGLint *attrib_list);
EGLBoolean eglDestroySurface(EGLDisplay dpy, EGLSurface surface);
EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface,
                           EGLint attribute, EGLint *value);

EGLBoolean eglBindAPI(EGLenum api);
EGLenum eglQueryAPI(void);

EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config,
                            EGLContext share_context,
                            const EGLint *attrib_list);
EGLBoolean eglDestroyContext(EGLDisplay dpy, EGLContext ctx);
EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw,
                          EGLSurface read, EGLContext ctx);

EGLContext eglGetCurrentContext(void);
EGLSurface eglGetCurrentSurface(EGLint readdraw);
EGLDisplay eglGetCurrentDisplay(void);

EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface);
EGLBoolean eglSwapInterval(EGLDisplay dpy, EGLint interval);
void (*eglGetProcAddress(const char *procname))(void);

/* Optional Arctian event helper (returns 1 if event read, 0 if none, <0 on error) */
int eglArctianPollEvent(EGLDisplay dpy, EGLSurface surface,
                        ArctianEGLEvent *ev, int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* __EGL_H__ */
