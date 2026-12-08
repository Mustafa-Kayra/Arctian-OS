/* POSIX Surec, Cekirdek Thread, TLS (arch_prctl) ve Futex alt sistemi.
 *
 * Desteklenenler:
 *   - Izole 64-bit adres alanli surecler (posix_proc_t)
 *   - Gercek cekirdek thread'leri (clone CLONE_VM|CLONE_THREAD|CLONE_SETTLS)
 *   - fork / vfork (MAP_PRIVATE kopya, MAP_SHARED/SHM paylasim, FD refcount)
 *   - execve (AFS'den ELF64 yukleme, FD_CLOEXEC temizleme)
 *   - wait4 / waitpid (WNOHANG, -1 / belirli PID, zombi toplama)
 *   - exit / exit_group (CLONE_CHILD_CLEARTID + futex wake -> pthread_join)
 *   - arch_prctl (ARCH_SET_FS / ARCH_GET_FS)
 *   - futex (WAIT / WAKE / REQUEUE / CMP_REQUEUE, fiziksel adres tablosu,
 *            zaman asimli bekleme -> pthread_mutex / cond / sem)
 */
#include "posix.h"
#include "alloc.h"
#include "afs.h"
#include "av.h"
#include "caps.h"
#include "clock.h"
#include "percpu.h"
#include "percpu_gdt.h"
#include "serial.h"
#include "wlf.h"
#include <string.h>

_Static_assert(sizeof(posix_siginfo_t) == 128, "posix_siginfo_t 128 bayt olmali");
_Static_assert(offsetof(posix_ucontext_t, uc_sigmask) == 296, "ucontext uc_sigmask offset 296");
_Static_assert(offsetof(posix_sigframe_t, uc) == 8, "sigframe uc offset 8");
_Static_assert(offsetof(posix_sigframe_t, info) == 8 + sizeof(posix_ucontext_t), "sigframe info offset");

static int posix_kill_proc_immediate(int pid, int exit_code, int term_sig, int reap_if_zombie);
static int posix_has_actionable_signal(posix_thr_t *t, posix_proc_t *p);

/* E2B: Dinamik kmalloc dilimli POSIX surec/thread/futex tablolari (sabit 32/256 siniri yok) */
#define PPROC_CHUNK_SHIFT 3u
#define PPROC_CHUNK_SIZE  (1u << PPROC_CHUNK_SHIFT) /* 8 surec / dilim */
#define PPROC_CHUNK_MASK  (PPROC_CHUNK_SIZE - 1u)
#define PPROC_MAX_CHUNKS  256u                      /* 2048 surece kadar dinamik */

#define PTHR_CHUNK_SHIFT  5u
#define PTHR_CHUNK_SIZE   (1u << PTHR_CHUNK_SHIFT)  /* 32 thread / dilim */
#define PTHR_CHUNK_MASK   (PTHR_CHUNK_SIZE - 1u)
#define PTHR_MAX_CHUNKS   256u                      /* 8192 thread'e kadar dinamik */

#define FWAIT_CHUNK_SHIFT 6u
#define FWAIT_CHUNK_SIZE  (1u << FWAIT_CHUNK_SHIFT) /* 64 bekleyen / dilim */
#define FWAIT_CHUNK_MASK  (FWAIT_CHUNK_SIZE - 1u)
#define FWAIT_MAX_CHUNKS  32u                       /* 2048 bekleyene kadar dinamik */

static posix_proc_t     *s_pproc_chunks[PPROC_MAX_CHUNKS];
static volatile uint32_t s_pproc_num_chunks = 0;
static volatile int      s_pproc_cap = 0;

static posix_thr_t      *s_pthr_chunks[PTHR_MAX_CHUNKS];
static volatile uint32_t s_pthr_num_chunks = 0;
static volatile int      s_pthr_cap = 0;

static spinlock_t        s_ptab_lock;
static int               s_next_tid = 1000;
#define ELF_LOADER_SLOTS 32
static sched_tid_t       s_elf_loader_tids[ELF_LOADER_SLOTS];

static void fwait_clear_tid(sched_tid_t tid);

/* ---- Futex bekleme kuyrugu (fiziksel adres tabanli -> MAP_SHARED uyumlu) ---- */
typedef struct {
    volatile int used;
    uint64_t     phys;
    sched_tid_t  sched_tid;
    volatile int woken;
} futex_waiter_t;

static futex_waiter_t   *s_fwait_chunks[FWAIT_MAX_CHUNKS];
static volatile uint32_t s_fwait_num_chunks = 0;
static volatile int      s_fwait_cap = 0;
static spinlock_t        s_futex_lock;

static inline posix_proc_t *pproc_slot(int i) {
    int cap = __atomic_load_n(&s_pproc_cap, __ATOMIC_ACQUIRE);
    if (i < 0 || i >= cap) return 0;
    posix_proc_t *ch = s_pproc_chunks[(uint32_t)i >> PPROC_CHUNK_SHIFT];
    return ch ? &ch[(uint32_t)i & PPROC_CHUNK_MASK] : 0;
}

static inline posix_thr_t *pthr_slot(int i) {
    int cap = __atomic_load_n(&s_pthr_cap, __ATOMIC_ACQUIRE);
    if (i < 0 || i >= cap) return 0;
    posix_thr_t *ch = s_pthr_chunks[(uint32_t)i >> PTHR_CHUNK_SHIFT];
    return ch ? &ch[(uint32_t)i & PTHR_CHUNK_MASK] : 0;
}

static inline futex_waiter_t *fwait_slot(int i) {
    int cap = __atomic_load_n(&s_fwait_cap, __ATOMIC_ACQUIRE);
    if (i < 0 || i >= cap) return 0;
    futex_waiter_t *ch = s_fwait_chunks[(uint32_t)i >> FWAIT_CHUNK_SHIFT];
    return ch ? &ch[(uint32_t)i & FWAIT_CHUNK_MASK] : 0;
}

static void posix_reap_elf_loaders(void) {
    sched_tid_t self = sched_current();
    sched_tid_t batch[ELF_LOADER_SLOTS];
    int bn = 0;
    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    for (int i = 0; i < ELF_LOADER_SLOTS; i++) {
        sched_tid_t tid = s_elf_loader_tids[i];
        if (tid > 0 && tid != self && sched_state(tid) == TASK_DONE) {
            batch[bn++] = tid;
            s_elf_loader_tids[i] = 0;
        }
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);
    for (int i = 0; i < bn; i++) {
        sched_reap(batch[i]);
    }
}

/* Cikis yapmis (used == 2) posix_thr_t girdilerinin cekirdek yiginlarini
 * (32 KB) ve sched_task_t yuvalarini guvenli sekilde geri kazanir. */
