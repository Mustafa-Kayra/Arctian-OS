/*
 * wayland_srv.h — Arctian masaüstü için minimal Wayland compositor arayüzü.
 *
 * Mimarî: LVGL kabuk DRM master olarak kalır (A2 dumb-buffer çıkışı);
 * Wayland istemcileri wl_shm yüzeylerini gönderir, bu modül kuyruk köprüsü
 * ile LVGL pencere çerçevelerine (windows.c) kompozit edilir. Kablo
 * protokolü libwayland-server ile yürütülür; olay döngüsü kendi
 * thread'indedir ve LVGL tarafıyla yalnızca mutex korumalı kuyruklar
 * üzerinden konuşur.
 */
#ifndef ARCTIAN_WAYLAND_SRV_H
#define ARCTIAN_WAYLAND_SRV_H

#include <stdint.h>
#include <stddef.h>

/* Compositor'i başlat: sock_dir altında wayland-0 soketi yaratılır
 * (örn. /run/arctian-wayland). 0 = başarılı. */
int  wlserver_start(const char *sock_dir);
void wlserver_stop(void);
void wlserver_wake(void);

/* Yüzey anlık görüntüsü (LVGL pump çağırır).
 * dirty: 0 yok, 1 yeniden çizim, 2 ilk commit (pencere henüz yok). */
typedef struct wlsrv_info {
    intptr_t    id;      /* kararlı yüzey kimliği (wsurf işaretçisi) */
    uint64_t    serial;  /* adres yeniden kullanımına dayanmayan kimlik */
    int         closed;  /* istemci/yüzey kapandı: pencere yıkılmalı */
    const char *title;
    int         w, h;
    void       *data;    /* XRGB8888 piksel verisi */
    int         stride;  /* bayt */
    int         dirty;
    void       *cookie;  /* wlsrv_present'e geri verilecek */
} wlsrv_info_t;

int  wlsrv_snapshot(wlsrv_info_t *arr, int max);
void wlsrv_present(intptr_t id, void *cookie);       /* blit sonrası release+frame */
void wlsrv_focus(intptr_t id);                       /* klavye odağı */
intptr_t wlsrv_focused_id(void);
void wlserver_close_surface_serial(uint64_t serial);  /* seri ile kapat (güvenli) */
void wlsrv_forget(intptr_t id);
void wlsrv_unpin(void *cookie);                   /* snapshot buffer'ını bırak */
int  wlsrv_copy_pixels(void *cookie, void *dst, int dst_stride, int max_w, int max_h);
/* Ebeveyn yüzeyin canvas'ına alt yüzeyleri çizer. Çizilen yüzey sayısı. */
int  wlsrv_composite(intptr_t id, void *dst, int dst_stride, int max_w, int max_h);
/* Alt yüzey commit ettiyse 1 döner (pencere yeniden çizilmeli). */
int  wlsrv_parent_dirty(intptr_t id);                      /* kapanmış yüzeyi tablodan sil */
/* Pencere yüzeyinin alt yüzey ağacında isabet testi; koordinatları
 * hedef yüzeye göre çevirir. 0 dönerse pencere yüzeyi geçerli. */
intptr_t wlsrv_hit_test(intptr_t win_id, int x, int y, int *out_x, int *out_y);
void wlsrv_pointer_position(intptr_t id, int x, int y);
void wlsrv_pointer_button(int btn, int state);  /* 0 sol, 1 sağ, 2 orta */
void wlsrv_pointer_button_to(intptr_t id, int btn, int state);  /* basış yüzeyine */
void wlserver_key_evdev(int code, int down);    /* odaklı istemciye tuş */
int  wlserver_client_count(void);

#endif
