/*
 * wayland_srv.c — minimal Wayland compositor (wl_shm + xdg_shell + wl_seat).
 *
 * Thread modeli:
 *   - WL thread : libwayland olay döngüsü; tüm wl_* çağrıları burada.
 *   - LVGL thread (pump): pencere yaratma, shm -> canvas blit, girdi.
 *   - evinput thread: tuş olayları -> kuyruk.
 * Paylaşılan yüzey tablosu tek mutex altında; WL tarafı işlemleri
 * (release/frame/close/girdi gönderimi) komut kuyruğuyla WL thread'e
 * aktarılır — libwayland kaynak API'si tek thread çağrısı ister.
 */
#define _GNU_SOURCE
#include "wayland_srv.h"

#include <errno.h>
#include <fcntl.h>
#include <SDL2/SDL.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/un.h>
#include <unistd.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <wayland-util.h>
#include <xkbcommon/xkbcommon.h>

#include "gen/xdg-shell-server-protocol.h"

/* ---- komut kuyruğu (LVGL/evinput -> WL thread) ---- */
enum {
    CMD_RELEASE = 1,   /* buffer blitlendi: wl_buffer.release + frame done */
    CMD_FOCUS   = 2,   /* klavye odağı değişti (a1 = wlsurf*) */
    CMD_CLOSE   = 3,   /* istemciyi kapat (a1 = wlsurf*) */
    CMD_KEY     = 4,   /* odaklı istemciye tuş (a2 = code, a3 = down) */
    CMD_PTRBTN  = 5,   /* imleç altındaki istemciye düğme (a2, a3) */
    CMD_PTRMOVE = 6,   /* imleç altındaki istemciye hareket (a2 = x, a3 = y) */
    CMD_PTRPOS  = 7,   /* enter/leave senkronu (a1 = wlsurf*) */
    CMD_PTRBTN_SURF = 8, /* belirli yüzeye düğme (a1 = wlsurf*, a2, a3) */
};

typedef struct cmd {
    struct cmd *next;
    int type;
    void *a1;
    int  a2, a3;
    void *a4;               /* CMD_RELEASE: buffer'ın ait olduğu yüzey */
} cmd_t;

/* ---- shm buffer (wl_buffer user_data) ---- */
struct wlpool;

typedef struct wlbuf {
    struct wl_resource *res;
    struct wlpool *pool;     /* pool yaşam referansı */
    size_t offset;           /* pool içi konum; adres mremap ile değişebilir */
    int w, h, stride;
    uint32_t format;
    int pins;                /* snapshot/blit sırasında canlı tutma */
    int dead;                /* istemci bıraktı; pins 0 olunca serbest */
    int released;            /* bu attach döneminde release gönderildi */
} wlbuf_t;


/* ---- shm pool ----
 * wl_shm_pool.destroy yalnız pool nesnesini kaldırır; buffer'lar
 * yaşadıkça mmap açık kalmalıdır (Wayland semantiği). */
typedef struct wlpool {
    uint8_t *map;
    size_t size;
    int refs;
    int fd;                  /* resize'te boyut doğrulaması için (dup) */
} wlpool_t;

/* Buffer'ın güncel veri adresi (pool yeniden eşlenmiş olabilir). */
static uint8_t *buf_data(wlbuf_t *b) {
    return b && b->pool && b->pool->map ? b->pool->map + b->offset : NULL;
}

static void pool_unref(wlpool_t *p) {
    if (!p) return;
    if (--p->refs > 0) return;
    if (p->map) munmap(p->map, p->size);
    if (p->fd >= 0) close(p->fd);
    free(p);
}

/* ---- Wayland yüzeyi ---- */
typedef struct wlsurf {
    uint64_t serial;        /* adres yeniden kullanımına dayanmayan kimlik */
    struct wl_client  *client;
    struct wl_resource *surface;
    struct wl_resource *xdg_surface;
    struct wl_resource *xdg_toplevel;
    struct wl_resource *frame_cb;
    char title[128];
    int  configured;
    int  closed;
    wlbuf_t *cur;          /* son commit (WL thread yazar) */
    atomic_int dirty;      /* LVGL henüz blitlemedi */
    atomic_int have_win;   /* LVGL penceresi kuruldu */

    /* wl_subsurface: ebeveyn penceresinin içine (sub_x, sub_y) konumuna
     * kompozit edilir; kendi penceresi olmaz. */
    struct wl_resource *subsurface;
    struct wlsurf *parent;
    struct wlsurf *children;
    struct wlsurf *sub_next;
    int sub_x, sub_y;
    int unmapped;            /* ebeveyni yok edildi: çizilmez, pencere olmaz */
    atomic_int parent_dirty; /* alt yüzey commit etti: ebeveyn yeniden çizilsin */

    /* yalnız LVGL thread */
    void *win, *canvas, *img;
    uint32_t *cvbuf;
    int cv_w, cv_h;
    int sx, sy, sw_, sh_;

    struct wlsurf *next;
} wlsurf_t;

typedef struct wlclient {
    struct wl_client *client;
    struct wl_resource *pointer, *keyboard;
    struct wl_resource *data_device;
    uint32_t offer_seq;      /* sunucu id aralığında ardışık offer kimliği */
    struct xkb_state *xkb_state;
    struct wlclient *next;
    /* wl_client_destroy, kaynakları yok etmeden önce destroy listener'ı
     * çağırır. Kaynak destructor'ları bu kaydı okuduğu için bellek,
     * bağlantı + her pointer/keyboard kaynağı için bir referansla tutulur. */
    int refs;
} wlclient_t;

typedef struct client_wrap {
    struct wl_listener destroy;
    wlclient_t wc;
} client_wrap_t;

static struct wl_display *s_disp;
static struct wl_event_loop *s_loop;
static SDL_Thread *s_thread;
static volatile int s_run;
static char s_sock_path[128];
static SDL_mutex *s_mu;

static wlsurf_t   *s_surfs;
static wlclient_t *s_clients;
static cmd_t *s_cmds, *s_cmds_tail;
static int s_client_count;

static wlsurf_t *s_focus;      /* klavye odağı (LVGL pump seçer) */
static wlsurf_t *s_ptr_sent;      /* istemciye 'enter' gönderilmiş yüzey (WL thread) */
static wlsurf_t *s_ptr_surf;   /* imlecin altındaki yüzey */
static int s_ptr_inside;

static int s_gmx, s_gmy;       /* son pump fare durumu */
static uint32_t s_gbtn;
static uint32_t s_serial = 1;
static uint64_t s_surf_serial = 1;

static struct xkb_context *s_xkb_ctx;
static struct xkb_keymap  *s_xkb_keymap;
static char *s_xkb_keymap_str;

static void post_cmd4(int type, void *a1, int a2, int a3, void *a4) {
    cmd_t *c = malloc(sizeof *c);
    if (!c) return;
    c->next = NULL; c->type = type; c->a1 = a1; c->a2 = a2; c->a3 = a3;
    c->a4 = a4;
    SDL_LockMutex(s_mu);
    if (s_cmds_tail) s_cmds_tail->next = c;
    else s_cmds = c;
    s_cmds_tail = c;
    SDL_UnlockMutex(s_mu);
}

static void post_cmd(int type, void *a1, int a2, int a3) {
    post_cmd4(type, a1, a2, a3, NULL);
}

static uint32_t next_serial(void) { return ++s_serial; }

/* ================= WL thread: protokol ================= */

static void buf_release_mem(wlbuf_t *b) {
    if (!b) return;
    pool_unref(b->pool);
    free(b);
}

static void buf_destroy_res(struct wl_resource *res) {
    wlbuf_t *b = wl_resource_get_user_data(res);
    if (!b) return;
    b->res = NULL;
    /* compositor hâlâ bu buffer'ı gösteriyorsa işaretçiyi bırak */
    SDL_LockMutex(s_mu);
    for (wlsurf_t *s = s_surfs; s; s = s->next)
        if (s->cur == b) s->cur = NULL;
    b->dead = 1;
    int free_now = (b->pins == 0);
    SDL_UnlockMutex(s_mu);
    if (free_now) buf_release_mem(b);
}

/* Snapshot alınan buffer'ı serbest bırakır (pin düşür). */
static void buf_unpin(wlbuf_t *b) {
    if (!b) return;
    SDL_LockMutex(s_mu);
    if (b->pins > 0) b->pins--;
    int free_now = (b->dead && b->pins == 0);
    SDL_UnlockMutex(s_mu);
    if (free_now) buf_release_mem(b);
}

static void pool_destroy_res(struct wl_resource *res) {
    wlpool_t *p = wl_resource_get_user_data(res);
    if (p) pool_unref(p);
}

static void buffer_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static const struct wl_buffer_interface buffer_if = {
    .destroy = buffer_destroy_req,
};

static void shm_pool_create_buffer(struct wl_client *cl,
                                   struct wl_resource *pool_res, uint32_t id,
                                   int32_t offset, int32_t width, int32_t height,
                                   int32_t stride, uint32_t format) {
    wlpool_t *p = wl_resource_get_user_data(pool_res);
    if (offset < 0 || height <= 0 || width <= 0 || stride < width * 4 ||
        (size_t)offset + (size_t)height * (size_t)stride > p->size) {
        wl_resource_post_error(pool_res, WL_SHM_ERROR_INVALID_STRIDE,
                               "pool aralığı dışında buffer");
        return;
    }
    wlbuf_t *b = calloc(1, sizeof *b);
    if (!b) { wl_resource_post_no_memory(pool_res); return; }
    b->res = wl_resource_create(cl, &wl_buffer_interface, 1, id);
    if (!b->res) { free(b); return; }
    (void)cl;
    b->offset = (size_t)offset;
    b->pool = p;
    p->refs++;
    b->w = width; b->h = height; b->stride = stride; b->format = format;
    wl_resource_set_implementation(b->res, &buffer_if, b, buf_destroy_res);
}