static void posix_reap_dead_tids(void) {
    posix_reap_elf_loaders();
    for (;;) {
        sched_tid_t batch[32];
        int bn = 0;
        uint64_t f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        int tcap = s_pthr_cap;
        for (int i = 0; i < tcap && bn < 32; i++) {
            posix_thr_t *t = pthr_slot(i);
            if (t && t->used == 2 && t->sched_tid > 0) {
                if (sched_state(t->sched_tid) == TASK_DONE) {
                    batch[bn++] = t->sched_tid;
                    t->sched_tid = 0;
                    t->proc = 0;
                    t->used = 0;
                }
            }
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        if (bn == 0) break;
        for (int i = 0; i < bn; i++) {
            sched_reap(batch[i]);
        }
    }
}

static void posix_reap_proc_exit_tid(sched_tid_t exit_stid) {
    if (exit_stid <= 0) return;
    int claimed = 0;
    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    int tcap = s_pthr_cap;
    for (int i = 0; i < tcap; i++) {
        posix_thr_t *t = pthr_slot(i);
        if (t && t->used == 2 && t->sched_tid == exit_stid) {
            t->sched_tid = 0;
            t->proc = 0;
            t->used = 0;
            claimed = 1;
            break;
        }
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);
    if (claimed) {
        for (int tries = 0; tries < 200000; tries++) {
            if (sched_state(exit_stid) == TASK_DONE) break;
            __asm__ volatile("pause" ::: "memory");
        }
        sched_reap(exit_stid);
    }
}

posix_thr_t *posix_cur_thr(void) {
    return (posix_thr_t *)sched_posix_thr_current();
}

posix_proc_t *posix_cur_proc(void) {
    posix_thr_t *t = posix_cur_thr();
    return t ? t->proc : 0;
}

static posix_proc_t *pproc_alloc(int ppid, const char *name) {
    posix_reap_dead_tids();
    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    posix_proc_t *p = 0;

    for (;;) {
        int cap = s_pproc_cap;
        for (int i = 0; i < cap; i++) {
            posix_proc_t *cand = pproc_slot(i);
            if (cand && !cand->used) {
                p = cand;
                break;
            }
        }
        if (p) break;

        uint32_t nc = s_pproc_num_chunks;
        if (nc >= PPROC_MAX_CHUNKS) break;

        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        posix_proc_t *new_ch = (posix_proc_t *)kmalloc(sizeof(posix_proc_t) * PPROC_CHUNK_SIZE);
        f = sched_irq_save();
        if (!new_ch) {
            spin_lock(&s_ptab_lock);
            break;
        }
        memset(new_ch, 0, sizeof(posix_proc_t) * PPROC_CHUNK_SIZE);

        spin_lock(&s_ptab_lock);
        if (s_pproc_num_chunks == nc && s_pproc_num_chunks < PPROC_MAX_CHUNKS) {
            s_pproc_chunks[s_pproc_num_chunks++] = new_ch;
            __atomic_store_n(&s_pproc_cap, (int)(s_pproc_num_chunks * PPROC_CHUNK_SIZE), __ATOMIC_RELEASE);
            p = &new_ch[0];
            break;
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        kfree(new_ch);
        f = sched_irq_save();
        spin_lock(&s_ptab_lock);
    }

    if (p) {
        memset(p, 0, sizeof(*p));
        p->used = 1;
        p->pid = s_next_tid++;
        p->ppid = ppid;
        p->pgid = p->pid;
        p->state = 1;
        p->nthreads = 0;
        p->uid = (uint16_t)caps_uid();
        p->euid = p->uid;
        p->gid = (uint16_t)caps_gid();
        p->egid = p->gid;
        p->cap_mask = CAP_FS | CAP_NET | CAP_GFX | CAP_AUDIO;
        p->dumpable = 1u;
        p->no_new_privs = 0u;
        spin_init(&p->lock);
        waitq_init(&p->wait_wq);
        strcpy(p->cwd, "/");
        if (name) {
            size_t n = strlen(name);
            if (n >= sizeof(p->name)) n = sizeof(p->name) - 1;
            memcpy(p->name, name, n);
            p->name[n] = 0;
        }
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);
    return p;
}

static posix_thr_t *pthr_alloc(posix_proc_t *p) {
    posix_reap_dead_tids();
    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    posix_thr_t *t = 0;

    for (;;) {
        int cap = s_pthr_cap;
        for (int i = 0; i < cap; i++) {
            posix_thr_t *cand = pthr_slot(i);
            if (cand && !cand->used) {
                t = cand;
                break;
            }
        }
        if (t) break;

        uint32_t nc = s_pthr_num_chunks;
        if (nc >= PTHR_MAX_CHUNKS) break;

        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        posix_thr_t *new_ch = (posix_thr_t *)kmalloc(sizeof(posix_thr_t) * PTHR_CHUNK_SIZE);
        f = sched_irq_save();
        if (!new_ch) {
            spin_lock(&s_ptab_lock);
            break;
        }
        memset(new_ch, 0, sizeof(posix_thr_t) * PTHR_CHUNK_SIZE);

        spin_lock(&s_ptab_lock);
        if (s_pthr_num_chunks == nc && s_pthr_num_chunks < PTHR_MAX_CHUNKS) {
            s_pthr_chunks[s_pthr_num_chunks++] = new_ch;
            __atomic_store_n(&s_pthr_cap, (int)(s_pthr_num_chunks * PTHR_CHUNK_SIZE), __ATOMIC_RELEASE);
            t = &new_ch[0];
            break;
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        kfree(new_ch);
        f = sched_irq_save();
        spin_lock(&s_ptab_lock);
    }

    if (t) {
        memset(t, 0, sizeof(*t));
        t->used = 1;
        t->tid = (p->nthreads == 0) ? p->pid : s_next_tid++;
        t->proc = p;
        t->altstack.ss_flags = SS_DISABLE;
        if (p->name[0]) {
            size_t cn = strlen(p->name);
            if (cn > 15u) cn = 15u;
            memcpy(t->comm, p->name, cn);
            t->comm[cn] = 0;
        }
        p->nthreads++;
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);
    return t;
}

static posix_proc_t *pproc_find_locked(int pid) {
    int cap = s_pproc_cap;
    for (int i = 0; i < cap; i++) {
        posix_proc_t *p = pproc_slot(i);
        if (p && p->used && p->pid == pid) return p;
    }
    return 0;
}

static void posix_notify_parent_locked(posix_proc_t *par, int *wake_list, int *wn, int max_w) {
    if (!par) return;
    if (par->state == 1) {
        spin_lock(&par->lock);
        uint64_t chld_h = par->sig_actions[SIGCHLD - 1].sa_handler;
        if (chld_h != SIG_IGN) {
            par->pending_sigs |= (1ull << (SIGCHLD - 1));
            if (chld_h > SIG_IGN) {
                int tcap = s_pthr_cap;
                for (int j = 0; j < tcap && *wn < max_w; j++) {
                    posix_thr_t *pt = pthr_slot(j);
                    if (pt && pt->used == 1 && pt->proc == par && pt->sched_tid > 0 &&
                        !(pt->sig_mask & (1ull << (SIGCHLD - 1)))) {
                        wake_list[(*wn)++] = pt->sched_tid;
                        break;
                    }
                }
            }
        }
        spin_unlock(&par->lock);
    }
    int w;
    while ((w = waitq_pop(&par->wait_wq)) >= 0 && *wn < max_w) {
        wake_list[(*wn)++] = w;
    }
}

/* Yeni ring-3 gorevinin kernel giris trampolini: TSS/percpu/FS_BASE ayarla
 * ve posix_enter_user(&t->init_regs) ile CPL3'e gir. */
static void posix_thr_trampoline(void *arg) {
    posix_thr_t *t = (posix_thr_t *)arg;
    while (!__atomic_load_n(&t->start_gate, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause" ::: "memory");
    sched_set_posix_thr(sched_current(), t);
    sched_set_fs_base(t->fs_base);
    sched_set_gs_base(t->gs_base);

    uint32_t ci = percpu_self_index();
    if (ci >= CPU_MAX_APICS) ci = 0;
    uint64_t ktop = sched_kstack_top_current();
    if (ktop) {
        gdt_set_rsp0(ci, ktop);
        percpu_t *pc = percpu_by_index(ci);
        if (pc) pc->syscall_kstack = ktop;
    }

    posix_regs_t regs = t->init_regs;
    posix_enter_user(&regs);
}

static int is_webkit_elf_path(const char *path) {
    if (!path || !path[0]) return 0;
    const char *s = path;
    if ((s[0] == 'C' || s[0] == 'c') && s[1] == ':') s += 2;
    while (*s == '/') s++;
    const char *w = "webkit.elf";
    for (int i = 0; ; i++) {
        char a = s[i];
        char b = w[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return 0;
        if (b == 0) return 1;
    }
}

static void extract_app_basename(const char *path, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!path) return;
    const char *last = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') last = p + 1;
    }
    size_t i = 0;
    for (; last[i] && i + 1 < cap; i++) out[i] = last[i];
    out[i] = 0;
}

static void set_proc_exe_path(posix_proc_t *p, const char *path) {
    if (!p) return;
    if (!path || !path[0]) {
        strcpy(p->exe_path, "/elf");
        return;
    }
    const char *s = path;
    if ((s[0] == 'C' || s[0] == 'c') && s[1] == ':' && s[2] == '/')
        s += 2; /* keep leading '/' */
    size_t pos = 0;
    if (s[0] != '/') p->exe_path[pos++] = '/';
    for (size_t i = 0; s[i] && pos + 1 < sizeof(p->exe_path); i++)
        p->exe_path[pos++] = s[i];
    p->exe_path[pos] = 0;
}

static int spawn_elf_common(const char *name,
                            const uint8_t *elf_mem, void *afs_handle,
                            uint64_t base_off, uint64_t size,
                            char *const argv[], int argc,
                            uint8_t is_system, const char *app_name) {
    if ((!elf_mem && !afs_handle) || size < 64) return -ENOEXEC;
    posix_proc_t *p = pproc_alloc(1, name ? name : "elf");
    if (!p) return -ENOMEM;
    set_proc_exe_path(p, name ? name : "/elf");
    p->is_system = is_system ? 1u : 0u;
    if (app_name && app_name[0]) {
        size_t al = strlen(app_name);
        if (al >= sizeof(p->app_name)) al = sizeof(p->app_name) - 1;
        memcpy(p->app_name, app_name, al);
        p->app_name[al] = 0;
    } else {
        extract_app_basename(name ? name : "elf", p->app_name, sizeof(p->app_name));
    }

    p->space = vmm_space_create();
    if (!p->space) { p->used = 0; return -ENOMEM; }
    if (posix_vm_init_proc(p) < 0) {
        vmm_space_destroy(p->space);
        p->space = 0;
        p->used = 0;
        return -ENOMEM;
    }
    posix_fd_init_stdio(p);

    char *def_argv[2] = { (char *)(name ? name : "elf"), 0 };
    char *def_envp[3] = { "PATH=/bin:/", "HOME=/", "TERM=arctian" };
    posix_elf_info_t info;
    int rc;
    if (afs_handle) {
        rc = posix_elf_load_afs_off(p, afs_handle, base_off, size,
                                    (argv && argc > 0) ? argv : def_argv,
                                    (argv && argc > 0) ? argc : 1,
                                    def_envp, 3, &info);
    } else {
        rc = posix_elf_load(p, elf_mem, size,
                            (argv && argc > 0) ? argv : def_argv,
                            (argv && argc > 0) ? argc : 1,
                            def_envp, 3, &info);
    }
    if (rc < 0) {
        posix_fd_close_all(p, 0);
        posix_vm_destroy_proc(p);
        p->used = 0;
        return rc;
    }

    posix_thr_t *t = pthr_alloc(p);
    if (!t) {
        posix_fd_close_all(p, 0);
        posix_vm_destroy_proc(p);
        p->used = 0;
        return -ENOMEM;
    }

    memset(&t->init_regs, 0, sizeof(t->init_regs));
    t->init_regs.rip = info.entry;
    t->init_regs.rsp = info.user_rsp;
    t->init_regs.cs  = 0x23;
    t->init_regs.ss  = 0x1B;
    t->init_regs.rflags = 0x202;  /* IF=1 */

    t->sched_tid = 0;
    t->start_gate = 0;
    sched_tid_t stid = sched_spawn_ex(p->name, posix_thr_trampoline, t, p->space);
    if (stid < 0) {
        t->used = 0;
        posix_fd_close_all(p, 0);
        posix_vm_destroy_proc(p);
        p->used = 0;
        return -ENOMEM;
    }
    __atomic_store_n(&t->sched_tid, stid, __ATOMIC_RELEASE);
    __atomic_store_n(&t->start_gate, 1, __ATOMIC_RELEASE);
    return p->pid;
}

int posix_spawn_elf_mem(const char *name, const uint8_t *elf, uint64_t size,
                        char *const argv[], int argc) {
    return spawn_elf_common(name, elf, 0, 0ull, size, argv, argc, 0u, name);
}

/* AFS yolundan ELF64 veya .wlf tutamagi bul (boyut siniri yok; akisli yuklenir). */
static void *find_afs_elf(const char *path, uint64_t *sz_out) {
    if (!path || !sz_out) return 0;
    asi_stat_t ast;
    memset(&ast, 0, sizeof(ast));
    void *h = posix_afs_lookup(path, 1, 0, 0, &ast, 0);
    if (!h) {
        char clean[192];
        const char *p = path;
        if (p[0] == '/') p++;
        size_t n = strlen(p);
        if (n < sizeof(clean)) {
            memcpy(clean, p, n + 1);
            h = afs_find_handle(path);
            if (!h) h = afs_find_handle(clean);
            if (!h) {
                char cpath[200];
                cpath[0] = 'C'; cpath[1] = ':'; cpath[2] = '/';
                if (n + 4 <= sizeof(cpath)) {
                    memcpy(cpath + 3, clean, n + 1);
                    h = afs_find_handle(cpath);
                }
            }
        }
        if (h && afs_stat_handle(h, &ast) != 0) return 0;
    }
    if (!h) return 0;
    if (ast.is_dir || ast.size < 64u) return 0;
    *sz_out = (uint64_t)ast.size;
    return h;
}

static void copy_wlf_label(const char *src, size_t max_src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!src) return;
    size_t i = 0;
    for (; i < max_src && i + 1 < cap && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

/* Ilk 64 bayta bak: ham ELF64 (\x7FELF -> base=0) veya WLF_FLAG_RING3_ELF
 * tasiyan .wlf konteyneri (base=payload_off, size=payload_len). */
static int resolve_afs_elf_slice(const char *path, void *afs_h, uint64_t file_sz,
                                 uint64_t *base_off_out, uint64_t *elf_sz_out,
                                 uint8_t *is_sys_out, char *app_name_out, size_t app_name_cap) {
    if (!afs_h || !base_off_out || !elf_sz_out || file_sz < 64u) return -ENOEXEC;
    uint8_t peek[64];
    if (afs_read_at(afs_h, peek, sizeof(peek), 0) != (uint32_t)sizeof(peek))
        return -EIO;

    if (peek[0] == 0x7Fu && peek[1] == 'E' && peek[2] == 'L' && peek[3] == 'F') {
        *base_off_out = 0ull;
        *elf_sz_out = file_sz;
        if (is_sys_out) *is_sys_out = is_webkit_elf_path(path) ? 1u : 0u;
        if (app_name_out && app_name_cap > 0) extract_app_basename(path, app_name_out, app_name_cap);
        return 0;
    }

    uint32_t magic = (uint32_t)peek[0] | ((uint32_t)peek[1] << 8) |
                     ((uint32_t)peek[2] << 16) | ((uint32_t)peek[3] << 24);
    if (magic == WLF_MAGIC) {
        if (file_sz < WLF_HEADER_SIZE) return -ENOEXEC;
        wlf_header_t wh;
        if (afs_read_at(afs_h, &wh, sizeof(wh), 0) != (uint32_t)sizeof(wh))
            return -EIO;
        if (wh.magic != WLF_MAGIC || wh.version != WLF_VERSION) return -ENOEXEC;
        if (!(wh.flags & WLF_FLAG_RING3_ELF)) return -ENOEXEC;
        if (wh.payload_off < WLF_HEADER_SIZE || wh.payload_len < 64u) return -ENOEXEC;
        if ((uint64_t)wh.payload_off + (uint64_t)wh.payload_len > file_sz) return -ENOEXEC;

        uint8_t em[4];
        if (afs_read_at(afs_h, em, sizeof(em), wh.payload_off) != (uint32_t)sizeof(em))
            return -EIO;
        if (em[0] != 0x7Fu || em[1] != 'E' || em[2] != 'L' || em[3] != 'F')
            return -ENOEXEC;

        *base_off_out = (uint64_t)wh.payload_off;
        *elf_sz_out = (uint64_t)wh.payload_len;
        if (is_sys_out) *is_sys_out = ((wh.flags & WLF_FLAG_SYSTEM) != 0) ? 1u : 0u;
        if (app_name_out && app_name_cap > 0) {
            if (wh.title[0]) copy_wlf_label(wh.title, sizeof(wh.title), app_name_out, app_name_cap);
            else if (wh.name[0]) copy_wlf_label(wh.name, sizeof(wh.name), app_name_out, app_name_cap);
            else extract_app_basename(path, app_name_out, app_name_cap);
        }
        return 0;
    }

    return -ENOEXEC;
}

typedef struct {
    char     path[192];
    void    *afs_h;
    uint64_t base_off;
    uint64_t sz;
    int      argc;
    uint8_t  is_system;
    char     app_name[48];
    char     args[8][96];
} async_elf_job_t;

static void async_elf_loader_fn(void *arg) {
    async_elf_job_t *job = (async_elf_job_t *)arg;
    if (job) {
        char *argv_ptrs[9];
        int ac = job->argc;
        if (ac < 0) ac = 0;
        if (ac > 8) ac = 8;
        for (int i = 0; i < ac; i++) argv_ptrs[i] = job->args[i];
        argv_ptrs[ac] = 0;
        spawn_elf_common(job->path, 0, job->afs_h, job->base_off, job->sz,
                         ac > 0 ? argv_ptrs : 0, ac,
                         job->is_system, job->app_name);
        kfree(job);
    }
    sched_exit();
}

int posix_spawn_elf_path(const char *path, char *const argv[], int argc) {
    if (!path) return -EINVAL;
    uint64_t file_sz = 0, base_off = 0, elf_sz = 0;
    void *h = find_afs_elf(path, &file_sz);
    if (!h) return -ENOENT;
    uint8_t is_sys = 0;
    char app_name[48];
    app_name[0] = 0;
    int rrc = resolve_afs_elf_slice(path, h, file_sz, &base_off, &elf_sz,
                                    &is_sys, app_name, sizeof(app_name));
    if (rrc < 0) return rrc;

    /* Arctian Shield: calistirma oncesi antivirus kapisi (sistem uygulamalari haric) */
    if (av_is_enabled() && !is_sys) {
        char threat[64];
        if (av_scan_file(path, threat, sizeof(threat))) {
            serial_printf("[av] TEHDIT ENGELLENDI: %s (%s)\n", path, threat);
            av_record_alert(path, threat);
            return -EACCES;
        }
    }

    /* 1.2 Onplan Koruma: Masaustu kompozitorunden (tid 0) gelen ELF baslatmalarini
     * arkaplan cekirdek is parcasina (SMP'de AP cekirdegine) devret; UI ve fare
     * ELF yuklenirken 1 ms bile donmaz. */
    if (sched_current() == 0) {
        posix_reap_elf_loaders();
        int slot = -1;
        uint64_t lf = sched_irq_save();
        spin_lock(&s_ptab_lock);
        for (int i = 0; i < ELF_LOADER_SLOTS; i++) {
            if (s_elf_loader_tids[i] == 0) {
                s_elf_loader_tids[i] = -1; /* rezerve */
                slot = i;
                break;
            }
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(lf);

        if (slot >= 0) {
            async_elf_job_t *job = (async_elf_job_t *)kmalloc(sizeof(async_elf_job_t));
            if (job) {
                memset(job, 0, sizeof(*job));
                size_t pn = strlen(path);
                if (pn >= sizeof(job->path)) pn = sizeof(job->path) - 1;
                memcpy(job->path, path, pn);
                job->path[pn] = 0;
                job->afs_h = h;
                job->base_off = base_off;
                job->sz = elf_sz;
                job->is_system = is_sys;
                memcpy(job->app_name, app_name, sizeof(job->app_name));
                int ac = (argv && argc > 0) ? argc : 0;
                if (ac > 8) ac = 8;
                job->argc = ac;
                for (int i = 0; i < ac; i++) {
                    if (!argv[i]) { job->argc = i; break; }
                    size_t al = strlen(argv[i]);
                    if (al >= sizeof(job->args[i])) al = sizeof(job->args[i]) - 1;
                    memcpy(job->args[i], argv[i], al);
                    job->args[i][al] = 0;
                }
                sched_tid_t ltid = sched_spawn("elf_loader", async_elf_loader_fn, job);
                if (ltid > 0) {
                    lf = sched_irq_save();
                    spin_lock(&s_ptab_lock);
                    s_elf_loader_tids[slot] = ltid;
                    spin_unlock(&s_ptab_lock);
                    sched_irq_restore(lf);
                    return 0;
                }
                kfree(job);
            }
            lf = sched_irq_save();
            spin_lock(&s_ptab_lock);
            s_elf_loader_tids[slot] = 0;
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(lf);
        }
    }
    return spawn_elf_common(path, 0, h, base_off, elf_sz, argv, argc, is_sys, app_name);
}

/* Kernel icinden bir POSIX surecinin bitmesini bekle (selftest / elfrun icin). */
int posix_wait_pid_kernel(int pid, int *exit_code_out) {
    for (;;) {
        uint64_t f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        posix_proc_t *c = pproc_find_locked(pid);
        if (!c) {
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(f);
            return -ECHILD;
        }
        if (c->state == 2) {
            int code = c->exit_code;
            sched_tid_t exit_stid = c->exit_sched_tid;
            c->exit_sched_tid = 0;
            c->used = 0;
            c->state = 0;
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(f);
            posix_reap_proc_exit_tid(exit_stid);
            posix_reap_dead_tids();
            if (exit_code_out) *exit_code_out = code;
            return pid;
        }
        waitq_add(&c->wait_wq, sched_current());
        sched_prepare_sleep_ms(20);
        spin_unlock(&s_ptab_lock);
        sched_commit_block();
        sched_irq_restore(f);
    }
}

/* ---- fork() / clone(vfork/posix_spawn) ---- */
int64_t posix_sys_fork_ex(posix_regs_t *regs, uint64_t child_stack, uint64_t flags,
                          uint64_t ptid, uint64_t ctid) {
    posix_thr_t *cur_t = posix_cur_thr();
    if (!cur_t || !cur_t->proc) return -ESRCH;
    posix_proc_t *par = cur_t->proc;
    int is_vfork = (flags & CLONE_VFORK) != 0;

    posix_proc_t *ch = pproc_alloc(par->pid, par->name);
    if (!ch) { serial_puts("[fork] fail: pproc_alloc\n"); return -ENOMEM; }
    ch->pgid = par->pgid;
    ch->uid = par->uid;
    ch->euid = par->euid;
    ch->gid = par->gid;
    ch->egid = par->egid;
    ch->cap_mask = par->cap_mask;
    ch->is_system = par->is_system;
    ch->dumpable = par->dumpable;
    ch->no_new_privs = par->no_new_privs;
    memcpy(ch->sig_actions, par->sig_actions, sizeof(ch->sig_actions));
    memcpy(ch->app_name, par->app_name, sizeof(ch->app_name));
    strcpy(ch->cwd, par->cwd);
    strcpy(ch->exe_path, par->exe_path);

    if (is_vfork) {
        /* Gercek vfork: ebeveynin adres alanini gecici paylas, bellek kopyalama */
        ch->space = par->space;
        ch->vmas = par->vmas;
        ch->vma_cap = par->vma_cap;
        ch->brk_base = par->brk_base;
        ch->brk_cur = par->brk_cur;
        ch->mmap_next = par->mmap_next;
        ch->vfork_active = 1;
        ch->vfork_done = 0;
    } else {
        ch->space = vmm_space_create();
        if (!ch->space) { serial_puts("[fork] fail: vmm_space_create\n"); ch->used = 0; return -ENOMEM; }
        if (posix_vm_init_proc(ch) < 0) {
            serial_puts("[fork] fail: vm_init_proc\n");
            vmm_space_destroy(ch->space);
            ch->space = 0;
            ch->used = 0;
            return -ENOMEM;
        }

        uint64_t fl = sched_irq_save();
        spin_lock(&par->lock);
        int vrc = posix_vm_clone(ch, par);
        spin_unlock(&par->lock);
        sched_irq_restore(fl);
        if (vrc < 0) {
            serial_printf("[fork] fail: vm_clone rc=%d\n", vrc);
            posix_vm_destroy_proc(ch);
            ch->used = 0;
            return vrc;
        }
    }

    posix_fd_clone_table(ch, par);

    posix_thr_t *ct = pthr_alloc(ch);
    if (!ct) {
        serial_puts("[fork] fail: pthr_alloc\n");
        posix_fd_close_all(ch, 0);
        if (is_vfork) {
            ch->space = 0;
            ch->vmas = 0;
            ch->vma_cap = 0;
            ch->vfork_active = 0;
        } else {
            posix_vm_destroy_proc(ch);
        }
        ch->used = 0;
        return -ENOMEM;
    }

    ct->fs_base = cur_t->fs_base;
    ct->gs_base = cur_t->gs_base;
    ct->clear_child_tid = (flags & CLONE_CHILD_CLEARTID) ? ctid : 0;
    ct->sig_mask = cur_t->sig_mask;
    ct->altstack = cur_t->altstack;
    memcpy(ct->comm, cur_t->comm, sizeof(ct->comm));
    ct->init_regs = *regs;
    ct->init_regs.rax = 0;  /* fork()/clone() cocukta 0 doner */
    if (child_stack) ct->init_regs.rsp = child_stack;
    ct->init_regs.cs = 0x23;
    ct->init_regs.ss = 0x1B;
    ct->init_regs.rflags |= 0x200;

    int32_t cpid32 = (int32_t)ch->pid;
    if ((flags & CLONE_PARENT_SETTID) && ptid)
        posix_ucopy_out(ptid, &cpid32, 4);
    if ((flags & CLONE_CHILD_SETTID) && ctid) {
        uint64_t pg0 = ctid & ~0xFFFull;
        uint64_t off = ctid & 0xFFFull;
        if (vmm_space_user_range(ctid, 4) && vmm_probe_user(ch->space, pg0, 1)) {
            if (off <= 0xFFCu) {
                uint64_t phys = vmm_translate(ch->space, ctid);
                if (phys) memcpy((void *)(uintptr_t)phys, &cpid32, 4);
            } else if (vmm_probe_user(ch->space, pg0 + 0x1000ull, 1)) {
                uint64_t phys0 = vmm_translate(ch->space, ctid);
                uint64_t phys1 = vmm_translate(ch->space, pg0 + 0x1000ull);
                if (phys0 && phys1) {
                    uint64_t n0 = 0x1000ull - off;
                    const uint8_t *src = (const uint8_t *)&cpid32;
                    memcpy((void *)(uintptr_t)phys0, src, (size_t)n0);
                    memcpy((void *)(uintptr_t)phys1, src + n0, (size_t)(4ull - n0));
                }
            }
        }
    }

    ct->sched_tid = 0;
    ct->start_gate = 0;
    sched_tid_t stid = sched_spawn_ex(ch->name, posix_thr_trampoline, ct, ch->space);
    if (stid < 0) {
        serial_printf("[fork] fail: sched_spawn_ex rc=%d\n", stid);
        ct->used = 0;
        posix_fd_close_all(ch, 0);
        if (is_vfork) {
            ch->space = 0;
            ch->vmas = 0;
            ch->vma_cap = 0;
            ch->vfork_active = 0;
        } else {
            posix_vm_destroy_proc(ch);
        }
        ch->used = 0;
        return -ENOMEM;
    }
    __atomic_store_n(&ct->sched_tid, stid, __ATOMIC_RELEASE);
    __atomic_store_n(&ct->start_gate, 1, __ATOMIC_RELEASE);

    if (is_vfork) {
        for (;;) {
            uint64_t f = sched_irq_save();
            spin_lock(&s_ptab_lock);
            int done = (!ch->used || ch->state != 1 || ch->vfork_done);
            if (done) {
                spin_unlock(&s_ptab_lock);
                sched_irq_restore(f);
                break;
            }
            waitq_add(&ch->wait_wq, sched_current());
            sched_prepare_sleep_ms(10);
            spin_unlock(&s_ptab_lock);
            sched_commit_block();
            sched_irq_restore(f);
        }
    }
    return ch->pid;
}

int64_t posix_sys_fork(posix_regs_t *regs) {
    return posix_sys_fork_ex(regs, 0, 0, 0, 0);
}

/* ---- clone() (gercek cekirdek thread'i veya yeni surec / posix_spawn) ---- */
int64_t posix_sys_clone(posix_regs_t *regs, uint64_t flags, uint64_t child_stack,
                        uint64_t ptid, uint64_t ctid, uint64_t newtls) {
    /* CLONE_THREAD yoksa (orn. fork, vfork, musl posix_spawn CLONE_VM|CLONE_VFORK)
     * izole yeni surec olustur; aksi halde ebeveynin execve/FD tablosu bozulur! */
    if (!(flags & CLONE_THREAD)) {
        return posix_sys_fork_ex(regs, child_stack, flags, ptid, ctid);
    }

    /* Gercek cekirdek thread'i: ayni posix_proc_t + ayni vmm_space_t + ayni FD tablosu */
    posix_thr_t *cur_t = posix_cur_thr();
    if (!cur_t || !cur_t->proc) return -ESRCH;
    if ((flags & CLONE_SETTLS) && newtls >= VMM_USER_TOP) return -EINVAL;
    posix_proc_t *p = cur_t->proc;

    posix_thr_t *nt = pthr_alloc(p);
    if (!nt) return -ENOMEM;

    nt->fs_base = (flags & CLONE_SETTLS) ? newtls : cur_t->fs_base;
    nt->gs_base = cur_t->gs_base;
    nt->clear_child_tid = (flags & CLONE_CHILD_CLEARTID) ? ctid : 0;
    nt->sig_mask = cur_t->sig_mask;
    nt->altstack.ss_sp = 0;
    nt->altstack.ss_flags = SS_DISABLE;
    nt->altstack.ss_size = 0;
    memcpy(nt->comm, cur_t->comm, sizeof(nt->comm));
    nt->init_regs = *regs;
    nt->init_regs.rax = 0;
    if (child_stack) nt->init_regs.rsp = child_stack;
    nt->init_regs.cs = 0x23;
    nt->init_regs.ss = 0x1B;
    nt->init_regs.rflags |= 0x200;

    int32_t tid32 = (int32_t)nt->tid;
    if ((flags & CLONE_PARENT_SETTID) && ptid)
        posix_ucopy_out(ptid, &tid32, 4);
    if ((flags & CLONE_CHILD_SETTID) && ctid)
        posix_ucopy_out(ctid, &tid32, 4);

    nt->sched_tid = 0;
    nt->start_gate = 0;
    sched_tid_t stid = sched_spawn_ex(p->name, posix_thr_trampoline, nt, p->space);
    if (stid < 0) {
        uint64_t f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        nt->used = 0;
        p->nthreads--;
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        return -ENOMEM;
    }
    __atomic_store_n(&nt->sched_tid, stid, __ATOMIC_RELEASE);
    __atomic_store_n(&nt->start_gate, 1, __ATOMIC_RELEASE);
    return nt->tid;
}

static void posix_quiesce_siblings(posix_proc_t *p, posix_thr_t *keep_t) {
    sched_tid_t self_tid = sched_current();
    for (;;) {
        sched_tid_t sib_batch[64];
        int sib_n = 0;
        int wait_spawn = 0;
        uint64_t sf = sched_irq_save();
        spin_lock(&s_ptab_lock);
        int tcap = s_pthr_cap;
        for (int i = 0; i < tcap && sib_n < 64; i++) {
            posix_thr_t *st = pthr_slot(i);
            if (!st || st->used != 1 || st->proc != p || st == keep_t)
                continue;
            sched_tid_t tid = __atomic_load_n(&st->sched_tid, __ATOMIC_ACQUIRE);
            if (tid <= 0) {
                wait_spawn = 1;
                continue;
            }
            st->used = 0;
            st->proc = 0;
            st->sched_tid = 0;
            if (tid != self_tid)
                sib_batch[sib_n++] = tid;
        }
        if (sib_n == 0 && !wait_spawn && keep_t)
            p->nthreads = 1;
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(sf);
        if (sib_n == 0) {
            if (wait_spawn) {
                __asm__ volatile("pause" ::: "memory");
                continue;
            }
            break;
        }
        for (int i = 0; i < sib_n; i++) {
            fwait_clear_tid(sib_batch[i]);
            sched_terminate_task(sib_batch[i]);
            sched_reap(sib_batch[i]);
        }
    }
}

/* ---- execve() ---- */
#define EXEC_MAX_ARGS 64
#define EXEC_MAX_ENVS 64
#define EXEC_STR_MAX  512

int64_t posix_sys_execve(posix_regs_t *regs, uint64_t path_va,
                         uint64_t argv_va, uint64_t envp_va) {
    posix_thr_t *cur_t = posix_cur_thr();
    if (!cur_t || !cur_t->proc) return -ESRCH;
    posix_proc_t *p = cur_t->proc;

    char path[192];
    if (posix_ucstr_in(path, sizeof(path), path_va) < 0) {
        serial_printf("[execve] pid=%d EFAULT\n", p->pid);
        return -EFAULT;
    }
    if (strcmp(path, "/proc/self/exe") == 0 && p->exe_path[0]) {
        strncpy(path, p->exe_path, sizeof(path) - 1);
        path[sizeof(path) - 1] = 0;
    }

    uint64_t file_sz = 0, base_off = 0, elf_sz = 0;
    void *afs_h = find_afs_elf(path, &file_sz);
    if (!afs_h) {
        serial_printf("[execve] pid=%d ENOENT path='%s'\n", p->pid, path);
        return -ENOENT;
    }
    uint8_t new_is_sys = 0;
    char new_app_name[48];
    new_app_name[0] = 0;
    int rrc = resolve_afs_elf_slice(path, afs_h, file_sz, &base_off, &elf_sz,
                                    &new_is_sys, new_app_name, sizeof(new_app_name));
    if (rrc < 0) {
        serial_printf("[execve] pid=%d ENOEXEC path='%s'\n", p->pid, path);
        return rrc;
    }

    /* Ring-3 Siki Izin Kapisi: sistem disi surec execve cagiriyorsa onay iste */
    if (sec_strict_is_enabled() && !p->is_system) {
        if (sec_consent_gate_proc(p, SEC_T_EXEC, path) != 0) {
            return -EACCES;
        }
    }

    /* Arctian Shield: calistirma oncesi antivirus kapisi (sistem uygulamalari haric) */
    if (av_is_enabled() && !new_is_sys) {
        char threat[64];
        if (av_scan_file(path, threat, sizeof(threat))) {
            serial_printf("[av] TEHDIT ENGELLENDI: %s (%s)\n", path, threat);
            av_record_alert(path, threat);
            return -EACCES;
        }
    }

    /* argv ve envp'yi eski adres alanindan heap tamponlarina kopyala
     * (thread-safe, cekirdek yiginini sisirmez, 64x512B destekler). */
    char *k_args = (char *)kmalloc((size_t)(EXEC_MAX_ARGS * EXEC_STR_MAX));
    char *k_envs = (char *)kmalloc((size_t)(EXEC_MAX_ENVS * EXEC_STR_MAX));
    if (!k_args || !k_envs) {
        if (k_args) kfree(k_args);
        if (k_envs) kfree(k_envs);
        return -ENOMEM;
    }
    char *k_argv[EXEC_MAX_ARGS];
    char *k_envp[EXEC_MAX_ENVS];
    int argc = 0, envc = 0;

    if (argv_va) {
        for (int i = 0; i < EXEC_MAX_ARGS; i++) {
            uint64_t ptr = 0;
            if (posix_ucopy_in(&ptr, argv_va + (uint64_t)i * 8, 8) < 0) break;
            if (!ptr) break;
            char *dst = k_args + (size_t)argc * EXEC_STR_MAX;
            if (posix_ucstr_in(dst, EXEC_STR_MAX, ptr) == 0) {
                k_argv[argc++] = dst;
            }
        }
    }
    if (argc == 0) {
        char *dst = k_args;
        strncpy(dst, path, EXEC_STR_MAX - 1);
        dst[EXEC_STR_MAX - 1] = 0;
        k_argv[0] = dst;
        argc = 1;
    }

    if (envp_va) {
        for (int i = 0; i < EXEC_MAX_ENVS; i++) {
            uint64_t ptr = 0;
            if (posix_ucopy_in(&ptr, envp_va + (uint64_t)i * 8, 8) < 0) break;
            if (!ptr) break;
            char *dst = k_envs + (size_t)envc * EXEC_STR_MAX;
            if (posix_ucstr_in(dst, EXEC_STR_MAX, ptr) == 0) {
                k_envp[envc++] = dst;
            }
        }
    }

    /* Yeni adres alani + yeni VMA dizisi kur; basarili olursa eskisini yik. */
    vmm_space_t old_sp = p->space;
    posix_vma_t *old_vmas = p->vmas;
    int old_vma_cap = p->vma_cap;
    uint64_t old_brk_base = p->brk_base;
    uint64_t old_brk_cur = p->brk_cur;
    uint64_t old_mmap_next = p->mmap_next;

    vmm_space_t new_sp = vmm_space_create();
    if (!new_sp) {
        kfree(k_args);
        kfree(k_envs);
        return -ENOMEM;
    }

    p->space = new_sp;
    p->vmas = 0;
    p->vma_cap = 0;
    int rc = posix_vm_init_proc(p);
    posix_elf_info_t info;
    if (rc == 0)
        rc = posix_elf_load_afs_off(p, afs_h, base_off, elf_sz,
                                    k_argv, argc, k_envp, envc, &info);

    kfree(k_args);
    kfree(k_envs);

    if (rc < 0) {
        posix_vm_destroy_proc(p);
        p->space = old_sp;
        p->vmas = old_vmas;
        p->vma_cap = old_vma_cap;
        p->brk_base = old_brk_base;
        p->brk_cur = old_brk_cur;
        p->mmap_next = old_mmap_next;
        return rc;
    }

    /* SMP guvenligi: old_sp yikilmadan once kardes thread'leri durdur ve bic. */
    posix_quiesce_siblings(p, cur_t);

    /* Yeni adres alanina gec; vfork degilse eski VMA/SHM ve PML4'u temizle. */
    sched_set_current_cr3(new_sp);
    if (p->vfork_active) {
        int wake_list[WAITQ_MAX];
        int wn = 0;
        uint64_t vf = sched_irq_save();
        spin_lock(&s_ptab_lock);
        p->vfork_active = 0;
        p->vfork_done = 1;
        int w;
        while ((w = waitq_pop(&p->wait_wq)) >= 0 && wn < WAITQ_MAX)
            wake_list[wn++] = w;
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(vf);
        for (int i = 0; i < wn; i++) sched_wake(wake_list[i]);
    } else {
        if (old_vmas) {
            for (int i = 0; i < old_vma_cap; i++) {
                if (old_vmas[i].used && old_vmas[i].shm_id >= 0)
                    posix_shm_unref(old_vmas[i].shm_id);
            }
            kfree(old_vmas);
        }
        if (old_sp) vmm_space_destroy(old_sp);
    }

    posix_fd_close_all(p, 1);  /* yalniz FD_CLOEXEC kapat */
    set_proc_exe_path(p, path);
    p->is_system = new_is_sys;
    memcpy(p->app_name, new_app_name, sizeof(p->app_name));
    p->sec_cache_n = 0;
    for (int i = 0; i < 64; i++) {
        if (p->sig_actions[i].sa_handler != 1ull /* SIG_IGN */)
            memset(&p->sig_actions[i], 0, sizeof(p->sig_actions[i]));
    }
    cur_t->fs_base = 0;
    cur_t->gs_base = 0;
    cur_t->clear_child_tid = 0;
    cur_t->altstack.ss_sp = 0;
    cur_t->altstack.ss_flags = SS_DISABLE;
    cur_t->altstack.ss_size = 0;
    if (p->app_name[0]) {
        size_t cn = strlen(p->app_name);
        if (cn > 15u) cn = 15u;
        memcpy(cur_t->comm, p->app_name, cn);
        cur_t->comm[cn] = 0;
    }
    sched_set_fs_base(0);
    sched_set_gs_base(0);

    /* Kullanici yazmaclarini yeni ELF girisine ayarla */
    memset(regs, 0, sizeof(*regs));
    regs->rip = info.entry;
    regs->rsp = info.user_rsp;
    regs->cs  = 0x23;
    regs->ss  = 0x1B;
    regs->rflags = 0x202;
    return 0;
}

/* ---- wait4() ---- */
int64_t posix_sys_wait4(int pid, uint64_t status_va, int options) {
    posix_thr_t *cur_t = posix_cur_thr();
    posix_proc_t *par = cur_t ? cur_t->proc : 0;
    if (!par) return -ESRCH;

    for (;;) {
        uint64_t f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        int has_child = 0;
        posix_proc_t *found = 0;
        int pcap = s_pproc_cap;
        for (int i = 0; i < pcap; i++) {
            posix_proc_t *c = pproc_slot(i);
            if (!c || !c->used || c->ppid != par->pid) continue;
            if (pid > 0 && c->pid != pid) continue;
            has_child = 1;
            if (c->state == 2) { found = c; break; }
        }
        if (!has_child) {
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(f);
            return -ECHILD;
        }
        if (found) {
            int cpid = found->pid;
            int wstatus = (found->term_sig > 0)
                        ? (found->term_sig & 0x7F)
                        : ((found->exit_code & 0xFF) << 8);
            sched_tid_t exit_stid = found->exit_sched_tid;
            found->exit_sched_tid = 0;
            found->used = 0;
            found->state = 0;
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(f);
            posix_reap_proc_exit_tid(exit_stid);
            posix_reap_dead_tids();
            if (status_va) posix_ucopy_out(status_va, &wstatus, 4);
            return cpid;
        }
        if (options & WNOHANG) {
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(f);
            return 0;
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);

        if (posix_has_actionable_signal(cur_t, par)) {
            return -EINTR;
        }

        f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        waitq_add(&par->wait_wq, sched_current());
        sched_prepare_sleep_ms(10);
        spin_unlock(&s_ptab_lock);
        sched_commit_block();
        sched_irq_restore(f);
    }
}

/* ---- exit() / exit_group() ---- */
void posix_sys_exit(int code, int group) {
    posix_reap_dead_tids();

    posix_thr_t *t = posix_cur_thr();
    if (!t || !t->proc) sched_exit();
    posix_proc_t *p = t->proc;

    /* CLONE_CHILD_CLEARTID: musl pthread_join bunun uzerinden uyanir! */
    if (t->clear_child_tid) {
        uint32_t zero = 0;
        posix_ucopy_out(t->clear_child_tid, &zero, 4);
        uint64_t phys = vmm_translate(p->space, t->clear_child_tid);
        if (phys) posix_futex_wake_phys(phys, 1);
    }
    fwait_clear_tid(sched_current());

    int last = 0;
    int wake_list[WAITQ_MAX * 2];
    int wn = 0;

    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    /* used=2: cikis sonrasi cekirdek yigini baska baglamda sched_reap ile geri alinir */
    t->proc = 0;
    t->used = (t->sched_tid > 0) ? 2 : 0;
    if (p->nthreads > 0) p->nthreads--;
    if (p->state == 1 && (group || p->nthreads <= 0)) {
        p->nthreads = 0;
        p->exit_code = code;
        p->state = 2; /* zombie */
        p->exit_sched_tid = t->sched_tid;
        last = 1;
        int w;
        while ((w = waitq_pop(&p->wait_wq)) >= 0 && wn < WAITQ_MAX)
            wake_list[wn++] = w;
        posix_proc_t *par = pproc_find_locked(p->ppid);
        posix_notify_parent_locked(par, wake_list, &wn, WAITQ_MAX * 2);
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);

    if (last) {
        /* SMP guvenligi: adres alanini (PML4) yikmadan once tum kardes
         * thread'lerin futex kuyrugunu temizle, durdur ve bic. */
        posix_quiesce_siblings(p, 0);
        posix_fd_close_all(p, 0);
        /* Kendi CR3'umuzden cekirdek CR3'une gec ki vmm_space_destroy
         * aktif CR3'u yikmaya calismasin. */
        vmm_state_t *vst = VMM_STATE;
        if (vst && vst->kernel_space) sched_set_current_cr3(vst->kernel_space);
        if (p->vfork_active) {
            uint64_t vf = sched_irq_save();
            spin_lock(&s_ptab_lock);
            p->space = 0;
            p->vmas = 0;
            p->vma_cap = 0;
            p->vfork_active = 0;
            p->vfork_done = 1;
            int w;
            while ((w = waitq_pop(&p->wait_wq)) >= 0 && wn < WAITQ_MAX * 2)
                wake_list[wn++] = w;
            spin_unlock(&s_ptab_lock);
            sched_irq_restore(vf);
        } else {
            posix_vm_destroy_proc(p);
        }
    }

    for (int i = 0; i < wn; i++) sched_wake(wake_list[i]);
    sched_set_posix_thr(sched_current(), 0);
    sched_set_fs_base(0);
    sched_set_gs_base(0);
    sched_exit();
    for (;;) __asm__ volatile("hlt");
}

/* ---- arch_prctl() ---- */
int64_t posix_sys_arch_prctl(int code, uint64_t addr) {
    posix_thr_t *t = posix_cur_thr();
    if (!t) return -ESRCH;
    if (code == ARCH_SET_FS) {
        if (addr >= VMM_USER_TOP) return -EINVAL;
        t->fs_base = addr;
        sched_set_fs_base(addr);
        return 0;
    }
    if (code == ARCH_GET_FS) {
        uint64_t cur = t->fs_base;
        if (posix_ucopy_out(addr, &cur, 8) < 0) return -EFAULT;
        return 0;
    }
    if (code == ARCH_SET_GS) {
        if (addr >= VMM_USER_TOP) return -EINVAL;
        t->gs_base = addr;
        sched_set_gs_base(addr);
        return 0;
    }
    if (code == ARCH_GET_GS) {
        uint64_t cur = t->gs_base;
        if (posix_ucopy_out(addr, &cur, 8) < 0) return -EFAULT;
        return 0;
    }
    return -EINVAL;
}

/* ---- prctl() & sinyaller ---- */
int64_t posix_sys_prctl(posix_proc_t *p, posix_thr_t *t, int option,
                        uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    switch (option) {
    case PR_SET_NAME: {
        if (!t) return -ESRCH;
        if (!a2) return -EFAULT;
        char buf[16];
        memset(buf, 0, sizeof(buf));
        for (int i = 0; i < 15; i++) {
            char c = 0;
            if (posix_ucopy_in(&c, a2 + (uint64_t)i, 1) < 0) return -EFAULT;
            buf[i] = c;
            if (c == 0) break;
        }
        memcpy(t->comm, buf, sizeof(t->comm));
        return 0;
    }
    case PR_GET_NAME:
        if (!t) return -ESRCH;
        if (!a2 || posix_ucopy_out(a2, t->comm, 16) < 0) return -EFAULT;
        return 0;
    case PR_GET_DUMPABLE:
        return p ? (int64_t)p->dumpable : 1;
    case PR_SET_DUMPABLE:
        if (!p) return -ESRCH;
        if (a2 != 0 && a2 != 1) return -EINVAL;
        p->dumpable = (uint8_t)a2;
        return 0;
    case PR_SET_NO_NEW_PRIVS:
        if (!p) return -ESRCH;
        if (a2 != 1 || a3 || a4 || a5) return -EINVAL;
        p->no_new_privs = 1;
        return 0;
    case PR_GET_NO_NEW_PRIVS:
        return p ? (int64_t)p->no_new_privs : 0;
    default:
        return 0;
    }
}

int64_t posix_sys_rt_sigaction(posix_proc_t *p, int sig, uint64_t act_va,
                               uint64_t oldact_va, uint64_t sigsetsize) {
    if (!p || sig < 1 || sig > 64 || sigsetsize != 8) return -EINVAL;
    if (act_va && (sig == 9 || sig == 19)) return -EINVAL;

    posix_sigaction_t next_act;
    if (act_va && posix_ucopy_in(&next_act, act_va, sizeof(next_act)) < 0)
        return -EFAULT;

    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    posix_sigaction_t prev_act = p->sig_actions[sig - 1];
    if (act_va) p->sig_actions[sig - 1] = next_act;
    spin_unlock(&p->lock);
    sched_irq_restore(fl);

    if (oldact_va && posix_ucopy_out(oldact_va, &prev_act, sizeof(prev_act)) < 0)
        return -EFAULT;
    return 0;
}

int64_t posix_sys_rt_sigprocmask(posix_thr_t *t, int how, uint64_t set_va,
                                 uint64_t oldset_va, uint64_t sigsetsize) {
    if (!t) return -ESRCH;
    if (sigsetsize != 8) return -EINVAL;

    uint64_t new_set = 0;
    if (set_va) {
        if (how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK)
            return -EINVAL;
        if (posix_ucopy_in(&new_set, set_va, 8) < 0) return -EFAULT;
        new_set &= ~((1ull << 8) | (1ull << 18)); /* SIGKILL / SIGSTOP maskelenemez */
    }

    uint64_t old_set = t->sig_mask;
    if (set_va) {
        if (how == SIG_BLOCK) t->sig_mask |= new_set;
        else if (how == SIG_UNBLOCK) t->sig_mask &= ~new_set;
        else t->sig_mask = new_set;
    }

    if (oldset_va && posix_ucopy_out(oldset_va, &old_set, 8) < 0)
        return -EFAULT;
    return 0;
}

int64_t posix_sys_sigaltstack(posix_thr_t *t, uint64_t ss_va, uint64_t old_ss_va) {
    if (!t) return -ESRCH;

    posix_stack_t next_ss;
    if (ss_va) {
        if (posix_ucopy_in(&next_ss, ss_va, sizeof(next_ss)) < 0) return -EFAULT;
        if (!(next_ss.ss_flags & SS_DISABLE) && next_ss.ss_size < 2048ull)
            return -ENOMEM;
    }

    posix_stack_t prev_ss = t->altstack;
    if (ss_va) {
        if (next_ss.ss_flags & SS_DISABLE) {
            t->altstack.ss_sp = 0;
            t->altstack.ss_flags = SS_DISABLE;
            t->altstack.ss_size = 0;
        } else {
            t->altstack = next_ss;
        }
    }

    if (old_ss_va && posix_ucopy_out(old_ss_va, &prev_ss, sizeof(prev_ss)) < 0)
        return -EFAULT;
    return 0;
}

static int posix_sig_default_fatal(int sig) {
    switch (sig) {
    case SIGCHLD:
    case SIGCONT:
    case SIGSTOP:
    case SIGTSTP:
    case SIGTTIN:
    case SIGTTOU:
    case SIGURG:
    case SIGWINCH:
        return 0;
    default:
        return (sig >= 1 && sig <= 64);
    }
}

static int posix_has_actionable_signal(posix_thr_t *t, posix_proc_t *p) {
    if (!t || !p) return 0;
    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    uint64_t unmask = ~t->sig_mask | (1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1));
    uint64_t avail = (t->pending_sigs | p->pending_sigs) & unmask;
    int hit = 0;
    while (avail) {
        int bit_idx = __builtin_ctzll(avail);
        avail &= ~(1ull << bit_idx);
        int sig = bit_idx + 1;
        uint64_t h = p->sig_actions[sig - 1].sa_handler;
        if (sig == SIGKILL || h > SIG_IGN || (h == SIG_DFL && posix_sig_default_fatal(sig))) {
            hit = 1;
            break;
        }
    }
    spin_unlock(&p->lock);
    sched_irq_restore(fl);
    return hit;
}

static void posix_term_self(posix_proc_t *p, int sig) __attribute__((noreturn));
static void posix_term_self(posix_proc_t *p, int sig) {
    if (p) p->term_sig = sig;
    posix_sys_exit(128 + sig, 1);
}

static void posix_queue_sig_to_proc_locked(posix_proc_t *tp, int sig,
                                           int *immediate_kill_out,
                                           sched_tid_t *wake_tids, int *wn, int max_w) {
    *immediate_kill_out = 0;
    if (!tp || tp->state != 1 || sig <= 0 || sig > 64) return;

    uint64_t bit = 1ull << (sig - 1);
    spin_lock(&tp->lock);
    uint64_t h = tp->sig_actions[sig - 1].sa_handler;

    if (sig != SIGKILL && sig != SIGSTOP && h == SIG_IGN) {
        spin_unlock(&tp->lock);
        return;
    }

    int can_deliver_now = 0;
    int tcap = s_pthr_cap;
    for (int i = 0; i < tcap; i++) {
        posix_thr_t *tt = pthr_slot(i);
        if (!tt || tt->used != 1 || tt->proc != tp) continue;
        if (sig == SIGKILL || sig == SIGSTOP || !(tt->sig_mask & bit)) {
            can_deliver_now = 1;
            break;
        }
    }

    if (can_deliver_now && (sig == SIGKILL || (h == SIG_DFL && posix_sig_default_fatal(sig)))) {
        *immediate_kill_out = 1;
        spin_unlock(&tp->lock);
        return;
    }

    tp->pending_sigs |= bit;
    for (int i = 0; i < tcap && *wn < max_w; i++) {
        posix_thr_t *tt = pthr_slot(i);
        if (!tt || tt->used != 1 || tt->proc != tp || tt->sched_tid <= 0) continue;
        if (sig == SIGKILL || sig == SIGSTOP || !(tt->sig_mask & bit)) {
            wake_tids[(*wn)++] = tt->sched_tid;
        }
    }
    spin_unlock(&tp->lock);
}

int64_t posix_sys_setpgid(posix_proc_t *p, int pid, int pgid) {
    if (!p) return -ESRCH;
    if (pid < 0 || pgid < 0) return -EINVAL;
    if (pid == 0) pid = p->pid;
    if (pgid == 0) pgid = pid;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_ptab_lock);
    posix_proc_t *tp = pproc_find_locked(pid);
    if (!tp || tp->state != 1) {
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(fl);
        return -ESRCH;
    }
    if (tp != p && tp->ppid != p->pid) {
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(fl);
        return -EPERM;
    }
    tp->pgid = pgid;
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(fl);
    return 0;
}

int64_t posix_sys_getpgrp(posix_proc_t *p) {
    return p ? (int64_t)p->pgid : 1;
}

int64_t posix_sys_setsid(posix_proc_t *p) {
    if (!p) return -ESRCH;
    p->pgid = p->pid;
    return (int64_t)p->pgid;
}

int64_t posix_sys_kill(posix_proc_t *p, int pid, int sig) {
    if (sig < 0 || sig > 64) return -EINVAL;
    if (!p) return -ESRCH;

    int kill_pids[128];
    int kn = 0;
    int kill_self = 0;
    sched_tid_t wake_tids[128];
    int wn = 0;
    int matched = 0;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_ptab_lock);
    if (pid > 0) {
        posix_proc_t *tp = pproc_find_locked(pid);
        if (tp) {
            matched = 1;
            if (sig > 0 && tp->state == 1) {
                int imm = 0;
                posix_queue_sig_to_proc_locked(tp, sig, &imm, wake_tids, &wn, 128);
                if (imm) {
                    if (tp == p) kill_self = 1;
                    else if (kn < 128) kill_pids[kn++] = tp->pid;
                }
            }
        }
    } else {
        int target_pgid = (pid == 0) ? p->pgid : (-pid);
        int pcap = s_pproc_cap;
        for (int i = 0; i < pcap; i++) {
            posix_proc_t *tp = pproc_slot(i);
            if (!tp || !tp->used || tp->pid <= 1) continue;
            if (pid == -1) {
                if (tp == p) continue;
            } else {
                if (tp->pgid != target_pgid) continue;
            }
            matched++;
            if (sig > 0 && tp->state == 1) {
                int imm = 0;
                posix_queue_sig_to_proc_locked(tp, sig, &imm, wake_tids, &wn, 128);
                if (imm) {
                    if (tp == p) kill_self = 1;
                    else if (kn < 128) kill_pids[kn++] = tp->pid;
                }
            }
        }
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(fl);

    if (!matched) return -ESRCH;
    for (int i = 0; i < wn; i++) sched_wake(wake_tids[i]);
    for (int i = 0; i < kn; i++) {
        (void)posix_kill_proc_immediate(kill_pids[i], 128 + sig, sig, 0);
    }
    if (kill_self) {
        posix_term_self(p, sig);
    }
    return 0;
}

static int64_t posix_tgkill_common(posix_proc_t *p, int tgid, int tid, int sig, int check_tgid) {
    if (sig < 0 || sig > 64 || tid <= 0 || (check_tgid && tgid <= 0)) return -EINVAL;

    int kill_pid = 0;
    int kill_self = 0;
    sched_tid_t wake_stid = 0;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_ptab_lock);
    posix_thr_t *tt = 0;
    int tcap = s_pthr_cap;
    for (int i = 0; i < tcap; i++) {
        posix_thr_t *cand = pthr_slot(i);
        if (!cand || cand->used != 1 || cand->tid != tid || !cand->proc || !cand->proc->used)
            continue;
        if (check_tgid && cand->proc->pid != tgid) continue;
        tt = cand;
        break;
    }
    if (!tt) {
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(fl);
        return -ESRCH;
    }
    if (sig > 0 && tt->proc->state == 1) {
        posix_proc_t *tp = tt->proc;
        uint64_t bit = 1ull << (sig - 1);
        spin_lock(&tp->lock);
        uint64_t h = tp->sig_actions[sig - 1].sa_handler;
        if (sig == SIGKILL || (h == SIG_DFL && posix_sig_default_fatal(sig) && !(tt->sig_mask & bit))) {
            if (tp == p) kill_self = 1;
            else kill_pid = tp->pid;
        } else if (sig == SIGSTOP || h != SIG_IGN) {
            tt->pending_sigs |= bit;
            if (tt->sched_tid > 0 && (sig == SIGSTOP || !(tt->sig_mask & bit))) {
                wake_stid = tt->sched_tid;
            }
        }
        spin_unlock(&tp->lock);
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(fl);

    if (wake_stid > 0) sched_wake(wake_stid);
    if (kill_pid > 0) {
        (void)posix_kill_proc_immediate(kill_pid, 128 + sig, sig, 0);
    }
    if (kill_self) {
        posix_term_self(p, sig);
    }
    return 0;
}

int64_t posix_sys_tkill(posix_proc_t *p, int tid, int sig) {
    return posix_tgkill_common(p, 0, tid, sig, 0);
}

int64_t posix_sys_tgkill(posix_proc_t *p, int tgid, int tid, int sig) {
    return posix_tgkill_common(p, tgid, tid, sig, 1);
}

void posix_deliver_pending_signals(posix_regs_t *regs) {
    posix_thr_t *t = posix_cur_thr();
    posix_proc_t *p = t ? t->proc : 0;
    if (!t || !p || !regs || p->state != 1) return;

    for (;;) {
        uint64_t fl = sched_irq_save();
        spin_lock(&p->lock);
        uint64_t unmask = ~t->sig_mask | (1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1));
        uint64_t avail = (t->pending_sigs | p->pending_sigs) & unmask;
        if (!avail) {
            spin_unlock(&p->lock);
            sched_irq_restore(fl);
            return;
        }
        int sig = __builtin_ctzll(avail) + 1;
        uint64_t bit = 1ull << (sig - 1);
        if (t->pending_sigs & bit) t->pending_sigs &= ~bit;
        else                       p->pending_sigs &= ~bit;
        posix_sigaction_t act = p->sig_actions[sig - 1];
        spin_unlock(&p->lock);
        sched_irq_restore(fl);

        if (sig == SIGKILL) {
            posix_term_self(p, SIGKILL);
        }
        if (act.sa_handler == SIG_IGN) {
            continue;
        }
        if (act.sa_handler == SIG_DFL) {
            if (posix_sig_default_fatal(sig)) {
                posix_term_self(p, sig);
            }
            continue;
        }

        if (act.sa_handler >= VMM_USER_TOP) {
            posix_term_self(p, SIGSEGV);
        }

        uint64_t sp = regs->rsp;
        int on_altstack = 0;
        if ((act.sa_flags & SA_ONSTACK) && !(t->altstack.ss_flags & SS_DISABLE) &&
            t->altstack.ss_sp && t->altstack.ss_size >= sizeof(posix_sigframe_t)) {
            uint64_t alt_lo = t->altstack.ss_sp;
            uint64_t alt_hi = alt_lo + t->altstack.ss_size;
            if (sp < alt_lo || sp >= alt_hi) {
                sp = alt_hi;
                on_altstack = 1;
            }
        }
        if (!on_altstack) {
            if (sp < 128ull + sizeof(posix_sigframe_t) + 16ull) {
                posix_term_self(p, SIGSEGV);
            }
            sp -= 128ull; /* x86-64 red zone */
        }

        uint64_t uc_addr = (sp - sizeof(posix_ucontext_t) - sizeof(posix_siginfo_t)) & ~0xFull;
        uint64_t frame_rsp = uc_addr - 8ull;
        uint64_t info_addr = uc_addr + sizeof(posix_ucontext_t);

        posix_sigframe_t frame;
        memset(&frame, 0, sizeof(frame));
        frame.pretcode = act.sa_restorer;

        frame.uc.uc_flags = 0;
        frame.uc.uc_link = 0;
        frame.uc.uc_stack = t->altstack;
        if (on_altstack) frame.uc.uc_stack.ss_flags |= SS_ONSTACK;

        frame.uc.uc_mcontext.gregs[POSIX_REG_R8]      = regs->r8;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R9]      = regs->r9;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R10]     = regs->r10;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R11]     = regs->r11;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R12]     = regs->r12;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R13]     = regs->r13;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R14]     = regs->r14;
        frame.uc.uc_mcontext.gregs[POSIX_REG_R15]     = regs->r15;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RDI]     = regs->rdi;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RSI]     = regs->rsi;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RBP]     = regs->rbp;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RBX]     = regs->rbx;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RDX]     = regs->rdx;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RAX]     = regs->rax;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RCX]     = regs->rcx;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RSP]     = regs->rsp;
        frame.uc.uc_mcontext.gregs[POSIX_REG_RIP]     = regs->rip;
        frame.uc.uc_mcontext.gregs[POSIX_REG_EFL]     = regs->rflags;
        frame.uc.uc_mcontext.gregs[POSIX_REG_CSGSFS]  = (regs->cs & 0xFFFFull);
        frame.uc.uc_mcontext.gregs[POSIX_REG_OLDMASK] = t->sig_mask;
        frame.uc.uc_sigmask[0] = t->sig_mask;

        frame.info.si_signo = sig;
        frame.info.si_errno = 0;
        frame.info.si_code  = 0;
        frame.info.si_pid   = p->pid;
        frame.info.si_uid   = (uint32_t)p->uid;

        if (posix_ucopy_out(frame_rsp, &frame, sizeof(frame)) < 0) {
            posix_term_self(p, SIGSEGV);
        }

        uint64_t new_mask = t->sig_mask | act.sa_mask;
        if (!(act.sa_flags & SA_NODEFER)) new_mask |= bit;
        new_mask &= ~((1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1)));
        t->sig_mask = new_mask;

        if (act.sa_flags & SA_RESETHAND) {
            uint64_t rfl = sched_irq_save();
            spin_lock(&p->lock);
            memset(&p->sig_actions[sig - 1], 0, sizeof(p->sig_actions[sig - 1]));
            spin_unlock(&p->lock);
            sched_irq_restore(rfl);
        }

        regs->rip    = act.sa_handler;
        regs->rsp    = frame_rsp;
        regs->rdi    = (uint64_t)sig;
        regs->rsi    = info_addr;
        regs->rdx    = uc_addr;
        regs->rax    = 0;
        regs->rflags = (regs->rflags & ~0x500ull) | 0x202ull;
        regs->cs     = 0x23;
        regs->ss     = 0x1B;
        return;
    }
}

