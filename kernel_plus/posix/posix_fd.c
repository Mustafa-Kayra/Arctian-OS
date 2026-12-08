/* POSIX Dosya Tablosu, Boru (pipe), poll/epoll, Zaman ve getrandom.
 *
 * Sanal dosyalar:
 *   /etc/resolv.conf  -> aktif DNS sunucusu (musl getaddrinfo icin!)
 *   /etc/hosts        -> 127.0.0.1 localhost
 *   /dev/null         -> EOF / yutucu
 *   /dev/urandom      -> net_rand32() entropi akisi
 */
#include "posix.h"
#include "alloc.h"
#include "afs.h"
#include "av.h"
#include "audio.h"
#include "clock.h"
#include "rtc.h"
#include "net.h"
#include "ipv4.h"
#include "percpu.h"
#include "serial.h"
#include <string.h>

/* ---- Dosya aciklama havuzu ---- */
static posix_file_t s_files[POSIX_MAX_FILES];
static spinlock_t   s_file_lock;

/* ---- Borular (pipe) ---- */
#define PPIPE_CAP  65536u
#define PPIPE_MASK (PPIPE_CAP - 1u)
typedef struct {
    int        used;
    spinlock_t lock;
    uint8_t   *buf;
    uint32_t   head;
    uint32_t   tail;
    uint32_t   count;
    int        readers;
    int        writers;
    waitq_t    rd_wq;
    waitq_t    wr_wq;
} ppipe_t;

static ppipe_t    s_pipes[POSIX_MAX_PIPES];
static spinlock_t s_pipe_tab_lock;

/* ---- Epoll ornekleri ---- */
typedef struct {
    int      used;
    int      fd;
    uint32_t events;
    uint64_t data;
} pepoll_ent_t;

typedef struct {
    int          used;
    spinlock_t   lock;
    pepoll_ent_t ents[POSIX_MAX_EPOLL_ENT];
} pepoll_t;

static pepoll_t   s_epolls[POSIX_MAX_EPOLLS];
static spinlock_t s_epoll_tab_lock;

/* ---- Eventfd (GLib GWakeup / WebKit RunLoop icin) ---- */
typedef struct {
    int        used;
    int        semaphore;
    spinlock_t lock;
    uint64_t   counter;
    waitq_t    rd_wq;
    waitq_t    wr_wq;
} pefd_t;

static pefd_t     s_efds[POSIX_MAX_EFDS];
static spinlock_t s_efd_tab_lock;

/* ---- Inotify ornekleri ---- */
typedef struct {
    int        used;
    spinlock_t lock;
    int32_t    next_wd;
} pinotify_t;

static pinotify_t s_inotifys[POSIX_MAX_INOTIFYS];
static spinlock_t s_inotify_tab_lock;

static char s_resolv_buf[128];
static const char s_hosts_buf[] = "127.0.0.1 localhost\n";

/* ---- OSS /dev/dsp & /dev/audio akis arayuzu ---- */
#define OSS_SNDCTL_DSP_RESET      0x00005000u
#define OSS_SNDCTL_DSP_SYNC       0x00005001u
#define OSS_SNDCTL_DSP_SPEED      0xC0045002u
#define OSS_SNDCTL_DSP_STEREO     0xC0045003u
#define OSS_SNDCTL_DSP_GETBLKSIZE 0xC0045004u
#define OSS_SNDCTL_DSP_SETFMT     0xC0045005u
#define OSS_SNDCTL_DSP_CHANNELS   0xC0045006u
#define OSS_SNDCTL_DSP_GETFMTS    0x8004500Bu
#define OSS_SNDCTL_DSP_GETOSPACE  0x8010500Cu
#define OSS_SNDCTL_DSP_GETODELAY  0x80045017u

#define OSS_AFMT_QUERY            0x00000000
#define OSS_AFMT_U8               0x00000008
#define OSS_AFMT_S16_LE           0x00000010

typedef struct {
    int fragments;
    int fragstotal;
    int fragsize;
    int bytes;
} oss_audio_buf_info_t;

typedef struct {
    int      used;
    int      mix_slot;
    uint32_t rate;
    int      channels;
    int      bits;
} pdsp_t;

static pdsp_t     s_dsp_slots[AUDIO_MIX_SLOTS];
static spinlock_t s_dsp_lock;

static int dsp_is_path(const char *path) {
    return path && (strcmp(path, "/dev/dsp") == 0 || strcmp(path, "/dev/audio") == 0);
}

static int dsp_is_file(const posix_file_t *f) {
    return f && f->kind == PFD_VFILE &&
           f->obj_id >= 0 && f->obj_id < AUDIO_MIX_SLOTS &&
           dsp_is_path(f->path);
}

static void dsp_close_obj(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= AUDIO_MIX_SLOTS) return;
    int was_used = 0;
    int mix_slot = -1;
    uint64_t fl = sched_irq_save();
    spin_lock(&s_dsp_lock);
    was_used = s_dsp_slots[slot_idx].used;
    mix_slot = s_dsp_slots[slot_idx].mix_slot;
    s_dsp_slots[slot_idx].used = 0;
    s_dsp_slots[slot_idx].mix_slot = -1;
    spin_unlock(&s_dsp_lock);
    sched_irq_restore(fl);
    if (was_used && mix_slot >= 0) audio_mix_close(mix_slot);
}

void posix_fd_init_subsys(void) {
    memset(s_files, 0, sizeof(s_files));
    memset(s_pipes, 0, sizeof(s_pipes));
    memset(s_epolls, 0, sizeof(s_epolls));
    memset(s_efds, 0, sizeof(s_efds));
    memset(s_inotifys, 0, sizeof(s_inotifys));
    memset(s_dsp_slots, 0, sizeof(s_dsp_slots));
    for (int i = 0; i < AUDIO_MIX_SLOTS; i++) s_dsp_slots[i].mix_slot = -1;
    spin_init(&s_file_lock);
    spin_init(&s_pipe_tab_lock);
    spin_init(&s_epoll_tab_lock);
    spin_init(&s_efd_tab_lock);
    spin_init(&s_inotify_tab_lock);
    spin_init(&s_dsp_lock);
}

posix_file_t *posix_file_alloc(int kind) {
    uint64_t fl = sched_irq_save();
    spin_lock(&s_file_lock);
    posix_file_t *f = 0;
    for (int i = 0; i < POSIX_MAX_FILES; i++) {
        if (s_files[i].kind == PFD_NONE) {
            memset(&s_files[i], 0, sizeof(s_files[i]));
            s_files[i].kind = kind;
            s_files[i].refs = 1;
            s_files[i].obj_id = -1;
            f = &s_files[i];
            break;
        }
    }
    spin_unlock(&s_file_lock);
    sched_irq_restore(fl);
    return f;
}

void posix_file_ref(posix_file_t *f) {
    if (!f) return;
    uint64_t fl = sched_irq_save();
    spin_lock(&s_file_lock);
    f->refs++;
    spin_unlock(&s_file_lock);
    sched_irq_restore(fl);
}

static void pipe_end_close(int id, int is_write) {
    if (id < 0 || id >= POSIX_MAX_PIPES) return;
    ppipe_t *pp = &s_pipes[id];
    sched_tid_t wakes[WAITQ_MAX * 2];
    int wn = 0;
    uint8_t *free_buf = 0;

    uint64_t fl = sched_irq_save();
    spin_lock(&pp->lock);
    if (is_write) { if (pp->writers > 0) pp->writers--; }
    else          { if (pp->readers > 0) pp->readers--; }
    int w;
    while ((w = waitq_pop(&pp->rd_wq)) >= 0 && wn < WAITQ_MAX * 2) wakes[wn++] = w;
    while ((w = waitq_pop(&pp->wr_wq)) >= 0 && wn < WAITQ_MAX * 2) wakes[wn++] = w;
    if (pp->readers == 0 && pp->writers == 0) {
        free_buf = pp->buf;
        pp->buf = 0;
        pp->used = 0;
    }
    spin_unlock(&pp->lock);
    sched_irq_restore(fl);

    for (int i = 0; i < wn; i++) sched_wake(wakes[i]);
    if (free_buf) kfree(free_buf);
}

void posix_file_unref(posix_file_t *f) {
    if (!f) return;
    int kind = PFD_NONE;
    int obj_id = -1;
    int is_dsp = 0;
    uint64_t fl = sched_irq_save();
    spin_lock(&s_file_lock);
    if (--f->refs <= 0) {
        is_dsp = dsp_is_file(f);
        kind = f->kind;
        obj_id = f->obj_id;
        f->kind = PFD_NONE;
        f->refs = 0;
    }
    spin_unlock(&s_file_lock);
    sched_irq_restore(fl);

    if (is_dsp) dsp_close_obj(obj_id);
    else if (kind == PFD_PIPE_R) pipe_end_close(obj_id, 0);
    else if (kind == PFD_PIPE_W) pipe_end_close(obj_id, 1);
    else if (kind == PFD_SOCK_INET || kind == PFD_SOCK_UNIX)
        posix_sock_close_obj(kind, obj_id);
    else if (kind == PFD_EPOLL && obj_id >= 0 && obj_id < POSIX_MAX_EPOLLS)
        s_epolls[obj_id].used = 0;
    else if (kind == PFD_SHM)
        posix_shm_unref(obj_id);
    else if (kind == PFD_GFX)
        posix_gfx_close_obj(obj_id);
    else if (kind == PFD_EVENTFD && obj_id >= 0 && obj_id < POSIX_MAX_EFDS)
        s_efds[obj_id].used = 0;
    else if (kind == PFD_INOTIFY && obj_id >= 0 && obj_id < POSIX_MAX_INOTIFYS)
        s_inotifys[obj_id].used = 0;
}

int posix_fd_install(posix_proc_t *p, posix_file_t *f, uint32_t fd_flags) {
    if (!p || !f) return -EINVAL;
    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    int fd = -EMFILE;
    for (int i = 0; i < POSIX_MAX_FDS; i++) {
        if (!p->fds[i].file) {
            p->fds[i].file = f;
            p->fds[i].fd_flags = fd_flags;
            fd = i;
            break;
        }
    }
    spin_unlock(&p->lock);
    sched_irq_restore(fl);
    return fd;
}

posix_file_t *posix_fd_get(posix_proc_t *p, int fd) {
    if (!p || fd < 0 || fd >= POSIX_MAX_FDS) return 0;
    return p->fds[fd].file;
}

void posix_fd_init_stdio(posix_proc_t *p) {
    for (int i = 0; i < 3; i++) {
        posix_file_t *f = posix_file_alloc(PFD_CONSOLE);
        if (f) {
            f->flags = (i == 0) ? O_RDONLY : O_WRONLY;
            p->fds[i].file = f;
            p->fds[i].fd_flags = 0;
        }
    }
}

void posix_fd_clone_table(posix_proc_t *dst, posix_proc_t *src) {
    uint64_t fl = sched_irq_save();
    spin_lock(&src->lock);
    for (int i = 0; i < POSIX_MAX_FDS; i++) {
        dst->fds[i].file = src->fds[i].file;
        dst->fds[i].fd_flags = src->fds[i].fd_flags;
        if (dst->fds[i].file) posix_file_ref(dst->fds[i].file);
    }
    spin_unlock(&src->lock);
    sched_irq_restore(fl);
}

void posix_fd_close_all(posix_proc_t *p, int cloexec_only) {
    posix_file_t *to_drop[POSIX_MAX_FDS];
    int dn = 0;
    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    for (int i = 0; i < POSIX_MAX_FDS; i++) {
        if (!p->fds[i].file) continue;
        if (cloexec_only && !(p->fds[i].fd_flags & FD_CLOEXEC)) continue;
        to_drop[dn++] = p->fds[i].file;
        p->fds[i].file = 0;
        p->fds[i].fd_flags = 0;
    }
    spin_unlock(&p->lock);
    sched_irq_restore(fl);
    for (int i = 0; i < dn; i++) posix_file_unref(to_drop[i]);
}

/* Yol normalizasyonu: goreli yolu dirfd veya cwd ile birlestir */
static void resolve_path_at(posix_proc_t *p, int dirfd, const char *in, char *out, size_t cap) {
    if (!in || !in[0]) { strncpy(out, "/", cap); out[cap - 1] = 0; return; }
    if (in[0] == '/' || (in[0] && in[1] == ':')) {
        strncpy(out, in, cap - 1);
        out[cap - 1] = 0;
        return;
    }
    const char *base = p ? p->cwd : "/";
    if (dirfd != AT_FDCWD && dirfd >= 0 && p) {
        posix_file_t *df = posix_fd_get(p, dirfd);
        if (df && df->path[0]) base = df->path;
    }
    size_t cl = strlen(base);
    size_t pos = 0;
    for (size_t i = 0; i < cl && pos + 1 < cap; i++) out[pos++] = base[i];
    if (pos > 0 && out[pos - 1] != '/' && pos + 1 < cap) out[pos++] = '/';
    for (size_t i = 0; in[i] && pos + 1 < cap; i++) out[pos++] = in[i];
    out[pos] = 0;
}

static void resolve_path(posix_proc_t *p, const char *in, char *out, size_t cap) {
    resolve_path_at(p, AT_FDCWD, in, out, cap);
}

/* Yol normalizasyonu: .. / . cozumler, C: onekini atar, / ile baslatir */
static void posix_canon_path(const char *in, char *out, size_t cap) {
    if (!out || cap < 2) { if (out && cap) out[0] = 0; return; }
    if (!in || !in[0]) { out[0] = '/'; out[1] = 0; return; }
    const char *s = in;
    if ((s[0] == 'C' || s[0] == 'c') && s[1] == ':') s += 2;
    char tmp[256];
    size_t len = 0;
    tmp[len++] = '/';
    while (*s) {
        while (*s == '/' || *s == '\\') s++;
        if (!*s) break;
        const char *seg = s;
        while (*s && *s != '/' && *s != '\\') s++;
        size_t sl = (size_t)(s - seg);
        if (sl == 1 && seg[0] == '.') continue;
        if (sl == 2 && seg[0] == '.' && seg[1] == '.') {
            if (len > 1) {
                len--;
                while (len > 1 && tmp[len - 1] != '/') len--;
            }
            continue;
        }
        if (len > 1 && len + 1 < sizeof(tmp)) tmp[len++] = '/';
        for (size_t i = 0; i < sl && len + 1 < sizeof(tmp); i++) tmp[len++] = seg[i];
    }
    if (len > 1 && tmp[len - 1] == '/') len--;
    tmp[len] = 0;
    strncpy(out, tmp, cap - 1);
    out[cap - 1] = 0;
}

static void cpath_join(char *dst, size_t cap, const char *prefix, const char *suffix) {
    if (!cap) return;
    size_t plen = strlen(prefix);
    size_t slen = strlen(suffix);
    if (plen >= cap) plen = cap - 1;
    memcpy(dst, prefix, plen);
    size_t rem = cap - 1 - plen;
    if (slen > rem) slen = rem;
    memcpy(dst + plen, suffix, slen);
    dst[plen + slen] = 0;
}

