/*
 * Standalone Wayland Wire-Protocol Self-Test Client
 * Connects to /tmp/test-wayland-0 (or argv[1]), tests globals, SCM_RIGHTS SHM,
 * SCM_RIGHTS XKB keymap, xdg_toplevel configure/ack, buffer attach/commit,
 * wl_callback.done + delete_id, and wl_buffer.release.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static uint32_t g_next_id = 2u;

static uint32_t alloc_id(void) {
    return g_next_id++;
}

static uint32_t align4(uint32_t v) {
    return (v + 3u) & ~3u;
}

typedef struct {
    uint8_t  buf[2048];
    uint32_t len;
} msg_b_t;

static void mb_init(msg_b_t *b) {
    b->len = 8u;
}

static void mb_u32(msg_b_t *b, uint32_t v) {
    memcpy(b->buf + b->len, &v, 4);
    b->len += 4u;
}

static void mb_i32(msg_b_t *b, int32_t v) {
    mb_u32(b, (uint32_t)v);
}

static void mb_str(msg_b_t *b, const char *s) {
    uint32_t sl = (uint32_t)strlen(s) + 1u;
    uint32_t pl = align4(sl);
    mb_u32(b, sl);
    memset(b->buf + b->len, 0, pl);
    memcpy(b->buf + b->len, s, sl);
    b->len += pl;
}

static int mb_send(int sock, msg_b_t *b, uint32_t obj_id, uint16_t op, int fd) {
    uint32_t w1 = ((b->len & 0xFFFFu) << 16) | (uint32_t)op;
    memcpy(b->buf, &obj_id, 4);
    memcpy(b->buf + 4, &w1, 4);

    if (fd < 0) {
        size_t off = 0;
        while (off < b->len) {
            ssize_t w = send(sock, b->buf + off, b->len - off, 0);
            if (w <= 0) return -1;
            off += (size_t)w;
        }
        return 0;
    }

    struct iovec iov = { .iov_base = b->buf, .iov_len = b->len };
    char cbuf[CMSG_SPACE(sizeof(int))];
    memset(cbuf, 0, sizeof(cbuf));
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);

    struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
    cm->cmsg_level = SOL_SOCKET;
    cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cm), &fd, sizeof(int));

    return (sendmsg(sock, &msg, 0) < 0) ? -1 : 0;
}

typedef struct {
    int      sock;
    uint8_t  rbuf[65536];
    size_t   rlen;
    int      fds[64];
    size_t   fd_head;
    size_t   fd_cnt;

    uint32_t reg_id;
    uint32_t comp_id, shm_id, xdg_id, seat_id, out_id, ddm_id, subc_id;
    uint32_t comp_name, shm_name, xdg_name, seat_name, out_name, ddm_name, subc_name;
    int      globals_mask;
    int      shm_formats_mask;
    int      got_seat_caps;
    int      got_output_done;
    int      got_keymap;
    int      got_toplevel_cfg;
    int      got_xdg_cfg;
    uint32_t xdg_cfg_serial;
    int      got_buf_release;
    int      got_frame_done;
    int      got_frame_delete;
    int      got_sync_done;

    uint32_t sync_cb_id;
    uint32_t kbd_id;
    uint32_t xdg_surf_id;
    uint32_t toplevel_id;
    uint32_t buf_id;
    uint32_t frame_cb_id;
} test_ctx_t;

static int pop_fd(test_ctx_t *t) {
    if (t->fd_cnt == 0) return -1;
    int fd = t->fds[t->fd_head];
    t->fd_head = (t->fd_head + 1u) % 64u;
    t->fd_cnt--;
    return fd;
}

static uint32_t rd_u32(const uint8_t *p, size_t *off) {
    uint32_t v;
    memcpy(&v, p + *off, 4);
    *off += 4u;
    return v;
}

static const char *rd_str(const uint8_t *p, size_t *off) {
    uint32_t len = rd_u32(p, off);
    if (len == 0) return "";
    const char *s = (const char *)(p + *off);
    *off += align4(len);
    return s;
}

static void handle_ev(test_ctx_t *t, uint32_t obj_id, uint16_t op, const uint8_t *p, size_t plen) {
    size_t off = 0;
    if (obj_id == 1u && op == 1u && plen >= 4u) { /* wl_display.delete_id */
        uint32_t del_id = rd_u32(p, &off);
        if (del_id == t->frame_cb_id && t->frame_cb_id != 0) t->got_frame_delete = 1;
    } else if (obj_id == 1u && op == 0u && plen >= 8u) { /* wl_display.error */
        uint32_t err_obj = rd_u32(p, &off);
        uint32_t code = rd_u32(p, &off);
        const char *msg = rd_str(p, &off);
        fprintf(stderr, "wl_display.error(obj=%u, code=%u, msg=%s)\n", err_obj, code, msg);
        exit(1);
    } else if (obj_id == t->reg_id && op == 0u) { /* wl_registry.global */
        uint32_t name = rd_u32(p, &off);
        const char *iface = rd_str(p, &off);
        uint32_t ver = rd_u32(p, &off);
        (void)ver;
        if (strcmp(iface, "wl_compositor") == 0) { t->comp_name = name; t->globals_mask |= 1; }
        else if (strcmp(iface, "wl_shm") == 0) { t->shm_name = name; t->globals_mask |= 2; }
        else if (strcmp(iface, "xdg_wm_base") == 0) { t->xdg_name = name; t->globals_mask |= 4; }
        else if (strcmp(iface, "wl_seat") == 0) { t->seat_name = name; t->globals_mask |= 8; }
        else if (strcmp(iface, "wl_output") == 0) { t->out_name = name; t->globals_mask |= 16; }
        else if (strcmp(iface, "wl_data_device_manager") == 0) { t->ddm_name = name; t->globals_mask |= 32; }
        else if (strcmp(iface, "wl_subcompositor") == 0) { t->subc_name = name; t->globals_mask |= 64; }
    } else if (obj_id == t->sync_cb_id && op == 0u) {
        t->got_sync_done = 1;
    } else if (obj_id == t->shm_id && op == 0u) {
        uint32_t fmt = rd_u32(p, &off);
        if (fmt == 0u) t->shm_formats_mask |= 1;
        if (fmt == 1u) t->shm_formats_mask |= 2;
    } else if (obj_id == t->seat_id && op == 0u) {
        uint32_t caps = rd_u32(p, &off);
        if ((caps & 3u) == 3u) t->got_seat_caps = 1;
    } else if (obj_id == t->out_id && op == 2u) {
        t->got_output_done = 1;
    } else if (obj_id == t->kbd_id && op == 0u) { /* wl_keyboard.keymap */
        uint32_t fmt = rd_u32(p, &off);
        uint32_t sz = rd_u32(p, &off);
        int fd = pop_fd(t);
        if (fmt == 1u && fd >= 0 && sz > 16u) {
            char buf[64];
            ssize_t r = read(fd, buf, sizeof(buf) - 1);
            if (r > 0) {
                buf[r] = '\0';
                if (strstr(buf, "xkb_keymap") != NULL) t->got_keymap = 1;
            }
        }
        if (fd >= 0) close(fd);
    } else if (obj_id == t->toplevel_id && op == 0u) {
        t->got_toplevel_cfg = 1;
    } else if (obj_id == t->xdg_surf_id && op == 0u) {
        t->xdg_cfg_serial = rd_u32(p, &off);
        t->got_xdg_cfg = 1;
    } else if (obj_id == t->buf_id && op == 0u) {
        t->got_buf_release = 1;
    } else if (obj_id == t->frame_cb_id && op == 0u) {
        t->got_frame_done = 1;
    }
}