int64_t posix_sys_rt_sigreturn(posix_regs_t *regs) {
    posix_thr_t *t = posix_cur_thr();
    if (!t || !regs) return -ESRCH;

    posix_ucontext_t uc;
    size_t copy_sz = offsetof(posix_ucontext_t, uc_sigmask) + sizeof(uint64_t);
    if (posix_ucopy_in(&uc, regs->rsp, copy_sz) < 0) {
        return -EFAULT;
    }

    uint64_t restored_rip = uc.uc_mcontext.gregs[POSIX_REG_RIP];
    uint64_t restored_rsp = uc.uc_mcontext.gregs[POSIX_REG_RSP];
    if (restored_rip >= VMM_USER_TOP || restored_rsp >= VMM_USER_TOP) {
        return -EFAULT;
    }

    regs->r8     = uc.uc_mcontext.gregs[POSIX_REG_R8];
    regs->r9     = uc.uc_mcontext.gregs[POSIX_REG_R9];
    regs->r10    = uc.uc_mcontext.gregs[POSIX_REG_R10];
    regs->r11    = uc.uc_mcontext.gregs[POSIX_REG_R11];
    regs->r12    = uc.uc_mcontext.gregs[POSIX_REG_R12];
    regs->r13    = uc.uc_mcontext.gregs[POSIX_REG_R13];
    regs->r14    = uc.uc_mcontext.gregs[POSIX_REG_R14];
    regs->r15    = uc.uc_mcontext.gregs[POSIX_REG_R15];
    regs->rdi    = uc.uc_mcontext.gregs[POSIX_REG_RDI];
    regs->rsi    = uc.uc_mcontext.gregs[POSIX_REG_RSI];
    regs->rbp    = uc.uc_mcontext.gregs[POSIX_REG_RBP];
    regs->rbx    = uc.uc_mcontext.gregs[POSIX_REG_RBX];
    regs->rdx    = uc.uc_mcontext.gregs[POSIX_REG_RDX];
    regs->rax    = uc.uc_mcontext.gregs[POSIX_REG_RAX];
    regs->rcx    = uc.uc_mcontext.gregs[POSIX_REG_RCX];
    regs->rsp    = restored_rsp;
    regs->rip    = restored_rip;
    regs->rflags = (uc.uc_mcontext.gregs[POSIX_REG_EFL] & 0x254DD5ull) | 0x202ull;
    regs->cs     = 0x23;
    regs->ss     = 0x1B;

    t->sig_mask = uc.uc_sigmask[0] & ~((1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1)));
    return 0;
}