static void pool_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    wl_resource_destroy(res);
}

static void pool_resize(struct wl_client *c, struct wl_resource *r, int32_t size) {
    (void)c;
    wlpool_t *p = wl_resource_get_user_data(r);
    if (!p || size <= 0) return;
    if ((size_t)size <= p->size) {   /* küçültme desteklenmiyor (Wayland izin vermez) */
        return;
    }
    /* Bayt aralığı gerçekten var mı? Aksi hâlde erişim SIGBUS üretir. */
    struct stat st;
    SDL_LockMutex(s_mu);
    if (p->fd < 0 || fstat(p->fd, &st) || st.st_size < (off_t)size) {
        SDL_UnlockMutex(s_mu);
        wl_resource_post_error(r, WL_SHM_ERROR_INVALID_FD,
                               "resize fd boyutunu asiyor");
        return;
    }
    /* mremap taşıyabilir; buffer adresleri offset'ten türetildiği için
     * taşınma güvenlidir. */
    void *m = mremap(p->map, p->size, (size_t)size, MREMAP_MAYMOVE);
    if (m == MAP_FAILED) {
        SDL_UnlockMutex(s_mu);
        wl_resource_post_no_memory(r);
        return;
    }
    p->map = m;
    p->size = (size_t)size;
    SDL_UnlockMutex(s_mu);
}

static const struct wl_shm_pool_interface shm_pool_if = {
    .create_buffer = shm_pool_create_buffer,
    .destroy = pool_destroy_req,
    .resize = pool_resize,
};

static void shm_create_pool(struct wl_client *cl, struct wl_resource *res,
                            uint32_t id, int32_t fd, int32_t size) {
    if (size <= 0) { close(fd); wl_resource_post_no_memory(res); return; }
    /* İstemci beyan edilen boyuttan kısa bir fd verebilir: mmap başarılı
     * olsa da erişim SIGBUS üretir. Gerçek dosya boyutunu doğrula. */
    struct stat st;
    if (fstat(fd, &st) || st.st_size < (off_t)size) {
        close(fd);
        wl_resource_post_error(res, WL_SHM_ERROR_INVALID_FD,
                               "pool boyutu fd boyutunu asiyor");
        return;
    }
    wlpool_t *p = calloc(1, sizeof *p);
    if (!p) { close(fd); wl_resource_post_no_memory(res); return; }
    /* fd'yi mmap'ten önce çoğalt: resize ve kopyalama sırasındaki boyut
     * doğrulaması bu tanıtıcıya bağlı. Alınamazsa havuz yaratılmaz. */
    p->fd = dup(fd);
    if (p->fd < 0) {
        close(fd);
        free(p);
        wl_resource_post_no_memory(res);
        return;
    }
    p->map = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p->map == MAP_FAILED) {
        p->map = NULL;
        if (p->fd >= 0) close(p->fd);
        free(p);
        wl_resource_post_no_memory(res);
        return;
    }
    p->size = (size_t)size;
    p->refs = 1;
    /* İstemci havuzu sonradan ftruncate ile küçültürse eşlenen sayfalar
     * SIGBUS üretir. Mümkünse shrink'e karşı mühürle (memfd). */
    if (p->fd >= 0)
        fcntl(p->fd, F_ADD_SEALS, F_SEAL_SHRINK);
    struct wl_resource *pool = wl_resource_create(cl, &wl_shm_pool_interface, 1, id);
    if (!pool) {
        munmap(p->map, p->size);
        if (p->fd >= 0) close(p->fd);
        free(p);
        return;
    }
    wl_resource_set_implementation(pool, &shm_pool_if, p, pool_destroy_res);
}

static const struct wl_shm_interface shm_if = {
    .create_pool = shm_create_pool,
};

/* ---- wl_surface ---- */

static void surface_destroy_res(struct wl_resource *res) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    if (!s) return;
    SDL_LockMutex(s_mu);
    s->closed = 1;
    s->cur = NULL;
    s->surface = NULL;
    if (s_focus == s) s_focus = NULL;
    if (s_ptr_surf == s) { s_ptr_surf = NULL; }
    /* Rol nesnelerini kilit altında ayır: yüzey bu arada serbest
     * bırakılırsa (wlsrv_forget) işaretçiler elimizde kalmasın. */
    struct wl_resource *toplevel_res = s->xdg_toplevel;
    struct wl_resource *surface_res = s->xdg_surface;
    s->xdg_toplevel = NULL;
    s->xdg_surface = NULL;
    /* Bekleyen frame callback'i burada bırak: yüzey serbest bırakıldıktan
     * sonra destructor'ı s-> üzerinden erişirse use-after-free olur. */
    struct wl_resource *cb_res = s->frame_cb;
    s->frame_cb = NULL;
    if (cb_res) wl_resource_set_user_data(cb_res, NULL);
    /* Yüzey gidince alt yüzeyleri "unmapped" olur: ebeveyn işaretçileri
     * sarkan bir wlsurf_t'ye bakmasın. */
    for (wlsurf_t *c = s->children; c; c = c->sub_next) {
        c->parent = NULL;
        c->unmapped = 1;   /* ebeveyn gitti: alt yüzey eşlenmemiş sayılır */
    }
    s->children = NULL;
    SDL_UnlockMutex(s_mu);
    if (cb_res) wl_resource_destroy(cb_res);
    /* Destructor'lar wlsurf_t'ye geri yazar; yüzey bu arada
     * wlsrv_forget ile serbest bırakılabileceği için user_data önce
     * NULL'lanır. */
    if (toplevel_res) {
        wl_resource_set_user_data(toplevel_res, NULL);
        wl_resource_destroy(toplevel_res);
    }
    if (surface_res) {
        wl_resource_set_user_data(surface_res, NULL);
        wl_resource_destroy(surface_res);
    }
}

static void surface_attach(struct wl_client *cl, struct wl_resource *res,
                           struct wl_resource *buf, int32_t x, int32_t y) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    wlbuf_t *b = buf ? wl_resource_get_user_data(buf) : NULL;
    if (x || y) {
        wl_resource_post_error(res, WL_DISPLAY_ERROR_INVALID_OBJECT,
                               "attach offset desteklenmiyor");
        return;
    }
    SDL_LockMutex(s_mu);
    s->cur = b;
    SDL_UnlockMutex(s_mu);
    /* Aynı buffer iki yüzeye attach edilse bile her commit döneminde
     * istemciye tek wl_buffer.release gider. */
    if (b) b->released = 0;
}

/* İstemci frame callback'i kendisi yok edebilir (wl_callback.destroy).
 * Bu durumda s->frame_cb dangling kalıp CMD_RELEASE'te çöp bir nesneye
 * done göndermemize yol açıyordu; destroy listener bunu temizler. */
static void frame_cb_destroyed(struct wl_resource *res) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    if (!s) return;
    SDL_LockMutex(s_mu);
    if (s->frame_cb == res) s->frame_cb = NULL;
    SDL_UnlockMutex(s_mu);
}

static void surface_frame(struct wl_client *cl, struct wl_resource *res,
                          uint32_t cb_id) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    struct wl_resource *cb = wl_resource_create(cl, &wl_callback_interface, 1, cb_id);
    if (!cb) return;
    wl_resource_set_implementation(cb, NULL, s, frame_cb_destroyed);
    struct wl_resource *old;
    SDL_LockMutex(s_mu);
    old = s->frame_cb;
    s->frame_cb = cb;
    SDL_UnlockMutex(s_mu);
    if (old) wl_resource_destroy(old);
}

static void surface_commit(struct wl_client *cl, struct wl_resource *res) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    SDL_LockMutex(s_mu);
    if (!s->configured && s->xdg_toplevel) {
        s->configured = 1;
        struct wl_array states;
        wl_array_init(&states);
        xdg_toplevel_send_configure(s->xdg_toplevel, 0, 0, &states);
        wl_array_release(&states);
        xdg_surface_send_configure(s->xdg_surface, next_serial());
    }
    if (s->cur) atomic_store(&s->dirty, 1);
    /* Alt yüzey kendi penceresini almaz: en üst ebeveyn yeniden çizilsin. */
    if (s->parent) {
        wlsurf_t *top = s;
        while (top->parent) top = top->parent;
        atomic_store(&top->parent_dirty, 1);
    }
    SDL_UnlockMutex(s_mu);
}

static void surface_set_opaque(struct wl_client *c, struct wl_resource *r, struct wl_resource *rg) { (void)c; (void)r; (void)rg; }
static void surface_set_input(struct wl_client *c, struct wl_resource *r, struct wl_resource *rg) { (void)c; (void)r; (void)rg; }
static void surface_damage(struct wl_client *c, struct wl_resource *r, int32_t a, int32_t b, int32_t d, int32_t e) { (void)c; (void)r; (void)a; (void)b; (void)d; (void)e; }
static void surface_set_bt(struct wl_client *c, struct wl_resource *r, int32_t t) { (void)c; (void)r; (void)t; }
static void surface_set_bs(struct wl_client *c, struct wl_resource *r, int32_t s) { (void)c; (void)r; (void)s; }
static void surface_damage_buffer(struct wl_client *c, struct wl_resource *r, int32_t a, int32_t b, int32_t d, int32_t e) { (void)c; (void)r; (void)a; (void)b; (void)d; (void)e; }
static void surface_offset(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) { (void)c; (void)r; (void)x; (void)y; }