static int afs_path_exists(const char *cpath) {
    if (afs_find_handle(cpath)) return 1;
    char dirp[256];
    size_t n = strlen(cpath);
    if (n > 0 && cpath[n - 1] != '/' && n + 2 <= sizeof(dirp)) {
        memcpy(dirp, cpath, n);
        dirp[n] = '/';
        dirp[n + 1] = 0;
        if (afs_find_handle(dirp)) return 1;
    }
    return 0;
}

/* POSIX yolunu tutarli C:/ AFS yoluna cevir ("/tmp/a" -> "C:/tmp/a", "/dev/shm/x" -> "C:/dev_shm/x") */
void posix_to_afs_path(const char *posix_path, char *out, size_t cap) {
    if (!posix_path || !posix_path[0] || cap < 5) { if (cap) out[0] = 0; return; }
    if ((posix_path[0] == 'C' || posix_path[0] == 'c') && posix_path[1] == ':') {
        strncpy(out, posix_path, cap - 1);
        out[cap - 1] = 0;
        return;
    }
    char canon[256];
    posix_canon_path(posix_path, canon, sizeof(canon));
    if (strcmp(canon, "/dev/shm") == 0) {
        strncpy(out, "C:/dev_shm", cap - 1);
        out[cap - 1] = 0;
        return;
    }
    if (strncmp(canon, "/dev/shm/", 9) == 0) {
        const char *sub = canon + 9;
        size_t n = strlen(sub);
        if (n + 12 > cap) n = cap - 12;
        memcpy(out, "C:/dev_shm/", 11);
        memcpy(out + 11, sub, n);
        out[11 + n] = 0;
        return;
    }
    /* Belt-and-suspenders fallback for bundled Firefox XKB/X11 data when /usr/share entries are absent */
    static const char *const opt_fx_prefixes[] = {
        "/usr/share/xkeyboard-config-2",
        "/usr/share/X11/xkb",
        "/usr/share/X11/locale",
        "/usr/share/icu",
        "/usr/libexec/glycin-loaders",
        "/usr/share/glycin-loaders",
        "/usr/lib/gdk-pixbuf-2.0",
        "/usr/share/mime",
        "/usr/share/icons",
        "/usr/share/glib-2.0",
        "/usr/share/fontconfig",
        "/usr/share/fonts",
        "/etc/fonts",
    };
    for (size_t i = 0; i < sizeof(opt_fx_prefixes) / sizeof(opt_fx_prefixes[0]); i++) {
        const char *pref = opt_fx_prefixes[i];
        size_t plen = strlen(pref);
        if (strncmp(canon, pref, plen) == 0 && (canon[plen] == 0 || canon[plen] == '/')) {
            char sys_chk[256], fx_chk[256];
            cpath_join(sys_chk, sizeof(sys_chk), "C:", pref);
            cpath_join(fx_chk, sizeof(fx_chk), "C:/opt/firefox", pref);
            if (!afs_path_exists(sys_chk) && afs_path_exists(fx_chk)) {
                cpath_join(out, cap, "C:/opt/firefox", canon);
                return;
            }
            break;
        }
    }
    const char *p = canon;
    while (*p == '/') p++;
    out[0] = 'C'; out[1] = ':'; out[2] = '/';
    size_t n = strlen(p);
    if (n + 4 > cap) n = cap - 4;
    memcpy(out + 3, p, n);
    out[3 + n] = 0;
}

static void afs_norm_cpath(const char *path, char *out, size_t cap) {
    posix_to_afs_path(path, out, cap);
}

static void posix_ensure_runtime_dir(const char *path) {
    if (!path || !path[0]) return;
    char canon[192];
    posix_canon_path(path, canon, sizeof(canon));
    if (strcmp(canon, "/tmp") == 0 || strncmp(canon, "/tmp/", 5) == 0) {
        if (!afs_find_handle("C:/tmp/")) afs_ensure_dir("C:/tmp");
    } else if (strcmp(canon, "/run") == 0 || strcmp(canon, "/run/user") == 0 ||
               strcmp(canon, "/run/user/1000") == 0 || strncmp(canon, "/run/", 5) == 0) {
        if (!afs_find_handle("C:/run/user/1000/")) afs_ensure_dir("C:/run/user/1000");
    } else if (strcmp(canon, "/dev/shm") == 0 || strncmp(canon, "/dev/shm/", 9) == 0) {
        if (!afs_find_handle("C:/dev_shm/")) afs_ensure_dir("C:/dev_shm");
    }
}

static uint32_t afs_handle_size(void *h) {
    if (!h) return 0;
    asi_stat_t st;
    memset(&st, 0, sizeof(st));
    if (afs_stat_handle(h, &st) != 0) return 0;
    return st.size;
}

static void *afs_lookup_raw(const char *path) {
    char cpath[256];
    posix_to_afs_path(path, cpath, sizeof(cpath));
    void *h = afs_find_handle(cpath);
    if (h) return h;
    size_t cn = strlen(cpath);
    if (cn > 0 && cpath[cn - 1] != '/' && cn + 2 <= sizeof(cpath)) {
        cpath[cn] = '/';
        cpath[cn + 1] = 0;
        h = afs_find_handle(cpath);
        if (h) return h;
    }
    h = afs_find_handle(path);
    if (h) return h;
    const char *p = (path[0] == '/') ? path + 1 : path;
    return afs_find_handle(p);
}

static int afs_apply_symlink(void *lh, const char *link_canon, const asi_stat_t *lst,
                             const char *suffix, char *out, size_t cap) {
    char target[256];
    if (!lh || !lst || lst->size == 0 || lst->size >= sizeof(target)) return -ENOENT;
    uint32_t got = afs_read_handle(lh, target, lst->size);
    if (got != lst->size) return -EIO;
    target[got] = 0;

    char combined[512];
    if (target[0] == '/') {
        strncpy(combined, target, sizeof(combined) - 1);
        combined[sizeof(combined) - 1] = 0;
    } else {
        const char *slash = 0;
        for (const char *q = link_canon; *q; q++) {
            if (*q == '/') slash = q;
        }
        size_t plen = slash ? (size_t)(slash - link_canon) : 0;
        if (plen == 0) {
            combined[0] = '/';
            combined[1] = 0;
        } else {
            if (plen >= sizeof(combined) - 2) return -ENAMETOOLONG;
            memcpy(combined, link_canon, plen);
            combined[plen] = '/';
            combined[plen + 1] = 0;
        }
        size_t cl = strlen(combined);
        size_t tl = strlen(target);
        if (cl + tl >= sizeof(combined)) return -ENAMETOOLONG;
        memcpy(combined + cl, target, tl + 1);
    }

    if (suffix && suffix[0]) {
        size_t cl = strlen(combined);
        size_t sl = strlen(suffix);
        if (cl + sl + 2 >= sizeof(combined)) return -ENAMETOOLONG;
        if (cl > 0 && combined[cl - 1] != '/' && suffix[0] != '/')
            combined[cl++] = '/';
        memcpy(combined + cl, suffix, sl + 1);
    }
    posix_canon_path(combined, out, cap);
    return 0;
}

void *posix_afs_lookup(const char *posix_path, int follow_last,
                       char *resolved_out, size_t resolved_cap,
                       asi_stat_t *st_out, int *err_out) {
    if (err_out) *err_out = -ENOENT;
    if (!posix_path || !posix_path[0]) return 0;

    char cur[256];
    posix_canon_path(posix_path, cur, sizeof(cur));

    for (int hop = 0; hop < 16; hop++) {
        void *h = afs_lookup_raw(cur);
        if (h) {
            asi_stat_t ast;
            memset(&ast, 0, sizeof(ast));
            if (afs_stat_handle(h, &ast) == 0 && (ast.mode & AFS_MODE_SYMLINK)) {
                if (!follow_last) {
                    if (resolved_out && resolved_cap) {
                        strncpy(resolved_out, cur, resolved_cap - 1);
                        resolved_out[resolved_cap - 1] = 0;
                    }
                    if (st_out) *st_out = ast;
                    if (err_out) *err_out = 0;
                    return h;
                }
                char next[256];
                int rc = afs_apply_symlink(h, cur, &ast, 0, next, sizeof(next));
                if (rc != 0) {
                    if (err_out) *err_out = rc;
                    return 0;
                }
                memcpy(cur, next, sizeof(cur));
                continue;
            }
            if (resolved_out && resolved_cap) {
                strncpy(resolved_out, cur, resolved_cap - 1);
                resolved_out[resolved_cap - 1] = 0;
            }
            if (st_out) *st_out = ast;
            if (err_out) *err_out = 0;
            return h;
        }

        int expanded = 0;
        for (size_t i = 1; cur[i]; i++) {
            if (cur[i] != '/') continue;
            char pref[256];
            memcpy(pref, cur, i);
            pref[i] = 0;
            void *ph = afs_lookup_raw(pref);
            if (!ph) continue;
            asi_stat_t past;
            memset(&past, 0, sizeof(past));
            if (afs_stat_handle(ph, &past) == 0 && (past.mode & AFS_MODE_SYMLINK)) {
                char next[256];
                int rc = afs_apply_symlink(ph, pref, &past, cur + i + 1, next, sizeof(next));
                if (rc != 0) {
                    if (err_out) *err_out = rc;
                    return 0;
                }
                memcpy(cur, next, sizeof(cur));
                expanded = 1;
                break;
            }
        }
        if (!expanded) {
            if (resolved_out && resolved_cap) {
                strncpy(resolved_out, cur, resolved_cap - 1);
                resolved_out[resolved_cap - 1] = 0;
            }
            if (err_out) *err_out = -ENOENT;
            return 0;
        }
    }

    if (err_out) *err_out = -ELOOP;
    return 0;
}

static void *afs_lookup_path(const char *path) {
    return posix_afs_lookup(path, 1, 0, 0, 0, 0);
}

static void build_resolv_conf(void) {
    uint8_t *d = ipv4_config.dns_server;
    int n = 0;
    const char *pre = "nameserver ";
    while (*pre) s_resolv_buf[n++] = *pre++;
    for (int i = 0; i < 4; i++) {
        uint8_t v = d[i];
        char tmp[4]; int ti = 0;
        if (v == 0) tmp[ti++] = '0';
        else { while (v) { tmp[ti++] = (char)('0' + (v % 10)); v /= 10; } }
        while (ti--) s_resolv_buf[n++] = tmp[ti];
        if (i < 3) s_resolv_buf[n++] = '.';
    }
    s_resolv_buf[n++] = '\n';
    s_resolv_buf[n] = 0;
}

