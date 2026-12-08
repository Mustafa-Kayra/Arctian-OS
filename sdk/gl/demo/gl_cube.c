#include <EGL/egl.h>
#include <GL/gl.h>
#include <GL/glu.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TEX_W 64
#define TEX_H 64

/* Minimal 5x7 uppercase + digit + punctuation bitmap font (rows MSB->LSB in bits 4..0) */
typedef struct {
    char ch;
    uint8_t rows[7];
} Glyph5x7;

static const Glyph5x7 g_font5x7[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x06,0x06}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1F,0x02,0x04,0x06,0x01,0x11,0x0E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
};

static const uint8_t *find_glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    for (size_t i = 0; i < sizeof(g_font5x7) / sizeof(g_font5x7[0]); i++) {
        if (g_font5x7[i].ch == c) return g_font5x7[i].rows;
    }
    return g_font5x7[0].rows;
}

static void draw_hud_text(float x, float y, float scale, const char *txt) {
    glBegin(GL_QUADS);
    for (const char *p = txt; *p; p++) {
        const uint8_t *rows = find_glyph(*p);
        for (int r = 0; r < 7; r++) {
            uint8_t bits = rows[r];
            for (int c = 0; c < 5; c++) {
                if (bits & (1u << (4 - c))) {
                    float px = x + (float)c * scale;
                    float py = y + (float)r * scale;
                    glVertex2f(px, py);
                    glVertex2f(px + scale, py);
                    glVertex2f(px + scale, py + scale);
                    glVertex2f(px, py + scale);
                }
            }
        }
        x += 6.0f * scale;
    }
    glEnd();
}

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

/* Generate two procedural RGBA textures:
 * tex_crate: metallic cyber-grid with glowing Arctian diamond emblem
 * tex_orb:   cyan/emerald energy grid for the orbiting mini-cube
 */
static void make_textures(GLuint tex_ids[2]) {
    uint8_t img[TEX_H * TEX_W * 4];

    for (int y = 0; y < TEX_H; y++) {
        for (int x = 0; x < TEX_W; x++) {
            int idx = (y * TEX_W + x) * 4;
            int border = (x < 3 || y < 3 || x >= TEX_W - 3 || y >= TEX_H - 3);
            int grid = (x % 16 == 0 || y % 16 == 0);
            int checker = (((x / 8) ^ (y / 8)) & 1);
            int dx = abs(x - TEX_W / 2);
            int dy = abs(y - TEX_H / 2);
            int diamond = (dx + dy <= 16);
            int ring = (dx + dy >= 13 && dx + dy <= 16);

            uint8_t r, g, b;
            if (border) {
                r = 38; g = 185; b = 245;
            } else if (ring) {
                r = 250; g = 204; b = 21;
            } else if (diamond) {
                r = 56; g = 189; b = 248;
            } else if (grid) {
                r = 70; g = 130; b = 190;
            } else {
                r = checker ? 28 : 42;
                g = checker ? 54 : 82;
                b = checker ? 92 : 132;
            }
            img[idx + 0] = r;
            img[idx + 1] = g;
            img[idx + 2] = b;
            img[idx + 3] = 255;
        }
    }
    glBindTexture(GL_TEXTURE_2D, tex_ids[0]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEX_W, TEX_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, img);

    for (int y = 0; y < TEX_H; y++) {
        for (int x = 0; x < TEX_W; x++) {
            int idx = (y * TEX_W + x) * 4;
            int diag = ((x + y) / 8) & 1;
            int frame = (x < 4 || y < 4 || x >= TEX_W - 4 || y >= TEX_H - 4);
            img[idx + 0] = frame ? 245 : (diag ? 22 : 16);
            img[idx + 1] = frame ? 158 : (diag ? 197 : 120);
            img[idx + 2] = frame ? 11  : (diag ? 94  : 75);
            img[idx + 3] = 215;
        }
    }
    glBindTexture(GL_TEXTURE_2D, tex_ids[1]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEX_W, TEX_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, img);
}