static void surface_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static const struct wl_surface_interface surface_if = {
    .destroy = surface_destroy_req,
    .attach = surface_attach,
    .damage = surface_damage,
    .frame = surface_frame,
    .set_opaque_region = surface_set_opaque,
    .set_input_region = surface_set_input,
    .commit = surface_commit,
    .set_buffer_transform = surface_set_bt,
    .set_buffer_scale = surface_set_bs,
    .damage_buffer = surface_damage_buffer,
    .offset = surface_offset,
};

/* ---- wl_compositor ---- */

static void compositor_create_surface(struct wl_client *cl, struct wl_resource *res,
                                      uint32_t id) {
    wlsurf_t *s = calloc(1, sizeof *s);
    if (!s) { wl_resource_post_no_memory(res); return; }
    s->client = cl;
    s->serial = ++s_surf_serial;
    s->surface = wl_resource_create(cl, &wl_surface_interface, 4, id);
    if (!s->surface) { free(s); return; }
    wl_resource_set_implementation(s->surface, &surface_if, s, surface_destroy_res);
    SDL_LockMutex(s_mu);
    s->next = s_surfs;
    s_surfs = s;
    SDL_UnlockMutex(s_mu);
}

static void region_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}
static void region_add(struct wl_client *cl, struct wl_resource *res,
                       int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)cl; (void)res; (void)x; (void)y; (void)w; (void)h;
}
static void region_subtract(struct wl_client *cl, struct wl_resource *res,
                            int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)cl; (void)res; (void)x; (void)y; (void)w; (void)h;
}

static const struct wl_region_interface region_if = {
    .destroy = region_destroy_req,
    .add = region_add,
    .subtract = region_subtract,
};

static void compositor_create_region(struct wl_client *cl, struct wl_resource *res,
                                     uint32_t id) {
    struct wl_resource *r = wl_resource_create(cl, &wl_region_interface, 1, id);
    if (r) wl_resource_set_implementation(r, &region_if, NULL, NULL);
}

static const struct wl_compositor_interface compositor_if = {
    .create_surface = compositor_create_surface,
    .create_region = compositor_create_region,
};

/* ---- xdg_shell ---- */

static void toplevel_set_title(struct wl_client *cl, struct wl_resource *res,
                               const char *title) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    snprintf(s->title, sizeof s->title, "%s", title ? title : "");
}

static void toplevel_set_app_id(struct wl_client *c, struct wl_resource *r,
                                const char *id) { (void)c; (void)r; (void)id; }

static void toplevel_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    wl_resource_destroy(res);
}

static void toplevel_nop_res(struct wl_client *c, struct wl_resource *r, struct wl_resource *x) { (void)c; (void)r; (void)x; }
static void toplevel_nop_i2(struct wl_client *c, struct wl_resource *r, int32_t a, int32_t b) { (void)c; (void)r; (void)a; (void)b; }
static void toplevel_nop_1(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void toplevel_nop_1r(struct wl_client *c, struct wl_resource *r, struct wl_resource *x) { (void)c; (void)r; (void)x; }
static void toplevel_nop_serial(struct wl_client *c, struct wl_resource *r, struct wl_resource *x, uint32_t s) { (void)c; (void)r; (void)x; (void)s; }
static void toplevel_nop_edges(struct wl_client *c, struct wl_resource *r, struct wl_resource *x, uint32_t serial, uint32_t edges) { (void)c; (void)r; (void)x; (void)serial; (void)edges; }
static void toplevel_nop_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *x, uint32_t s, int32_t a, int32_t b) { (void)c; (void)r; (void)x; (void)s; (void)a; (void)b; }

static void toplevel_destroy_res(struct wl_resource *res) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    if (s) s->xdg_toplevel = NULL;
}

static const struct xdg_toplevel_interface toplevel_if = {
    .destroy = toplevel_destroy_req,
    .set_parent = toplevel_nop_1r,
    .set_title = toplevel_set_title,
    .set_app_id = toplevel_set_app_id,
    .show_window_menu = toplevel_nop_menu,
    .move = toplevel_nop_serial,
    .resize = toplevel_nop_edges,
    .set_max_size = toplevel_nop_i2,
    .set_min_size = toplevel_nop_i2,
    .set_maximized = toplevel_nop_1,
    .unset_maximized = toplevel_nop_1,
    .set_fullscreen = toplevel_nop_1r,
    .unset_fullscreen = toplevel_nop_1,
    .set_minimized = toplevel_nop_1,
};

static void xdg_surf_get_toplevel(struct wl_client *cl, struct wl_resource *res,
                                  uint32_t id) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    if (s->xdg_toplevel) {
        wl_resource_post_error(res, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED,
                               "zaten toplevel var");
        return;
    }
    s->xdg_toplevel = wl_resource_create(cl, &xdg_toplevel_interface, 1, id);
    if (!s->xdg_toplevel) { wl_resource_post_no_memory(res); return; }
    wl_resource_set_implementation(s->xdg_toplevel, &toplevel_if, s, toplevel_destroy_res);
}

static void xdg_surf_ack_configure(struct wl_client *c, struct wl_resource *r,
                                   uint32_t serial) {
    wlsurf_t *s = wl_resource_get_user_data(r);
    SDL_LockMutex(s_mu);
    s->configured = 1;
    SDL_UnlockMutex(s_mu);
    (void)serial;
}

static void xdg_surf_set_geometry(struct wl_client *c, struct wl_resource *r,
        int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }

static void xdg_surf_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    wl_resource_destroy(res);
}

static void xdg_surf_get_popup(struct wl_client *c, struct wl_resource *r, uint32_t i,
                               struct wl_resource *p, struct wl_resource *pos) { (void)c; (void)r; (void)i; (void)p; (void)pos; }

static void xdg_surface_destroy_res(struct wl_resource *res) {
    wlsurf_t *s = wl_resource_get_user_data(res);
    if (s) s->xdg_surface = NULL;
}

static const struct xdg_surface_interface xdg_surface_if = {
    .destroy = xdg_surf_destroy_req,
    .get_toplevel = xdg_surf_get_toplevel,
    .get_popup = xdg_surf_get_popup,
    .set_window_geometry = xdg_surf_set_geometry,
    .ack_configure = xdg_surf_ack_configure,
};

static void wm_base_get_xdg_surface(struct wl_client *cl, struct wl_resource *res,
                                    uint32_t id, struct wl_resource *surf_res) {
    wlsurf_t *s = wl_resource_get_user_data(surf_res);
    if (s->xdg_surface) {
        wl_resource_post_error(res, XDG_WM_BASE_ERROR_ROLE,
                               "yuzeyin zaten xdg_surface'i var");
        return;
    }
    s->xdg_surface = wl_resource_create(cl, &xdg_surface_interface, 1, id);
    if (!s->xdg_surface) { wl_resource_post_no_memory(res); return; }
    wl_resource_set_implementation(s->xdg_surface, &xdg_surface_if, s, xdg_surface_destroy_res);
}

static void wm_base_pong(struct wl_client *cl, struct wl_resource *res,
                         uint32_t serial) {
    (void)cl; (void)res; (void)serial;
}

static void wm_base_destroy(struct wl_client *cl, struct wl_resource *res) {
    wl_resource_destroy(res);
}

static void wm_base_create_positioner(struct wl_client *c, struct wl_resource *r,
                                      uint32_t i) { (void)c; (void)r; (void)i; }

static const struct xdg_wm_base_interface wm_base_if = {
    .destroy = wm_base_destroy,
    .create_positioner = wm_base_create_positioner,
    .get_xdg_surface = wm_base_get_xdg_surface,
    .pong = wm_base_pong,
};

/* ---- wl_output ---- */

static void output_release(struct wl_client *cl, struct wl_resource *res) {
    wl_resource_destroy(res);
}

static const struct wl_output_interface output_if = {
    .release = output_release,
};

/* ---- wl_seat ---- */

static void ptr_set_cursor(struct wl_client *cl, struct wl_resource *res,
                           uint32_t serial, struct wl_resource *surface,
                           int32_t hx, int32_t hy) {
    (void)cl; (void)res; (void)serial; (void)surface; (void)hx; (void)hy;
}
static void wlclient_unref_res(struct wl_resource *res);

static void ptr_destroy_res(struct wl_resource *res) {
    client_wrap_t *w = wl_resource_get_user_data(res);
    if (w && w->wc.pointer == res) w->wc.pointer = NULL;
    wlclient_unref_res(res);
}

static void ptr_release_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static const struct wl_pointer_interface pointer_if = {
    .set_cursor = ptr_set_cursor,
    .release = ptr_release_req,
};

static void seat_get_pointer(struct wl_client *cl, struct wl_resource *res,
                             uint32_t id) {
    wlclient_t *c = wl_resource_get_user_data(res);
    c->pointer = wl_resource_create(cl, &wl_pointer_interface, 5, id);
    if (c->pointer) {
        client_wrap_t *w = (client_wrap_t *)((char *)c - offsetof(client_wrap_t, wc));
        w->wc.refs++;
        wl_resource_set_implementation(c->pointer, &pointer_if, w, ptr_destroy_res);
    }
}

static void kbd_destroy_res(struct wl_resource *res) {
    client_wrap_t *w = wl_resource_get_user_data(res);
    if (w && w->wc.keyboard == res) w->wc.keyboard = NULL;
    wlclient_unref_res(res);
}