static int posix_ci_prefix(const char *path, const char *pref) {
    size_t i = 0;
    for (; pref[i]; i++) {
        char a = path[i];
        char b = pref[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return path[i] == 0 || path[i] == '/';
}

static int posix_path_is_sensitive(const char *resolved, char *canon_out, size_t cap) {
    posix_canon_path(resolved, canon_out, cap);
    if (posix_ci_prefix(canon_out, "/belgeler") ||
        posix_ci_prefix(canon_out, "/masaustu") ||
        posix_ci_prefix(canon_out, "/indirilenler")) {
        return 1;
    }
    return 0;
}

static const char s_meminfo_buf[] =
    "MemTotal:        4194304 kB\n"
    "MemFree:         3145728 kB\n"
    "MemAvailable:    3145728 kB\n"
    "Buffers:           65536 kB\n"
    "Cached:           262144 kB\n";

/* ---- openat / close ---- */
static int parse_proc_self_fd(posix_proc_t *p, const char *path) {
    const char *rest = 0;
    if (strncmp(path, "/proc/self/fd/", 14) == 0) {
        rest = path + 14;
    } else if (p && strncmp(path, "/proc/", 6) == 0) {
        const char *q = path + 6;
        uint32_t pid = 0;
        if (*q >= '0' && *q <= '9') {
            while (*q >= '0' && *q <= '9') { pid = pid * 10u + (uint32_t)(*q - '0'); q++; }
            if ((int)pid == p->pid && strncmp(q, "/fd/", 4) == 0) rest = q + 4;
        }
    }
    if (!rest || *rest < '0' || *rest > '9') return -1;
    int fd = 0;
    while (*rest >= '0' && *rest <= '9') {
        if (fd > 100000) return -1;
        fd = fd * 10 + (*rest - '0');
        rest++;
    }
    return (*rest == 0) ? fd : -1;
}

int64_t posix_sys_openat(posix_proc_t *p, int dirfd, uint64_t path_va, int flags, uint32_t mode) {
    (void)mode;
    char raw[192], path[192];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));

    if (p && !p->is_system && sec_strict_is_enabled()) {
        char canon[192];
        if (posix_path_is_sensitive(path, canon, sizeof(canon))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon) != 0)
                return -EACCES;
        }
    }

    uint32_t fd_flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;

    if (strcmp(path, "/dev/null") == 0) {
        posix_file_t *f = posix_file_alloc(PFD_DEVNULL);
        if (!f) return -ENFILE;
        f->flags = (uint32_t)flags;
        int fd = posix_fd_install(p, f, fd_flags);
        if (fd < 0) posix_file_unref(f);
        return fd;
    }
    if (strcmp(path, "/dev/urandom") == 0 || strcmp(path, "/dev/random") == 0) {
        posix_file_t *f = posix_file_alloc(PFD_URANDOM);
        if (!f) return -ENFILE;
        f->flags = (uint32_t)flags;
        int fd = posix_fd_install(p, f, fd_flags);
        if (fd < 0) posix_file_unref(f);
        return fd;
    }
    if (dsp_is_path(path)) {
        if (!audio_present()) return -ENODEV;
        posix_file_t *f = posix_file_alloc(PFD_VFILE);
        if (!f) return -ENFILE;

        int mix_slot = audio_mix_open(48000u, 2u, 16u);
        if (mix_slot < 0) {
            posix_file_unref(f);
            return -EBUSY;
        }

        int slot_idx = -1;
        uint64_t fl = sched_irq_save();
        spin_lock(&s_dsp_lock);
        for (int i = 0; i < AUDIO_MIX_SLOTS; i++) {
            if (!s_dsp_slots[i].used) {
                s_dsp_slots[i].used = 1;
                s_dsp_slots[i].mix_slot = mix_slot;
                s_dsp_slots[i].rate = 48000u;
                s_dsp_slots[i].channels = 2;
                s_dsp_slots[i].bits = 16;
                slot_idx = i;
                break;
            }
        }
        spin_unlock(&s_dsp_lock);
        sched_irq_restore(fl);

        if (slot_idx < 0) {
            audio_mix_close(mix_slot);
            posix_file_unref(f);
            return -EBUSY;
        }

        f->flags = (uint32_t)flags;
        f->obj_id = slot_idx;
        strncpy(f->path, path, sizeof(f->path) - 1);
        int fd = posix_fd_install(p, f, fd_flags);
        if (fd < 0) posix_file_unref(f);
        return fd;
    }
    if (strcmp(path, "/etc/resolv.conf") == 0) {
        build_resolv_conf();
        posix_file_t *f = posix_file_alloc(PFD_VFILE);
        if (!f) return -ENFILE;
        f->flags = (uint32_t)flags;
        f->vdata = s_resolv_buf;
        f->vlen  = (uint32_t)strlen(s_resolv_buf);
        strncpy(f->path, path, sizeof(f->path) - 1);
        int fd = posix_fd_install(p, f, fd_flags);
        if (fd < 0) posix_file_unref(f);
        return fd;
    }
    if (strcmp(path, "/etc/hosts") == 0) {
        posix_file_t *f = posix_file_alloc(PFD_VFILE);
        if (!f) return -ENFILE;
        f->flags = (uint32_t)flags;
        f->vdata = s_hosts_buf;
        f->vlen  = (uint32_t)(sizeof(s_hosts_buf) - 1);
        strncpy(f->path, path, sizeof(f->path) - 1);
        int fd = posix_fd_install(p, f, fd_flags);
        if (fd < 0) posix_file_unref(f);
        return fd;
    }
    if (strcmp(path, "/proc/meminfo") == 0) {
        posix_file_t *f = posix_file_alloc(PFD_VFILE);
        if (!f) return -ENFILE;
        f->flags = (uint32_t)flags;
        f->vdata = s_meminfo_buf;
        f->vlen  = (uint32_t)(sizeof(s_meminfo_buf) - 1);
        strncpy(f->path, path, sizeof(f->path) - 1);
        int fd = posix_fd_install(p, f, fd_flags);
        if (fd < 0) posix_file_unref(f);
        return fd;
    }
    {
        int pfd = parse_proc_self_fd(p, path);
        if (pfd >= 0) {
            posix_file_t *orig = posix_fd_get(p, pfd);
            if (!orig) return -ENOENT;
            int acc = flags & O_ACCMODE;
            if (orig->kind == PFD_SHM) {
                if (acc == O_WRONLY || acc == O_RDWR) {
                    if ((orig->flags & O_ACCMODE) == O_RDONLY) return -EACCES;
                    uint32_t seals = 0;
                    if (posix_shm_get_seals(orig->obj_id, &seals) == 0 && (seals & F_SEAL_WRITE))
                        return -EPERM;
                }
                posix_file_t *f = posix_file_alloc(PFD_SHM);
                if (!f) return -ENFILE;
                if (posix_shm_ref(orig->obj_id) != 0) { posix_file_unref(f); return -EBADF; }
                f->obj_id = orig->obj_id;
                f->flags = (uint32_t)flags;
                if (orig->path[0]) strncpy(f->path, orig->path, sizeof(f->path) - 1);
                int fd = posix_fd_install(p, f, fd_flags);
                if (fd < 0) posix_file_unref(f);
                return fd;
            }
            if (orig->kind == PFD_DEVNULL || orig->kind == PFD_URANDOM) {
                posix_file_t *f = posix_file_alloc(orig->kind);
                if (!f) return -ENFILE;
                f->flags = (uint32_t)flags;
                int fd = posix_fd_install(p, f, fd_flags);
                if (fd < 0) posix_file_unref(f);
                return fd;
            }
            if (orig->kind == PFD_AFS && orig->path[0]) {
                strncpy(path, orig->path, sizeof(path) - 1);
                path[sizeof(path) - 1] = 0;
            } else {
                posix_file_ref(orig);
                int fd = posix_fd_install(p, orig, fd_flags);
                if (fd < 0) posix_file_unref(orig);
                return fd;
            }
        }
    }

    posix_ensure_runtime_dir(path);

    char resolved[256];
    asi_stat_t ast;
    int lerr = 0;
    void *h_nf = posix_afs_lookup(path, 0, resolved, sizeof(resolved), &ast, &lerr);
    if (lerr == -ELOOP) return -ELOOP;
    if (h_nf && (flags & O_CREAT) && (flags & O_EXCL)) {
        return -EEXIST;
    }
    if (h_nf && (ast.mode & AFS_MODE_SYMLINK) && (flags & O_NOFOLLOW)) {
        return -ELOOP;
    }

    void *h = (h_nf && !(ast.mode & AFS_MODE_SYMLINK))
              ? h_nf
              : posix_afs_lookup(path, 1, resolved, sizeof(resolved), &ast, &lerr);
    if (lerr == -ELOOP) return -ELOOP;
    if (h) {
        int acc = flags & O_ACCMODE;
        if (acc == O_WRONLY || acc == O_RDWR || (flags & O_TRUNC)) {
            if (ast.mode & AFS_MODE_PROTECTED)
                return -EPERM;
        }
    }
    if (!h && (flags & O_CREAT)) {
        char cpath[256];
        afs_norm_cpath(resolved[0] ? resolved : path, cpath, sizeof(cpath));
        h = afs_create_handle(cpath);
        if (h) {
            afs_write_handle(h, "", 0);
            memset(&ast, 0, sizeof(ast));
            afs_stat_handle(h, &ast);
        }
    }
    if (!h) return -ENOENT;
    if ((flags & O_TRUNC) && ((flags & O_ACCMODE) != O_RDONLY)) {
        afs_write_handle(h, "", 0);
    }

    posix_file_t *f = posix_file_alloc(PFD_AFS);
    if (!f) return -ENFILE;
    f->is_dir = ast.is_dir ? 1 : 0;
    f->flags = (uint32_t)flags;
    f->afs_handle = h;
    f->offset = (flags & O_APPEND) ? afs_handle_size(h) : 0;
    strncpy(f->path, resolved[0] ? resolved : path, sizeof(f->path) - 1);

    int fd = posix_fd_install(p, f, fd_flags);
    if (fd < 0) posix_file_unref(f);
    return fd;
}

int64_t posix_sys_close(posix_proc_t *p, int fd) {
    if (!p || fd < 0 || fd >= POSIX_MAX_FDS) return -EBADF;
    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    posix_file_t *f = p->fds[fd].file;
    if (!f) { spin_unlock(&p->lock); sched_irq_restore(fl); return -EBADF; }
    p->fds[fd].file = 0;
    p->fds[fd].fd_flags = 0;
    spin_unlock(&p->lock);
    sched_irq_restore(fl);
    posix_file_unref(f);
    return 0;
}

int64_t posix_sys_fsync(posix_proc_t *p, int fd) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (f->kind == PFD_AFS && afs_flush() != 0) return -EIO;
    return 0;
}

/* ---- Pipe okuma / yazma ---- */
static int64_t pipe_do_read(posix_file_t *f, uint8_t *dst, uint64_t len) {
    int id = f->obj_id;
    if (id < 0 || id >= POSIX_MAX_PIPES) return -EIO;
    ppipe_t *pp = &s_pipes[id];

    for (;;) {
        uint64_t fl = sched_irq_save();
        spin_lock(&pp->lock);
        if (pp->count > 0) {
            uint64_t take = (len < pp->count) ? len : pp->count;
            uint32_t pos = pp->head & PPIPE_MASK;
            uint32_t first = PPIPE_CAP - pos;
            if (first > (uint32_t)take) first = (uint32_t)take;
            memcpy(dst, pp->buf + pos, first);
            if (take > first) memcpy(dst + first, pp->buf, (size_t)(take - first));
            pp->head = (pp->head + (uint32_t)take) & PPIPE_MASK;
            pp->count -= (uint32_t)take;
            int w = waitq_pop(&pp->wr_wq);
            spin_unlock(&pp->lock);
            if (w >= 0) sched_wake(w);
            sched_irq_restore(fl);
            return (int64_t)take;
        }
        if (pp->writers == 0) {
            spin_unlock(&pp->lock);
            sched_irq_restore(fl);
            return 0;  /* EOF */
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock(&pp->lock);
            sched_irq_restore(fl);
            return -EAGAIN;
        }
        waitq_add(&pp->rd_wq, sched_current());
        sched_prepare_block();
        spin_unlock(&pp->lock);
        sched_commit_block();
        sched_irq_restore(fl);
    }
}

static int64_t pipe_do_write(posix_file_t *f, const uint8_t *src, uint64_t len) {
    int id = f->obj_id;
    if (id < 0 || id >= POSIX_MAX_PIPES) return -EIO;
    ppipe_t *pp = &s_pipes[id];
    uint64_t done = 0;

    while (done < len) {
        uint64_t fl = sched_irq_save();
        spin_lock(&pp->lock);
        if (pp->readers == 0) {
            spin_unlock(&pp->lock);
            sched_irq_restore(fl);
            return done ? (int64_t)done : -EPIPE;
        }
        uint32_t space = PPIPE_CAP - pp->count;
        if (space > 0) {
            uint64_t chunk = len - done;
            if (chunk > space) chunk = space;
            uint32_t pos = pp->tail & PPIPE_MASK;
            uint32_t first = PPIPE_CAP - pos;
            if (first > (uint32_t)chunk) first = (uint32_t)chunk;
            memcpy(pp->buf + pos, src + done, first);
            if (chunk > first) memcpy(pp->buf, src + done + first, (size_t)(chunk - first));
            pp->tail = (pp->tail + (uint32_t)chunk) & PPIPE_MASK;
            pp->count += (uint32_t)chunk;
            done += chunk;
            int w = waitq_pop(&pp->rd_wq);
            spin_unlock(&pp->lock);
            if (w >= 0) sched_wake(w);
            sched_irq_restore(fl);
            if (f->flags & O_NONBLOCK) break;
            continue;
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock(&pp->lock);
            sched_irq_restore(fl);
            return done ? (int64_t)done : -EAGAIN;
        }
        waitq_add(&pp->wr_wq, sched_current());
        sched_prepare_block();
        spin_unlock(&pp->lock);
        sched_commit_block();
        sched_irq_restore(fl);
    }
    return (int64_t)done;
}

/* ---- read / write / readv / writev ---- */
static int64_t file_read_kbuf(posix_file_t *f, uint8_t *kbuf, uint64_t len) {
    if (len == 0) return 0;
    switch (f->kind) {
    case PFD_DEVNULL: return 0;
    case PFD_CONSOLE: return 0;
    case PFD_URANDOM:
        for (uint64_t i = 0; i < len; i += 4) {
            uint32_t r = net_rand32();
            uint64_t c = (len - i < 4) ? (len - i) : 4;
            memcpy(kbuf + i, &r, (size_t)c);
        }
        return (int64_t)len;
    case PFD_VFILE:
        if (!f->vdata || f->offset >= f->vlen) return 0;
        {
            uint64_t avail = f->vlen - f->offset;
            if (avail > len) avail = len;
            memcpy(kbuf, f->vdata + f->offset, (size_t)avail);
            f->offset += avail;
            return (int64_t)avail;
        }
    case PFD_AFS: {
        int n = afs_read_at(f->afs_handle, kbuf, (uint32_t)len, (uint32_t)f->offset);
        if (n > 0) f->offset += (uint64_t)n;
        return n < 0 ? -EIO : (int64_t)n;
    }
    case PFD_PIPE_R:
        return pipe_do_read(f, kbuf, len);
    case PFD_SOCK_INET:
    case PFD_SOCK_UNIX:
        return posix_sock_read(f, kbuf, len, 0);
    case PFD_GFX:
        return posix_gfx_read_events(f->obj_id, kbuf, len, (f->flags & O_NONBLOCK) ? 1 : 0);
    case PFD_SHM: {
        uint64_t sz = posix_shm_size(f->obj_id);
        if (f->offset >= sz) return 0;
        uint64_t avail = sz - f->offset;
        if (avail > len) avail = len;
        uint64_t done = 0;
        while (done < avail) {
            uint64_t pos = f->offset + done;
            uint64_t pa = posix_shm_frame(f->obj_id, pos >> 12);
            if (!pa) break;
            uint64_t off = pos & 0xFFFull;
            uint64_t ch = 0x1000ull - off;
            if (ch > avail - done) ch = avail - done;
            memcpy(kbuf + done, (const void *)(uintptr_t)(pa + off), (size_t)ch);
            done += ch;
        }
        f->offset += done;
        return (int64_t)done;
    }
    case PFD_EVENTFD: {
        if (len < 8) return -EINVAL;
        int id = f->obj_id;
        if (id < 0 || id >= POSIX_MAX_EFDS || !s_efds[id].used) return -EBADF;
        pefd_t *ef = &s_efds[id];
        for (;;) {
            uint64_t fl = sched_irq_save();
            spin_lock(&ef->lock);
            if (ef->counter > 0) {
                uint64_t val = ef->semaphore ? 1ull : ef->counter;
                ef->counter -= val;
                int w = waitq_pop(&ef->wr_wq);
                spin_unlock(&ef->lock);
                if (w >= 0) sched_wake(w);
                sched_irq_restore(fl);
                memcpy(kbuf, &val, 8);
                return 8;
            }
            if (f->flags & O_NONBLOCK) {
                spin_unlock(&ef->lock);
                sched_irq_restore(fl);
                return -EAGAIN;
            }
            waitq_add(&ef->rd_wq, sched_current());
            sched_prepare_block();
            spin_unlock(&ef->lock);
            sched_commit_block();
            sched_irq_restore(fl);
        }
    }
    case PFD_INOTIFY:
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        sched_sleep_ms(50);
        return -EINTR;
    default:
        return -EBADF;
    }
}

static int64_t dsp_do_write(posix_file_t *f, const uint8_t *src, uint64_t len) {
    if (!dsp_is_file(f)) return -EBADF;
    int slot_idx = f->obj_id;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_dsp_lock);
    int used = s_dsp_slots[slot_idx].used;
    int mix_slot = s_dsp_slots[slot_idx].mix_slot;
    spin_unlock(&s_dsp_lock);
    sched_irq_restore(fl);
    if (!used || mix_slot < 0) return -EBADF;

    uint64_t done = 0;
    while (done < len) {
        uint64_t rem = len - done;
        uint32_t chunk = (rem > AUDIO_MIX_RING_BYTES) ? AUDIO_MIX_RING_BYTES : (uint32_t)rem;
        int wr = audio_mix_write(mix_slot, src + done, chunk);
        if (wr < 0) return done ? (int64_t)done : -EIO;
        if (wr > 0) {
            done += (uint64_t)wr;
            continue;
        }
        if (f->flags & O_NONBLOCK)
            return done ? (int64_t)done : -EAGAIN;
        audio_service();
        sched_sleep_ms(2);
        fl = sched_irq_save();
        spin_lock(&s_dsp_lock);
        used = s_dsp_slots[slot_idx].used;
        spin_unlock(&s_dsp_lock);
        sched_irq_restore(fl);
        if (!used) break;
    }
    return (int64_t)done;
}