/* ---- futex() ---- */
static void fwait_clear_tid(sched_tid_t tid) {
    if (tid <= 0) return;
    uint64_t f = sched_irq_save();
    spin_lock(&s_futex_lock);
    int cap = s_fwait_cap;
    for (int i = 0; i < cap; i++) {
        futex_waiter_t *fw = fwait_slot(i);
        if (fw && fw->used && fw->sched_tid == tid) {
            fw->used = 0;
            fw->woken = 1;
        }
    }
    spin_unlock(&s_futex_lock);
    sched_irq_restore(f);
}

static futex_waiter_t *fwait_alloc_locked(uint64_t *fl_inout) {
    for (;;) {
        int cap = s_fwait_cap;
        for (int i = 0; i < cap; i++) {
            futex_waiter_t *fw = fwait_slot(i);
            if (fw && !fw->used) return fw;
        }
        uint32_t nc = s_fwait_num_chunks;
        if (nc >= FWAIT_MAX_CHUNKS) return 0;

        spin_unlock(&s_futex_lock);
        sched_irq_restore(*fl_inout);
        futex_waiter_t *new_ch = (futex_waiter_t *)kmalloc(sizeof(futex_waiter_t) * FWAIT_CHUNK_SIZE);
        *fl_inout = sched_irq_save();
        if (!new_ch) {
            spin_lock(&s_futex_lock);
            return 0;
        }
        memset(new_ch, 0, sizeof(futex_waiter_t) * FWAIT_CHUNK_SIZE);

        spin_lock(&s_futex_lock);
        if (s_fwait_num_chunks == nc && s_fwait_num_chunks < FWAIT_MAX_CHUNKS) {
            s_fwait_chunks[s_fwait_num_chunks++] = new_ch;
            __atomic_store_n(&s_fwait_cap, (int)(s_fwait_num_chunks * FWAIT_CHUNK_SIZE), __ATOMIC_RELEASE);
            return &new_ch[0];
        }
        spin_unlock(&s_futex_lock);
        sched_irq_restore(*fl_inout);
        kfree(new_ch);
        *fl_inout = sched_irq_save();
        spin_lock(&s_futex_lock);
    }
}