static void kbd_release_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static const struct wl_keyboard_interface keyboard_if = {
    .release = kbd_release_req,
};

static void seat_get_keyboard(struct wl_client *cl, struct wl_resource *res,
                              uint32_t id) {
    wlclient_t *c = wl_resource_get_user_data(res);
    c->keyboard = wl_resource_create(cl, &wl_keyboard_interface, 8, id);
    if (!c->keyboard) return;
    {
        client_wrap_t *w = (client_wrap_t *)((char *)c - offsetof(client_wrap_t, wc));
        w->wc.refs++;
        wl_resource_set_implementation(c->keyboard, &keyboard_if, w, kbd_destroy_res);
    }
    if (s_xkb_keymap_str) {
        size_t ks_len = strlen(s_xkb_keymap_str) + 1;
        int kfd = memfd_create("arctian-keymap", 0);
        if (kfd >= 0) {
            if (ftruncate(kfd, (off_t)ks_len) == 0 &&
                write(kfd, s_xkb_keymap_str, ks_len) == (ssize_t)ks_len) {
                lseek(kfd, 0, SEEK_SET);
                wl_keyboard_send_keymap(c->keyboard,
                                        WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                        kfd, (uint32_t)ks_len);
            }
            close(kfd);  /* istemci fd'yi aldı; libwayland kendi kopyalar */
        }
    }
    wl_keyboard_send_repeat_info(c->keyboard, 25, 600);
}

static void seat_release(struct wl_client *cl, struct wl_resource *res) {
    wl_resource_destroy(res);
}

static const struct wl_seat_interface seat_if = {
    .get_pointer = seat_get_pointer,
    .get_keyboard = seat_get_keyboard,
    .release = seat_release,
};

/* ---- wl_data_device_manager (pano) ----
 * Pano: bir istemci set_selection ile kaynak bildirir, diğer istemcilere
 * wl_data_offer olarak duyurulur, receive() çağrısında kaynağa send()
 * ile fd geçirilir. DnD (start_drag) henüz yok. */

static void client_unref(client_wrap_t *w);

#define ARCTIAN_MIME_MAX 16
#define ARCTIAN_MIME_LEN 96

typedef struct datasrc {
    struct wl_resource *res;
    struct wl_client   *client;
    char mimes[ARCTIAN_MIME_MAX][ARCTIAN_MIME_LEN];
    int  nmimes;
} datasrc_t;

typedef struct dataoff {
    datasrc_t *src;
    struct wl_resource *res;
    struct dataoff *next;
} dataoff_t;

static dataoff_t *s_offers;   /* açık offer'lar: kaynak ölünce src NULL'lanır */

static datasrc_t *s_selection;

static void selection_changed(datasrc_t *ds, struct wl_client *owner);

static void data_source_offer(struct wl_client *cl, struct wl_resource *res,
                              const char *mime) {
    (void)cl;
    datasrc_t *ds = wl_resource_get_user_data(res);
    if (!ds || !mime || ds->nmimes >= ARCTIAN_MIME_MAX) return;
    snprintf(ds->mimes[ds->nmimes], ARCTIAN_MIME_LEN, "%s", mime);
    ds->nmimes++;
}