static int64_t file_write_kbuf(posix_file_t *f, const uint8_t *kbuf, uint64_t len) {
    if (len == 0) return 0;
    switch (f->kind) {
    case PFD_DEVNULL: return (int64_t)len;
    case PFD_VFILE:
        if (dsp_is_file(f)) return dsp_do_write(f, kbuf, len);
        return -EBADF;
    case PFD_CONSOLE:
        for (uint64_t i = 0; i < len; i++) serial_putc((char)kbuf[i]);
        return (int64_t)len;
    case PFD_AFS: {
        if (f->flags & O_APPEND) f->offset = afs_handle_size(f->afs_handle);
        if (f->offset > 0xFFFFFFFFull || len > 0xFFFFFFFFull ||
            f->offset + len > 0xFFFFFFFFull)
            return -ENOSPC;
        if (afs_write_at(f->afs_handle, kbuf, (uint32_t)len, (uint32_t)f->offset) != 0)
            return -EIO;
        f->offset += len;
        return (int64_t)len;
    }
    case PFD_PIPE_W:
        return pipe_do_write(f, kbuf, len);
    case PFD_SOCK_INET:
    case PFD_SOCK_UNIX:
        return posix_sock_write(f, kbuf, len, 0);
    case PFD_SHM: {
        if ((f->flags & O_ACCMODE) == O_RDONLY)
            return -EBADF;
        uint32_t seals = 0;
        if (posix_shm_get_seals(f->obj_id, &seals) == 0 && (seals & F_SEAL_WRITE))
            return -EPERM;
        uint64_t end = f->offset + len;
        if (end > posix_shm_size(f->obj_id)) {
            int rc = posix_shm_resize(f->obj_id, end);
            if (rc < 0) return rc;
        }
        uint64_t done = 0;
        while (done < len) {
            uint64_t pos = f->offset + done;
            uint64_t pa = posix_shm_frame(f->obj_id, pos >> 12);
            if (!pa) break;
            uint64_t off = pos & 0xFFFull;
            uint64_t ch = 0x1000ull - off;
            if (ch > len - done) ch = len - done;
            memcpy((void *)(uintptr_t)(pa + off), kbuf + done, (size_t)ch);
            done += ch;
        }
        f->offset += done;
        return (int64_t)done;
    }
    case PFD_EVENTFD: {
        if (len < 8) return -EINVAL;
        int id = f->obj_id;
        if (id < 0 || id >= POSIX_MAX_EFDS || !s_efds[id].used) return -EBADF;
        uint64_t add = 0;
        memcpy(&add, kbuf, 8);
        if (add == ~0ull) return -EINVAL;
        pefd_t *ef = &s_efds[id];
        for (;;) {
            uint64_t fl = sched_irq_save();
            spin_lock(&ef->lock);
            if (ef->counter <= (~0ull - 1ull) - add) {
                ef->counter += add;
                int w = waitq_pop(&ef->rd_wq);
                spin_unlock(&ef->lock);
                if (w >= 0) sched_wake(w);
                sched_irq_restore(fl);
                return 8;
            }
            if (f->flags & O_NONBLOCK) {
                spin_unlock(&ef->lock);
                sched_irq_restore(fl);
                return -EAGAIN;
            }
            waitq_add(&ef->wr_wq, sched_current());
            sched_prepare_block();
            spin_unlock(&ef->lock);
            sched_commit_block();
            sched_irq_restore(fl);
        }
    }
    default:
        return -EBADF;
    }
}

static inline int fd_read_may_sleep(posix_file_t *f) {
    return f->kind == PFD_PIPE_R || f->kind == PFD_SOCK_INET ||
           f->kind == PFD_SOCK_UNIX || f->kind == PFD_GFX ||
           f->kind == PFD_EVENTFD || f->kind == PFD_INOTIFY ||
           dsp_is_file(f);
}

int64_t posix_sys_read(posix_proc_t *p, int fd, uint64_t buf_va, uint64_t len) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (len == 0) return 0;
    if (len > (1024ull * 1024ull)) len = 1024ull * 1024ull;
    if (f->kind == PFD_SOCK_INET && len > 65536ull) len = 65536ull;
    else if (f->kind == PFD_SOCK_UNIX && len > 131072ull) len = 131072ull;
    else if (f->kind == PFD_PIPE_R && len > PPIPE_CAP) len = PPIPE_CAP;
    if (!posix_uprobe(buf_va, len, 1)) return -EFAULT;

    uint8_t sbuf[1024];
    uint8_t *kbuf = (len <= sizeof(sbuf)) ? sbuf : (uint8_t *)kmalloc((size_t)len);
    if (!kbuf) return -ENOMEM;
    int64_t n = file_read_kbuf(f, kbuf, len);
    if (n > 0) {
        if (fd_read_may_sleep(f)) posix_ucopy_out(buf_va, kbuf, (uint64_t)n);
        else memcpy((void *)(uintptr_t)buf_va, kbuf, (size_t)n);
    }
    if (kbuf != sbuf) kfree(kbuf);
    return n;
}

int64_t posix_sys_write(posix_proc_t *p, int fd, uint64_t buf_va, uint64_t len) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (len == 0) return 0;
    if (len > (1024ull * 1024ull)) len = 1024ull * 1024ull;
    if (!posix_uprobe(buf_va, len, 0)) return -EFAULT;

    uint8_t sbuf[1024];
    uint8_t *kbuf = (len <= sizeof(sbuf)) ? sbuf : (uint8_t *)kmalloc((size_t)len);
    if (!kbuf) return -ENOMEM;
    memcpy(kbuf, (const void *)(uintptr_t)buf_va, (size_t)len);
    int64_t n = file_write_kbuf(f, kbuf, len);
    if (kbuf != sbuf) kfree(kbuf);
    return n;
}

static int file_is_nonseekable(posix_file_t *f) {
    return dsp_is_file(f) ||
           f->kind == PFD_PIPE_R || f->kind == PFD_PIPE_W ||
           f->kind == PFD_SOCK_INET || f->kind == PFD_SOCK_UNIX ||
           f->kind == PFD_CONSOLE || f->kind == PFD_EPOLL ||
           f->kind == PFD_EVENTFD || f->kind == PFD_GFX ||
           f->kind == PFD_INOTIFY;
}

int64_t posix_sys_pread64(posix_proc_t *p, int fd, uint64_t buf_va, uint64_t len, int64_t off) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (file_is_nonseekable(f)) return -ESPIPE;
    if (off < 0) return -EINVAL;
    if (len == 0) return 0;
    if (len > (1024ull * 1024ull)) len = 1024ull * 1024ull;
    if (!posix_uprobe(buf_va, len, 1)) return -EFAULT;

    uint8_t sbuf[1024];
    uint8_t *kbuf = (len <= sizeof(sbuf)) ? sbuf : (uint8_t *)kmalloc((size_t)len);
    if (!kbuf) return -ENOMEM;
    int64_t n = -EBADF;
    uint64_t uoff = (uint64_t)off;

    switch (f->kind) {
    case PFD_DEVNULL:
        n = 0;
        break;
    case PFD_URANDOM:
        n = file_read_kbuf(f, kbuf, len);
        break;
    case PFD_VFILE:
        if (!f->vdata || uoff >= f->vlen) {
            n = 0;
        } else {
            uint64_t avail = f->vlen - uoff;
            if (avail > len) avail = len;
            memcpy(kbuf, f->vdata + uoff, (size_t)avail);
            n = (int64_t)avail;
        }
        break;
    case PFD_AFS:
        if (!f->afs_handle) {
            n = -EBADF;
        } else if (uoff > 0xFFFFFFFFull) {
            n = 0;
        } else {
            int r = afs_read_at(f->afs_handle, kbuf, (uint32_t)len, (uint32_t)uoff);
            n = r < 0 ? -EIO : (int64_t)r;
        }
        break;
    case PFD_SHM: {
        uint64_t sz = posix_shm_size(f->obj_id);
        if (uoff >= sz) {
            n = 0;
        } else {
            uint64_t avail = sz - uoff;
            if (avail > len) avail = len;
            uint64_t done = 0;
            while (done < avail) {
                uint64_t pos = uoff + done;
                uint64_t pa = posix_shm_frame(f->obj_id, pos >> 12);
                if (!pa) break;
                uint64_t poff = pos & 0xFFFull;
                uint64_t ch = 0x1000ull - poff;
                if (ch > avail - done) ch = avail - done;
                memcpy(kbuf + done, (const void *)(uintptr_t)(pa + poff), (size_t)ch);
                done += ch;
            }
            n = (int64_t)done;
        }
        break;
    }
    default:
        n = -ESPIPE;
        break;
    }

    if (n > 0) memcpy((void *)(uintptr_t)buf_va, kbuf, (size_t)n);
    if (kbuf != sbuf) kfree(kbuf);
    return n;
}

int64_t posix_sys_pwrite64(posix_proc_t *p, int fd, uint64_t buf_va, uint64_t len, int64_t off) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (file_is_nonseekable(f)) return -ESPIPE;
    if (off < 0) return -EINVAL;
    if (len == 0) return 0;
    if (len > (1024ull * 1024ull)) len = 1024ull * 1024ull;
    if (!posix_uprobe(buf_va, len, 0)) return -EFAULT;

    uint8_t sbuf[1024];
    uint8_t *kbuf = (len <= sizeof(sbuf)) ? sbuf : (uint8_t *)kmalloc((size_t)len);
    if (!kbuf) return -ENOMEM;
    memcpy(kbuf, (const void *)(uintptr_t)buf_va, (size_t)len);
    int64_t n = -EBADF;
    uint64_t uoff = (uint64_t)off;

    switch (f->kind) {
    case PFD_DEVNULL:
        n = (int64_t)len;
        break;
    case PFD_VFILE:
        n = -EBADF;
        break;
    case PFD_AFS:
        if (!f->afs_handle) {
            n = -EBADF;
        } else if (uoff > 0xFFFFFFFFull || len > 0xFFFFFFFFull || uoff + len > 0xFFFFFFFFull) {
            n = -ENOSPC;
        } else if (afs_write_at(f->afs_handle, kbuf, (uint32_t)len, (uint32_t)uoff) != 0) {
            n = -EIO;
        } else {
            n = (int64_t)len;
        }
        break;
    case PFD_SHM: {
        if ((f->flags & O_ACCMODE) == O_RDONLY) {
            n = -EBADF;
            break;
        }
        uint32_t seals = 0;
        if (posix_shm_get_seals(f->obj_id, &seals) == 0 && (seals & F_SEAL_WRITE)) {
            n = -EPERM;
            break;
        }
        uint64_t end = uoff + len;
        if (end > posix_shm_size(f->obj_id)) {
            int rc = posix_shm_resize(f->obj_id, end);
            if (rc < 0) { n = rc; break; }
        }
        uint64_t done = 0;
        while (done < len) {
            uint64_t pos = uoff + done;
            uint64_t pa = posix_shm_frame(f->obj_id, pos >> 12);
            if (!pa) break;
            uint64_t poff = pos & 0xFFFull;
            uint64_t ch = 0x1000ull - poff;
            if (ch > len - done) ch = len - done;
            memcpy((void *)(uintptr_t)(pa + poff), kbuf + done, (size_t)ch);
            done += ch;
        }
        n = (int64_t)done;
        break;
    }
    default:
        n = -ESPIPE;
        break;
    }

    if (kbuf != sbuf) kfree(kbuf);
    return n;
}

int64_t posix_sys_readv(posix_proc_t *p, int fd, uint64_t iov_va, int iovcnt) {
    if (iovcnt <= 0 || iovcnt > 64) return -EINVAL;
    int64_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        posix_iovec_t iov;
        if (posix_ucopy_in(&iov, iov_va + (uint64_t)i * sizeof(iov), sizeof(iov)) < 0)
            return total ? total : -EFAULT;
        if (iov.iov_len == 0) continue;
        int64_t n = posix_sys_read(p, fd, (uint64_t)(uintptr_t)iov.iov_base, iov.iov_len);
        if (n < 0) return total ? total : n;
        total += n;
        if ((uint64_t)n < iov.iov_len) break;
    }
    return total;
}

int64_t posix_sys_writev(posix_proc_t *p, int fd, uint64_t iov_va, int iovcnt) {
    if (iovcnt <= 0 || iovcnt > 64) return -EINVAL;
    int64_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        posix_iovec_t iov;
        if (posix_ucopy_in(&iov, iov_va + (uint64_t)i * sizeof(iov), sizeof(iov)) < 0)
            return total ? total : -EFAULT;
        if (iov.iov_len == 0) continue;
        int64_t n = posix_sys_write(p, fd, (uint64_t)(uintptr_t)iov.iov_base, iov.iov_len);
        if (n < 0) return total ? total : n;
        total += n;
        if ((uint64_t)n < iov.iov_len) break;
    }
    return total;
}

int64_t posix_sys_preadv(posix_proc_t *p, int fd, uint64_t iov_va, int iovcnt, int64_t off) {
    if (off < 0) return -EINVAL;
    if (iovcnt <= 0 || iovcnt > 64) return -EINVAL;
    int64_t total = 0;
    int64_t cur = off;
    for (int i = 0; i < iovcnt; i++) {
        posix_iovec_t iov;
        if (posix_ucopy_in(&iov, iov_va + (uint64_t)i * sizeof(iov), sizeof(iov)) < 0)
            return total ? total : -EFAULT;
        if (iov.iov_len == 0) continue;
        int64_t n = posix_sys_pread64(p, fd, (uint64_t)(uintptr_t)iov.iov_base, iov.iov_len, cur);
        if (n < 0) return total ? total : n;
        total += n;
        cur += n;
        if ((uint64_t)n < iov.iov_len) break;
    }
    return total;
}

int64_t posix_sys_pwritev(posix_proc_t *p, int fd, uint64_t iov_va, int iovcnt, int64_t off) {
    if (off < 0) return -EINVAL;
    if (iovcnt <= 0 || iovcnt > 64) return -EINVAL;
    int64_t total = 0;
    int64_t cur = off;
    for (int i = 0; i < iovcnt; i++) {
        posix_iovec_t iov;
        if (posix_ucopy_in(&iov, iov_va + (uint64_t)i * sizeof(iov), sizeof(iov)) < 0)
            return total ? total : -EFAULT;
        if (iov.iov_len == 0) continue;
        int64_t n = posix_sys_pwrite64(p, fd, (uint64_t)(uintptr_t)iov.iov_base, iov.iov_len, cur);
        if (n < 0) return total ? total : n;
        total += n;
        cur += n;
        if ((uint64_t)n < iov.iov_len) break;
    }
    return total;
}