void posix_futex_wake_phys(uint64_t phys, int count) {
    if (!phys || count <= 0) return;
    int woken_total = 0;
    while (woken_total < count) {
        sched_tid_t wake_ids[64];
        int wn = 0;
        uint64_t f = sched_irq_save();
        spin_lock(&s_futex_lock);
        int cap = s_fwait_cap;
        for (int i = 0; i < cap && wn < 64 && (woken_total + wn) < count; i++) {
            futex_waiter_t *fw = fwait_slot(i);
            if (fw && fw->used && fw->phys == phys && !fw->woken) {
                fw->woken = 1;
                wake_ids[wn++] = fw->sched_tid;
            }
        }
        spin_unlock(&s_futex_lock);
        sched_irq_restore(f);
        if (wn == 0) break;
        for (int i = 0; i < wn; i++) sched_wake(wake_ids[i]);
        woken_total += wn;
    }
}

int64_t posix_sys_futex(uint64_t uaddr, int op, uint32_t val,
                        uint64_t timeout_va, uint64_t uaddr2, uint32_t val3) {
    posix_proc_t *p = posix_cur_proc();
    if (!p || (uaddr & 3ull)) return -EINVAL;
    int cmd = op & FUTEX_CMD_MASK;

    if (!posix_uprobe(uaddr, 4, 0)) return -EFAULT;
    uint64_t phys = vmm_translate(p->space, uaddr);
    if (!phys) return -EFAULT;

    if (cmd == FUTEX_WAIT || cmd == FUTEX_WAIT_BITSET) {
        uint64_t deadline = 0;
        int has_tmo = 0;
        if (timeout_va) {
            posix_timespec_t ts;
            if (posix_ucopy_in(&ts, timeout_va, sizeof(ts)) < 0) return -EFAULT;
            if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L)
                return -EINVAL;
            uint64_t ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
            if (ms == 0 && ts.tv_nsec > 0) ms = 1;
            if (cmd == FUTEX_WAIT_BITSET) {
                /* Mutlak zaman: FUTEX_CLOCK_REALTIME ise gercek zamana gore farki al */
                if (op & FUTEX_CLOCK_REALTIME) {
                    uint64_t rt_now = posix_realtime_ms();
                    uint64_t rem = (ms > rt_now) ? (ms - rt_now) : 0;
                    deadline = clock_ms() + rem;
                } else {
                    deadline = ms;
                }
            } else {
                deadline = clock_ms() + ms;
            }
            has_tmo = 1;
        }

        uint64_t f = sched_irq_save();
        spin_lock(&s_futex_lock);
        uint32_t cur_val = *(volatile uint32_t *)(uintptr_t)phys;
        if (cur_val != val) {
            spin_unlock(&s_futex_lock);
            sched_irq_restore(f);
            return -EAGAIN;
        }
        futex_waiter_t *fw = fwait_alloc_locked(&f);
        if (!fw) {
            spin_unlock(&s_futex_lock);
            sched_irq_restore(f);
            return -ENOMEM;
        }
        fw->used = 1;
        fw->phys = phys;
        fw->sched_tid = sched_current();
        fw->woken = 0;

        if (has_tmo) {
            uint64_t now = clock_ms();
            if (now >= deadline) {
                fw->used = 0;
                spin_unlock(&s_futex_lock);
                sched_irq_restore(f);
                return -ETIMEDOUT;
            }
            uint64_t rem = deadline - now;
            if (rem > 0x7FFFFFFFull) rem = 0x7FFFFFFFull;
            sched_prepare_sleep_ms((uint32_t)rem);
        } else {
            sched_prepare_block();
        }
        spin_unlock(&s_futex_lock);
        sched_commit_block();

        spin_lock(&s_futex_lock);
        int was_woken = fw->woken;
        fw->used = 0;
        spin_unlock(&s_futex_lock);
        sched_irq_restore(f);

        if (!was_woken && has_tmo && clock_ms() >= deadline)
            return -ETIMEDOUT;
        if (!was_woken && posix_has_actionable_signal(posix_cur_thr(), p))
            return -EINTR;
        return 0;
    }

    if (cmd == FUTEX_WAKE || cmd == FUTEX_WAKE_BITSET) {
        int want = (int)val;
        if (want <= 0) return 0;
        int woken_total = 0;
        while (woken_total < want) {
            sched_tid_t wake_ids[64];
            int wn = 0;
            uint64_t f = sched_irq_save();
            spin_lock(&s_futex_lock);
            int cap = s_fwait_cap;
            for (int i = 0; i < cap && wn < 64 && (woken_total + wn) < want; i++) {
                futex_waiter_t *fw = fwait_slot(i);
                if (fw && fw->used && fw->phys == phys && !fw->woken) {
                    fw->woken = 1;
                    wake_ids[wn++] = fw->sched_tid;
                }
            }
            spin_unlock(&s_futex_lock);
            sched_irq_restore(f);
            if (wn == 0) break;
            for (int i = 0; i < wn; i++) sched_wake(wake_ids[i]);
            woken_total += wn;
        }
        return woken_total;
    }

    if (cmd == FUTEX_REQUEUE || cmd == FUTEX_CMP_REQUEUE) {
        if (uaddr2 & 3ull) return -EINVAL;
        if (!posix_uprobe(uaddr2, 4, 0)) return -EFAULT;
        uint64_t phys2 = vmm_translate(p->space, uaddr2);
        if (!phys2) return -EFAULT;
        int wake_max = (int)val;
        int req_max = (int)(uint32_t)timeout_va;
        int woken_total = 0, rn = 0;

        uint64_t f = sched_irq_save();
        spin_lock(&s_futex_lock);
        if (cmd == FUTEX_CMP_REQUEUE) {
            uint32_t cur_val = *(volatile uint32_t *)(uintptr_t)phys;
            if (cur_val != val3) {
                spin_unlock(&s_futex_lock);
                sched_irq_restore(f);
                return -EAGAIN;
            }
        }
        int cap = s_fwait_cap;
        for (int i = 0; i < cap; i++) {
            futex_waiter_t *fw = fwait_slot(i);
            if (!fw || !fw->used || fw->phys != phys || fw->woken)
                continue;
            if (woken_total < wake_max) {
                fw->woken = 1;
                sched_tid_t tid = fw->sched_tid;
                spin_unlock(&s_futex_lock);
                sched_irq_restore(f);
                sched_wake(tid);
                woken_total++;
                f = sched_irq_save();
                spin_lock(&s_futex_lock);
                cap = s_fwait_cap;
            } else if (rn < req_max) {
                fw->phys = phys2;
                rn++;
            } else {
                break;
            }
        }
        spin_unlock(&s_futex_lock);
        sched_irq_restore(f);
        return woken_total + rn;
    }

    return -ENOSYS;
}

