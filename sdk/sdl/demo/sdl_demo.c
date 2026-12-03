#include <SDL2/SDL.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FB_W 320
#define FB_H 200
#define MAP_W 16
#define MAP_H 16
#define TEX_SZ 32
#define MAX_ORBS 10

static const uint8_t g_world_map[MAP_H][MAP_W] = {
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
    {1,0,0,0,0,0,2,0,0,0,3,0,0,0,0,1},
    {1,0,0,0,0,0,2,0,0,0,3,0,0,4,0,1},
    {1,0,0,2,2,0,0,0,0,0,0,0,0,4,0,1},
    {1,0,0,2,0,0,0,3,3,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,3,0,0,0,4,4,0,0,1},
    {1,2,2,0,0,0,0,0,0,0,0,4,0,0,0,1},
    {1,0,0,0,0,4,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,4,0,0,0,2,2,0,0,3,0,1},
    {1,0,3,0,0,0,0,0,0,2,0,0,0,3,0,1},
    {1,0,3,3,0,0,0,1,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,1,0,0,4,0,0,0,0,1},
    {1,0,0,2,0,0,0,0,0,0,4,4,0,2,0,1},
    {1,0,0,2,0,3,0,0,0,0,0,0,0,2,0,1},
    {1,0,0,0,0,3,0,0,0,0,0,0,0,0,0,1},
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}
};

typedef struct {
    double x, y;
    double vx, vy;
    int alive;
    uint32_t color;
    double respawn_at;
} Orb;

static uint32_t g_fb[FB_W * FB_H];
static double   g_zbuf[FB_W];
static uint32_t g_textures[4][TEX_SZ * TEX_SZ];
static Orb      g_orbs[MAX_ORBS];
static SDL_AudioDeviceID g_audio_dev = 0;

static void synth_beep(int freq_start, int freq_end, int ms, float amp) {
    if (!g_audio_dev) return;
    if (SDL_GetQueuedAudioSize(g_audio_dev) > 24000u) return;

    const int rate = 22050;
    int samples = (rate * ms) / 1000;
    if (samples <= 0 || samples > 8192) return;

    int16_t buf[8192];
    double phase = 0.0;
    for (int i = 0; i < samples; i++) {
        double t = (double)i / (double)samples;
        double f = (double)freq_start + ((double)freq_end - (double)freq_start) * t;
        double env = (1.0 - t);
        phase += (2.0 * 3.14159265358979 * f) / (double)rate;
        double wave = (sin(phase) >= 0.0) ? 1.0 : -1.0;
        buf[i] = (int16_t)(wave * env * (double)amp * 16000.0);
    }
    SDL_QueueAudio(g_audio_dev, buf, (Uint32)(samples * (int)sizeof(int16_t)));
}

static void generate_textures(void) {
    for (int y = 0; y < TEX_SZ; y++) {
        for (int x = 0; x < TEX_SZ; x++) {
            int idx = y * TEX_SZ + x;
            int border = (x == 0 || y == 0 || x == TEX_SZ - 1 || y == TEX_SZ - 1);

            /* 0: Cyan cyber-grid steel */
            uint32_t c0 = border ? 0xFF0B2538u : (((x % 8 == 0) || (y % 8 == 0)) ? 0xFF1D6FA5u : 0xFF133854u);
            if ((x >= 12 && x < 20) && (y >= 12 && y < 20)) c0 = 0xFF38BDF8u;
            g_textures[0][idx] = c0;

            /* 1: Brick red-orange */
            int brick_row = (y / 8);
            int bx = (x + (brick_row & 1) * 8) % 16;
            int mortar = (y % 8 == 0) || (bx == 0);
            uint32_t c1 = mortar ? 0xFF2B1B17u : (((x ^ y) & 4) ? 0xFFB8442Au : 0xFF9E3620u);
            g_textures[1][idx] = c1;

            /* 2: Emerald matrix circuit */
            uint32_t c2 = border ? 0xFF0A2E1Du : 0xFF11472Eu;
            if ((x == 16 || y == 16) && ((x + y) & 2)) c2 = 0xFF22C55Eu;
            g_textures[2][idx] = c2;

            /* 3: Gold / Amber caution */
            int stripe = ((x + y) / 6) & 1;
            uint32_t c3 = border ? 0xFF3A2808u : (stripe ? 0xFFEAB308u : 0xFF5C430Du);
            g_textures[3][idx] = c3;
        }
    }
}