/* 36-vertex textured cube with per-face normals & subtle vertex tint */
static const float g_cube_pos[36 * 3] = {
    /* Front (+Z) */
    -1,-1, 1,   1,-1, 1,   1, 1, 1,   -1,-1, 1,   1, 1, 1,  -1, 1, 1,
    /* Back (-Z) */
     1,-1,-1,  -1,-1,-1,  -1, 1,-1,    1,-1,-1,  -1, 1,-1,   1, 1,-1,
    /* Right (+X) */
     1,-1, 1,   1,-1,-1,   1, 1,-1,    1,-1, 1,   1, 1,-1,   1, 1, 1,
    /* Left (-X) */
    -1,-1,-1,  -1,-1, 1,  -1, 1, 1,   -1,-1,-1,  -1, 1, 1,  -1, 1,-1,
    /* Top (+Y) */
    -1, 1, 1,   1, 1, 1,   1, 1,-1,   -1, 1, 1,   1, 1,-1,  -1, 1,-1,
    /* Bottom (-Y) */
    -1,-1,-1,   1,-1,-1,   1,-1, 1,   -1,-1,-1,   1,-1, 1,  -1,-1, 1
};

static const float g_cube_norm[36 * 3] = {
    0,0,1,  0,0,1,  0,0,1,  0,0,1,  0,0,1,  0,0,1,
    0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1,
    1,0,0,  1,0,0,  1,0,0,  1,0,0,  1,0,0,  1,0,0,
   -1,0,0, -1,0,0, -1,0,0, -1,0,0, -1,0,0, -1,0,0,
    0,1,0,  0,1,0,  0,1,0,  0,1,0,  0,1,0,  0,1,0,
    0,-1,0, 0,-1,0, 0,-1,0, 0,-1,0, 0,-1,0, 0,-1,0
};

static const float g_cube_uv[36 * 2] = {
    0,1, 1,1, 1,0,  0,1, 1,0, 0,0,
    0,1, 1,1, 1,0,  0,1, 1,0, 0,0,
    0,1, 1,1, 1,0,  0,1, 1,0, 0,0,
    0,1, 1,1, 1,0,  0,1, 1,0, 0,0,
    0,1, 1,1, 1,0,  0,1, 1,0, 0,0,
    0,1, 1,1, 1,0,  0,1, 1,0, 0,0
};

static const float g_cube_col[36 * 4] = {
    1.0f,1.0f,1.0f,1.0f, 0.9f,0.95f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f, 0.9f,0.95f,1.0f,1.0f,
    1.0f,0.9f,0.9f,1.0f, 1.0f,0.95f,0.9f,1.0f, 1.0f,0.9f,0.9f,1.0f, 1.0f,0.9f,0.9f,1.0f, 1.0f,0.9f,0.9f,1.0f, 1.0f,0.95f,0.9f,1.0f,
    0.9f,1.0f,0.95f,1.0f, 0.9f,1.0f,0.95f,1.0f, 1.0f,1.0f,1.0f,1.0f, 0.9f,1.0f,0.95f,1.0f, 1.0f,1.0f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f,
    0.95f,0.9f,1.0f,1.0f, 0.95f,0.9f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f, 0.95f,0.9f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f,
    1.0f,1.0f,0.92f,1.0f, 1.0f,1.0f,0.92f,1.0f, 1.0f,1.0f,1.0f,1.0f, 1.0f,1.0f,0.92f,1.0f, 1.0f,1.0f,1.0f,1.0f, 1.0f,1.0f,1.0f,1.0f,
    0.85f,0.9f,1.0f,1.0f, 0.85f,0.9f,1.0f,1.0f, 0.9f,0.95f,1.0f,1.0f, 0.85f,0.9f,1.0f,1.0f, 0.9f,0.95f,1.0f,1.0f, 0.9f,0.95f,1.0f,1.0f
};

static void draw_immediate_unit_cube(void) {
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < 36; i++) {
        glNormal3fv(&g_cube_norm[i * 3]);
        glTexCoord2fv(&g_cube_uv[i * 2]);
        glColor4fv(&g_cube_col[i * 4]);
        glVertex3fv(&g_cube_pos[i * 3]);
    }
    glEnd();
}