static int pump_events(test_ctx_t *t, int timeout_ms) {
    struct pollfd pfd = { .fd = t->sock, .events = POLLIN };
    int rc = poll(&pfd, 1, timeout_ms);
    if (rc <= 0) return rc;

    struct iovec iov = {
        .iov_base = t->rbuf + t->rlen,
        .iov_len = sizeof(t->rbuf) - t->rlen
    };
    char cbuf[CMSG_SPACE(sizeof(int) * 8)];
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);

    ssize_t n = recvmsg(t->sock, &msg, 0);
    if (n <= 0) return -1;
    t->rlen += (size_t)n;

    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
            size_t nfds = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            const int *fds = (const int *)CMSG_DATA(cm);
            for (size_t i = 0; i < nfds; i++) {
                if (t->fd_cnt < 64u) {
                    size_t tail = (t->fd_head + t->fd_cnt) % 64u;
                    t->fds[tail] = fds[i];
                    t->fd_cnt++;
                } else {
                    close(fds[i]);
                }
            }
        }
    }

    size_t pos = 0;
    while (t->rlen - pos >= 8u) {
        uint32_t obj_id, w1;
        memcpy(&obj_id, t->rbuf + pos, 4);
        memcpy(&w1, t->rbuf + pos + 4, 4);
        uint16_t sz = (uint16_t)(w1 >> 16);
        uint16_t op = (uint16_t)(w1 & 0xFFFFu);
        if (sz < 8u || t->rlen - pos < sz) break;
        handle_ev(t, obj_id, op, t->rbuf + pos + 8u, (size_t)sz - 8u);
        pos += sz;
    }
    if (pos > 0) {
        if (pos < t->rlen) memmove(t->rbuf, t->rbuf + pos, t->rlen - pos);
        t->rlen -= pos;
    }
    return 1;
}