static void data_source_destroy(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static void data_source_set_actions(struct wl_client *cl, struct wl_resource *res,
                                    uint32_t actions) { (void)cl; (void)res; (void)actions; }

static const struct wl_data_source_interface data_source_if = {
    .offer = data_source_offer,
    .destroy = data_source_destroy,
    .set_actions = data_source_set_actions,
};

static void data_source_destroy_res(struct wl_resource *res) {
    datasrc_t *ds = wl_resource_get_user_data(res);
    if (!ds) return;
    for (dataoff_t *o = s_offers; o; o = o->next)
        if (o->src == ds) o->src = NULL;
    if (s_selection == ds) {
        s_selection = NULL;
        selection_changed(NULL, NULL);
    }
    free(ds);
}

static void data_offer_destroy_res(struct wl_resource *res) {
    dataoff_t *o = wl_resource_get_user_data(res);
    if (!o) return;
    for (dataoff_t **pp = &s_offers; *pp; pp = &(*pp)->next)
        if (*pp == o) { *pp = o->next; break; }
    free(o);
}

static void data_offer_accept(struct wl_client *cl, struct wl_resource *res,
                              uint32_t serial, const char *mime) {
    (void)cl; (void)serial; (void)mime; (void)res;
}

static void data_offer_receive(struct wl_client *cl, struct wl_resource *res,
                               const char *mime, int32_t fd) {
    (void)cl;
    dataoff_t *o = wl_resource_get_user_data(res);
    if (o && o->src && o->src->res && mime)
        wl_data_source_send_send(o->src->res, mime, fd);
    /* wl_closure fd'yi dup eder; kendi kopyamız burada kapanır. */
    close(fd);
}

static void data_offer_destroy(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static void data_offer_set_actions(struct wl_client *cl, struct wl_resource *res,
                                   uint32_t actions, uint32_t preferred) {
    (void)cl; (void)res; (void)actions; (void)preferred;
}

static const struct wl_data_offer_interface data_offer_if = {
    .accept = data_offer_accept,
    .receive = data_offer_receive,
    .destroy = data_offer_destroy,
    .finish = data_offer_destroy,
    .set_actions = data_offer_set_actions,
};

/* Yeni pano kaynağını tüm istemcilere duyur. owner: set_selection yapan
 * istemci (kendisine offer gönderilmez). */
static void selection_changed(datasrc_t *ds, struct wl_client *owner) {
    s_selection = ds;
    for (wlclient_t *c = s_clients; c; c = c->next) {
        if (!c->data_device || c->client == owner) continue;
        if (!ds) {
            wl_data_device_send_selection(c->data_device, NULL);
            continue;
        }
        /* Sunucu id aralığı [0xff000000, 0xffffffff] ve her istemci için
         * ardışık olmalı; libwayland istemcisi aksi hâlde bağlantıyı atar. */
        if (!c->offer_seq) c->offer_seq = 0xff000000u;
        uint32_t id = c->offer_seq++;
        if (!id || wl_client_get_object(c->client, id)) continue;
        struct wl_resource *off = wl_resource_create(c->client,
                                     &wl_data_offer_interface, 3, id);
        if (!off) continue;
        dataoff_t *o = calloc(1, sizeof *o);
        if (!o) { wl_resource_destroy(off); continue; }
        o->src = ds;
        o->res = off;
        o->next = s_offers;
        s_offers = o;
        wl_resource_set_implementation(off, &data_offer_if, o, data_offer_destroy_res);
        for (int i = 0; i < ds->nmimes; i++)
            wl_data_offer_send_offer(off, ds->mimes[i]);
        wl_data_device_send_selection(c->data_device, off);
    }
}

static void data_device_start_drag(struct wl_client *cl, struct wl_resource *res,
        struct wl_resource *src, struct wl_resource *origin,
        struct wl_resource *icon, uint32_t serial) {
    (void)cl; (void)res; (void)src; (void)origin; (void)icon; (void)serial;
}

static void data_device_set_selection(struct wl_client *cl, struct wl_resource *res,
        struct wl_resource *src, uint32_t serial) {
    (void)serial;
    datasrc_t *ds = src ? wl_resource_get_user_data(src) : NULL;
    if (ds == s_selection) return;
    selection_changed(ds, cl);
}

static void data_device_release(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static const struct wl_data_device_interface data_device_if = {
    .start_drag = data_device_start_drag,
    .set_selection = data_device_set_selection,
    .release = data_device_release,
};

static void data_device_destroy_res(struct wl_resource *res) {
    client_wrap_t *w = wl_resource_get_user_data(res);
    if (!w) return;
    if (w->wc.data_device == res) w->wc.data_device = NULL;
    /* ddm_get_data_device'te alınan referans burada bırakılır. */
    client_unref(w);
}

static void ddm_create_data_source(struct wl_client *cl, struct wl_resource *res,
                                   uint32_t id) {
    datasrc_t *ds = calloc(1, sizeof *ds);
    if (!ds) { wl_resource_post_no_memory(res); return; }
    ds->res = wl_resource_create(cl, &wl_data_source_interface, 3, id);
    if (!ds->res) { free(ds); wl_resource_post_no_memory(res); return; }
    ds->client = cl;
    wl_resource_set_implementation(ds->res, &data_source_if, ds, data_source_destroy_res);
}

static void ddm_get_data_device(struct wl_client *cl, struct wl_resource *res,
                                uint32_t id, struct wl_resource *seat_res) {
    (void)seat_res;
    wlclient_t *c = NULL;
    for (wlclient_t *it = s_clients; it; it = it->next)
        if (it->client == cl) { c = it; break; }
    struct wl_resource *r = wl_resource_create(cl, &wl_data_device_interface, 3, id);
    if (!r) { wl_resource_post_no_memory(res); return; }
    client_wrap_t *w = c ? (client_wrap_t *)((char *)c - offsetof(client_wrap_t, wc)) : NULL;
    if (w) w->wc.refs++;
    wl_resource_set_implementation(r, &data_device_if, w, data_device_destroy_res);
    if (c) {
        if (c->data_device && c->data_device != r) wl_resource_destroy(c->data_device);
        c->data_device = r;
        /* Yeni istemciye mevcut pano hemen duyurulur. */
        if (s_selection && s_selection->client != cl) selection_changed(s_selection, cl);
    }
}

static const struct wl_data_device_manager_interface ddm_if = {
    .create_data_source = ddm_create_data_source,
    .get_data_device = ddm_get_data_device,
};

/* ---- wl_subcompositor / wl_subsurface ----
 * Firefox (ve bazı GTK uygulamaları) wl_subcompositor global'i yoksa
 * çalışmayı reddeder: MOZ_RELEASE_ASSERT(GetSubcompositor())
 * "(We're missing subcompositor interface!)". Alt yüzeyler kendi
 * penceresini almaz; ebeveyn penceresinin canvas'ına (sub_x, sub_y)
 * konumuna alfa harmanıyla kompozit edilir. */

static void sub_unlink(wlsurf_t *c) {
    wlsurf_t *p = c->parent;
    if (!p) return;
    wlsurf_t **pp = &p->children;
    while (*pp && *pp != c) pp = &(*pp)->sub_next;
    if (*pp) *pp = c->sub_next;
    c->parent = NULL;
    c->sub_next = NULL;
    atomic_store(&p->dirty, 1);
    atomic_store(&p->parent_dirty, 1);
}

static void subsurface_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static void subsurface_destroy_res(struct wl_resource *res) {
    wlsurf_t *c = wl_resource_get_user_data(res);
    if (!c) return;
    SDL_LockMutex(s_mu);
    c->subsurface = NULL;
    sub_unlink(c);
    SDL_UnlockMutex(s_mu);
}

static void subsurface_set_position(struct wl_client *cl, struct wl_resource *res,
                                    int32_t x, int32_t y) {
    (void)cl;
    wlsurf_t *c = wl_resource_get_user_data(res);
    if (!c) return;
    SDL_LockMutex(s_mu);
    c->sub_x = x;
    c->sub_y = y;
    if (c->parent) atomic_store(&c->parent->parent_dirty, 1);
    SDL_UnlockMutex(s_mu);
}

/* Yığın sırası: liste başı en üstte. place_above/place_below verilen
 * kardeşe GÖRE konumlandırır (protokol gereği); kardeş yoksa en üste ya
 * da en alta eklenir. */
static void sub_place(wlsurf_t *c, struct wl_resource *sibling_res, int above) {
    wlsurf_t *p = c->parent;
    if (!p) return;
    wlsurf_t *sib = sibling_res ? wl_resource_get_user_data(sibling_res) : NULL;
    if (sib && sib->parent != p) sib = NULL;
    if (sib == c) return;   /* kendini kardeş göstermek listeyi bozar */
    sub_unlink(c);
    c->parent = p;
    if (!sib) {
        if (above) {
            c->sub_next = p->children;
            p->children = c;
        } else {
            wlsurf_t **q = &p->children;
            while (*q) q = &(*q)->sub_next;
            c->sub_next = NULL;
            *q = c;
        }
    } else if (above) {
        wlsurf_t **q = &p->children;
        while (*q && *q != sib) q = &(*q)->sub_next;
        c->sub_next = sib;
        *q = c;
    } else {
        c->sub_next = sib->sub_next;
        sib->sub_next = c;
    }
    atomic_store(&p->dirty, 1);
    atomic_store(&p->parent_dirty, 1);
}

static void subsurface_place_above(struct wl_client *cl, struct wl_resource *res,
                                   struct wl_resource *sibling) {
    (void)cl;
    wlsurf_t *c = wl_resource_get_user_data(res);
    if (!c) return;
    SDL_LockMutex(s_mu);
    sub_place(c, sibling, 1);
    SDL_UnlockMutex(s_mu);
}

static void subsurface_place_below(struct wl_client *cl, struct wl_resource *res,
                                   struct wl_resource *sibling) {
    (void)cl;
    wlsurf_t *c = wl_resource_get_user_data(res);
    if (!c) return;
    SDL_LockMutex(s_mu);
    sub_place(c, sibling, 0);
    SDL_UnlockMutex(s_mu);
}

/* Senkron mod desteklenmiyor: commit'ler doğrudan uygulanır (desync gibi). */
static void subsurface_set_sync(struct wl_client *cl, struct wl_resource *res) { (void)cl; (void)res; }
static void subsurface_set_desync(struct wl_client *cl, struct wl_resource *res) { (void)cl; (void)res; }

static const struct wl_subsurface_interface subsurface_if = {
    .destroy = subsurface_destroy_req,
    .set_position = subsurface_set_position,
    .place_above = subsurface_place_above,
    .place_below = subsurface_place_below,
    .set_sync = subsurface_set_sync,
    .set_desync = subsurface_set_desync,
};

static void subcompositor_destroy_req(struct wl_client *cl, struct wl_resource *res) {
    (void)cl;
    wl_resource_destroy(res);
}

static void subcompositor_get_subsurface(struct wl_client *cl, struct wl_resource *res,
                                         uint32_t id, struct wl_resource *surface_res,
                                         struct wl_resource *parent_res) {
    wlsurf_t *c = wl_resource_get_user_data(surface_res);
    wlsurf_t *p = wl_resource_get_user_data(parent_res);
    if (!c || !p || c == p) {
        wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                               "geçersiz alt yüzey/ebeveyn");
        return;
    }
    if (c->xdg_surface || c->subsurface) {
        wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                               "yüzeyin zaten bir rolü var");
        return;
    }
    struct wl_resource *r = wl_resource_create(cl, &wl_subsurface_interface, 1, id);
    if (!r) {
        wl_resource_post_no_memory(res);
        return;
    }
    SDL_LockMutex(s_mu);
    c->parent = p;
    c->subsurface = r;
    c->sub_next = p->children;
    p->children = c;
    atomic_store(&p->parent_dirty, 1);
    SDL_UnlockMutex(s_mu);
    wl_resource_set_implementation(r, &subsurface_if, c, subsurface_destroy_res);
    fprintf(stderr, "[wlserver] alt yüzey: %p -> ebeveyn %p\n", (void *)c, (void *)p);
}

static const struct wl_subcompositor_interface subcompositor_if = {
    .destroy = subcompositor_destroy_req,
    .get_subsurface = subcompositor_get_subsurface,
};

/* ---- globals ---- */

static void global_bind(struct wl_client *cl, void *data, uint32_t ver, uint32_t id) {
    const struct wl_interface *iface = data;
    fprintf(stderr, "[wlserver] bind %s v%u\n", iface->name, ver);
    struct wl_resource *r = wl_resource_create(cl, iface, (int)ver, id);
    if (!r) return;
    if (iface == &wl_compositor_interface)
        wl_resource_set_implementation(r, &compositor_if, NULL, NULL);
    else if (iface == &wl_shm_interface) {
        wl_resource_set_implementation(r, &shm_if, NULL, NULL);
        wl_shm_send_format(r, WL_SHM_FORMAT_XRGB8888);
        wl_shm_send_format(r, WL_SHM_FORMAT_ARGB8888);
    } else if (iface == &wl_seat_interface) {
        wlclient_t *c = NULL;
        for (wlclient_t *it = s_clients; it; it = it->next)
            if (it->client == cl) { c = it; break; }
        if (!c) {
            fprintf(stderr, "[wlserver] seat bind: istemci kaydi yok!\n");
            wl_resource_destroy(r);
            return;
        }
        wl_resource_set_implementation(r, &seat_if, c, NULL);
        wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER |
                                      WL_SEAT_CAPABILITY_KEYBOARD);
        wl_seat_send_name(r, "arctian-seat");
    } else if (iface == &wl_output_interface) {
        wl_resource_set_implementation(r, &output_if, NULL, NULL);
        wl_output_send_geometry(r, 0, 0, 320, 200, WL_OUTPUT_SUBPIXEL_UNKNOWN,
                                "Arctian", "virtual", WL_OUTPUT_TRANSFORM_NORMAL);
        wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                            1280, 800, 60000);
        wl_output_send_scale(r, 1);
        wl_output_send_done(r);
    } else if (iface == &wl_data_device_manager_interface)
        wl_resource_set_implementation(r, &ddm_if, NULL, NULL);
    else if (iface == &wl_subcompositor_interface)
        wl_resource_set_implementation(r, &subcompositor_if, NULL, NULL);
    else if (iface == &xdg_wm_base_interface)
        wl_resource_set_implementation(r, &wm_base_if, NULL, NULL);
    else
        wl_resource_destroy(r);
}

/* ---- istemci yaşam döngüsü ---- */

/* Kaynak user_data'sı client_wrap_t* taşır (wlclient_t onun içindedir). */
static void client_unref(client_wrap_t *w);

static void wlclient_unref_res(struct wl_resource *res) {
    client_wrap_t *w = wl_resource_get_user_data(res);
    if (w) client_unref(w);
}

static void client_unref(client_wrap_t *w) {
    if (!w) return;
    if (--w->wc.refs > 0) return;
    if (w->wc.xkb_state) xkb_state_unref(w->wc.xkb_state);
    free(w);
}

static void client_destroy_handler(struct wl_listener *l, void *data) {
    client_wrap_t *w = (client_wrap_t *)((char *)l - offsetof(client_wrap_t, destroy));
    SDL_LockMutex(s_mu);
    wlclient_t **pp = &s_clients;
    while (*pp && *pp != &w->wc) pp = &(*pp)->next;
    if (*pp) *pp = w->wc.next;
    if (s_client_count > 0) s_client_count--;
    /* Kaynak destructor'ları artık bu kaydı kullanmamalı. */
    w->wc.client = NULL;
    w->wc.pointer = NULL;
    w->wc.keyboard = NULL;
    for (wlsurf_t *s = s_surfs; s; s = s->next)
        if (s->client == (struct wl_client *)data) {
            s->closed = 1;
            s->cur = NULL;
            if (s_focus == s) s_focus = NULL;
            if (s_ptr_surf == s) { s_ptr_surf = NULL; }
        }
    SDL_UnlockMutex(s_mu);
    client_unref(w);   /* bağlantı referansı */
    (void)data;
}

