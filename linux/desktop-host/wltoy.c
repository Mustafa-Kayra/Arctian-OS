/*
 * wltoy.c — Arctian Wayland compositor'u için test istemcisi.
 *
 * xdg_toplevel + wl_shm yüzeyi açar, kare geri çağrılarıyla animasyonlu
 * gradyan çizer. Amaç: compositor'un pencere/blit/girdi yolunu
 * kanıtlamak (Firefox'tan önceki basamak taşı).
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdint.h>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

static struct wl_display *disp;
static struct wl_registry *registry;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_keyboard *kbd;
static struct wl_pointer *ptr;
static int kbd_keymap_ok, kbd_enter_ok, ptr_enter_ok;
static struct xdg_wm_base *wm;
static struct xdg_surface *xdg;
static struct xdg_toplevel *top;
static struct wl_surface *surf;
static struct wl_callback *frame_cb;
static struct wl_buffer *buf_res;

static int W = 480, H = 300;
static uint8_t *pix;
static size_t pix_size;
static uint32_t tick;
static int configured;

static int memfd_alloc(size_t size) {
    int fd = (int)syscall(SYS_memfd_create, "wltoy", 0);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size)) { close(fd); return -1; }
    return fd;
}

static struct wl_buffer *make_buffer(void) {
    pix_size = (size_t)W * H * 4;
    int fd = memfd_alloc(pix_size);
    if (fd < 0) return NULL;
    /* ARCTIAN_WLTOY_RESIZE=1: küçük havuzla başla, wl_shm_pool.resize ile
     * büyüt — compositor'ün resize yolunu gerçekten sınar. */
    int want_resize = getenv("ARCTIAN_WLTOY_RESIZE") != NULL;
    int32_t pool_size = want_resize ? (int32_t)(pix_size / 4) : (int32_t)pix_size;
    pix = mmap(NULL, pix_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pix == MAP_FAILED) { close(fd); return NULL; }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, pool_size);
    close(fd);
    if (want_resize) {
        wl_shm_pool_resize(pool, (int32_t)pix_size);
        fprintf(stderr, "[wltoy] pool resize: %d -> %d\n", pool_size, (int32_t)pix_size);
    }
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, W, H, W * 4,
                                                      WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    return buf;
}

static void draw(void) {
    for (int y = 0; y < H; y++) {
        uint32_t *row = (uint32_t *)(pix + (size_t)y * W * 4);
        for (int x = 0; x < W; x++) {
            uint8_t r = (uint8_t)(x * 255 / W);
            uint8_t g = (uint8_t)(y * 255 / H);
            uint8_t b = (uint8_t)(tick * 7);
            row[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        }
    }
    /* beyaz bant: compositor blit kanıtını kolaylaştırır */
    for (int y = H / 3; y < 2 * H / 3; y++) {
        uint32_t *row = (uint32_t *)(pix + (size_t)y * W * 4);
        for (int x = W / 4; x < 3 * W / 4; x++)
            row[x] = 0xFFFFFFFFu;
    }
}

static const struct wl_callback_listener frame_listener;

static void frame_done(void *data, struct wl_callback *cb, uint32_t t) {
    (void)data; (void)t;
    if ((tick % 30) == 0) fprintf(stderr, "[wltoy] frame %u\n", tick);
    wl_callback_destroy(cb);
    frame_cb = NULL;
    tick++;
    draw();
    wl_surface_attach(surf, buf_res, 0, 0);
    wl_surface_damage(surf, 0, 0, W, H);
    frame_cb = wl_surface_frame(surf);
    wl_callback_add_listener(frame_cb, &frame_listener, NULL);
    wl_surface_commit(surf);
}

static const struct wl_callback_listener frame_listener = { .done = frame_done };

static void xdg_surface_configure(void *data, struct xdg_surface *s,
                                  uint32_t serial) {
    (void)data;
    fprintf(stderr, "[wltoy] configure serial=%u\n", serial);
    xdg_surface_ack_configure(s, serial);
    configured = 1;
    draw();
    wl_surface_attach(surf, buf_res, 0, 0);
    wl_surface_damage(surf, 0, 0, W, H);
    frame_cb = wl_surface_frame(surf);
    wl_callback_add_listener(frame_cb, &frame_listener, NULL);
    wl_surface_commit(surf);
}

static const struct xdg_surface_listener xdg_surf_l = { .configure = xdg_surface_configure };

static void toplevel_configure(void *data, struct xdg_toplevel *t,
                               int32_t w, int32_t h, struct wl_array *states) {
    (void)data; (void)t; (void)states;
    if (w > 0 && h > 0) { W = w; H = h; }
}

static void toplevel_close(void *data, struct xdg_toplevel *t) {
    (void)data; (void)t;
    exit(0);
}

static const struct xdg_toplevel_listener top_l = {
    .configure = toplevel_configure,
    .close = toplevel_close,
};

static void wm_ping(void *data, struct xdg_wm_base *w, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(w, serial);
}

static const struct xdg_wm_base_listener wm_l = { .ping = wm_ping };

static void kbd_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd,
                       uint32_t size) {
    (void)d; (void)k; (void)fmt;
    if (fd >= 0) close(fd);
    kbd_keymap_ok = 1;
    fprintf(stderr, "[wltoy] keymap: %u bayt\n", size);
}
static void kbd_enter(void *d, struct wl_keyboard *k, uint32_t serial,
                      struct wl_surface *s, struct wl_array *keys) {
    (void)d; (void)k; (void)serial; (void)s; (void)keys;
    kbd_enter_ok = 1;
    fprintf(stderr, "[wltoy] keyboard enter\n");
}
static void kbd_leave(void *d, struct wl_keyboard *k, uint32_t serial,
                      struct wl_surface *s) {
    (void)d; (void)k; (void)serial; (void)s;
}
static void kbd_key(void *d, struct wl_keyboard *k, uint32_t serial,
                    uint32_t t, uint32_t code, uint32_t state) {
    (void)d; (void)k; (void)serial; (void)t; (void)state;
    fprintf(stderr, "[wltoy] key code=%u state=%u\n", code, state);
}
static void kbd_mods(void *d, struct wl_keyboard *k, uint32_t serial,
                     uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    (void)d; (void)k; (void)serial; (void)dep; (void)lat; (void)lock; (void)grp;
}
static void kbd_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)d; (void)k; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener kbd_l = {
    .keymap = kbd_keymap, .enter = kbd_enter, .leave = kbd_leave,
    .key = kbd_key, .modifiers = kbd_mods, .repeat_info = kbd_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)serial; (void)s; (void)x; (void)y;
    ptr_enter_ok = 1;
    fprintf(stderr, "[wltoy] pointer enter\n");
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *s) {
    (void)d; (void)p; (void)serial; (void)s;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t,
                       wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)t; (void)x; (void)y;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial,
                       uint32_t t, uint32_t btn, uint32_t state) {
    (void)d; (void)p; (void)serial; (void)t; (void)state;
    fprintf(stderr, "[wltoy] button %u state=%u\n", btn, state);
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis,
                     wl_fixed_t v) { (void)d; (void)p; (void)t; (void)axis; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_l = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
    .button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
    .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
    (void)d;
    fprintf(stderr, "[wltoy] seat caps=%u\n", caps);
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !kbd) {
        kbd = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(kbd, &kbd_l, NULL);
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ptr) {
        ptr = wl_seat_get_pointer(s);
        wl_pointer_add_listener(ptr, &ptr_l, NULL);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) {
    (void)d; (void)s;
    fprintf(stderr, "[wltoy] seat name=%s\n", n);
}
static const struct wl_seat_listener seat_l = { .capabilities = seat_caps,
                                                .name = seat_name };