int64_t posix_sys_sendfile(posix_proc_t *p, int out_fd, int in_fd, uint64_t off_va, uint64_t count) {
    posix_file_t *in_f = posix_fd_get(p, in_fd);
    posix_file_t *out_f = posix_fd_get(p, out_fd);
    if (!in_f || !out_f) return -EBADF;
    if (count == 0) return 0;
    int64_t off = 0;
    if (off_va) {
        if (posix_ucopy_in(&off, off_va, sizeof(off)) < 0) return -EFAULT;
        if (off < 0) return -EINVAL;
    }
    uint8_t *kbuf = (uint8_t *)kmalloc(65536u);
    if (!kbuf) return -ENOMEM;
    uint64_t done = 0;
    int64_t res = 0;
    while (done < count) {
        uint64_t ch = count - done;
        if (ch > 65536ull) ch = 65536ull;
        int64_t nr;
        if (off_va) {
            if (in_f->kind == PFD_AFS && in_f->afs_handle) {
                if ((uint64_t)off > 0xFFFFFFFFull) { nr = 0; }
                else {
                    int r = afs_read_at(in_f->afs_handle, kbuf, (uint32_t)ch, (uint32_t)off);
                    nr = r < 0 ? -EIO : (int64_t)r;
                }
            } else if (in_f->kind == PFD_SHM) {
                uint64_t sz = posix_shm_size(in_f->obj_id);
                if ((uint64_t)off >= sz) nr = 0;
                else {
                    uint64_t avail = sz - (uint64_t)off;
                    if (avail > ch) avail = ch;
                    uint64_t d = 0;
                    while (d < avail) {
                        uint64_t pos = (uint64_t)off + d;
                        uint64_t pa = posix_shm_frame(in_f->obj_id, pos >> 12);
                        if (!pa) break;
                        uint64_t poff = pos & 0xFFFull;
                        uint64_t c2 = 0x1000ull - poff;
                        if (c2 > avail - d) c2 = avail - d;
                        memcpy(kbuf + d, (const void *)(uintptr_t)(pa + poff), (size_t)c2);
                        d += c2;
                    }
                    nr = (int64_t)d;
                }
            } else {
                nr = file_read_kbuf(in_f, kbuf, ch);
            }
        } else {
            nr = file_read_kbuf(in_f, kbuf, ch);
        }
        if (nr < 0) { res = done ? (int64_t)done : nr; break; }
        if (nr == 0) break;
        int64_t nw = file_write_kbuf(out_f, kbuf, (uint64_t)nr);
        if (nw < 0) { res = done ? (int64_t)done : nw; break; }
        done += (uint64_t)nw;
        if (off_va) off += nw;
        if (nw < nr) break;
    }
    kfree(kbuf);
    if (off_va && done > 0) {
        if (posix_ucopy_out(off_va, &off, sizeof(off)) < 0) return -EFAULT;
    }
    return res < 0 ? res : (int64_t)done;
}

/* ---- lseek / stat / fstat ---- */
int64_t posix_sys_lseek(posix_proc_t *p, int fd, int64_t off, int whence) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (dsp_is_file(f) || f->kind == PFD_PIPE_R || f->kind == PFD_PIPE_W ||
        f->kind == PFD_SOCK_INET || f->kind == PFD_SOCK_UNIX)
        return -ESPIPE;

    int64_t base = 0;
    int64_t sz = 0;
    if (f->kind == PFD_AFS && f->afs_handle) sz = (int64_t)afs_handle_size(f->afs_handle);
    else if (f->kind == PFD_VFILE) sz = (int64_t)f->vlen;
    else if (f->kind == PFD_SHM) sz = (int64_t)posix_shm_size(f->obj_id);

    if (whence == SEEK_SET) base = 0;
    else if (whence == SEEK_CUR) base = (int64_t)f->offset;
    else if (whence == SEEK_END) base = sz;
    else return -EINVAL;

    int64_t npos = base + off;
    if (npos < 0) return -EINVAL;
    f->offset = (uint64_t)npos;
    return npos;
}

static void fill_stat_for_file(posix_file_t *f, posix_stat_t *st) {
    memset(st, 0, sizeof(*st));
    st->st_dev = 1;
    st->st_ino = (uint64_t)(uintptr_t)f;
    st->st_nlink = 1;
    st->st_blksize = 4096;
    if (f->kind == PFD_CONSOLE || f->kind == PFD_DEVNULL ||
        f->kind == PFD_URANDOM || dsp_is_file(f)) {
        st->st_mode = S_IFCHR | 0666u;
    } else if (f->kind == PFD_PIPE_R || f->kind == PFD_PIPE_W) {
        st->st_mode = S_IFIFO | 0600u;
    } else if (f->kind == PFD_SOCK_INET || f->kind == PFD_SOCK_UNIX) {
        st->st_mode = S_IFSOCK | 0777u;
    } else if (f->kind == PFD_VFILE) {
        st->st_mode = S_IFREG | 0444u;
        st->st_size = f->vlen;
    } else if (f->kind == PFD_SHM || f->kind == PFD_GFX) {
        st->st_mode = S_IFREG | 0666u;
        int sid = (f->kind == PFD_GFX) ? posix_gfx_shm_id(f->obj_id) : f->obj_id;
        st->st_size = (int64_t)posix_shm_size(sid);
    } else if (f->kind == PFD_AFS && f->afs_handle) {
        st->st_ino = (uint64_t)(uintptr_t)f->afs_handle;
        asi_stat_t ast;
        memset(&ast, 0, sizeof(ast));
        if (afs_stat_handle(f->afs_handle, &ast) == 0) {
            uint32_t perm = (ast.mode & 07777u) ? (ast.mode & 07777u) : (ast.is_dir ? 0755u : 0644u);
            st->st_mode = (ast.is_dir ? S_IFDIR : S_IFREG) | perm;
            st->st_uid  = ast.uid;
            st->st_gid  = ast.gid;
            st->st_size = (int64_t)ast.size;
        } else {
            st->st_mode = f->is_dir ? (S_IFDIR | 0755u) : (S_IFREG | 0644u);
            st->st_size = (int64_t)afs_handle_size(f->afs_handle);
        }
    } else {
        st->st_mode = S_IFREG | 0644u;
    }
    st->st_blocks = (st->st_size + 511) / 512;
}

int64_t posix_sys_fstat(posix_proc_t *p, int fd, uint64_t st_va) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    posix_stat_t st;
    fill_stat_for_file(f, &st);
    if (posix_ucopy_out(st_va, &st, sizeof(st)) < 0) return -EFAULT;
    return 0;
}

int64_t posix_sys_newfstatat(posix_proc_t *p, int dirfd, uint64_t path_va, uint64_t st_va, int flags) {
    if ((flags & AT_EMPTY_PATH) && dirfd >= 0)
        return posix_sys_fstat(p, dirfd, st_va);
    char raw[192], path[192];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));

    posix_stat_t st;
    memset(&st, 0, sizeof(st));
    st.st_dev = 1; st.st_nlink = 1; st.st_blksize = 4096;

    posix_ensure_runtime_dir(path);
    char canon[192];
    posix_canon_path(path, canon, sizeof(canon));

    if (strcmp(canon, "/") == 0 || strcmp(canon, "/etc") == 0 || strcmp(canon, "/dev") == 0 ||
        strcmp(canon, "/tmp") == 0 || strcmp(canon, "/run") == 0 ||
        strcmp(canon, "/run/user") == 0 || strcmp(canon, "/run/user/1000") == 0 ||
        strcmp(canon, "/dev/shm") == 0) {
        st.st_mode = S_IFDIR | 0755u;
    } else if (strcmp(path, "/etc/resolv.conf") == 0) {
        build_resolv_conf();
        st.st_mode = S_IFREG | 0444u;
        st.st_size = (int64_t)strlen(s_resolv_buf);
    } else if (strcmp(path, "/etc/hosts") == 0) {
        st.st_mode = S_IFREG | 0444u;
        st.st_size = (int64_t)(sizeof(s_hosts_buf) - 1);
    } else if (strcmp(path, "/dev/null") == 0 || strcmp(path, "/dev/urandom") == 0 ||
               dsp_is_path(path)) {
        st.st_mode = S_IFCHR | 0666u;
    } else {
        int follow = (flags & AT_SYMLINK_NOFOLLOW) ? 0 : 1;
        asi_stat_t ast;
        int lerr = 0;
        void *h = posix_afs_lookup(path, follow, 0, 0, &ast, &lerr);
        if (!h) return (lerr < 0) ? lerr : -ENOENT;
        if (ast.mode & AFS_MODE_SYMLINK) {
            st.st_mode = S_IFLNK | 0777u;
        } else {
            int is_dir = ast.is_dir ? 1 : 0;
            uint32_t perm = (ast.mode & 07777u) ? (ast.mode & 07777u) : (is_dir ? 0755u : 0644u);
            st.st_mode = (is_dir ? S_IFDIR : S_IFREG) | perm;
        }
        st.st_uid  = ast.uid;
        st.st_gid  = ast.gid;
        st.st_size = (int64_t)ast.size;
        st.st_ino  = (uint64_t)(uintptr_t)h;
    }
    st.st_blocks = (st.st_size + 511) / 512;
    if (posix_ucopy_out(st_va, &st, sizeof(st)) < 0) return -EFAULT;
    return 0;
}

/* ---- pipe2 / dup / dup3 / fcntl ---- */
int64_t posix_sys_pipe2(posix_proc_t *p, uint64_t fds_va, int flags) {
    uint8_t *buf = (uint8_t *)kmalloc(PPIPE_CAP);
    if (!buf) return -ENOMEM;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_pipe_tab_lock);
    int id = -1;
    for (int i = 0; i < POSIX_MAX_PIPES; i++) {
        if (!s_pipes[i].used) {
            s_pipes[i].used = 1;
            spin_init(&s_pipes[i].lock);
            s_pipes[i].buf = buf;
            s_pipes[i].head = s_pipes[i].tail = s_pipes[i].count = 0;
            s_pipes[i].readers = 1;
            s_pipes[i].writers = 1;
            waitq_init(&s_pipes[i].rd_wq);
            waitq_init(&s_pipes[i].wr_wq);
            id = i;
            break;
        }
    }
    spin_unlock(&s_pipe_tab_lock);
    sched_irq_restore(fl);
    if (id < 0) { kfree(buf); return -ENFILE; }

    posix_file_t *fr = posix_file_alloc(PFD_PIPE_R);
    posix_file_t *fw = posix_file_alloc(PFD_PIPE_W);
    if (!fr || !fw) {
        if (fr) posix_file_unref(fr);
        if (fw) posix_file_unref(fw);
        s_pipes[id].used = 0;
        kfree(buf);
        return -ENFILE;
    }
    fr->obj_id = id; fr->flags = O_RDONLY | ((flags & O_NONBLOCK) ? O_NONBLOCK : 0);
    fw->obj_id = id; fw->flags = O_WRONLY | ((flags & O_NONBLOCK) ? O_NONBLOCK : 0);

    uint32_t fdf = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    int rfd = posix_fd_install(p, fr, fdf);
    int wfd = (rfd >= 0) ? posix_fd_install(p, fw, fdf) : -EMFILE;
    if (rfd < 0 || wfd < 0) {
        if (rfd >= 0) posix_sys_close(p, rfd); else posix_file_unref(fr);
        posix_file_unref(fw);
        return -EMFILE;
    }
    int32_t pair[2] = { rfd, wfd };
    if (posix_ucopy_out(fds_va, pair, 8) < 0) {
        posix_sys_close(p, rfd);
        posix_sys_close(p, wfd);
        return -EFAULT;
    }
    return 0;
}

int64_t posix_sys_dup(posix_proc_t *p, int oldfd) {
    posix_file_t *f = posix_fd_get(p, oldfd);
    if (!f) return -EBADF;
    posix_file_ref(f);
    int nfd = posix_fd_install(p, f, 0);
    if (nfd < 0) posix_file_unref(f);
    return nfd;
}

int64_t posix_sys_dup3(posix_proc_t *p, int oldfd, int newfd, int flags) {
    if (newfd < 0 || newfd >= POSIX_MAX_FDS) return -EBADF;
    posix_file_t *f = posix_fd_get(p, oldfd);
    if (!f) return -EBADF;
    if (oldfd == newfd) return newfd;

    posix_file_t *old_new = 0;
    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    old_new = p->fds[newfd].file;
    posix_file_ref(f);
    p->fds[newfd].file = f;
    p->fds[newfd].fd_flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    spin_unlock(&p->lock);
    sched_irq_restore(fl);
    if (old_new) posix_file_unref(old_new);
    return newfd;
}

int64_t posix_sys_fcntl(posix_proc_t *p, int fd, int cmd, uint64_t arg) {
    if (!p || fd < 0 || fd >= POSIX_MAX_FDS || !p->fds[fd].file) return -EBADF;
    posix_file_t *f = p->fds[fd].file;
    switch (cmd) {
    case F_DUPFD:
    case F_DUPFD_CLOEXEC: {
        int minfd = (int)arg;
        if (minfd < 0 || minfd >= POSIX_MAX_FDS) return -EINVAL;
        uint64_t fl = sched_irq_save();
        spin_lock(&p->lock);
        int res = -EMFILE;
        for (int i = minfd; i < POSIX_MAX_FDS; i++) {
            if (!p->fds[i].file) {
                posix_file_ref(f);
                p->fds[i].file = f;
                p->fds[i].fd_flags = (cmd == F_DUPFD_CLOEXEC) ? FD_CLOEXEC : 0;
                res = i;
                break;
            }
        }
        spin_unlock(&p->lock);
        sched_irq_restore(fl);
        return res;
    }
    case F_GETFD: return (int64_t)p->fds[fd].fd_flags;
    case F_SETFD: p->fds[fd].fd_flags = (uint32_t)(arg & FD_CLOEXEC); return 0;
    case F_GETFL: return (int64_t)f->flags;
    case F_SETFL:
        f->flags = (f->flags & O_ACCMODE) | ((uint32_t)arg & (O_NONBLOCK | O_APPEND));
        return 0;
    case F_GETLK: {
        posix_flock_t flk;
        if (!arg || posix_ucopy_in(&flk, arg, sizeof(flk)) < 0) return -EFAULT;
        flk.l_type = F_UNLCK;
        if (posix_ucopy_out(arg, &flk, sizeof(flk)) < 0) return -EFAULT;
        return 0;
    }
    case F_SETLK:
    case F_SETLKW:
        return 0;
    case F_ADD_SEALS:
        if (f->kind != PFD_SHM) return -EINVAL;
        return posix_shm_add_seals(f->obj_id, (uint32_t)arg);
    case F_GET_SEALS: {
        if (f->kind != PFD_SHM) return -EINVAL;
        uint32_t seals = 0;
        int rc = posix_shm_get_seals(f->obj_id, &seals);
        return (rc < 0) ? rc : (int64_t)seals;
    }
    default:
        return 0;
    }
}