static int render_frame(int w, int h, const GLuint tex_ids[2],
                        float rot_x, float rot_y, float cam_dist,
                        int use_lighting, int fps) {
    int tris = 0;

    glViewport(0, 0, w, h);
    glClearColor(0.04f, 0.06f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    /* 1. Gradient backdrop (2D ortho, no depth write) */
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, (double)w, (double)h, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glBegin(GL_QUADS);
    glColor3f(0.03f, 0.05f, 0.11f); glVertex2f(0.0f, 0.0f);
    glColor3f(0.03f, 0.05f, 0.11f); glVertex2f((GLfloat)w, 0.0f);
    glColor3f(0.08f, 0.12f, 0.24f); glVertex2f((GLfloat)w, (GLfloat)h);
    glColor3f(0.08f, 0.12f, 0.24f); glVertex2f(0.0f, (GLfloat)h);
    glEnd();
    tris += 2;

    /* 2. 3D Perspective scene */
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(45.0, (double)w / (double)(h > 0 ? h : 1), 0.1, 100.0);

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(0.0, 0.4, (double)cam_dist, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0);

    if (use_lighting) {
        static const GLfloat lpos[4] = { 3.0f, 4.0f, 5.0f, 1.0f };
        static const GLfloat lamb[4] = { 0.22f, 0.24f, 0.30f, 1.0f };
        static const GLfloat ldif[4] = { 0.95f, 0.95f, 1.00f, 1.0f };
        static const GLfloat lspe[4] = { 0.55f, 0.65f, 0.80f, 1.0f };
        glEnable(GL_LIGHTING);
        glEnable(GL_LIGHT0);
        glEnable(GL_COLOR_MATERIAL);
        glLightfv(GL_LIGHT0, GL_POSITION, lpos);
        glLightfv(GL_LIGHT0, GL_AMBIENT, lamb);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, ldif);
        glLightfv(GL_LIGHT0, GL_SPECULAR, lspe);
        glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 24.0f);
        static const GLfloat mspec[4] = { 0.6f, 0.6f, 0.7f, 1.0f };
        glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, mspec);
    }

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glEnable(GL_TEXTURE_2D);

    /* Main spinning textured cube via glDrawArrays */
    glPushMatrix();
    glRotatef(rot_x, 1.0f, 0.0f, 0.0f);
    glRotatef(rot_y, 0.0f, 1.0f, 0.0f);

    glBindTexture(GL_TEXTURE_2D, tex_ids[0]);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);

    glVertexPointer(3, GL_FLOAT, 0, g_cube_pos);
    glNormalPointer(GL_FLOAT, 0, g_cube_norm);
    glColorPointer(4, GL_FLOAT, 0, g_cube_col);
    glTexCoordPointer(2, GL_FLOAT, 0, g_cube_uv);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    tris += 12;

    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glPopMatrix();

    /* Orbiting translucent satellite cube via immediate mode + GL_BLEND */
    float orbit_rad = rot_y * 0.03f;
    glPushMatrix();
    glTranslatef(cosf(orbit_rad) * 2.15f, sinf(orbit_rad * 1.5f) * 0.65f, sinf(orbit_rad) * 2.15f);
    glRotatef(rot_y * 2.2f, 0.4f, 1.0f, 0.2f);
    glScalef(0.38f, 0.38f, 0.38f);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindTexture(GL_TEXTURE_2D, tex_ids[1]);
    draw_immediate_unit_cube();
    tris += 12;
    glDisable(GL_BLEND);
    glPopMatrix();

    /* 3. 2D HUD Overlay */
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, (double)w, (double)h, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glBegin(GL_QUADS);
    glColor4f(0.04f, 0.07f, 0.14f, 0.72f);
    glVertex2f(10.0f, 10.0f);
    glVertex2f(370.0f, 10.0f);
    glVertex2f(370.0f, 74.0f);
    glVertex2f(10.0f, 74.0f);
    glEnd();
    tris += 2;

    char line1[64], line2[64], line3[64];
    snprintf(line1, sizeof(line1), "ARCTIAN GL 1.X / EGL 1.4");
    snprintf(line2, sizeof(line2), "FPS:%3d  TRIS:%3d  %dx%d", fps, tris, w, h);
    snprintf(line3, sizeof(line3), "SPACE:PAUSE  L:LIGHT  T:FILTER  ESC:EXIT");

    glColor4f(0.22f, 0.75f, 0.98f, 1.0f);
    draw_hud_text(20.0f, 18.0f, 2.0f, line1);
    glColor4f(0.92f, 0.95f, 1.00f, 1.0f);
    draw_hud_text(20.0f, 36.0f, 2.0f, line2);
    glColor4f(0.65f, 0.76f, 0.90f, 0.95f);
    draw_hud_text(20.0f, 54.0f, 1.5f, line3);

    glDisable(GL_BLEND);
    return tris;
}

