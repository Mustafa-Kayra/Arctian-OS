/*
 * kmsout.c — EGL'siz KMS çıkışı (dumb buffer + modeset).
 *
 * SDL dummy video sürücüsüyle birlikte çalışır: uygulama yazılım yüzeye
 * çizer, bu modül pikselleri doğrudan DRM dumb buffer'a kopyalayıp CRTC'yi
 * sürer. Hiçbir GPU/Mesa/EGL bağımlılığı yoktur; i915/amdgpu/virtio-gpu/
 * bochs-drm dahil her KMS sürücüsünde çalışır.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static int      s_fd = -1;
static uint32_t s_fb_id;
static uint32_t s_crtc_id;
static uint32_t s_conn_id;
static uint8_t *s_map;
static size_t   s_map_len;
static uint32_t s_pitch;
static int      s_w, s_h;
static drmModeCrtc *s_saved_crtc;
static int          s_dirty_ok = 1;   /* DIRTYFB desteklenmiyorsa kapanır */

/* imleç durumu (yumuşak imleç) */
static int s_cx = -1, s_cy = -1, s_cw, s_ch;

/* 12x18 ok imleci: '*' dolgu, '.' kontur */
static const char *CURSOR[18] = {
	"*...........",
	"**..........",
	"*.*.........",
	"*..*........",
	"*...*.......",
	"*....*......",
	"*.....*.....",
	"*......*....",
	"*.......*...",
	"*........*..",
	"*.....***...",
	"*..*..*.....",
	"*.*.*.......",
	"**..*.......",
	"*...*.......",
	"....*.......",
	".....*......",
	"............",
};

int kmsout_open(int *w, int *h) {
	char path[32];
	for (int i = 0; i < 16 && s_fd < 0; i++) {
		snprintf(path, sizeof path, "/dev/dri/card%d", i);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		drmModeRes *res = drmModeGetResources(fd);
		if (!res) { close(fd); continue; }
		drmModeConnector *conn = NULL;
		for (int c = 0; c < res->count_connectors; c++) {
			drmModeConnector *cn = drmModeGetConnector(fd, res->connectors[c]);
			if (!cn) continue;
			if (cn->connection == DRM_MODE_CONNECTED && cn->count_modes > 0) { conn = cn; break; }
			drmModeFreeConnector(cn);
		}
		if (!conn) { drmModeFreeResources(res); close(fd); continue; }

		uint32_t crtc_id = 0;
		if (conn->encoder_id) {
			drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoder_id);
			if (enc) { crtc_id = enc->crtc_id; drmModeFreeEncoder(enc); }
		}
		if (!crtc_id) {
			for (int e = 0; e < conn->count_encoders && !crtc_id; e++) {
				drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
				if (!enc) continue;
				for (int c2 = 0; c2 < res->count_crtcs; c2++) {
					if (enc->possible_crtcs & (1u << c2)) { crtc_id = res->crtcs[c2]; break; }
				}
				drmModeFreeEncoder(enc);
			}
		}
		if (!crtc_id) { drmModeFreeConnector(conn); drmModeFreeResources(res); close(fd); continue; }

		drmModeModeInfo *mode = &conn->modes[0];
		for (int m = 0; m < conn->count_modes; m++)
			if (conn->modes[m].type & DRM_MODE_TYPE_PREFERRED) { mode = &conn->modes[m]; break; }

		struct drm_mode_create_dumb creq = {0};
		creq.width = mode->hdisplay;
		creq.height = mode->vdisplay;
		creq.bpp = 32;
		if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq)) {
			drmModeFreeConnector(conn); drmModeFreeResources(res); close(fd); continue;
		}
		uint32_t fb_id = 0;
		if (drmModeAddFB(fd, creq.width, creq.height, 24, 32, creq.pitch, creq.handle, &fb_id)) {
			struct drm_mode_destroy_dumb dreq = {0};
			dreq.handle = creq.handle;
			drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
			drmModeFreeConnector(conn); drmModeFreeResources(res); close(fd); continue;
		}
		struct drm_mode_map_dumb mreq = {0};
		mreq.handle = creq.handle;
		if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq)) {
			drmModeRmFB(fd, fb_id);
			drmModeFreeConnector(conn); drmModeFreeResources(res); close(fd); continue;
		}
		uint8_t *map = mmap(NULL, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);
		if (map == MAP_FAILED) {
			drmModeRmFB(fd, fb_id);
			drmModeFreeConnector(conn); drmModeFreeResources(res); close(fd); continue;
		}
		memset(map, 0, creq.size);

		s_saved_crtc = drmModeGetCrtc(fd, crtc_id);
		if (drmModeSetCrtc(fd, crtc_id, fb_id, 0, 0, &conn->connector_id, 1, mode)) {
			drmModeFreeCrtc(s_saved_crtc); s_saved_crtc = NULL;
			munmap(map, creq.size);
			drmModeRmFB(fd, fb_id);
			drmModeFreeConnector(conn); drmModeFreeResources(res); close(fd); continue;
		}

		s_fd = fd;
		s_fb_id = fb_id;
		s_crtc_id = crtc_id;
		s_conn_id = conn->connector_id;
		s_map = map;
		s_map_len = creq.size;
		s_pitch = creq.pitch;
		s_w = mode->hdisplay;
		s_h = mode->vdisplay;
		drmModeFreeConnector(conn);
		drmModeFreeResources(res);
		fprintf(stderr, "[kmsout] %s: %dx%d dumb buffer etkin (crtc %u)\n",
			path, s_w, s_h, s_crtc_id);
	}
	if (s_fd < 0) return -1;
	if (w) *w = s_w;
	if (h) *h = s_h;
	return 0;
}