/* ---- Birlesik hazirlik yoklamasi (poll + epoll) ---- */
uint32_t posix_file_poll_mask(posix_file_t *f) {
    if (!f) return POLLNVAL;
    switch (f->kind) {
    case PFD_CONSOLE:
    case PFD_DEVNULL:
    case PFD_URANDOM:
    case PFD_VFILE:
        if (dsp_is_file(f)) {
            int mix_slot = -1;
            uint64_t fl = sched_irq_save();
            spin_lock(&s_dsp_lock);
            if (s_dsp_slots[f->obj_id].used) mix_slot = s_dsp_slots[f->obj_id].mix_slot;
            spin_unlock(&s_dsp_lock);
            sched_irq_restore(fl);
            if (mix_slot < 0) return POLLERR;
            if (audio_mix_free(mix_slot) == 0u) audio_service();
            return (audio_mix_free(mix_slot) > 0u) ? POLLOUT : 0u;
        }
        return POLLIN | POLLOUT;
    case PFD_AFS:
    case PFD_SHM:
        return POLLIN | POLLOUT;
    case PFD_PIPE_R: {
        if (f->obj_id < 0 || f->obj_id >= POSIX_MAX_PIPES) return POLLERR;
        ppipe_t *pp = &s_pipes[f->obj_id];
        uint32_t m = 0;
        if (pp->count > 0) m |= POLLIN;
        if (pp->writers == 0) m |= POLLHUP;
        return m;
    }
    case PFD_PIPE_W: {
        if (f->obj_id < 0 || f->obj_id >= POSIX_MAX_PIPES) return POLLERR;
        ppipe_t *pp = &s_pipes[f->obj_id];
        uint32_t m = 0;
        if (pp->readers == 0) m |= POLLERR | POLLHUP;
        else if (pp->count < PPIPE_CAP) m |= POLLOUT;
        return m;
    }
    case PFD_SOCK_INET:
    case PFD_SOCK_UNIX:
        return posix_sock_poll_mask(f->kind, f->obj_id);
    case PFD_GFX:
        return posix_gfx_poll_mask(f->obj_id);
    case PFD_EVENTFD: {
        if (f->obj_id < 0 || f->obj_id >= POSIX_MAX_EFDS || !s_efds[f->obj_id].used)
            return POLLERR;
        uint32_t m = 0;
        if (s_efds[f->obj_id].counter > 0) m |= POLLIN;
        if (s_efds[f->obj_id].counter < (~0ull - 1ull)) m |= POLLOUT;
        return m;
    }
    case PFD_INOTIFY:
        return 0;
    default:
        return POLLNVAL;
    }
}

int64_t posix_sys_poll(posix_proc_t *p, uint64_t fds_va, uint64_t nfds, int timeout_ms) {
    if (nfds > POSIX_MAX_FDS) return -EINVAL;
    posix_pollfd_t kfds[POSIX_MAX_FDS];
    if (nfds > 0 && posix_ucopy_in(kfds, fds_va, nfds * sizeof(posix_pollfd_t)) < 0)
        return -EFAULT;

    uint64_t deadline = (timeout_ms > 0) ? (clock_ms() + (uint64_t)timeout_ms) : 0;

    for (;;) {
        if (percpu_self_index() == 0) ipv4_poll();
        int ready = 0;
        for (uint64_t i = 0; i < nfds; i++) {
            kfds[i].revents = 0;
            if (kfds[i].fd < 0) continue;
            posix_file_t *f = posix_fd_get(p, kfds[i].fd);
            if (!f) { kfds[i].revents = POLLNVAL; ready++; continue; }
            uint32_t m = posix_file_poll_mask(f);
            uint32_t hit = m & ((uint32_t)kfds[i].events | POLLERR | POLLHUP | POLLNVAL);
            if (hit) { kfds[i].revents = (int16_t)hit; ready++; }
        }
        if (ready > 0 || timeout_ms == 0) {
            if (nfds > 0) posix_ucopy_out(fds_va, kfds, nfds * sizeof(posix_pollfd_t));
            return ready;
        }
        if (timeout_ms > 0 && clock_ms() >= deadline) {
            if (nfds > 0) posix_ucopy_out(fds_va, kfds, nfds * sizeof(posix_pollfd_t));
            return 0;
        }
        sched_sleep_ms(1);
    }
}

int64_t posix_sys_epoll_create1(posix_proc_t *p, int flags) {
    uint64_t fl = sched_irq_save();
    spin_lock(&s_epoll_tab_lock);
    int id = -1;
    for (int i = 0; i < POSIX_MAX_EPOLLS; i++) {
        if (!s_epolls[i].used) {
            memset(&s_epolls[i], 0, sizeof(s_epolls[i]));
            s_epolls[i].used = 1;
            spin_init(&s_epolls[i].lock);
            id = i;
            break;
        }
    }
    spin_unlock(&s_epoll_tab_lock);
    sched_irq_restore(fl);
    if (id < 0) return -ENFILE;

    posix_file_t *f = posix_file_alloc(PFD_EPOLL);
    if (!f) { s_epolls[id].used = 0; return -ENFILE; }
    f->obj_id = id;
    int fd = posix_fd_install(p, f, (flags & O_CLOEXEC) ? FD_CLOEXEC : 0);
    if (fd < 0) posix_file_unref(f);
    return fd;
}

int64_t posix_sys_epoll_ctl(posix_proc_t *p, int epfd, int op, int fd, uint64_t ev_va) {
    posix_file_t *ef = posix_fd_get(p, epfd);
    if (!ef || ef->kind != PFD_EPOLL) return -EBADF;
    if (!posix_fd_get(p, fd)) return -EBADF;
    pepoll_t *ep = &s_epolls[ef->obj_id];

    posix_epoll_event_t ev;
    memset(&ev, 0, sizeof(ev));
    if (op != EPOLL_CTL_DEL) {
        if (posix_ucopy_in(&ev, ev_va, sizeof(ev)) < 0) return -EFAULT;
    }

    uint64_t fl = sched_irq_save();
    spin_lock(&ep->lock);
    int rc = 0;
    if (op == EPOLL_CTL_ADD) {
        int slot = -1;
        for (int i = 0; i < POSIX_MAX_EPOLL_ENT; i++) {
            if (ep->ents[i].used && ep->ents[i].fd == fd) { rc = -EEXIST; break; }
            if (!ep->ents[i].used && slot < 0) slot = i;
        }
        if (rc == 0) {
            if (slot < 0) rc = -ENOMEM;
            else {
                ep->ents[slot].used = 1;
                ep->ents[slot].fd = fd;
                ep->ents[slot].events = ev.events;
                ep->ents[slot].data = ev.data;
            }
        }
    } else if (op == EPOLL_CTL_MOD) {
        rc = -ENOENT;
        for (int i = 0; i < POSIX_MAX_EPOLL_ENT; i++) {
            if (ep->ents[i].used && ep->ents[i].fd == fd) {
                ep->ents[i].events = ev.events;
                ep->ents[i].data = ev.data;
                rc = 0;
                break;
            }
        }
    } else if (op == EPOLL_CTL_DEL) {
        rc = -ENOENT;
        for (int i = 0; i < POSIX_MAX_EPOLL_ENT; i++) {
            if (ep->ents[i].used && ep->ents[i].fd == fd) {
                ep->ents[i].used = 0;
                rc = 0;
                break;
            }
        }
    } else {
        rc = -EINVAL;
    }
    spin_unlock(&ep->lock);
    sched_irq_restore(fl);
    return rc;
}

int64_t posix_sys_epoll_wait(posix_proc_t *p, int epfd, uint64_t evs_va, int maxev, int timeout_ms) {
    posix_file_t *ef = posix_fd_get(p, epfd);
    if (!ef || ef->kind != PFD_EPOLL) return -EBADF;
    if (maxev <= 0) return -EINVAL;
    if (maxev > 64) maxev = 64;
    pepoll_t *ep = &s_epolls[ef->obj_id];

    posix_epoll_event_t out[64];
    uint64_t deadline = (timeout_ms > 0) ? (clock_ms() + (uint64_t)timeout_ms) : 0;

    for (;;) {
        if (percpu_self_index() == 0) ipv4_poll();
        int n = 0;
        for (int i = 0; i < POSIX_MAX_EPOLL_ENT && n < maxev; i++) {
            if (!ep->ents[i].used) continue;
            posix_file_t *f = posix_fd_get(p, ep->ents[i].fd);
            if (!f) continue;
            uint32_t m = posix_file_poll_mask(f);
            uint32_t hit = m & (ep->ents[i].events | EPOLLERR | EPOLLHUP);
            if (hit) {
                out[n].events = hit;
                out[n].data   = ep->ents[i].data;
                n++;
            }
        }
        if (n > 0 || timeout_ms == 0) {
            if (n > 0 && posix_ucopy_out(evs_va, out, (uint64_t)n * sizeof(out[0])) < 0)
                return -EFAULT;
            return n;
        }
        if (timeout_ms > 0 && clock_ms() >= deadline) return 0;
        sched_sleep_ms(1);
    }
}

/* ---- Zaman ve entropi ---- */
static int64_t rtc_unix_seconds(void) {
    rtc_time_t t;
    memset(&t, 0, sizeof(t));
    rtc_read_time(&t);
    int y = t.year, m = t.month, d = t.day;
    if (y < 1970) y = 2026;
    /* Howard Hinnant sivil gun formulu */
    y -= (m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
    return days * 86400 + (int64_t)t.hour * 3600 + (int64_t)t.minute * 60 + (int64_t)t.second;
}

static int64_t s_rt_offset_ms = 0;
static int s_rt_init = 0;

uint64_t posix_realtime_ms(void) {
    uint64_t up = clock_ms();
    int64_t rtc_ms = rtc_unix_seconds() * 1000ll;
    if (!s_rt_init) {
        s_rt_offset_ms = rtc_ms - (int64_t)up;
        s_rt_init = 1;
    } else {
        int64_t cur = (int64_t)up + s_rt_offset_ms;
        int64_t diff = rtc_ms - cur;
        if (diff > 2000ll || diff < -2000ll)
            s_rt_offset_ms = rtc_ms - (int64_t)up;
    }
    int64_t rt = (int64_t)up + s_rt_offset_ms;
    return (rt < 0) ? 0 : (uint64_t)rt;
}

int64_t posix_sys_clock_gettime(int clk_id, uint64_t ts_va) {
    posix_timespec_t ts;
    if (clk_id == CLOCK_REALTIME || clk_id == 5 /* CLOCK_REALTIME_COARSE */) {
        uint64_t rt = posix_realtime_ms();
        ts.tv_sec  = (int64_t)(rt / 1000ull);
        ts.tv_nsec = (int64_t)((rt % 1000ull) * 1000000ull);
    } else {
        uint64_t ms = clock_ms();
        ts.tv_sec  = (int64_t)(ms / 1000ull);
        ts.tv_nsec = (int64_t)((ms % 1000ull) * 1000000ull);
    }
    if (posix_ucopy_out(ts_va, &ts, sizeof(ts)) < 0) return -EFAULT;
    return 0;
}

int64_t posix_sys_nanosleep(uint64_t req_va, uint64_t rem_va) {
    posix_timespec_t req;
    if (posix_ucopy_in(&req, req_va, sizeof(req)) < 0) return -EFAULT;
    if (req.tv_sec < 0 || req.tv_nsec < 0 || req.tv_nsec >= 1000000000L) return -EINVAL;
    uint64_t ms = (uint64_t)req.tv_sec * 1000ull + (uint64_t)(req.tv_nsec / 1000000L);
    if (ms == 0 && req.tv_nsec > 0) ms = 1;
    if (ms > 0) sched_sleep_ms((uint32_t)ms);
    if (rem_va) {
        posix_timespec_t z = { 0, 0 };
        posix_ucopy_out(rem_va, &z, sizeof(z));
    }
    return 0;
}

int64_t posix_sys_getrandom(uint64_t buf_va, uint64_t len, uint32_t flags) {
    (void)flags;
    if (len == 0) return 0;
    if (len > 4096) len = 4096;
    if (!posix_uprobe(buf_va, len, 1)) return -EFAULT;
    uint8_t tmp[256];
    uint64_t done = 0;
    while (done < len) {
        uint64_t ch = (len - done > sizeof(tmp)) ? sizeof(tmp) : (len - done);
        for (uint64_t i = 0; i < ch; i += 4) {
            uint32_t r = net_rand32();
            uint64_t c = (ch - i < 4) ? (ch - i) : 4;
            memcpy(tmp + i, &r, (size_t)c);
        }
        posix_ucopy_out(buf_va + done, tmp, ch);
        done += ch;
    }
    return (int64_t)done;
}

int64_t posix_sys_memfd_create(posix_proc_t *p, uint64_t name_va, uint32_t flags) {
    char name[64];
    if (name_va) posix_ucstr_in(name, sizeof(name), name_va);
    if (flags & ~(MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL | MFD_EXEC)) return -EINVAL;
    int sid = posix_shm_create(0);
    if (sid < 0) return sid;
    posix_shm_init_sealing(sid, (flags & MFD_ALLOW_SEALING) ? 1 : 0);
    posix_file_t *f = posix_file_alloc(PFD_SHM);
    if (!f) { posix_shm_unref(sid); return -ENFILE; }
    f->obj_id = sid;
    f->flags = O_RDWR;
    int fd = posix_fd_install(p, f, (flags & MFD_CLOEXEC) ? FD_CLOEXEC : 0);
    if (fd < 0) posix_file_unref(f);
    return fd;
}

int64_t posix_sys_ftruncate(posix_proc_t *p, int fd, int64_t len) {
    if (len < 0) return -EINVAL;
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (f->kind == PFD_SHM) return posix_shm_resize(f->obj_id, (uint64_t)len);
    if (f->kind == PFD_AFS && f->afs_handle) {
        if ((uint64_t)len > 0xFFFFFFFFull) return -ENOSPC;
        return afs_truncate_handle(f->afs_handle, (uint32_t)len) == 0 ? 0 : -EIO;
    }
    return -EINVAL;
}

int64_t posix_sys_fallocate(posix_proc_t *p, int fd, int mode, int64_t offset, int64_t len) {
    if (offset < 0 || len <= 0) return -EINVAL;
    if ((uint64_t)offset > 0x7FFFFFFFFFFFFFFFull - (uint64_t)len) return -EINVAL;
    if (mode != 0) return -EOPNOTSUPP;
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    uint64_t end = (uint64_t)offset + (uint64_t)len;
    if (f->kind == PFD_SHM) {
        int rc = posix_shm_ref(f->obj_id);
        if (rc < 0) return rc;
        uint64_t cur = posix_shm_size(f->obj_id);
        int64_t res = (end > cur) ? posix_shm_resize(f->obj_id, end) : 0;
        posix_shm_unref(f->obj_id);
        return res;
    }
    if (f->kind == PFD_AFS && f->afs_handle) {
        uint64_t cur = afs_handle_size(f->afs_handle);
        if (end > cur) {
            if (end > 0xFFFFFFFFull) return -ENOSPC;
            return afs_truncate_handle(f->afs_handle, (uint32_t)end) == 0 ? 0 : -EIO;
        }
        return 0;
    }
    return -EOPNOTSUPP;
}

int64_t posix_sys_getcwd(posix_proc_t *p, uint64_t buf_va, uint64_t size) {
    size_t n = strlen(p->cwd) + 1;
    if (size < n) return -ERANGE;
    if (posix_ucopy_out(buf_va, p->cwd, n) < 0) return -EFAULT;
    return (int64_t)n;
}

int64_t posix_sys_chdir(posix_proc_t *p, uint64_t path_va) {
    char raw[192], path[192];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path(p, raw, path, sizeof(path));
    strncpy(p->cwd, path, sizeof(p->cwd) - 1);
    p->cwd[sizeof(p->cwd) - 1] = 0;
    return 0;
}

int64_t posix_sys_mkdirat(posix_proc_t *p, int dirfd, uint64_t path_va, uint32_t mode) {
    (void)mode;
    char raw[192], path[192], cpath[208];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));
    if (p && !p->is_system && sec_strict_is_enabled()) {
        char canon[192];
        if (posix_path_is_sensitive(path, canon, sizeof(canon))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon) != 0)
                return -EACCES;
        }
    }
    posix_ensure_runtime_dir(path);
    afs_norm_cpath(path, cpath, sizeof(cpath));
    afs_ensure_dir(cpath);
    return 0;
}