static void roundtrip(test_ctx_t *t) {
    msg_b_t b;
    t->got_sync_done = 0;
    t->sync_cb_id = alloc_id();
    mb_init(&b);
    mb_u32(&b, t->sync_cb_id);
    if (mb_send(t->sock, &b, 1u, 0u, -1) < 0) exit(2); /* wl_display.sync */
    for (int i = 0; i < 50 && !t->got_sync_done; i++) {
        if (pump_events(t, 50) < 0) exit(2);
    }
    if (!t->got_sync_done) {
        fprintf(stderr, "roundtrip timeout\n");
        exit(2);
    }
}

static void bind_global(test_ctx_t *t, uint32_t name, const char *iface, uint32_t ver, uint32_t id) {
    msg_b_t b;
    mb_init(&b);
    mb_u32(&b, name);
    mb_str(&b, iface);
    mb_u32(&b, ver);
    mb_u32(&b, id);
    if (mb_send(t->sock, &b, t->reg_id, 0u, -1) < 0) exit(3);
}

int main(int argc, char **argv) {
    const char *sock_path = (argc > 1) ? argv[1] : "/tmp/test-wayland-0";

    test_ctx_t t;
    memset(&t, 0, sizeof(t));
    t.sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (t.sock < 0) { perror("socket"); return 1; }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    if (connect(t.sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect");
        return 1;
    }

    msg_b_t b;
    t.reg_id = alloc_id();
    mb_init(&b);
    mb_u32(&b, t.reg_id);
    mb_send(t.sock, &b, 1u, 1u, -1); /* wl_display.get_registry */
    roundtrip(&t);

    if (t.globals_mask != 0x7F) {
        fprintf(stderr, "Missing globals: mask=0x%x (expected 0x7f)\n", t.globals_mask);
        return 1;
    }

    t.comp_id = alloc_id(); bind_global(&t, t.comp_name, "wl_compositor", 4u, t.comp_id);
    t.shm_id  = alloc_id(); bind_global(&t, t.shm_name, "wl_shm", 1u, t.shm_id);
    t.xdg_id  = alloc_id(); bind_global(&t, t.xdg_name, "xdg_wm_base", 2u, t.xdg_id);
    t.seat_id = alloc_id(); bind_global(&t, t.seat_name, "wl_seat", 5u, t.seat_id);
    t.out_id  = alloc_id(); bind_global(&t, t.out_name, "wl_output", 2u, t.out_id);
    t.ddm_id  = alloc_id(); bind_global(&t, t.ddm_name, "wl_data_device_manager", 3u, t.ddm_id);
    t.subc_id = alloc_id(); bind_global(&t, t.subc_name, "wl_subcompositor", 1u, t.subc_id);

    t.kbd_id = alloc_id();
    mb_init(&b); mb_u32(&b, t.kbd_id);
    mb_send(t.sock, &b, t.seat_id, 1u, -1); /* wl_seat.get_keyboard */

    uint32_t ptr_id = alloc_id();
    mb_init(&b); mb_u32(&b, ptr_id);
    mb_send(t.sock, &b, t.seat_id, 0u, -1); /* wl_seat.get_pointer */

    roundtrip(&t);

    if (t.shm_formats_mask != 3 || !t.got_seat_caps || !t.got_output_done || !t.got_keymap) {
        fprintf(stderr, "Init checks failed: shm=%d seat=%d out=%d keymap=%d\n",
                t.shm_formats_mask, t.got_seat_caps, t.got_output_done, t.got_keymap);
        return 1;
    }

    /* Create SHM pool via memfd_create + SCM_RIGHTS */
    const int W = 64, H = 64, STRIDE = W * 4;
    const size_t POOL_SZ = (size_t)STRIDE * (size_t)H;
    int shm_fd = memfd_create("test-wl-shm", MFD_CLOEXEC);
    if (shm_fd < 0 || ftruncate(shm_fd, (off_t)POOL_SZ) < 0) {
        perror("memfd_create");
        return 1;
    }
    uint32_t *pix = mmap(NULL, POOL_SZ, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (pix == MAP_FAILED) { perror("mmap"); return 1; }
    for (int i = 0; i < W * H; i++) pix[i] = 0xFF112233u;

    uint32_t pool_id = alloc_id();
    mb_init(&b);
    mb_u32(&b, pool_id);
    mb_i32(&b, (int32_t)POOL_SZ);
    mb_send(t.sock, &b, t.shm_id, 0u, shm_fd); /* wl_shm.create_pool */
    close(shm_fd);

    t.buf_id = alloc_id();
    mb_init(&b);
    mb_u32(&b, t.buf_id);
    mb_i32(&b, 0);
    mb_i32(&b, W);
    mb_i32(&b, H);
    mb_i32(&b, STRIDE);
    mb_u32(&b, 0u); /* ARGB8888 */
    mb_send(t.sock, &b, pool_id, 0u, -1); /* wl_shm_pool.create_buffer */

    /* Create wl_surface + xdg_surface + xdg_toplevel */
    uint32_t surf_id = alloc_id();
    mb_init(&b); mb_u32(&b, surf_id);
    mb_send(t.sock, &b, t.comp_id, 0u, -1); /* create_surface */

    t.xdg_surf_id = alloc_id();
    mb_init(&b); mb_u32(&b, t.xdg_surf_id); mb_u32(&b, surf_id);
    mb_send(t.sock, &b, t.xdg_id, 2u, -1); /* get_xdg_surface */

    t.toplevel_id = alloc_id();
    mb_init(&b); mb_u32(&b, t.toplevel_id);
    mb_send(t.sock, &b, t.xdg_surf_id, 1u, -1); /* get_toplevel */

    mb_init(&b); mb_str(&b, "Test Window");
    mb_send(t.sock, &b, t.toplevel_id, 2u, -1); /* set_title */

    mb_init(&b);
    mb_send(t.sock, &b, surf_id, 6u, -1); /* initial commit */

    roundtrip(&t);
    if (!t.got_toplevel_cfg || !t.got_xdg_cfg) {
        fprintf(stderr, "Did not receive xdg configure (tl=%d xdg=%d)\n",
                t.got_toplevel_cfg, t.got_xdg_cfg);
        return 1;
    }

    mb_init(&b); mb_u32(&b, t.xdg_cfg_serial);
    mb_send(t.sock, &b, t.xdg_surf_id, 4u, -1); /* ack_configure */

    mb_init(&b); mb_u32(&b, t.buf_id); mb_i32(&b, 0); mb_i32(&b, 0);
    mb_send(t.sock, &b, surf_id, 1u, -1); /* wl_surface.attach */

    mb_init(&b); mb_i32(&b, 0); mb_i32(&b, 0); mb_i32(&b, W); mb_i32(&b, H);
    mb_send(t.sock, &b, surf_id, 9u, -1); /* wl_surface.damage_buffer */

    t.frame_cb_id = alloc_id();
    mb_init(&b); mb_u32(&b, t.frame_cb_id);
    mb_send(t.sock, &b, surf_id, 3u, -1); /* wl_surface.frame */

    mb_init(&b);
    mb_send(t.sock, &b, surf_id, 6u, -1); /* wl_surface.commit */

    roundtrip(&t);
    if (!t.got_buf_release || !t.got_frame_done || !t.got_frame_delete) {
        fprintf(stderr, "Commit handshake incomplete: rel=%d done=%d del=%d\n",
                t.got_buf_release, t.got_frame_done, t.got_frame_delete);
        return 1;
    }

    munmap(pix, POOL_SZ);
    close(t.sock);
    printf("PASS: globals=0x%x shm_formats=0x%x keymap=%d configure=%d release=%d frame_done=%d delete_id=%d\n",
           t.globals_mask, t.shm_formats_mask, t.got_keymap, t.got_xdg_cfg,
           t.got_buf_release, t.got_frame_done, t.got_frame_delete);
    return 0;
}