static void px(int x, int y, uint32_t c) {
	if (x < 0 || y < 0 || x >= s_w || y >= s_h) return;
	*(uint32_t *)(s_map + (size_t)y * s_pitch + (size_t)x * 4) = c;
}

/* imleç bölgesini arka plandan geri yükle + yeni konuma çiz */
void kmsout_blit(const uint32_t *src, int sw, int sh, int x, int y, int w, int h,
		 int mx, int my) {
	if (s_fd < 0 || !src) return;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > s_w) w = s_w - x;
	if (y + h > s_h) h = s_h - y;
	if (w <= 0 || h <= 0) return;
	for (int ry = 0; ry < h; ry++) {
		int sy2 = y + ry;
		if (sy2 >= sh) break;
		memcpy(s_map + (size_t)sy2 * s_pitch + (size_t)x * 4,
		       src + (size_t)sy2 * sw + x, (size_t)w * 4);
	}

		/* bu çağrıda yazılan tüm bölgeler (dirtyfb için birleşim) */
	int dx0 = x, dy0 = y, dx1 = x + w, dy1 = y + h;

	/* imleç: eski bölgeyi geri yükle, yenisini çiz */
	if (s_cx >= 0 && (mx != s_cx || my != s_cy)) {
		for (int ry = 0; ry < s_ch; ry++) {
			int yy = s_cy + ry;
			if (yy < 0 || yy >= sh || yy >= s_h) continue;
			for (int rx = 0; rx < s_cw; rx++) {
				int xx = s_cx + rx;
				if (xx < 0 || xx >= sw || xx >= s_w) continue;
				px(xx, yy, src[(size_t)yy * sw + xx]);
			}
		}
		if (s_cx < dx0) dx0 = s_cx;
		if (s_cy < dy0) dy0 = s_cy;
		if (s_cx + s_cw > dx1) dx1 = s_cx + s_cw;
		if (s_cy + s_ch > dy1) dy1 = s_cy + s_ch;
		s_cx = -1;
	}
	if (mx >= 0) {
		int bw = 12, bh = 18;
		if (s_cx != mx || s_cy != my) {
			s_cx = mx; s_cy = my; s_cw = bw; s_ch = bh;
		}
		for (int ry = 0; ry < bh; ry++) {
			for (int rx = 0; rx < bw; rx++) {
				char c = CURSOR[ry][rx];
				if (c == '*') px(mx + rx, my + ry, 0x00FFFFFF);
				else if (c == '.') px(mx + rx, my + ry, 0x00000000);
			}
		}
		if (mx < dx0) dx0 = mx;
		if (my < dy0) dy0 = my;
		if (mx + bw > dx1) dx1 = mx + bw;
		if (my + bh > dy1) dy1 = my + bh;
	}

	/* Sanal sürücüler (virtio-gpu vb.) mmap yazılarını kendiliğinden
	 * host'a iletmez: dirty bölgeyi bildir. Yerel sürücülerde gereksizdir,
	 * ioctl desteklenmezse bir daha denenmez. */
	if (s_dirty_ok) {
		drmModeClip clip = { dx0, dy0, dx1, dy1 };
		if (drmModeDirtyFB(s_fd, s_fb_id, &clip, 1) &&
		    (errno == ENOSYS || errno == EINVAL || errno == EOPNOTSUPP)) {
			s_dirty_ok = 0;
			fprintf(stderr, "[kmsout] DirtyFB desteklenmiyor, atlanıyor\n");
		}
	}
}

int kms_w(void) { return s_w; }
int kms_h(void) { return s_h; }

void kmsout_size(int *w, int *h) {
	if (w) *w = s_w;
	if (h) *h = s_h;
}

void kmsout_close(void) {
	if (s_fd < 0) return;
	if (s_saved_crtc) {
		drmModeSetCrtc(s_fd, s_saved_crtc->crtc_id, s_saved_crtc->buffer_id,
			       s_saved_crtc->x, s_saved_crtc->y, &s_conn_id, 1,
			       &s_saved_crtc->mode);
		drmModeFreeCrtc(s_saved_crtc);
		s_saved_crtc = NULL;
	}
	if (s_map) { munmap(s_map, s_map_len); s_map = NULL; }
	if (s_fb_id) { drmModeRmFB(s_fd, s_fb_id); s_fb_id = 0; }
	close(s_fd);
	s_fd = -1;
}