int64_t posix_sys_unlinkat(posix_proc_t *p, int dirfd, uint64_t path_va, int flags) {
    (void)flags;
    char raw[192], path[192], resolved[256], cpath[256];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));
    if (p && !p->is_system && sec_strict_is_enabled()) {
        char canon[192];
        if (posix_path_is_sensitive(path, canon, sizeof(canon))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon) != 0)
                return -EACCES;
        }
    }
    int lerr = 0;
    (void)posix_afs_lookup(path, 0, resolved, sizeof(resolved), 0, &lerr);
    const char *use_p = resolved[0] ? resolved : path;
    afs_norm_cpath(use_p, cpath, sizeof(cpath));
    const char *ap = (use_p[0] == '/') ? use_p + 1 : use_p;
    if (afs_is_protected(cpath) || afs_is_protected(ap) || afs_is_protected(use_p))
        return -EPERM;
    if (afs_remove(cpath) == 0) return 0;
    return afs_remove(ap) == 0 ? 0 : -ENOENT;
}

int64_t posix_sys_rename(posix_proc_t *p, uint64_t old_va, uint64_t new_va) {
    char r1[192], r2[192], p1[192], p2[192], c1[208], c2[208];
    if (posix_ucstr_in(r1, sizeof(r1), old_va) < 0) return -EFAULT;
    if (posix_ucstr_in(r2, sizeof(r2), new_va) < 0) return -EFAULT;
    resolve_path(p, r1, p1, sizeof(p1));
    resolve_path(p, r2, p2, sizeof(p2));
    if (p && !p->is_system && sec_strict_is_enabled()) {
        char canon1[192], canon2[192];
        if (posix_path_is_sensitive(p1, canon1, sizeof(canon1))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon1) != 0)
                return -EACCES;
        }
        if (posix_path_is_sensitive(p2, canon2, sizeof(canon2))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon2) != 0)
                return -EACCES;
        }
    }
    afs_norm_cpath(p1, c1, sizeof(c1));
    afs_norm_cpath(p2, c2, sizeof(c2));
    const char *ap1 = (p1[0] == '/') ? p1 + 1 : p1;
    const char *ap2 = (p2[0] == '/') ? p2 + 1 : p2;
    if (afs_is_protected(c1) || afs_is_protected(ap1) || afs_is_protected(p1) ||
        afs_is_protected(c2) || afs_is_protected(ap2) || afs_is_protected(p2))
        return -EPERM;
    if (afs_rename_replace(c1, c2) == 0) return 0;
    return afs_rename_replace(ap1, ap2) == 0 ? 0 : -ENOENT;
}

/* Linux x86-64 struct linux_dirent64 */
typedef struct __attribute__((packed)) {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[1];
} posix_dirent64_t;

int64_t posix_sys_getdents64(posix_proc_t *p, int fd, uint64_t dirp_va, uint64_t count) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (f->kind != PFD_AFS || !f->is_dir) return -ENOTDIR;
    if (count < 24) return -EINVAL;

    char cpath[208];
    afs_norm_cpath(f->path, cpath, sizeof(cpath));
    int total = afs_count_dir(cpath);
    const char *dir_arg = cpath;
    if (total <= 0) {
        const char *ap = (f->path[0] == '/') ? f->path + 1 : f->path;
        int t2 = afs_count_dir(ap);
        if (t2 > 0) { total = t2; dir_arg = ap; }
    }

    uint64_t written = 0;
    int idx = (int)f->offset;
    while (idx < total) {
        char name[AFS_PATH_MAX];
        int is_dir = 0;
        if (afs_list_dir(dir_arg, idx, name, (int)sizeof(name), &is_dir) != 0) break;
        size_t nlen = strlen(name);
        uint16_t reclen = (uint16_t)((19u + nlen + 1u + 7u) & ~7u);
        if (written + reclen > count) break;

        uint8_t ent[280];
        if (reclen > sizeof(ent)) { idx++; continue; }
        memset(ent, 0, reclen);
        posix_dirent64_t *d = (posix_dirent64_t *)ent;
        d->d_ino    = (uint64_t)(idx + 2);
        d->d_off    = (int64_t)(idx + 1);
        d->d_reclen = reclen;
        uint8_t dtype = is_dir ? 4u /* DT_DIR */ : 8u /* DT_REG */;
        if (!is_dir) {
            char ep[256];
            size_t dl = strlen(dir_arg);
            if (dl + 1 + nlen < sizeof(ep)) {
                memcpy(ep, dir_arg, dl);
                if (dl > 0 && ep[dl - 1] != '/') ep[dl++] = '/';
                memcpy(ep + dl, name, nlen + 1);
                asi_stat_t est;
                if (afs_stat(ep, &est) == 0 && (est.mode & AFS_MODE_SYMLINK))
                    dtype = 10u; /* DT_LNK */
            }
        }
        d->d_type   = dtype;
        memcpy(d->d_name, name, nlen + 1);

        if (posix_ucopy_out(dirp_va + written, ent, reclen) < 0)
            return written ? (int64_t)written : -EFAULT;
        written += reclen;
        idx++;
    }
    f->offset = (uint64_t)idx;
    return (int64_t)written;
}

int64_t posix_sys_access(posix_proc_t *p, int dirfd, uint64_t path_va, int mode) {
    (void)mode;
    char raw[192], path[192], canon[192];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));
    posix_ensure_runtime_dir(path);
    posix_canon_path(path, canon, sizeof(canon));
    if (strcmp(canon, "/") == 0 || strcmp(canon, "/etc") == 0 || strcmp(canon, "/dev") == 0 ||
        strcmp(canon, "/tmp") == 0 || strcmp(canon, "/run") == 0 ||
        strcmp(canon, "/run/user") == 0 || strcmp(canon, "/run/user/1000") == 0 ||
        strcmp(canon, "/dev/shm") == 0 ||
        strcmp(path, "/etc/resolv.conf") == 0 ||
        strcmp(path, "/etc/hosts") == 0 || strcmp(path, "/dev/null") == 0 ||
        strcmp(path, "/proc/meminfo") == 0 ||
        dsp_is_path(path))
        return 0;
    return afs_lookup_path(path) ? 0 : -ENOENT;
}

int64_t posix_sys_symlinkat(posix_proc_t *p, uint64_t target_va, int dirfd, uint64_t linkpath_va) {
    char target[256], raw[192], path[192], resolved[256], cpath[256];
    if (posix_ucstr_in(target, sizeof(target), target_va) < 0) return -EFAULT;
    if (posix_ucstr_in(raw, sizeof(raw), linkpath_va) < 0) return -EFAULT;
    if (!target[0] || !raw[0]) return -ENOENT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));

    if (p && !p->is_system && sec_strict_is_enabled()) {
        char canon[192];
        if (posix_path_is_sensitive(path, canon, sizeof(canon))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon) != 0)
                return -EACCES;
        }
    }

    posix_ensure_runtime_dir(path);
    int lerr = 0;
    void *existing = posix_afs_lookup(path, 0, resolved, sizeof(resolved), 0, &lerr);
    if (lerr == -ELOOP) return -ELOOP;
    if (existing) return -EEXIST;

    afs_norm_cpath(resolved[0] ? resolved : path, cpath, sizeof(cpath));
    void *h = afs_create_handle(cpath);
    if (!h) return -EIO;
    uint32_t tlen = (uint32_t)strlen(target);
    if (afs_write_handle(h, target, tlen) != 0) {
        afs_remove(cpath);
        return -EIO;
    }
    if (afs_set_symlink_handle(h, 1) != 0) {
        afs_remove(cpath);
        return -EIO;
    }
    return 0;
}

int64_t posix_sys_linkat(posix_proc_t *p, int olddirfd, uint64_t oldpath_va,
                         int newdirfd, uint64_t newpath_va, int flags) {
    char raw_old[192], raw_new[192], oldpath[192], newpath[192];
    char old_res[256], new_res[256], new_cpath[256];
    if (posix_ucstr_in(raw_old, sizeof(raw_old), oldpath_va) < 0) return -EFAULT;
    if (posix_ucstr_in(raw_new, sizeof(raw_new), newpath_va) < 0) return -EFAULT;
    if (!raw_old[0] || !raw_new[0]) return -ENOENT;
    resolve_path_at(p, olddirfd, raw_old, oldpath, sizeof(oldpath));
    resolve_path_at(p, newdirfd, raw_new, newpath, sizeof(newpath));

    if (p && !p->is_system && sec_strict_is_enabled()) {
        char canon[192];
        if (posix_path_is_sensitive(newpath, canon, sizeof(canon))) {
            if (sec_consent_gate_proc(p, SEC_T_PATH, canon) != 0)
                return -EACCES;
        }
    }

    int follow = (flags & 0x400 /* AT_SYMLINK_FOLLOW */) ? 1 : 0;
    asi_stat_t old_ast;
    int lerr = 0;
    void *h_old = posix_afs_lookup(oldpath, follow, old_res, sizeof(old_res), &old_ast, &lerr);
    if (!h_old) return (lerr < 0) ? lerr : -ENOENT;
    if (old_ast.is_dir) return -EPERM;

    posix_ensure_runtime_dir(newpath);
    lerr = 0;
    void *existing = posix_afs_lookup(newpath, 0, new_res, sizeof(new_res), 0, &lerr);
    if (lerr == -ELOOP) return -ELOOP;
    if (existing) return -EEXIST;

    afs_norm_cpath(new_res[0] ? new_res : newpath, new_cpath, sizeof(new_cpath));
    void *h_new = afs_create_handle(new_cpath);
    if (!h_new) return -EIO;

    if (old_ast.mode & AFS_MODE_SYMLINK) {
        char target[256];
        uint32_t tlen = old_ast.size;
        if (tlen >= sizeof(target)) tlen = (uint32_t)(sizeof(target) - 1);
        uint32_t got = tlen ? afs_read_handle(h_old, target, tlen) : 0;
        if (afs_write_handle(h_new, target, got) != 0 || afs_set_symlink_handle(h_new, 1) != 0) {
            afs_remove(new_cpath);
            return -EIO;
        }
        return 0;
    }

    if (afs_write_handle(h_new, "", 0) != 0) {
        afs_remove(new_cpath);
        return -EIO;
    }
    if (old_ast.size > 0) {
        uint8_t *buf = (uint8_t *)kmalloc(65536u);
        if (!buf) { afs_remove(new_cpath); return -ENOMEM; }
        uint32_t off = 0;
        while (off < old_ast.size) {
            uint32_t ch = old_ast.size - off;
            if (ch > 65536u) ch = 65536u;
            int r = afs_read_at(h_old, buf, ch, off);
            if (r <= 0 || afs_write_at(h_new, buf, (uint32_t)r, off) != 0) {
                kfree(buf);
                afs_remove(new_cpath);
                return -EIO;
            }
            off += (uint32_t)r;
        }
        kfree(buf);
    }
    return 0;
}

int64_t posix_sys_readlinkat(posix_proc_t *p, int dirfd, uint64_t path_va,
                             uint64_t buf_va, uint64_t bufsiz) {
    if (!p || bufsiz == 0) return -EINVAL;
    char raw[192], path[192];
    if (posix_ucstr_in(raw, sizeof(raw), path_va) < 0) return -EFAULT;
    resolve_path_at(p, dirfd, raw, path, sizeof(path));
    if (strcmp(path, "/proc/self/exe") == 0) {
        const char *exe = p->exe_path[0] ? p->exe_path : "/elf";
        size_t n = strlen(exe);
        if (n > bufsiz) n = (size_t)bufsiz;
        if (posix_ucopy_out(buf_va, exe, n) < 0) return -EFAULT;
        return (int64_t)n;
    }
    {
        int pfd = parse_proc_self_fd(p, path);
        if (pfd >= 0) {
            posix_file_t *f = posix_fd_get(p, pfd);
            if (!f) return -ENOENT;
            const char *target = f->path[0] ? f->path : (f->kind == PFD_SHM ? "/memfd:shm" : "/anon_inode:fd");
            size_t n = strlen(target);
            if (n > bufsiz) n = (size_t)bufsiz;
            if (posix_ucopy_out(buf_va, target, n) < 0) return -EFAULT;
            return (int64_t)n;
        }
    }
    asi_stat_t ast;
    int lerr = 0;
    void *h = posix_afs_lookup(path, 0, 0, 0, &ast, &lerr);
    if (!h) return (lerr < 0) ? lerr : -ENOENT;
    if (!(ast.mode & AFS_MODE_SYMLINK)) return -EINVAL;
    char target[256];
    uint32_t n = ast.size;
    if (n >= sizeof(target)) n = (uint32_t)(sizeof(target) - 1);
    uint32_t got = (n > 0) ? afs_read_handle(h, target, n) : 0;
    if (got > bufsiz) got = (uint32_t)bufsiz;
    if (got > 0 && posix_ucopy_out(buf_va, target, got) < 0) return -EFAULT;
    return (int64_t)got;
}

int64_t posix_sys_eventfd2(posix_proc_t *p, uint32_t initval, int flags) {
    uint64_t fl = sched_irq_save();
    spin_lock(&s_efd_tab_lock);
    int id = -1;
    for (int i = 0; i < POSIX_MAX_EFDS; i++) {
        if (!s_efds[i].used) {
            memset(&s_efds[i], 0, sizeof(s_efds[i]));
            s_efds[i].used = 1;
            s_efds[i].semaphore = (flags & 1) ? 1 : 0; /* EFD_SEMAPHORE */
            s_efds[i].counter = initval;
            spin_init(&s_efds[i].lock);
            waitq_init(&s_efds[i].rd_wq);
            waitq_init(&s_efds[i].wr_wq);
            id = i;
            break;
        }
    }
    spin_unlock(&s_efd_tab_lock);
    sched_irq_restore(fl);
    if (id < 0) return -ENFILE;

    posix_file_t *f = posix_file_alloc(PFD_EVENTFD);
    if (!f) { s_efds[id].used = 0; return -ENFILE; }
    f->obj_id = id;
    f->flags = O_RDWR | ((flags & O_NONBLOCK) ? O_NONBLOCK : 0);
    int fd = posix_fd_install(p, f, (flags & O_CLOEXEC) ? FD_CLOEXEC : 0);
    if (fd < 0) posix_file_unref(f);
    return fd;
}