static uint32_t shade_color(uint32_t col, double dist, int side) {
    double factor = 1.0 / (1.0 + dist * dist * 0.045);
    if (side) factor *= 0.72;
    if (factor < 0.14) factor = 0.14;
    if (factor > 1.0) factor = 1.0;

    uint32_t r = (uint32_t)(((col >> 16) & 0xFFu) * factor);
    uint32_t g = (uint32_t)(((col >> 8) & 0xFFu) * factor);
    uint32_t b = (uint32_t)((col & 0xFFu) * factor);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void spawn_orbs(void) {
    static const double coords[MAX_ORBS][2] = {
        { 3.5,  2.5}, { 8.5,  2.5}, {12.5,  2.5}, { 5.5,  5.5}, {13.5,  6.5},
        { 3.5,  8.5}, { 8.5,  8.5}, {12.5, 10.5}, { 5.5, 13.5}, {11.5, 13.5}
    };
    static const uint32_t cols[4] = { 0xFFEF4444u, 0xFF38BDF8u, 0xFF22C55Eu, 0xFFF59E0Bu };
    for (int i = 0; i < MAX_ORBS; i++) {
        g_orbs[i].x = coords[i][0];
        g_orbs[i].y = coords[i][1];
        g_orbs[i].vx = ((i & 1) ? 0.85 : -0.85);
        g_orbs[i].vy = ((i & 2) ? 0.65 : -0.65);
        g_orbs[i].alive = 1;
        g_orbs[i].color = cols[i & 3];
        g_orbs[i].respawn_at = 0.0;
    }
}

static int can_walk(double x, double y) {
    const double margin = 0.22;
    int x0 = (int)(x - margin), x1 = (int)(x + margin);
    int y0 = (int)(y - margin), y1 = (int)(y + margin);
    if (x0 < 0 || y0 < 0 || x1 >= MAP_W || y1 >= MAP_H) return 0;
    return g_world_map[y0][x0] == 0 && g_world_map[y0][x1] == 0 &&
           g_world_map[y1][x0] == 0 && g_world_map[y1][x1] == 0;
}

static void render_scene(double px, double py, double dirx, double diry,
                         double planex, double planey, double now_s, double recoil) {
    /* Sky & floor gradients */
    for (int y = 0; y < FB_H; y++) {
        uint32_t row_col;
        if (y < FB_H / 2) {
            int t = (y * 40) / (FB_H / 2);
            row_col = 0xFF000000u | ((uint32_t)(10 + t / 2) << 16) |
                      ((uint32_t)(14 + t / 2) << 8) | (uint32_t)(28 + t);
        } else {
            int dy = y - FB_H / 2;
            int t = (dy * 52) / (FB_H / 2);
            row_col = 0xFF000000u | ((uint32_t)(18 + t / 2) << 16) |
                      ((uint32_t)(20 + t / 2) << 8) | (uint32_t)(26 + t);
        }
        uint32_t *row = g_fb + y * FB_W;
        for (int x = 0; x < FB_W; x++) row[x] = row_col;
    }

    /* Wall raycasting */
    for (int x = 0; x < FB_W; x++) {
        double cam_x = 2.0 * x / (double)FB_W - 1.0;
        double ray_dx = dirx + planex * cam_x;
        double ray_dy = diry + planey * cam_x;

        int map_x = (int)px;
        int map_y = (int)py;
        double delta_x = (ray_dx == 0.0) ? 1e30 : fabs(1.0 / ray_dx);
        double delta_y = (ray_dy == 0.0) ? 1e30 : fabs(1.0 / ray_dy);

        double side_x, side_y;
        int step_x, step_y;
        if (ray_dx < 0.0) { step_x = -1; side_x = (px - map_x) * delta_x; }
        else              { step_x =  1; side_x = (map_x + 1.0 - px) * delta_x; }
        if (ray_dy < 0.0) { step_y = -1; side_y = (py - map_y) * delta_y; }
        else              { step_y =  1; side_y = (map_y + 1.0 - py) * delta_y; }

        int hit = 0, side = 0, tile = 1;
        for (int step = 0; step < 64 && !hit; step++) {
            if (side_x < side_y) { side_x += delta_x; map_x += step_x; side = 0; }
            else                 { side_y += delta_y; map_y += step_y; side = 1; }
            if (map_x < 0 || map_y < 0 || map_x >= MAP_W || map_y >= MAP_H) {
                hit = 1; tile = 1;
            } else if (g_world_map[map_y][map_x] > 0) {
                hit = 1; tile = g_world_map[map_y][map_x];
            }
        }

        double dist = side ? (side_y - delta_y) : (side_x - delta_x);
        if (dist < 0.05) dist = 0.05;
        g_zbuf[x] = dist;

        int line_h = (int)((double)FB_H / dist);
        int draw_start = -line_h / 2 + FB_H / 2;
        int draw_end   =  line_h / 2 + FB_H / 2;
        int y0 = (draw_start < 0) ? 0 : draw_start;
        int y1 = (draw_end >= FB_H) ? (FB_H - 1) : draw_end;

        double wall_x = side ? (px + dist * ray_dx) : (py + dist * ray_dy);
        wall_x -= floor(wall_x);
        int tex_x = (int)(wall_x * (double)TEX_SZ);
        if (tex_x < 0) tex_x = 0;
        if (tex_x >= TEX_SZ) tex_x = TEX_SZ - 1;

        int tex_id = (tile >= 1 && tile <= 4) ? (tile - 1) : 0;
        double step_tex = (double)TEX_SZ / (double)(line_h > 0 ? line_h : 1);
        double tex_pos = (double)(y0 - FB_H / 2 + line_h / 2) * step_tex;

        for (int y = y0; y <= y1; y++) {
            int tex_y = ((int)tex_pos) & (TEX_SZ - 1);
            tex_pos += step_tex;
            uint32_t col = g_textures[tex_id][tex_y * TEX_SZ + tex_x];
            g_fb[y * FB_W + x] = shade_color(col, dist, side);
        }
    }

    /* Sort & draw glowing target orbs */
    int order[MAX_ORBS];
    double dists[MAX_ORBS];
    int n_alive = 0;
    for (int i = 0; i < MAX_ORBS; i++) {
        if (!g_orbs[i].alive) continue;
        order[n_alive] = i;
        double dx = g_orbs[i].x - px;
        double dy = g_orbs[i].y - py;
        dists[n_alive] = dx * dx + dy * dy;
        n_alive++;
    }
    for (int i = 0; i < n_alive - 1; i++) {
        for (int j = i + 1; j < n_alive; j++) {
            if (dists[j] > dists[i]) {
                double td = dists[i]; dists[i] = dists[j]; dists[j] = td;
                int ti = order[i]; order[i] = order[j]; order[j] = ti;
            }
        }
    }

    double inv_det = 1.0 / (planex * diry - dirx * planey);
    for (int i = 0; i < n_alive; i++) {
        Orb *o = &g_orbs[order[i]];
        double sx = o->x - px;
        double sy = o->y - py;
        double tx = inv_det * (diry * sx - dirx * sy);
        double ty = inv_det * (-planey * sx + planex * sy);
        if (ty <= 0.15) continue;

        int screen_x = (int)((FB_W / 2.0) * (1.0 + tx / ty));
        int sz = (int)fabs((double)FB_H / ty * 0.48);
        int bob = (int)(sin(now_s * 5.0 + (double)order[i]) * (double)sz * 0.12);
        int cy = FB_H / 2 + bob;
        int rad = sz / 2;
        if (rad < 2) rad = 2;
        if (rad > FB_H) rad = FB_H;

        int x0 = screen_x - rad, x1 = screen_x + rad;
        int y0 = cy - rad, y1 = cy + rad;
        for (int x = (x0 < 0 ? 0 : x0); x <= (x1 >= FB_W ? FB_W - 1 : x1); x++) {
            if (ty >= g_zbuf[x]) continue;
            int dx = x - screen_x;
            for (int y = (y0 < 0 ? 0 : y0); y <= (y1 >= FB_H ? FB_H - 1 : y1); y++) {
                int dy = y - cy;
                int d2 = dx * dx + dy * dy;
                int r2 = rad * rad;
                if (d2 <= r2) {
                    uint32_t col = (d2 * 4 < r2) ? 0xFFFFFFFFu : o->color;
                    g_fb[y * FB_W + x] = shade_color(col, ty * 0.55, 0);
                }
            }
        }
    }

    /* Simple blaster sprite + muzzle flash */
    int gun_x = FB_W / 2 - 14;
    int gun_y = FB_H - 34 + (int)(recoil * 12.0);
    for (int gy = 0; gy < 34; gy++) {
        int py_gun = gun_y + gy;
        if (py_gun < 0 || py_gun >= FB_H) continue;
        for (int gx = 0; gx < 28; gx++) {
            if (gy < 12 && (gx < 9 || gx >= 19)) continue;
            uint32_t gc = ((gx == 13 || gx == 14) && gy < 18) ? 0xFF38BDF8u :
                          ((gx < 4 || gx >= 24) ? 0xFF1F2937u : 0xFF4B5563u);
            g_fb[py_gun * FB_W + (gun_x + gx)] = gc;
        }
    }
    if (recoil > 0.35) {
        for (int fy = -8; fy <= 8; fy++) {
            for (int fx = -8; fx <= 8; fx++) {
                if (fx * fx + fy * fy <= 64) {
                    int px_f = FB_W / 2 + fx;
                    int py_f = gun_y - 4 + fy;
                    if (px_f >= 0 && px_f < FB_W && py_f >= 0 && py_f < FB_H)
                        g_fb[py_f * FB_W + px_f] = (fx * fx + fy * fy <= 18) ? 0xFFFFFFFFu : 0xFF38BDF8u;
                }
            }
        }
    }
}

static void draw_hud(SDL_Renderer *ren, int win_w, int win_h,
                     double px, double py, int score, int hits,
                     SDL_bool rel_mode, int fps) {
    /* Minimap */
    const int cell = 6;
    const int mx0 = 12, my0 = 12;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 10, 14, 22, 190);
    SDL_Rect map_bg = { mx0 - 3, my0 - 3, MAP_W * cell + 6, MAP_H * cell + 6 };
    SDL_RenderFillRect(ren, &map_bg);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, 59, 130, 246, 255);
    SDL_RenderDrawRect(ren, &map_bg);

    for (int y = 0; y < MAP_H; y++) {
        for (int x = 0; x < MAP_W; x++) {
            uint8_t t = g_world_map[y][x];
            if (t == 0) continue;
            if (t == 1) SDL_SetRenderDrawColor(ren, 56, 189, 248, 255);
            else if (t == 2) SDL_SetRenderDrawColor(ren, 220, 80, 50, 255);
            else if (t == 3) SDL_SetRenderDrawColor(ren, 34, 197, 94, 255);
            else SDL_SetRenderDrawColor(ren, 234, 179, 8, 255);
            SDL_Rect r = { mx0 + x * cell, my0 + y * cell, cell, cell };
            SDL_RenderFillRect(ren, &r);
        }
    }
    for (int i = 0; i < MAX_ORBS; i++) {
        if (!g_orbs[i].alive) continue;
        SDL_SetRenderDrawColor(ren, 248, 113, 113, 255);
        SDL_Rect r = { mx0 + (int)(g_orbs[i].x * cell) - 1, my0 + (int)(g_orbs[i].y * cell) - 1, 3, 3 };
        SDL_RenderFillRect(ren, &r);
    }
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    SDL_Rect pr = { mx0 + (int)(px * cell) - 2, my0 + (int)(py * cell) - 2, 4, 4 };
    SDL_RenderFillRect(ren, &pr);

    /* Center crosshair */
    int cx = win_w / 2, cy = win_h / 2;
    SDL_SetRenderDrawColor(ren, 56, 189, 248, 255);
    SDL_RenderDrawLine(ren, cx - 8, cy, cx - 3, cy);
    SDL_RenderDrawLine(ren, cx + 3, cy, cx + 8, cy);
    SDL_RenderDrawLine(ren, cx, cy - 8, cx, cy - 3);
    SDL_RenderDrawLine(ren, cx, cy + 3, cx, cy + 8);

    /* Top-right status bar (Score / Hits / Pointer Lock / FPS) */
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 10, 14, 22, 195);
    SDL_Rect bar = { win_w - 190, 12, 178, 34 };
    SDL_RenderFillRect(ren, &bar);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, rel_mode ? 34 : 234, rel_mode ? 197 : 179, rel_mode ? 94 : 8, 255);
    SDL_RenderDrawRect(ren, &bar);

    /* Score progress bar inside HUD */
    int fill_w = (score % 1000) * 164 / 1000;
    if (fill_w < 6 && score > 0) fill_w = 6;
    SDL_SetRenderDrawColor(ren, 30, 41, 59, 255);
    SDL_Rect s_bg = { win_w - 183, 20, 164, 8 };
    SDL_RenderFillRect(ren, &s_bg);
    SDL_SetRenderDrawColor(ren, 56, 189, 248, 255);
    SDL_Rect s_fg = { win_w - 183, 20, fill_w, 8 };
    SDL_RenderFillRect(ren, &s_fg);

    /* Hits pips + FPS indicator pip */
    int pips = hits > 12 ? 12 : hits;
    for (int i = 0; i < pips; i++) {
        SDL_SetRenderDrawColor(ren, 34, 197, 94, 255);
        SDL_Rect p = { win_w - 183 + i * 11, 33, 8, 6 };
        SDL_RenderFillRect(ren, &p);
    }
    (void)fps;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "Arctian SDL2 3D Raycaster (WASD/Arrows, Mouse/Click=Shoot, M=Grab, F11=Full)",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        640, 400,
        SDL_WINDOW_RESIZABLE
    );
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING, FB_W, FB_H);
    if (!ren || !tex) {
        fprintf(stderr, "Renderer/Texture init failed: %s\n", SDL_GetError());
        if (tex) SDL_DestroyTexture(tex);
        if (ren) SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 22050;
    want.format = AUDIO_S16LSB;
    want.channels = 1;
    want.samples = 512;
    g_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_audio_dev) {
        SDL_PauseAudioDevice(g_audio_dev, 0);
        synth_beep(330, 660, 90, 0.35f);
    }

    generate_textures();
    spawn_orbs();

    double px = 2.0, py = 2.0;
    double dirx = 1.0, diry = 0.0;
    double planex = 0.0, planey = 0.66;

    double move_fwd_until = 0.0, move_back_until = 0.0;
    double strafe_l_until = 0.0, strafe_r_until = 0.0;
    double turn_l_until = 0.0, turn_r_until = 0.0;
    double recoil = 0.0;

    int score = 0, hits = 0;
    int running = 1;
    int fullscreen = 0;
    SDL_bool rel_mode = SDL_FALSE;
    int mouse_drag = 0;

    Uint64 last_ticks = SDL_GetTicks64();
    Uint64 fps_timer = last_ticks;
    int fps_frames = 0, fps = 60;

    while (running) {
        Uint64 now_ticks = SDL_GetTicks64();
        double dt = (double)(now_ticks - last_ticks) / 1000.0;
        if (dt > 0.05) dt = 0.05;
        if (dt < 0.001) dt = 0.001;
        last_ticks = now_ticks;
        double now_s = (double)now_ticks / 1000.0;

        int fire_req = 0;
        double mouse_turn = 0.0;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    running = 0;
                    break;
                case SDL_KEYDOWN: {
                    SDL_Keycode k = ev.key.keysym.sym;
                    if (k == SDLK_ESCAPE) {
                        if (rel_mode) {
                            rel_mode = SDL_FALSE;
                            SDL_SetRelativeMouseMode(SDL_FALSE);
                        } else {
                            running = 0;
                        }
                    } else if (k == 'w' || k == SDLK_UP) {
                        move_fwd_until = now_s + 0.14;
                    } else if (k == 's' || k == SDLK_DOWN) {
                        move_back_until = now_s + 0.14;
                    } else if (k == 'a') {
                        strafe_l_until = now_s + 0.14;
                    } else if (k == 'd') {
                        strafe_r_until = now_s + 0.14;
                    } else if (k == 'q' || k == SDLK_LEFT) {
                        turn_l_until = now_s + 0.14;
                    } else if (k == 'e' || k == SDLK_RIGHT) {
                        turn_r_until = now_s + 0.14;
                    } else if (k == ' ' || k == SDLK_RETURN) {
                        fire_req = 1;
                    } else if (k == 'm' || k == SDLK_TAB) {
                        rel_mode = rel_mode ? SDL_FALSE : SDL_TRUE;
                        SDL_SetRelativeMouseMode(rel_mode);
                    } else if (k == 'f') {
                        fullscreen = !fullscreen;
                        SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                    }
                    break;
                }
                case SDL_MOUSEMOTION:
                    if (rel_mode || mouse_drag) {
                        mouse_turn += (double)ev.motion.xrel * 0.0055;
                    }
                    break;
                case SDL_MOUSEBUTTONDOWN:
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        fire_req = 1;
                        mouse_drag = 1;
                    } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                        rel_mode = rel_mode ? SDL_FALSE : SDL_TRUE;
                        SDL_SetRelativeMouseMode(rel_mode);
                    }
                    break;
                case SDL_MOUSEBUTTONUP:
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        mouse_drag = 0;
                    }
                    break;
                default:
                    break;
            }
        }

        double rot = mouse_turn;
        if (now_s < turn_l_until) rot -= 2.3 * dt;
        if (now_s < turn_r_until) rot += 2.3 * dt;
        if (rot != 0.0) {
            double c = cos(rot), s = sin(rot);
            double odx = dirx;
            dirx = dirx * c - diry * s;
            diry = odx * s + diry * c;
            double opx = planex;
            planex = planex * c - planey * s;
            planey = opx * s + planey * c;
        }

        double fwd = 0.0, str = 0.0;
        if (now_s < move_fwd_until)  fwd += 3.6 * dt;
        if (now_s < move_back_until) fwd -= 3.6 * dt;
        if (now_s < strafe_l_until)  str -= 3.0 * dt;
        if (now_s < strafe_r_until)  str += 3.0 * dt;

        if (fwd != 0.0 || str != 0.0) {
            double nx = px + dirx * fwd - diry * str;
            double ny = py + diry * fwd + dirx * str;
            int moved = 0;
            if (can_walk(nx, py)) { px = nx; moved = 1; }
            if (can_walk(px, ny)) { py = ny; moved = 1; }
            if (!moved) synth_beep(120, 80, 35, 0.2f);
        }

        /* Update orbs */
        for (int i = 0; i < MAX_ORBS; i++) {
            Orb *o = &g_orbs[i];
            if (!o->alive) {
                if (now_s >= o->respawn_at) {
                    o->alive = 1;
                }
                continue;
            }
            double nx = o->x + o->vx * dt;
            double ny = o->y + o->vy * dt;
            if (!can_walk(nx, o->y)) o->vx = -o->vx;
            else o->x = nx;
            if (!can_walk(o->x, ny)) o->vy = -o->vy;
            else o->y = ny;
        }

        /* Handle laser fire */
        if (fire_req && recoil <= 0.15) {
            recoil = 1.0;
            synth_beep(880, 220, 75, 0.45f);
            int best = -1;
            double best_d = 1e9;
            for (int i = 0; i < MAX_ORBS; i++) {
                if (!g_orbs[i].alive) continue;
                double dx = g_orbs[i].x - px;
                double dy = g_orbs[i].y - py;
                double along = dx * dirx + dy * diry;
                double perp = fabs(dx * (-diry) + dy * dirx);
                if (along > 0.1 && along < g_zbuf[FB_W / 2] && perp < 0.35 && along < best_d) {
                    best_d = along;
                    best = i;
                }
            }
            if (best >= 0) {
                g_orbs[best].alive = 0;
                g_orbs[best].respawn_at = now_s + 4.0;
                score += 100;
                hits++;
                synth_beep(520, 1240, 110, 0.55f);
            }
        }
        if (recoil > 0.0) {
            recoil -= dt * 4.5;
            if (recoil < 0.0) recoil = 0.0;
        }

        render_scene(px, py, dirx, diry, planex, planey, now_s, recoil);
        SDL_UpdateTexture(tex, NULL, g_fb, FB_W * (int)sizeof(uint32_t));
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);

        int win_w = 640, win_h = 400;
        SDL_GetRendererOutputSize(ren, &win_w, &win_h);
        draw_hud(ren, win_w, win_h, px, py, score, hits, rel_mode, fps);
        SDL_RenderPresent(ren);

        fps_frames++;
        if (now_ticks - fps_timer >= 1000u) {
            fps = fps_frames;
            fps_frames = 0;
            fps_timer = now_ticks;
        }
        SDL_Delay(16);
    }

    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