static void registry_global(void *data, struct wl_registry *r, uint32_t name,
                            const char *iface, uint32_t ver) {
    (void)data;
    fprintf(stderr, "[wltoy] global %s v%u\n", iface, ver);
    if (!strcmp(iface, wl_compositor_interface.name))
        comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, wl_shm_interface.name))
        shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, xdg_wm_base_interface.name))
        wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name)) {
        seat = wl_registry_bind(r, name, &wl_seat_interface, 5);
        wl_seat_add_listener(seat, &seat_l, NULL);
    }
}

static void registry_remove(void *data, struct wl_registry *r, uint32_t name) {
    (void)data; (void)r; (void)name;
}

static const struct wl_registry_listener reg_l = {
    .global = registry_global,
    .global_remove = registry_remove,
};

int main(void) {
    disp = wl_display_connect(NULL);
    if (!disp) { fprintf(stderr, "[wltoy] wayland soketine bağlanılamadı\n"); return 1; }
    registry = wl_display_get_registry(disp);
    wl_registry_add_listener(registry, &reg_l, NULL);
    wl_display_roundtrip(disp);
    fprintf(stderr, "[wltoy] globaller: comp=%p shm=%p wm=%p seat=%p\n",
            (void *)comp, (void *)shm, (void *)wm, (void *)seat);
    if (!comp || !shm || !wm) {
        fprintf(stderr, "[wltoy] gerekli global'lar yok (compositor=%p shm=%p xdg=%p)\n",
                (void *)comp, (void *)shm, (void *)wm);
        return 1;
    }
    xdg_wm_base_add_listener(wm, &wm_l, NULL);

    surf = wl_compositor_create_surface(comp);
    xdg = xdg_wm_base_get_xdg_surface(wm, surf);
    xdg_surface_add_listener(xdg, &xdg_surf_l, NULL);
    top = xdg_surface_get_toplevel(xdg);
    xdg_toplevel_add_listener(top, &top_l, NULL);
    xdg_toplevel_set_title(top, "Arctian Wayland Test");
    wl_surface_commit(surf);

    buf_res = make_buffer();
    if (!buf_res) { fprintf(stderr, "[wltoy] buffer yaratılamadı\n"); return 1; }

    /* Sınır yalnızca ARCTIAN_WLTOY_DISPATCH_LIMIT verildiğinde uygulanır:
     * varsayılan olarak istemci bağlantı kapanana kadar açık kalır. */
    long dispatch_limit = 0;
    const char *lim = getenv("ARCTIAN_WLTOY_DISPATCH_LIMIT");
    if (lim && *lim) dispatch_limit = strtol(lim, NULL, 10);

    long frames = 0;
    while (wl_display_dispatch(disp) >= 0) {
        ++frames;
        if (frames == 400)
            fprintf(stderr, "[wltoy] DURUM keymap=%d kbd_enter=%d ptr_enter=%d\n",
                    kbd_keymap_ok, kbd_enter_ok, ptr_enter_ok);
        if (dispatch_limit > 0 && frames >= dispatch_limit) break;
    }
    return 0;
}