int64_t posix_sys_inotify_init1(posix_proc_t *p, int flags) {
    uint64_t fl = sched_irq_save();
    spin_lock(&s_inotify_tab_lock);
    int id = -1;
    for (int i = 0; i < POSIX_MAX_INOTIFYS; i++) {
        if (!s_inotifys[i].used) {
            memset(&s_inotifys[i], 0, sizeof(s_inotifys[i]));
            s_inotifys[i].used = 1;
            s_inotifys[i].next_wd = 1;
            spin_init(&s_inotifys[i].lock);
            id = i;
            break;
        }
    }
    spin_unlock(&s_inotify_tab_lock);
    sched_irq_restore(fl);
    if (id < 0) return -ENFILE;

    posix_file_t *f = posix_file_alloc(PFD_INOTIFY);
    if (!f) { s_inotifys[id].used = 0; return -ENFILE; }
    f->obj_id = id;
    f->flags = O_RDONLY | ((flags & O_NONBLOCK) ? O_NONBLOCK : 0);
    int fd = posix_fd_install(p, f, (flags & O_CLOEXEC) ? FD_CLOEXEC : 0);
    if (fd < 0) posix_file_unref(f);
    return fd;
}

int64_t posix_sys_inotify_add_watch(posix_proc_t *p, int fd, uint64_t path_va, uint32_t mask) {
    (void)mask;
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (f->kind != PFD_INOTIFY || f->obj_id < 0 || f->obj_id >= POSIX_MAX_INOTIFYS)
        return -EINVAL;
    char path[192];
    if (posix_ucstr_in(path, sizeof(path), path_va) < 0) return -EFAULT;
    pinotify_t *ino = &s_inotifys[f->obj_id];
    uint64_t fl = sched_irq_save();
    spin_lock(&ino->lock);
    int32_t wd = ino->next_wd++;
    if (ino->next_wd <= 0) ino->next_wd = 1;
    spin_unlock(&ino->lock);
    sched_irq_restore(fl);
    return (int64_t)wd;
}

int64_t posix_sys_inotify_rm_watch(posix_proc_t *p, int fd, int32_t wd) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    if (f->kind != PFD_INOTIFY || wd < 1) return -EINVAL;
    return 0;
}

int64_t posix_sys_statfs(uint64_t buf_va) {
    if (!buf_va) return -EFAULT;
    int64_t st[15]; /* Linux x86-64 struct statfs = 120 bytes */
    memset(st, 0, sizeof(st));
    st[0] = 0xEF53;   /* f_type (EXT2/3/4 super magic) */
    st[1] = 4096;     /* f_bsize */
    st[2] = 65536;    /* f_blocks (~256 MB) */
    st[3] = 32768;    /* f_bfree (~128 MB) */
    st[4] = 32768;    /* f_bavail */
    st[5] = 512;      /* f_files */
    st[6] = 256;      /* f_ffree */
    st[8] = 63;       /* f_namelen */
    st[9] = 4096;     /* f_frsize */
    if (posix_ucopy_out(buf_va, st, sizeof(st)) < 0) return -EFAULT;
    return 0;
}

static int dsp_handle_ioctl(int slot_idx, uint32_t req32, int *ival, oss_audio_buf_info_t *osp) {
    if (slot_idx < 0 || slot_idx >= AUDIO_MIX_SLOTS) return -EBADF;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_dsp_lock);
    if (!s_dsp_slots[slot_idx].used || s_dsp_slots[slot_idx].mix_slot < 0) {
        spin_unlock(&s_dsp_lock);
        sched_irq_restore(fl);
        return -EBADF;
    }
    int mix_slot = s_dsp_slots[slot_idx].mix_slot;
    uint32_t rate = s_dsp_slots[slot_idx].rate;
    int channels = s_dsp_slots[slot_idx].channels;
    int bits = s_dsp_slots[slot_idx].bits;
    int reconfig = 0;
    int rc = 0;

    switch (req32) {
    case OSS_SNDCTL_DSP_RESET:
        reconfig = 1;
        break;
    case OSS_SNDCTL_DSP_SYNC:
        break;
    case OSS_SNDCTL_DSP_SETFMT: {
        int fmt = *ival;
        if (fmt == OSS_AFMT_QUERY) {
            *ival = (bits == 8) ? OSS_AFMT_U8 : OSS_AFMT_S16_LE;
        } else {
            if (fmt == OSS_AFMT_U8) bits = 8;
            else { bits = 16; *ival = OSS_AFMT_S16_LE; }
            s_dsp_slots[slot_idx].bits = bits;
            reconfig = 1;
        }
        break;
    }
    case OSS_SNDCTL_DSP_CHANNELS: {
        int ch = *ival;
        if (ch != 0) {
            if (ch < 1) ch = 1;
            if (ch > 2) ch = 2;
            channels = ch;
            s_dsp_slots[slot_idx].channels = channels;
            reconfig = 1;
        }
        *ival = channels;
        break;
    }
    case OSS_SNDCTL_DSP_STEREO: {
        int st = *ival;
        channels = st ? 2 : 1;
        s_dsp_slots[slot_idx].channels = channels;
        reconfig = 1;
        *ival = (channels == 2) ? 1 : 0;
        break;
    }
    case OSS_SNDCTL_DSP_SPEED: {
        int spd = *ival;
        if (spd > 0) {
            if (spd < 8000) spd = 8000;
            if (spd > 96000) spd = 96000;
            rate = (uint32_t)spd;
            s_dsp_slots[slot_idx].rate = rate;
            reconfig = 1;
        }
        *ival = (int)rate;
        break;
    }
    case OSS_SNDCTL_DSP_GETFMTS:
        *ival = OSS_AFMT_S16_LE | OSS_AFMT_U8;
        break;
    case OSS_SNDCTL_DSP_GETBLKSIZE:
        *ival = 4096;
        break;
    case OSS_SNDCTL_DSP_GETODELAY:
        break;
    case OSS_SNDCTL_DSP_GETOSPACE:
        break;
    default:
        rc = -ENOTTY;
        break;
    }
    spin_unlock(&s_dsp_lock);
    sched_irq_restore(fl);

    if (rc != 0) return rc;
    if (reconfig) {
        if (audio_mix_reconfig(mix_slot, rate, (uint8_t)channels, (uint8_t)bits) != 0) {
            return -EIO;
        }
    } else if (req32 == OSS_SNDCTL_DSP_SYNC) {
        audio_service();
    } else if (req32 == OSS_SNDCTL_DSP_GETODELAY) {
        *ival = (int)audio_mix_buffered(mix_slot);
    } else if (req32 == OSS_SNDCTL_DSP_GETOSPACE) {
        uint32_t free_b = audio_mix_free(mix_slot);
        uint32_t frag = 4096u;
        uint32_t tot_b = AUDIO_MIX_RING_BYTES;
        osp->fragsize = (int)frag;
        osp->fragstotal = (int)(tot_b / frag);
        osp->bytes = (int)free_b;
        osp->fragments = (int)(free_b / frag);
    }
    return 0;
}

int posix_dsp_selftest(void) {
    if (!audio_present()) return 0;

    int mix0 = audio_mix_open(48000u, 2u, 16u);
    int mix1 = audio_mix_open(22050u, 1u, 8u);
    if (mix0 < 0 || mix1 < 0 || mix0 == mix1) {
        if (mix0 >= 0) audio_mix_close(mix0);
        if (mix1 >= 0) audio_mix_close(mix1);
        return -1;
    }

    int s0 = -1, s1 = -1;
    uint64_t fl = sched_irq_save();
    spin_lock(&s_dsp_lock);
    for (int i = 0; i < AUDIO_MIX_SLOTS; i++) {
        if (!s_dsp_slots[i].used) {
            if (s0 < 0) {
                s0 = i;
                s_dsp_slots[i].used = 1;
                s_dsp_slots[i].mix_slot = mix0;
                s_dsp_slots[i].rate = 48000u;
                s_dsp_slots[i].channels = 2;
                s_dsp_slots[i].bits = 16;
            } else if (s1 < 0) {
                s1 = i;
                s_dsp_slots[i].used = 1;
                s_dsp_slots[i].mix_slot = mix1;
                s_dsp_slots[i].rate = 22050u;
                s_dsp_slots[i].channels = 1;
                s_dsp_slots[i].bits = 8;
                break;
            }
        }
    }
    spin_unlock(&s_dsp_lock);
    sched_irq_restore(fl);

    if (s0 < 0 || s1 < 0) {
        if (s0 >= 0) dsp_close_obj(s0); else audio_mix_close(mix0);
        if (s1 >= 0) dsp_close_obj(s1); else audio_mix_close(mix1);
        return -1;
    }

    int fmt0 = OSS_AFMT_S16_LE, ch0 = 2, spd0 = 44100;
    int fmt1 = OSS_AFMT_U8, ch1 = 1, spd1 = 11025;
    oss_audio_buf_info_t bi;
    memset(&bi, 0, sizeof(bi));

    int ok = 1;
    if (dsp_handle_ioctl(s0, OSS_SNDCTL_DSP_SETFMT, &fmt0, &bi) != 0 || fmt0 != OSS_AFMT_S16_LE) ok = 0;
    if (dsp_handle_ioctl(s0, OSS_SNDCTL_DSP_CHANNELS, &ch0, &bi) != 0 || ch0 != 2) ok = 0;
    if (dsp_handle_ioctl(s0, OSS_SNDCTL_DSP_SPEED, &spd0, &bi) != 0 || spd0 != 44100) ok = 0;
    if (dsp_handle_ioctl(s0, OSS_SNDCTL_DSP_GETOSPACE, &fmt0, &bi) != 0 || bi.bytes <= 0 || bi.fragsize != 4096) ok = 0;

    if (dsp_handle_ioctl(s1, OSS_SNDCTL_DSP_SETFMT, &fmt1, &bi) != 0 || fmt1 != OSS_AFMT_U8) ok = 0;
    if (dsp_handle_ioctl(s1, OSS_SNDCTL_DSP_CHANNELS, &ch1, &bi) != 0 || ch1 != 1) ok = 0;
    if (dsp_handle_ioctl(s1, OSS_SNDCTL_DSP_SPEED, &spd1, &bi) != 0 || spd1 != 11025) ok = 0;
    if (dsp_handle_ioctl(s1, OSS_SNDCTL_DSP_GETOSPACE, &fmt1, &bi) != 0 || bi.bytes <= 0 || bi.fragsize != 4096) ok = 0;

    uint8_t pcm0[512];
    uint8_t pcm1[256];
    memset(pcm0, 0, sizeof(pcm0));
    memset(pcm1, 128, sizeof(pcm1));
    if (audio_mix_write(mix0, pcm0, sizeof(pcm0)) != (int)sizeof(pcm0)) ok = 0;
    if (audio_mix_write(mix1, pcm1, sizeof(pcm1)) != (int)sizeof(pcm1)) ok = 0;

    dsp_close_obj(s0);
    dsp_close_obj(s1);
    return ok ? 0 : -1;
}

int64_t posix_sys_ioctl(posix_proc_t *p, int fd, uint64_t req, uint64_t arg) {
    posix_file_t *f = posix_fd_get(p, fd);
    if (!f) return -EBADF;
    uint32_t req32 = (uint32_t)req;
    if (req32 == 0x5421u /* FIONBIO */) {
        int val = 0;
        if (!arg || posix_ucopy_in(&val, arg, 4) < 0) return -EFAULT;
        if (val) f->flags |= O_NONBLOCK;
        else f->flags &= ~O_NONBLOCK;
        return 0;
    }
    if (req32 == 0x541Bu /* FIONREAD */) {
        int avail = 0;
        switch (f->kind) {
        case PFD_PIPE_R:
        case PFD_PIPE_W: {
            if (f->obj_id < 0 || f->obj_id >= POSIX_MAX_PIPES) return -EBADF;
            ppipe_t *pp = &s_pipes[f->obj_id];
            uint64_t fl = sched_irq_save();
            spin_lock(&pp->lock);
            avail = pp->used ? (int)pp->count : 0;
            spin_unlock(&pp->lock);
            sched_irq_restore(fl);
            break;
        }
        case PFD_SOCK_UNIX:
        case PFD_SOCK_INET:
            avail = posix_sock_rx_avail(f->kind, f->obj_id);
            break;
        case PFD_AFS: {
            uint32_t sz = f->afs_handle ? afs_handle_size(f->afs_handle) : 0;
            avail = (f->offset < sz) ? (int)(sz - f->offset) : 0;
            break;
        }
        case PFD_VFILE:
            avail = (f->vdata && f->offset < f->vlen) ? (int)(f->vlen - f->offset) : 0;
            break;
        case PFD_SHM: {
            uint64_t sz = posix_shm_size(f->obj_id);
            if (f->offset < sz) {
                uint64_t rem = sz - f->offset;
                avail = (rem > 0x7FFFFFFFull) ? 0x7FFFFFFF : (int)rem;
            }
            break;
        }
        default:
            return -ENOTTY;
        }
        if (!arg || posix_ucopy_out(arg, &avail, sizeof(avail)) < 0) return -EFAULT;
        return 0;
    }
    if (req32 == 0x5413u /* TIOCGWINSZ */ && f->kind == PFD_CONSOLE) {
        uint16_t ws[4] = { 25, 80, 0, 0 };
        posix_ucopy_out(arg, ws, sizeof(ws));
        return 0;
    }
    if (dsp_is_file(f)) {
        int ival = 0;
        oss_audio_buf_info_t osp;
        memset(&osp, 0, sizeof(osp));
        if (req32 == OSS_SNDCTL_DSP_SETFMT || req32 == OSS_SNDCTL_DSP_CHANNELS ||
            req32 == OSS_SNDCTL_DSP_STEREO || req32 == OSS_SNDCTL_DSP_SPEED) {
            if (!arg || posix_ucopy_in(&ival, arg, sizeof(ival)) < 0) return -EFAULT;
        }
        int rc = dsp_handle_ioctl(f->obj_id, req32, &ival, &osp);
        if (rc != 0) return rc;
        if (req32 == OSS_SNDCTL_DSP_GETOSPACE) {
            if (!arg || posix_ucopy_out(arg, &osp, sizeof(osp)) < 0) return -EFAULT;
        } else if (req32 != OSS_SNDCTL_DSP_RESET && req32 != OSS_SNDCTL_DSP_SYNC) {
            if (arg && posix_ucopy_out(arg, &ival, sizeof(ival)) < 0) return -EFAULT;
        }
        return 0;
    }
    return -ENOTTY;
}