static int run_headless_test(void) {
    const int W = 320, H = 240;
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint maj = 0, min = 0;
    if (!eglInitialize(dpy, &maj, &min)) {
        fprintf(stderr, "headless-test: eglInitialize failed (0x%x)\n", eglGetError());
        return 1;
    }

    static const EGLint cfg_attrs[] = {
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &ncfg) || ncfg < 1) {
        fprintf(stderr, "headless-test: eglChooseConfig failed\n");
        return 1;
    }

    EGLint surf_attrs[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
    /* Test EGL_DEFAULT_DISPLAY without a window (win = 0 -> headless offscreen buffer) */
    EGLSurface surf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)0, surf_attrs);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "headless-test: eglCreateWindowSurface(0) failed\n");
        return 1;
    }

    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, NULL);
    if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx)) {
        fprintf(stderr, "headless-test: eglCreateContext/MakeCurrent failed\n");
        return 1;
    }

    GLuint tex_ids[2] = {0, 0};
    glGenTextures(2, tex_ids);
    make_textures(tex_ids);

    /* 1. Render full spinning textured 3D cube + HUD */
    int tris = render_frame(W, H, tex_ids, 25.0f, 42.0f, 4.6f, 1, 60);
    eglSwapBuffers(dpy, surf);

    uint8_t *rgba = (uint8_t *)malloc((size_t)W * (size_t)H * 4u);
    if (!rgba) return 1;
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);

    int non_black = 0;
    int bright_3d = 0;
    uint32_t distinct[256];
    int distinct_cnt = 0;

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const uint8_t *p = rgba + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            uint32_t rgb = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
            if (p[0] > 0 || p[1] > 0 || p[2] > 0) non_black++;
            if (p[0] > 35 || p[1] > 70 || p[2] > 100) bright_3d++;
            if (distinct_cnt < 256) {
                uint32_t q = rgb & 0xF0F0F0u;
                int seen = 0;
                for (int k = 0; k < distinct_cnt; k++) {
                    if (distinct[k] == q) { seen = 1; break; }
                }
                if (!seen) distinct[distinct_cnt++] = q;
            }
        }
    }

    /* 2. Z-buffer occlusion test */
    glViewport(0, 0, W, H);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(60.0, (double)W / (double)H, 0.5, 20.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* Draw near textured blue-cyan quad at z = -2.0 */
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex_ids[0]);
    glColor3f(1.0f, 1.0f, 1.0f);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex3f(-1.0f, -1.0f, -2.0f);
    glTexCoord2f(1.0f, 0.0f); glVertex3f( 1.0f, -1.0f, -2.0f);
    glTexCoord2f(1.0f, 1.0f); glVertex3f( 1.0f,  1.0f, -2.0f);
    glTexCoord2f(0.0f, 1.0f); glVertex3f(-1.0f,  1.0f, -2.0f);
    glEnd();

    /* Draw far red quad at z = -5.0: MUST be rejected by Z-buffer */
    glDisable(GL_TEXTURE_2D);
    glColor3f(1.0f, 0.0f, 0.0f);
    glBegin(GL_QUADS);
    glVertex3f(-3.0f, -3.0f, -5.0f);
    glVertex3f( 3.0f, -3.0f, -5.0f);
    glVertex3f( 3.0f,  3.0f, -5.0f);
    glVertex3f(-3.0f,  3.0f, -5.0f);
    glEnd();

    uint8_t center_px[4] = {0};
    glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center_px);
    int zbuf_reject_ok = (center_px[2] > center_px[0] + 40);

    /* Draw even closer green quad at z = -1.0: MUST pass Z-buffer */
    glColor3f(0.0f, 1.0f, 0.0f);
    glBegin(GL_QUADS);
    glVertex3f(-0.5f, -0.5f, -1.0f);
    glVertex3f( 0.5f, -0.5f, -1.0f);
    glVertex3f( 0.5f,  0.5f, -1.0f);
    glVertex3f(-0.5f,  0.5f, -1.0f);
    glEnd();

    uint8_t center_px2[4] = {0};
    glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center_px2);
    int zbuf_accept_ok = (center_px2[1] > 200 && center_px2[0] < 30 && center_px2[2] < 30);

    /* 3. Alpha blending test */
    glDisable(GL_DEPTH_TEST);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, 0, H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(1.0f, 0.0f, 0.0f, 0.5f);
    glBegin(GL_QUADS);
    glVertex2f(0, 0); glVertex2f((GLfloat)W, 0);
    glVertex2f((GLfloat)W, (GLfloat)H); glVertex2f(0, (GLfloat)H);
    glEnd();
    uint8_t blend_px[4] = {0};
    glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, blend_px);
    int blend_ok = (blend_px[0] > 100 && blend_px[2] > 100 && blend_px[1] < 20);

    printf("[gl_cube --headless-test] EGL=%d.%d GL=\"%s\" (%s)\n",
           maj, min, (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
    printf("  scene: tris=%d non_black=%d/%d bright_3d=%d distinct_colors=%d\n",
           tris, non_black, W * H, bright_3d, distinct_cnt);
    printf("  zbuf_reject_far=%s (rgb=%u,%u,%u) zbuf_accept_near=%s (rgb=%u,%u,%u) blend=%s (rgb=%u,%u,%u)\n",
           zbuf_reject_ok ? "PASS" : "FAIL", center_px[0], center_px[1], center_px[2],
           zbuf_accept_ok ? "PASS" : "FAIL", center_px2[0], center_px2[1], center_px2[2],
           blend_ok ? "PASS" : "FAIL", blend_px[0], blend_px[1], blend_px[2]);

    free(rgba);
    glDeleteTextures(2, tex_ids);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    eglDestroySurface(dpy, surf);
    eglTerminate(dpy);

    if (non_black < W * H / 2 || bright_3d < 4000 || distinct_cnt < 12 ||
        !zbuf_reject_ok || !zbuf_accept_ok || !blend_ok) {
        fprintf(stderr, "headless-test: FAILED\n");
        return 1;
    }
    printf("headless-test: ALL CHECKS PASSED\n");
    return 0;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--headless-test") == 0) {
            return run_headless_test();
        }
    }

    int win_w = 720;
    int win_h = 520;

    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint maj = 0, min = 0;
    if (!eglInitialize(dpy, &maj, &min)) {
        fprintf(stderr, "gl_cube: eglInitialize failed\n");
        return 1;
    }

    static const EGLint cfg_attrs[] = {
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &ncfg) || ncfg < 1) {
        fprintf(stderr, "gl_cube: eglChooseConfig failed\n");
        return 1;
    }

    ArctianEGLWindow nw;
    memset(&nw, 0, sizeof(nw));
    nw.magic = EGL_ARCTIAN_WINDOW_MAGIC;
    nw.title = "Arctian OpenGL 3D Cube";
    nw.width = win_w;
    nw.height = win_h;
    nw.fd = -1;

    EGLSurface surf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)&nw, NULL);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "gl_cube: eglCreateWindowSurface failed (0x%x)\n", eglGetError());
        eglTerminate(dpy);
        return 1;
    }

    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, NULL);
    if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx)) {
        fprintf(stderr, "gl_cube: eglCreateContext/MakeCurrent failed\n");
        eglDestroySurface(dpy, surf);
        eglTerminate(dpy);
        return 1;
    }

    GLuint tex_ids[2] = {0, 0};
    glGenTextures(2, tex_ids);
    make_textures(tex_ids);

    int running = 1;
    int paused = 0;
    int use_lighting = 1;
    int linear_filter = 1;
    int dragging = 0;
    int last_mx = 0, last_my = 0;

    float rot_x = 22.0f;
    float rot_y = 35.0f;
    float cam_dist = 4.6f;

    uint64_t last_t = now_ms();
    uint64_t fps_t = last_t;
    int fps_frames = 0;
    int fps_val = 60;

    while (running) {
        ArctianEGLEvent ev;
        while (eglArctianPollEvent(dpy, surf, &ev, 0) > 0) {
            if (ev.type == 8u) { /* ARCTIAN_EV_CLOSE */
                running = 0;
            } else if (ev.type == 7u) { /* ARCTIAN_EV_RESIZE */
                eglQuerySurface(dpy, surf, EGL_WIDTH, &win_w);
                eglQuerySurface(dpy, surf, EGL_HEIGHT, &win_h);
            } else if (ev.type == 5u) { /* ARCTIAN_EV_KEY_DOWN */
                if (ev.key == 27u || ev.key == 'q' || ev.key == 'Q') {
                    running = 0;
                } else if (ev.key == ' ') {
                    paused = !paused;
                } else if (ev.key == 'l' || ev.key == 'L') {
                    use_lighting = !use_lighting;
                } else if (ev.key == 't' || ev.key == 'T') {
                    linear_filter = !linear_filter;
                    GLint filt = linear_filter ? GL_LINEAR : GL_NEAREST;
                    for (int i = 0; i < 2; i++) {
                        glBindTexture(GL_TEXTURE_2D, tex_ids[i]);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
                    }
                }
            } else if (ev.type == 2u && ev.delta == 1) { /* ARCTIAN_EV_MOUSE_DOWN */
                dragging = 1;
                last_mx = ev.x;
                last_my = ev.y;
            } else if (ev.type == 3u && ev.delta == 1) { /* ARCTIAN_EV_MOUSE_UP */
                dragging = 0;
            } else if (ev.type == 1u && dragging) { /* ARCTIAN_EV_MOUSE_MOVE */
                rot_y += (float)(ev.x - last_mx) * 0.6f;
                rot_x += (float)(ev.y - last_my) * 0.6f;
                last_mx = ev.x;
                last_my = ev.y;
            } else if (ev.type == 4u) { /* ARCTIAN_EV_MOUSE_WHEEL */
                cam_dist -= (float)ev.delta * 0.25f;
                if (cam_dist < 2.4f) cam_dist = 2.4f;
                if (cam_dist > 10.0f) cam_dist = 10.0f;
            }
        }

        uint64_t cur_t = now_ms();
        float dt = (cur_t > last_t) ? (float)(cur_t - last_t) * 0.001f : 0.016f;
        if (dt > 0.1f) dt = 0.1f;
        last_t = cur_t;

        if (!paused && !dragging) {
            rot_y += 42.0f * dt;
            rot_x += 19.0f * dt;
        }

        eglQuerySurface(dpy, surf, EGL_WIDTH, &win_w);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &win_h);
        render_frame(win_w, win_h, tex_ids, rot_x, rot_y, cam_dist, use_lighting, fps_val);
        eglSwapBuffers(dpy, surf);

        fps_frames++;
        if (cur_t - fps_t >= 1000ull) {
            fps_val = fps_frames;
            fps_frames = 0;
            fps_t = cur_t;
        }

        struct timespec req = { 0, 16000000L };
        nanosleep(&req, NULL);
    }

    glDeleteTextures(2, tex_ids);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    eglDestroySurface(dpy, surf);
    eglTerminate(dpy);
    return 0;
}