static void new_client(struct wl_listener *l, void *data) {
    struct wl_client *cl = data;
    client_wrap_t *w = calloc(1, sizeof *w);
    if (!w) return;
    w->wc.client = cl;
    w->wc.refs = 1;
    w->destroy.notify = client_destroy_handler;
    wl_client_add_destroy_listener(cl, &w->destroy);
    SDL_LockMutex(s_mu);
    w->wc.next = s_clients;
    s_clients = &w->wc;
    s_client_count++;
    SDL_UnlockMutex(s_mu);
}

/* ---- komut kuyruğu işleme (WL thread) ---- */

static wlclient_t *client_of(struct wl_client *cl) {
    for (wlclient_t *it = s_clients; it; it = it->next)
        if (it->client == cl) return it;
    return NULL;
}

static void send_modifiers(wlclient_t *c) {
    if (!c->keyboard || !c->xkb_state) return;
    uint32_t dep = xkb_state_serialize_mods(c->xkb_state, XKB_STATE_MODS_DEPRESSED);
    uint32_t lat = xkb_state_serialize_mods(c->xkb_state, XKB_STATE_MODS_LATCHED);
    uint32_t loc = xkb_state_serialize_mods(c->xkb_state, XKB_STATE_MODS_LOCKED);
    uint32_t grp = xkb_state_serialize_layout(c->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
    wl_keyboard_send_modifiers(c->keyboard, next_serial(), dep, lat, loc, grp);
}

static wlsurf_t *s_last_focus;   /* wlsrv_forget temizler */

static void keyboard_focus(wlsurf_t *s) {
    if (s_last_focus == s) return;
    /* eski odaktan çık (yüzey kaynağı yaşamaya devam eder; closed ise atla) */
    if (s_last_focus && !s_last_focus->closed) {
        wlclient_t *c = client_of(s_last_focus->client);
        if (c && c->keyboard)
            wl_keyboard_send_leave(c->keyboard, next_serial(),
                                   s_last_focus->surface);
    }
    s_last_focus = s;
    SDL_LockMutex(s_mu);
    s_focus = s;
    SDL_UnlockMutex(s_mu);
    if (!s) return;
    wlclient_t *c = client_of(s->client);
    if (!c || !c->keyboard) return;
    if (!c->xkb_state && s_xkb_keymap)
        c->xkb_state = xkb_state_new(s_xkb_keymap);
    struct wl_array keys;
    wl_array_init(&keys);
    wl_keyboard_send_enter(c->keyboard, next_serial(), s->surface, &keys);
    wl_array_release(&keys);
    send_modifiers(c);
}

static void ptr_enter_leave_locked(wlsurf_t *old, wlsurf_t *nw, int x, int y);

static void run_cmd(cmd_t *cm) {
    switch (cm->type) {
    case CMD_RELEASE: {
        wlbuf_t *b = cm->a1;
        if (!b) break;
        if (b->res && !b->released) {
            b->released = 1;
            wl_buffer_send_release(b->res);
        }
        wlsurf_t *s = (wlsurf_t *)cm->a4;
        if (!s) {
            SDL_LockMutex(s_mu);
            for (s = s_surfs; s; s = s->next)
                if (s->cur == b) break;
            SDL_UnlockMutex(s_mu);
        }
        static int s_dbg_rel;
        if (s_dbg_rel < 3) {
            s_dbg_rel++;
            fprintf(stderr, "[wlserver] release: surf=%p frame_cb=%p\n",
                    (void *)s, s ? (void *)s->frame_cb : NULL);
        }
        buf_unpin(b);
        if (s) {
            SDL_LockMutex(s_mu);
            struct wl_resource *cb = s->frame_cb;
            s->frame_cb = NULL;
            SDL_UnlockMutex(s_mu);
            if (cb) {
                wl_callback_send_done(cb, next_serial());
                wl_resource_destroy(cb);
            }
        }
        break;
    }
    case CMD_FOCUS:
        SDL_LockMutex(s_mu);
        wlsurf_t *f = cm->a1;
        SDL_UnlockMutex(s_mu);
        keyboard_focus(f);
        break;
    case CMD_CLOSE: {
        /* Kuyruğa işaretçi değil kimlik konur: yüzey bu arada serbest
         * bırakılmış olabilir. İstemci zorla düşürülmez (zaten kapanmış
         * bir wl_client üzerinde wl_client_destroy çöküyor), kapatma
         * isteği gönderilir. */
        uint64_t serial = (uint64_t)(uintptr_t)cm->a1;
        SDL_LockMutex(s_mu);
        wlsurf_t *s = NULL;
        for (wlsurf_t *it = s_surfs; it; it = it->next)
            if (it->serial == serial) { s = it; break; }
        /* Kaynak kilit altında kullanılır: yüzey bu arada serbest
         * bırakılırsa işaretçi elimizde kalmasın. */
        if (s && s->xdg_toplevel) xdg_toplevel_send_close(s->xdg_toplevel);
        SDL_UnlockMutex(s_mu);
        break;
    }
    case CMD_KEY: {
        wlsurf_t *s;
        SDL_LockMutex(s_mu);
        s = s_focus;
        SDL_UnlockMutex(s_mu);
        if (!s) break;
        wlclient_t *cl = client_of(s->client);
        if (!cl || !cl->keyboard) break;
        if (!cl->xkb_state && s_xkb_keymap) cl->xkb_state = xkb_state_new(s_xkb_keymap);
        uint32_t code = (uint32_t)cm->a2, down = (uint32_t)cm->a3;
        if (cl->xkb_state) xkb_state_update_key(cl->xkb_state, code + 8,
                                                down ? XKB_KEY_DOWN : XKB_KEY_UP);
        wl_keyboard_send_key(cl->keyboard, next_serial(), 0, code, down ? 1 : 0);
        send_modifiers(cl);
        break;
    }
    case CMD_PTRPOS: {
        ptr_enter_leave_locked(s_ptr_sent, cm->a1, cm->a2, cm->a3);
        s_ptr_sent = cm->a1;
        break;
    }
    case CMD_PTRMOVE: {
        SDL_LockMutex(s_mu);
        wlsurf_t *s = s_ptr_surf;
        SDL_UnlockMutex(s_mu);
        if (!s || s->closed) break;
        wlclient_t *cl = client_of(s->client);
        if (!cl || !cl->pointer) break;
        wl_pointer_send_motion(cl->pointer, next_serial(),
                               wl_fixed_from_int(cm->a2),
                               wl_fixed_from_int(cm->a3));
        wl_pointer_send_frame(cl->pointer);
        break;
    }
    case CMD_PTRBTN_SURF: {
        wlsurf_t *s = cm->a1;
        if (!s || s->closed) break;
        wlclient_t *cl = client_of(s->client);
        if (!cl || !cl->pointer) break;
        uint32_t btnmap[3] = { 272, 273, 274 };
        int btn = cm->a2, state = cm->a3;
        if (btn >= 0 && btn < 3)
            wl_pointer_send_button(cl->pointer, next_serial(), 0,
                                   btnmap[btn], state);
        wl_pointer_send_frame(cl->pointer);
        break;
    }
    case CMD_PTRBTN: {
        wlsurf_t *s;
        SDL_LockMutex(s_mu);
        s = s_ptr_surf;
        SDL_UnlockMutex(s_mu);
        if (!s) break;
        wlclient_t *cl = client_of(s->client);
        if (!cl || !cl->pointer) break;
        uint32_t btnmap[3] = { 272, 273, 274 };  /* sol, sağ, orta */
        int btn = cm->a2, state = cm->a3;
        if (btn >= 0 && btn < 3)
            wl_pointer_send_button(cl->pointer, next_serial(), 0,
                                   btnmap[btn], state);
        wl_pointer_send_frame(cl->pointer);
        break;
    }
    }
    free(cm);
}

static void drain_cmds(void) {
    for (;;) {
        SDL_LockMutex(s_mu);
        cmd_t *c = s_cmds;
        if (c) { s_cmds = c->next; if (!s_cmds) s_cmds_tail = NULL; }
        SDL_UnlockMutex(s_mu);
        if (!c) return;
        run_cmd(c);
    }
}

static int s_wake[2];

static int wake_read(int fd, uint32_t mask, void *data) {
    (void)mask; (void)data;
    char tmp[64];
    while (read(fd, tmp, sizeof tmp) > 0) {}
    drain_cmds();
    return 0;
}

static int loop_main(void *arg) {
    (void)arg;
    while (s_run) {
        wl_event_loop_dispatch(s_loop, 50);
        wl_display_flush_clients(s_disp);
        drain_cmds();
    }
    return 0;
}

/* ================= dış arayüz ================= */

int wlserver_start(const char *sock_dir) {
    if (s_disp) return 0;
    mkdir(sock_dir, 0700);
    snprintf(s_sock_path, sizeof s_sock_path, "%s/wayland-0", sock_dir);
    unlink(s_sock_path);

    s_disp = wl_display_create();
    if (!s_disp) return -1;
    s_loop = wl_display_get_event_loop(s_disp);
    if (wl_display_add_socket(s_disp, s_sock_path)) {
        wl_display_destroy(s_disp); s_disp = NULL;
        return -1;
    }

    s_xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (s_xkb_ctx) {
        /* Türkçe Q varsayılan; ARCTIAN_XKB_LAYOUT ile değiştirilebilir
         * (örn. "us" veya "tr,us" — gruplar arasında geçiş A5'te). */
        const char *layout = getenv("ARCTIAN_XKB_LAYOUT");
        if (!layout || !*layout) layout = getenv("XKB_DEFAULT_LAYOUT");
        if (!layout || !*layout) layout = "tr";
        const char *variant = getenv("ARCTIAN_XKB_VARIANT");
        struct xkb_rule_names names = {
            .rules = "evdev", .model = "pc105", .layout = layout,
            .variant = (variant && *variant) ? variant : NULL,
        };
        s_xkb_keymap = xkb_keymap_new_from_names(s_xkb_ctx, &names,
                                                 XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (s_xkb_keymap)
            s_xkb_keymap_str = strdup(xkb_keymap_get_as_string(s_xkb_keymap,
                                     XKB_KEYMAP_FORMAT_TEXT_V1));
    }

    static struct wl_listener cl_listener;
    cl_listener.notify = new_client;
    wl_display_add_client_created_listener(s_disp, &cl_listener);

    wl_global_create(s_disp, &wl_compositor_interface, 5, (void *)&wl_compositor_interface, global_bind);
    wl_global_create(s_disp, &wl_shm_interface, 1, (void *)&wl_shm_interface, global_bind);
    wl_global_create(s_disp, &wl_seat_interface, 7, (void *)&wl_seat_interface, global_bind);
    wl_global_create(s_disp, &wl_output_interface, 4, (void *)&wl_output_interface, global_bind);
    wl_global_create(s_disp, &xdg_wm_base_interface, 2, (void *)&xdg_wm_base_interface, global_bind);
    wl_global_create(s_disp, &wl_data_device_manager_interface, 3,
                     (void *)&wl_data_device_manager_interface, global_bind);
    wl_global_create(s_disp, &wl_subcompositor_interface, 1,
                     (void *)&wl_subcompositor_interface, global_bind);

    if (pipe(s_wake)) { s_wake[0] = s_wake[1] = -1; }
    else {
        fcntl(s_wake[0], F_SETFL, O_NONBLOCK);
        wl_event_loop_add_fd(s_loop, s_wake[0], WL_EVENT_READABLE, wake_read, NULL);
    }

    s_mu = SDL_CreateMutex();
    if (!s_mu) return -1;
    s_run = 1;
    s_thread = SDL_CreateThread(loop_main, "wayland", NULL);
    if (!s_thread) {
        s_run = 0;
        SDL_DestroyMutex(s_mu);
        s_mu = NULL;
        wl_display_destroy(s_disp);
        s_disp = NULL;
        return -1;
    }
    fprintf(stderr, "[wlserver] soket: %s\n", s_sock_path);
    return 0;
}

void wlserver_stop(void) {
    if (!s_disp) return;
    s_run = 0;
    if (s_thread) {
        SDL_WaitThread(s_thread, NULL);
        s_thread = NULL;
    }
    unlink(s_sock_path);
    if (s_xkb_keymap_str) free(s_xkb_keymap_str);
    if (s_xkb_keymap) xkb_keymap_unref(s_xkb_keymap);
    if (s_xkb_ctx) xkb_context_unref(s_xkb_ctx);
    wl_display_destroy(s_disp);
    s_disp = NULL;
}

int wlserver_client_count(void) {
    SDL_LockMutex(s_mu);
    int n = s_client_count;
    SDL_UnlockMutex(s_mu);
    return n;
}

int wlsrv_snapshot(wlsrv_info_t *arr, int max) {
    int n = 0;
    SDL_LockMutex(s_mu);
    for (wlsurf_t *s = s_surfs; s && n < max; s = s->next) {
        /* Alt yüzeyler kendi penceresini almaz (bkz. wlsrv_composite);
         * ebeveyni yok edilmiş olanlar da eşlenmemiştir. */
        if (s->parent || s->unmapped) continue;
        if (s->closed) {
            arr[n].id = (intptr_t)s;
            arr[n].serial = s->serial;
            arr[n].closed = 1;
            arr[n].title = s->title;
            arr[n].w = arr[n].h = 0;
            arr[n].data = NULL;
            arr[n].stride = 0;
            arr[n].dirty = 0;
            arr[n].cookie = NULL;
            n++;
            continue;
        }
        if (!s->cur) continue;
        arr[n].id       = (intptr_t)s;
        arr[n].serial   = s->serial;
        arr[n].closed   = s->closed;
        arr[n].title    = s->title;
        arr[n].w        = s->cur->w;
        arr[n].h        = s->cur->h;
        arr[n].data     = buf_data(s->cur);
        arr[n].stride   = s->cur->stride;
        arr[n].dirty    = atomic_load(&s->dirty) ? 1 : 0;
        s->cur->pins++;
        arr[n].cookie   = s->cur;
        n++;
    }
    SDL_UnlockMutex(s_mu);
    return n;
}

void wlsrv_forget(intptr_t id) {
    SDL_LockMutex(s_mu);
    wlsurf_t **pp = &s_surfs;
    while (*pp && (intptr_t)(*pp) != id) pp = &(*pp)->next;
    wlsurf_t *s = *pp;
    if (s && s->closed && !s->xdg_surface && !s->xdg_toplevel) {
        *pp = s->next;
        if (s_focus == s) s_focus = NULL;
        if (s_last_focus == s) s_last_focus = NULL;
        if (s_ptr_surf == s) s_ptr_surf = NULL;
        if (s_ptr_sent == s) s_ptr_sent = NULL;
        /* Ebeveyn serbest kalırken alt yüzeylerde sarkan işaretçi
         * bırakma; kaynağı kalmamış olanları da tablodan düşür. */
        wlsurf_t *c = s->children, *nx;
        s->children = NULL;
        for (; c; c = nx) {
            nx = c->sub_next;
            c->parent = NULL;
            c->sub_next = NULL;
            if (c->closed && !c->surface && !c->subsurface) {
                wlsurf_t **cp = &s_surfs;
                while (*cp && *cp != c) cp = &(*cp)->next;
                if (*cp) *cp = c->next;
                free(c);
            }
        }
    } else {
        s = NULL;   /* hâlâ WL thread'de rol nesnesi var: sonra bırakılır */
    }
    SDL_UnlockMutex(s_mu);
    if (s) free(s);
}

/* Snapshot buffer'ını kilit altında kopyalar: istemci tam bu sırada
 * wl_shm_pool.resize yapsa bile eşleme taşınamaz. Dönen: satır sayısı. */
int wlsrv_copy_pixels(void *cookie, void *dst, int dst_stride, int max_w, int max_h) {
    wlbuf_t *b = (wlbuf_t *)cookie;
    if (!b || !dst) return 0;
    int rows = 0;
    SDL_LockMutex(s_mu);
    uint8_t *src = buf_data(b);
    if (src) {
        int cw = b->w < max_w ? b->w : max_w;
        int ch = b->h < max_h ? b->h : max_h;
        /* Dosya gerçekten bu kadar büyük mü? İstemci ftruncate ile
         * küçültmüş olabilir; EOF ötesine dokunmamak SIGBUS'u önler. */
        if (b->pool && b->pool->fd >= 0) {
            struct stat st;
            if (fstat(b->pool->fd, &st) == 0) {
                off_t avail = st.st_size - (off_t)b->offset;
                int max_rows = avail > 0 ? (int)(avail / (b->stride ? b->stride : 1)) : 0;
                if (ch > max_rows) ch = max_rows;
            } else {
                ch = 0;
            }
        }
        for (int y = 0; y < ch; y++) {
            memcpy((uint8_t *)dst + (size_t)y * dst_stride,
                   src + (size_t)y * b->stride, (size_t)cw * 4);
            rows++;
        }
    }
    SDL_UnlockMutex(s_mu);
    return rows;
}

/* Alt yüzey ağacında (x, y) noktasının üstündeki en üst yüzey.
 * Liste başı en üstte olduğundan baştan taranır; koordinatlar her
 * seviyede çocuğa göre çevrilir. Bulunamazsa 0 (pencere yüzeyi). */
static intptr_t hit_node(wlsurf_t *p, int x, int y, int *hx, int *hy, int depth) {
    if (!p || depth > 8) return 0;
    wlsurf_t *order[32];
    int n = 0;
    for (wlsurf_t *c = p->children; c && n < (int)(sizeof order / sizeof order[0]); c = c->sub_next)
        order[n++] = c;
    for (int i = 0; i < n; i++) {
        wlsurf_t *c = order[i];
        int lx = x - c->sub_x, ly = y - c->sub_y;
        intptr_t r = hit_node(c, lx, ly, hx, hy, depth + 1);
        if (r) return r;
        if (!c->closed && c->cur && lx >= 0 && ly >= 0 &&
            lx < c->cur->w && ly < c->cur->h) {
            *hx = lx;
            *hy = ly;
            return (intptr_t)c;
        }
    }
    return 0;
}

intptr_t wlsrv_hit_test(intptr_t win_id, int x, int y, int *out_x, int *out_y) {
    intptr_t hit = 0;
    SDL_LockMutex(s_mu);
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if ((intptr_t)it == win_id) {
            int hx = x, hy = y;
            hit = hit_node(it, x, y, &hx, &hy, 0);
            if (hit) {
                if (out_x) *out_x = hx;
                if (out_y) *out_y = hy;
            }
            break;
        }
    SDL_UnlockMutex(s_mu);
    return hit;
}

int wlsrv_parent_dirty(intptr_t id) {
    int d = 0;
    SDL_LockMutex(s_mu);
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if ((intptr_t)it == id) {
            d = atomic_load(&it->parent_dirty) ? 1 : 0;
            atomic_store(&it->parent_dirty, 0);
            break;
        }
    SDL_UnlockMutex(s_mu);
    return d;
}

/* Alt yüzeyleri ebeveyn penceresinin canvas'ına (sub_x, sub_y) konumuna
 * alfa harmanıyla çizer. Kopyalama kilit altında yapılır; bittikten sonra
 * kullanılan çocuk buffer'ları için release + frame done gönderilir. */
/* Havuzun gerçekten kaç satır sağladığı: istemci ftruncate ile
 * küçültmüş olabilir; EOF ötesine dokunmamak SIGBUS'u önler. */
static int buf_rows_avail(wlbuf_t *b, int want) {
    if (!b || !b->pool || b->pool->fd < 0) return want;
    struct stat st;
    if (fstat(b->pool->fd, &st) != 0) return 0;
    off_t avail = st.st_size - (off_t)b->offset;
    int max_rows = avail > 0 ? (int)(avail / (b->stride > 0 ? b->stride : 1)) : 0;
    return want > max_rows ? max_rows : want;
}

/* Tek bir shm buffer'ı (px, py) konumuna alfa harmanıyla çizer.
 * XRGB8888 buffer'lar opaktır: yüksek bayt alfa değil, dolgu baytıdır. */
static void blend_buf(wlbuf_t *b, int px, int py, void *dst, int dst_stride,
                      int max_w, int max_h) {
    if (!b || b->w <= 0 || b->h <= 0 || b->stride <= 0) return;
    uint8_t *src = buf_data(b);
    if (!src) return;
    int cw = b->w, ch = buf_rows_avail(b, b->h);
    int opaque = (b->format == WL_SHM_FORMAT_XRGB8888);
    for (int y = 0; y < ch; y++) {
        int dy = py + y;
        if (dy < 0 || dy >= max_h) continue;
        uint32_t *drow = (uint32_t *)((uint8_t *)dst + (size_t)dy * dst_stride);
        const uint32_t *srow = (const uint32_t *)(src + (size_t)y * b->stride);
        for (int x = 0; x < cw; x++) {
            int dx = px + x;
            if (dx < 0 || dx >= max_w) continue;
            uint32_t sp = srow[x];
            unsigned a = opaque ? 255u : (sp >> 24);
            if (a == 0) continue;
            if (a >= 255) { drow[dx] = sp & 0x00ffffffu; continue; }
            uint32_t dp = drow[dx];
            unsigned ia = 255 - a;
            unsigned r = (sp & 0xff) + ((dp & 0xff) * ia) / 255;
            unsigned g = ((sp >> 8) & 0xff) + (((dp >> 8) & 0xff) * ia) / 255;
            unsigned bl = ((sp >> 16) & 0xff) + (((dp >> 16) & 0xff) * ia) / 255;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (bl > 255) bl = 255;
            drow[dx] = r | (g << 8) | (bl << 16);
        }
    }
}

/* Alt yüzey ağacını çizer. Liste başı en üstte; bu yüzden önce en
 * alttaki (listenin sonu) boyanır. Offset'ler birikerek iç içe alt
 * yüzeyler de doğru yere düşer. Kilit çağıran tarafta tutulur. */
static void composite_node(wlsurf_t *p, int ox, int oy, void *dst, int dst_stride,
                           int max_w, int max_h, wlbuf_t **rel,
                           wlsurf_t **relsurf, int *nrel, int maxrel, int depth) {
    if (!p || depth > 8) return;
    wlsurf_t *order[32];
    int n = 0;
    for (wlsurf_t *c = p->children; c && n < (int)(sizeof order / sizeof order[0]); c = c->sub_next)
        order[n++] = c;

    for (int i = n - 1; i >= 0; i--) {
        wlsurf_t *c = order[i];
        int cx = ox + c->sub_x, cy = oy + c->sub_y;
        wlbuf_t *b = c->closed ? NULL : c->cur;
        if (b) {
            blend_buf(b, cx, cy, dst, dst_stride, max_w, max_h);
            /* Release komutu kuyruğa girerken buffer pinlenmeli: istemci
             * bu arada wl_buffer'ı yok edebilir (use-after-free). */
            if (atomic_load(&c->dirty)) {
                b->pins++;
                if (*nrel < maxrel) {
                    rel[*nrel] = b;
                    relsurf[*nrel] = c;
                    (*nrel)++;
                } else {
                    b->pins--;
                }
                atomic_store(&c->dirty, 0);
            }
        }
        composite_node(c, cx, cy, dst, dst_stride, max_w, max_h,
                       rel, relsurf, nrel, maxrel, depth + 1);
    }
}

int wlsrv_composite(intptr_t id, void *dst, int dst_stride, int max_w, int max_h) {
    if (!dst) return 0;
    wlbuf_t *rel[16];
    wlsurf_t *relsurf[16];
    int nrel = 0;

    SDL_LockMutex(s_mu);
    wlsurf_t *p = NULL;
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if ((intptr_t)it == id) { p = it; break; }
    if (p)
        composite_node(p, 0, 0, dst, dst_stride, max_w, max_h,
                       rel, relsurf, &nrel, (int)(sizeof rel / sizeof rel[0]), 0);
    SDL_UnlockMutex(s_mu);

    for (int i = 0; i < nrel; i++) post_cmd4(CMD_RELEASE, rel[i], 0, 0, relsurf[i]);
    return nrel;
}

void wlsrv_present(intptr_t id, void *cookie) {
    SDL_LockMutex(s_mu);
    for (wlsurf_t *s = s_surfs; s; s = s->next)
        if ((intptr_t)s == id) { atomic_store(&s->dirty, 0); break; }
    SDL_UnlockMutex(s_mu);
    post_cmd(CMD_RELEASE, cookie, 0, 0);
}

/* Snapshot'ı alınmış ama blit edilmemiş buffer'ları bırak (pump hatası). */
void wlsrv_unpin(void *cookie) {
    buf_unpin((wlbuf_t *)cookie);
}

void wlsrv_focus(intptr_t id) {
    SDL_LockMutex(s_mu);
    wlsurf_t *s = NULL;
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if ((intptr_t)it == id) { s = it; break; }
    SDL_UnlockMutex(s_mu);
    if (s) post_cmd(CMD_FOCUS, s, 0, 0);
}

intptr_t wlsrv_focused_id(void) {
    SDL_LockMutex(s_mu);
    wlsurf_t *s = s_focus;
    SDL_UnlockMutex(s_mu);
    return s ? (intptr_t)s : 0;
}

void wlserver_close_surface_serial(uint64_t serial) {
    SDL_LockMutex(s_mu);
    wlsurf_t *s = NULL;
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if (it->serial == serial) { s = it; break; }
    if (s) s->closed = 1;
    SDL_UnlockMutex(s_mu);
    if (s) {
        post_cmd(CMD_CLOSE, (void *)(uintptr_t)serial, 0, 0);
        wlserver_wake();
    }
}

void wlserver_key_evdev(int code, int down) {
    post_cmd(CMD_KEY, NULL, code, down);
    wlserver_wake();
}

void wlsrv_pointer_button(int btn, int state) {
    post_cmd(CMD_PTRBTN, NULL, btn, state);
    wlserver_wake();
}

/* Basışın yapıldığı yüzeye düğme olayı gönderir (imleç dışarı çıksa da). */
void wlsrv_pointer_button_to(intptr_t id, int btn, int state) {
    SDL_LockMutex(s_mu);
    wlsurf_t *s = NULL;
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if ((intptr_t)it == id) { s = it; break; }
    SDL_UnlockMutex(s_mu);
    if (!s) return;
    post_cmd(CMD_PTRBTN_SURF, s, btn, state);
    wlserver_wake();
}

static void ptr_enter_leave_locked(wlsurf_t *old, wlsurf_t *nw, int x, int y) {
    /* yalnız WL thread: enter/leave olayları */
    if (old == nw) return;
    if (old && !old->closed) {
        wlclient_t *cl = client_of(old->client);
        if (cl && cl->pointer) {
            wl_pointer_send_leave(cl->pointer, next_serial(), old->surface);
            wl_pointer_send_frame(cl->pointer);
        }
    }
    if (nw && !nw->closed) {
        wlclient_t *cl = client_of(nw->client);
        if (cl && cl->pointer) {
            wl_pointer_send_enter(cl->pointer, next_serial(), nw->surface, 0, 0);
            wl_pointer_send_frame(cl->pointer);
        }
    }
    (void)x; (void)y;
}

/* pump'ın bildirdiği fare konumu; hangi yüzeyin altında olduğunu
 * LVGL tarafı hesaplayıp verir (id = 0 -> masaüstü). */
void wlsrv_pointer_position(intptr_t id, int x, int y) {
    SDL_LockMutex(s_mu);
    wlsurf_t *nw = NULL;
    for (wlsurf_t *it = s_surfs; it; it = it->next)
        if ((intptr_t)it == id) { nw = it; break; }
    wlsurf_t *old = s_ptr_surf;
    s_ptr_surf = nw;
    SDL_UnlockMutex(s_mu);
    if (old != nw) {
        /* enter/leave WL thread'de: küçük bir komutla tetikle */
        post_cmd(CMD_PTRPOS, (void *)nw, x, y);
        wlserver_wake();
    }
    if (nw) post_cmd(CMD_PTRMOVE, NULL, x, y);
}

void wlserver_wake(void) {
    if (s_wake[1] >= 0) {
        char c = 1;
        ssize_t r = write(s_wake[1], &c, 1);
        (void)r;
    }
}