/* ---- E2B: Unified "RAM Doldu!" OOM Kancalari ---- */

static void pproc_name_copy(char *dst, int cap, const char *src) {
    int i = 0;
    if (cap <= 0) return;
    if (!src) { dst[0] = 0; return; }
    for (; src[i] && i < cap - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

int posix_oom_list_cb(asi_oom_app_t *out, int max_out) {
    if (!out || max_out <= 0) return 0;
    int n = 0;
    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    int pcap = s_pproc_cap;
    int tcap = s_pthr_cap;
    for (int i = 0; i < pcap && n < max_out; i++) {
        posix_proc_t *p = pproc_slot(i);
        if (!p || !p->used || p->state != 1 || p->pid <= 1) continue;

        asi_oom_app_t *e = &out[n++];
        e->pid = p->pid;
        uint32_t kb = p->space ? vmm_space_ram_kb(p->space) : 0u;
        kb += (uint32_t)(p->nthreads > 0 ? p->nthreads : 1) * 32u;
        if (kb == 0u) kb = 64u;
        e->ram_kb = kb;

        uint8_t frz = 0;
        for (int j = 0; j < tcap; j++) {
            posix_thr_t *t = pthr_slot(j);
            if (t && t->used == 1 && t->proc == p && t->sched_tid > 0) {
                if (sched_is_frozen(t->sched_tid)) { frz = 1; break; }
            }
        }
        e->frozen = frz;
        e->kind = ASI_OOM_KIND_POSIX;
        e->reserved[0] = 0;
        e->reserved[1] = 0;
        pproc_name_copy(e->name, sizeof(e->name), p->name[0] ? p->name : "posix");
    }
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);
    return n;
}

void posix_oom_freeze_cb(int freeze) {
    int cursor = 0;
    for (;;) {
        sched_tid_t batch[64];
        int bn = 0;
        uint64_t f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        int tcap = s_pthr_cap;
        while (cursor < tcap && bn < 64) {
            posix_thr_t *t = pthr_slot(cursor++);
            if (t && t->used == 1 && t->proc && t->proc->used &&
                t->proc->state == 1 && t->sched_tid > 0) {
                batch[bn++] = t->sched_tid;
            }
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);

        if (bn == 0) break;
        for (int i = 0; i < bn; i++) {
            if (freeze) (void)sched_freeze_task(batch[i]);
            else        (void)sched_thaw_task(batch[i]);
        }
    }
}

static int posix_kill_proc_immediate(int pid, int exit_code, int term_sig, int reap_if_zombie) {
    if (pid <= 1) return -ESRCH;

    uint64_t f = sched_irq_save();
    spin_lock(&s_ptab_lock);
    posix_proc_t *p = pproc_find_locked(pid);
    if (!p || p->state == 0) {
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        return -ESRCH;
    }
    if (p->state == 2) {
        if (reap_if_zombie) {
            p->used = 0;
            p->state = 0;
        }
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
        return 0;
    }

    p->state = 2; /* zombie / teardown claimed */
    p->exit_code = exit_code;
    p->term_sig = term_sig;
    p->nthreads = 0;

    int wake_list[WAITQ_MAX * 2];
    int wn = 0;
    int w;
    while ((w = waitq_pop(&p->wait_wq)) >= 0 && wn < WAITQ_MAX)
        wake_list[wn++] = w;
    posix_proc_t *par = pproc_find_locked(p->ppid);
    posix_notify_parent_locked(par, wake_list, &wn, WAITQ_MAX * 2);
    int keep_zombie = (wn > 0) || (par != 0);
    spin_unlock(&s_ptab_lock);
    sched_irq_restore(f);

    /* Surecin tum cekirdek thread'lerini durdur, futex kuyrugunu temizle ve bic */
    posix_quiesce_siblings(p, 0);

    /* FD'leri kapat (boru/soket/SHM/GFX pencereleri temizlenir) */
    posix_fd_close_all(p, 0);

    /* Adres alanini ve tum fiziksel sayfalari hemen geri kazan */
    vmm_state_t *vst = VMM_STATE;
    if (p->space && vst && vst->kernel_space && vmm_current() == p->space) {
        sched_set_current_cr3(vst->kernel_space);
    }
    if (p->vfork_active) {
        f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        p->space = 0;
        p->vmas = 0;
        p->vma_cap = 0;
        p->vfork_active = 0;
        p->vfork_done = 1;
        while ((w = waitq_pop(&p->wait_wq)) >= 0 && wn < WAITQ_MAX * 2)
            wake_list[wn++] = w;
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
    } else {
        posix_vm_destroy_proc(p);
    }

    if (!keep_zombie) {
        f = sched_irq_save();
        spin_lock(&s_ptab_lock);
        p->state = 0;
        p->used = 0;
        spin_unlock(&s_ptab_lock);
        sched_irq_restore(f);
    }

    for (int i = 0; i < wn; i++) sched_wake(wake_list[i]);
    return 0;
}

int posix_oom_kill_cb(int pid) {
    return (posix_kill_proc_immediate(pid, -9, SIGKILL, 1) == 0) ? 0 : -1;
}

int posix_fault_handler(int int_no, uint64_t err, uint64_t cr2, uint64_t rip) {
    posix_thr_t *t = posix_cur_thr();
    if (!t || !t->proc) return 0;
    if (int_no == 14) posix_vm_dump_fault(t->proc, cr2);
    serial_printf("[posix] ring3 hata (int=%d err=0x%X cr2=0x%X%08X rip=0x%X%08X) -> pid=%d tid=%d olduruldu\n",
                  int_no, (unsigned)err,
                  (unsigned)(cr2 >> 32), (unsigned)cr2,
                  (unsigned)(rip >> 32), (unsigned)rip,
                  t->proc->pid, t->tid);
    posix_sys_exit(-11, 1);
    return 1;
}
