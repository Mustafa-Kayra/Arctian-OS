/* POSIX ELF64 akisli (streaming) yukleyici:
 *   - PT_LOAD + statik PIE (ET_DYN + PT_DYNAMIC) + ET_EXEC
 *   - Kucuk cekirdek tamponu (256 KB) ile AFS'den dogrudan Ring-3 sayfalarina
 *     akisli yukleme -> 40 MB - 128 MB+ ELF64 ikilileri (JSC/WebKit) 16 MB
 *     siniri ve dev kmalloc olmadan yuklenir.
 *   - 4 MB kullanici yigini (ust 64 KB hazir, kalan ~3.94 MB demand-zeroed).
 *   - System V AMD64 ABI ilk yigin duzeni (argc, argv, envp, auxv).
 */
#include "posix.h"
#include "alloc.h"
#include "afs.h"
#include "clock.h"
#include "net.h"
#include "serial.h"
#include <string.h>

#define PAGE_SZ   0x1000ull
#define PAGE_MASK (~(PAGE_SZ - 1ull))
#define PAGE_UP(x) (((uint64_t)(x) + PAGE_SZ - 1ull) & PAGE_MASK)

#define ET_EXEC 2
#define ET_DYN  3

#define PT_LOAD    1
#define PT_DYNAMIC 2
#define PT_INTERP  3
#define PT_PHDR    6
#define PT_TLS     7

#define PF_X 1u
#define PF_W 2u
#define PF_R 4u

#define AT_NULL   0
#define AT_PHDR   3
#define AT_PHENT  4
#define AT_PHNUM  5
#define AT_PAGESZ 6
#define AT_BASE   7
#define AT_FLAGS  8
#define AT_ENTRY  9
#define AT_UID    11
#define AT_EUID   12
#define AT_GID    13
#define AT_EGID   14
#define AT_SECURE 23
#define AT_RANDOM 25

#define POSIX_PIE_LOAD_BASE   0x0000008000400000ull
#define INTERP_LOAD_BASE      0x00007F0000000000ull
#define POSIX_USER_STACK_TOP  0x00007FFFFFF00000ull
#define POSIX_USER_STACK_SZ   POSIX_USER_STACK_SZ_BYTES    /* 4 MB */
#define POSIX_USER_STACK_INIT (64ull * 1024ull)            /* ilk 64 KB hazir */

#define ELF_STREAM_BUF_SZ     (256u * 1024u)
#define ELF_STREAM_BUF_MIN    (64u * 1024u)
#define ELF_MAX_STACK_ARGS    64
#define ELF_MAX_STACK_ENVS    64

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) elf64_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} __attribute__((packed)) elf64_phdr_t;

typedef struct {
    int64_t (*read_at)(void *ctx, void *dst, uint64_t len, uint64_t off);
    void    *ctx;
    uint64_t size;
} posix_elf_src_t;

/* ---- Kernel RO ELF Sayfa Onbellegi (.text / .rodata paylasimi) ---- */
#define ELF_CACHE_BUCKETS    32768u
#define ELF_CACHE_CHUNK      256u
#define ELF_CACHE_MAX_CHUNKS 1024u /* en fazla 262144 sayfa (~1 GiB, RAM/3 ile sinirli) */
#define ELF_CACHE_BATCH_CAP  32u

typedef struct {
    uint64_t file_key;
    uint64_t file_size;
    uint64_t file_off;
    uint64_t phys;
    uint32_t valid_bytes;
    int32_t  next;
    uint8_t  used;
} elf_cache_ent_t;

typedef struct {
    uint64_t file_off;
    uint64_t phys;
    uint32_t valid_bytes;
} elf_cache_batch_item_t;

typedef struct {
    uint64_t start;
    uint64_t end;
} elf_wrange_t;

static int32_t         *s_ec_buckets = 0;
static elf_cache_ent_t *s_ec_chunks[ELF_CACHE_MAX_CHUNKS];
static uint32_t         s_ec_num_chunks = 0;
static int32_t          s_ec_free_head = -1;
static uint32_t         s_ec_count = 0;
static uint64_t         s_ec_max_entries = 0;
static spinlock_t       s_ec_lock;
static volatile uint32_t s_ec_reclaiming = 0;

static inline uint64_t ec_max_entries(void) {
    uint64_t cap = __atomic_load_n(&s_ec_max_entries, __ATOMIC_RELAXED);
    if (cap == 0) {
        vmm_meminfo_t mi;
        vmm_mem_info(&mi);
        cap = mi.frames_total / 3ull;
        uint64_t hard_cap = (uint64_t)ELF_CACHE_MAX_CHUNKS * ELF_CACHE_CHUNK;
        if (cap > hard_cap) cap = hard_cap;
        if (cap == 0) cap = 1;
        __atomic_store_n(&s_ec_max_entries, cap, __ATOMIC_RELAXED);
    }
    return cap;
}

static inline elf_cache_ent_t *ec_slot(int32_t idx) {
    if (idx < 0) return 0;
    uint32_t ch = (uint32_t)idx / ELF_CACHE_CHUNK;
    if (ch >= s_ec_num_chunks) return 0;
    return &s_ec_chunks[ch][(uint32_t)idx % ELF_CACHE_CHUNK];
}

static inline uint32_t ec_hash(uint64_t key, uint64_t off) {
    uint64_t x = key ^ (off * 0x9E3779B97F4A7C15ull);
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return (uint32_t)(x & (ELF_CACHE_BUCKETS - 1u));
}

static void elf_cache_invalidate_stale(uint64_t file_key, uint64_t file_size) {
    if (!file_key) return;
    if (!__atomic_load_n(&s_ec_buckets, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&s_ec_count, __ATOMIC_RELAXED) == 0)
        return;
    for (;;) {
        uint64_t frames[64];
        int fn = 0;
        uint64_t fl = sched_irq_save();
        spin_lock(&s_ec_lock);
        if (s_ec_buckets && s_ec_count > 0) {
            int stale = 0;
            for (uint32_t c = 0; c < s_ec_num_chunks && !stale; c++) {
                elf_cache_ent_t *arr = s_ec_chunks[c];
                for (uint32_t j = 0; j < ELF_CACHE_CHUNK; j++) {
                    if (arr[j].used && arr[j].file_key == file_key && arr[j].file_size != file_size) {
                        stale = 1;
                        break;
                    }
                }
            }
            if (stale) {
                for (uint32_t b = 0; b < ELF_CACHE_BUCKETS && fn < 64; b++) {
                    int32_t *pp = &s_ec_buckets[b];
                    while (*pp >= 0 && fn < 64) {
                        int32_t idx = *pp;
                        elf_cache_ent_t *e = ec_slot(idx);
                        if (!e || !e->used) { *pp = -1; break; }
                        if (e->file_key == file_key) {
                            *pp = e->next;
                            frames[fn++] = e->phys;
                            e->used = 0;
                            e->phys = 0;
                            e->next = s_ec_free_head;
                            s_ec_free_head = idx;
                            if (s_ec_count > 0) s_ec_count--;
                        } else {
                            pp = &e->next;
                        }
                    }
                }
            }
        }
        spin_unlock(&s_ec_lock);
        sched_irq_restore(fl);
        if (fn == 0) break;
        for (int i = 0; i < fn; i++) vmm_free_frame(frames[i]);
    }
}

static uint64_t elf_cache_lookup_ref(uint64_t file_key, uint64_t file_size,
                                     uint64_t file_off, uint32_t valid_bytes) {
    if (!file_key || !__atomic_load_n(&s_ec_buckets, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&s_ec_count, __ATOMIC_RELAXED) == 0)
        return 0;
    uint32_t b = ec_hash(file_key, file_off);
    uint64_t pa = 0;
    uint64_t fl = sched_irq_save();
    spin_lock(&s_ec_lock);
    if (s_ec_buckets) {
        int32_t idx = s_ec_buckets[b];
        while (idx >= 0) {
            elf_cache_ent_t *e = ec_slot(idx);
            if (!e || !e->used) break;
            if (e->file_key == file_key && e->file_size == file_size &&
                e->file_off == file_off && e->valid_bytes == valid_bytes) {
                pa = e->phys;
                vmm_frame_ref(pa);
                break;
            }
            idx = e->next;
        }
    }
    spin_unlock(&s_ec_lock);
    sched_irq_restore(fl);
    return pa;
}

static void elf_cache_insert_batch(uint64_t file_key, uint64_t file_size,
                                   const elf_cache_batch_item_t *items, uint32_t n_items) {
    if (!file_key || !items || n_items == 0) return;
    if (vmm_oom_pressure() >= VMM_OOM_LOW) return;

    uint64_t max_entries = ec_max_entries();
    if (__atomic_load_n(&s_ec_count, __ATOMIC_RELAXED) >= max_entries) return;

    if (!__atomic_load_n(&s_ec_buckets, __ATOMIC_ACQUIRE)) {
        int32_t *nb = (int32_t *)kmalloc(ELF_CACHE_BUCKETS * sizeof(int32_t));
        if (!nb) return;
        for (uint32_t i = 0; i < ELF_CACHE_BUCKETS; i++) nb[i] = -1;
        uint64_t fl = sched_irq_save();
        spin_lock(&s_ec_lock);
        if (!s_ec_buckets) {
            __atomic_store_n(&s_ec_buckets, nb, __ATOMIC_RELEASE);
            nb = 0;
        }
        spin_unlock(&s_ec_lock);
        sched_irq_restore(fl);
        if (nb) kfree(nb);
    }

    uint64_t fl = sched_irq_save();
    spin_lock(&s_ec_lock);
    if (!s_ec_buckets) {
        spin_unlock(&s_ec_lock);
        sched_irq_restore(fl);
        return;
    }

    for (uint32_t k = 0; k < n_items; k++) {
        uint64_t file_off = items[k].file_off;
        uint64_t phys = items[k].phys;
        uint32_t valid_bytes = items[k].valid_bytes;
        if (!phys) continue;
        if (s_ec_count >= max_entries) break;

        if (s_ec_free_head < 0) {
            uint32_t nc = s_ec_num_chunks;
            if (nc >= ELF_CACHE_MAX_CHUNKS) break;
            spin_unlock(&s_ec_lock);
            sched_irq_restore(fl);
            elf_cache_ent_t *new_ch = (elf_cache_ent_t *)kmalloc(ELF_CACHE_CHUNK * sizeof(elf_cache_ent_t));
            if (!new_ch) return;
            memset(new_ch, 0, ELF_CACHE_CHUNK * sizeof(elf_cache_ent_t));
            fl = sched_irq_save();
            spin_lock(&s_ec_lock);
            if (s_ec_num_chunks == nc && s_ec_num_chunks < ELF_CACHE_MAX_CHUNKS) {
                uint32_t base = nc * ELF_CACHE_CHUNK;
                s_ec_chunks[s_ec_num_chunks++] = new_ch;
                for (int32_t j = (int32_t)ELF_CACHE_CHUNK - 1; j >= 0; j--) {
                    new_ch[j].next = s_ec_free_head;
                    s_ec_free_head = (int32_t)base + j;
                }
                new_ch = 0;
            }
            if (new_ch) {
                spin_unlock(&s_ec_lock);
                sched_irq_restore(fl);
                kfree(new_ch);
                fl = sched_irq_save();
                spin_lock(&s_ec_lock);
            }
            if (s_ec_free_head < 0 || s_ec_count >= max_entries) break;
        }

        uint32_t b = ec_hash(file_key, file_off);
        int32_t cur = s_ec_buckets[b];
        int dup = 0;
        while (cur >= 0) {
            elf_cache_ent_t *e = ec_slot(cur);
            if (!e || !e->used) break;
            if (e->file_key == file_key && e->file_size == file_size &&
                e->file_off == file_off && e->valid_bytes == valid_bytes) {
                dup = 1;
                break;
            }
            cur = e->next;
        }
        if (dup) continue;

        int32_t idx = s_ec_free_head;
        elf_cache_ent_t *ent = ec_slot(idx);
        if (ent) {
            s_ec_free_head = ent->next;
            ent->file_key = file_key;
            ent->file_size = file_size;
            ent->file_off = file_off;
            ent->phys = phys;
            ent->valid_bytes = valid_bytes;
            ent->next = s_ec_buckets[b];
            ent->used = 1;
            s_ec_buckets[b] = idx;
            s_ec_count++;
            vmm_frame_ref(phys);
        }
    }

    spin_unlock(&s_ec_lock);
    sched_irq_restore(fl);
}

void posix_elf_cache_reclaim(void) {
    if (__atomic_exchange_n(&s_ec_reclaiming, 1u, __ATOMIC_ACQUIRE))
        return;
    for (;;) {
        uint64_t frames[64];
        int fn = 0;
        uint64_t fl = sched_irq_save();
        spin_lock(&s_ec_lock);
        if (s_ec_buckets && s_ec_count > 0) {
            for (uint32_t b = 0; b < ELF_CACHE_BUCKETS && fn < 64; b++) {
                int32_t *pp = &s_ec_buckets[b];
                while (*pp >= 0 && fn < 64) {
                    int32_t idx = *pp;
                    elf_cache_ent_t *e = ec_slot(idx);
                    if (!e || !e->used) { *pp = -1; break; }
                    if (vmm_frame_refcount(e->phys) <= 1u) {
                        *pp = e->next;
                        frames[fn++] = e->phys;
                        e->used = 0;
                        e->phys = 0;
                        e->next = s_ec_free_head;
                        s_ec_free_head = idx;
                        if (s_ec_count > 0) s_ec_count--;
                    } else {
                        pp = &e->next;
                    }
                }
            }
        }
        spin_unlock(&s_ec_lock);
        sched_irq_restore(fl);
        if (fn == 0) break;
        for (int i = 0; i < fn; i++) vmm_free_frame(frames[i]);
    }
    __atomic_store_n(&s_ec_reclaiming, 0u, __ATOMIC_RELEASE);
}

static int ro_page_overlaps_writable(const uint8_t *ph_buf, uint16_t phnum,
                                     uint16_t phentsize, uint64_t load_bias, uint64_t va,
                                     const elf_wrange_t *wr, int n_wr, int wr_overflow) {
    uint64_t va_end = va + PAGE_SZ;
    if (!wr_overflow) {
        for (int j = 0; j < n_wr; j++) {
            if (va < wr[j].end && va_end > wr[j].start) return 1;
        }
        return 0;
    }
    for (uint16_t j = 0; j < phnum; j++) {
        elf64_phdr_t oph;
        memcpy(&oph, ph_buf + (uint64_t)j * phentsize, sizeof(oph));
        if (oph.p_type != PT_LOAD || oph.p_memsz == 0) continue;
        if (!(oph.p_flags & PF_W)) continue;
        uint64_t o_start = (load_bias + oph.p_vaddr) & PAGE_MASK;
        uint64_t o_end = PAGE_UP(load_bias + oph.p_vaddr + oph.p_memsz);
        if (va < o_end && va_end > o_start) return 1;
    }
    return 0;
}

/* Kullanici VA'sina fiziksel cerceve uzerinden yaz (CR3 degistirmeden guvenli). */
static int write_to_space(vmm_space_t sp, uint64_t va, const void *src, uint64_t len) {
    const uint8_t *s = (const uint8_t *)src;
    while (len > 0) {
        uint64_t pte = vmm_space_get_user_pte(sp, va & PAGE_MASK);
        if (!(pte & VMM_PTE_P)) return -1;
        uint64_t pa = pte & VMM_ADDR_MASK;
        uint64_t off = va & (PAGE_SZ - 1ull);
        uint64_t chunk = PAGE_SZ - off;
        if (chunk > len) chunk = len;
        memcpy((void *)(uintptr_t)(pa + off), s, (size_t)chunk);
        va += chunk;
        s += chunk;
        len -= chunk;
    }
    return 0;
}

typedef struct {
    void    *afs_handle;
    uint64_t base_offset;
} afs_src_ctx_t;

static int64_t afs_src_read_at(void *ctx, void *dst, uint64_t len, uint64_t off) {
    afs_src_ctx_t *ac = (afs_src_ctx_t *)ctx;
    if (!ac || !ac->afs_handle) return -1;
    if (off > 0xFFFFFFFFull - ac->base_offset || len > 0xFFFFFFFFull) return -1;
    uint32_t got = afs_read_at(ac->afs_handle, dst, (uint32_t)len,
                               (uint32_t)(ac->base_offset + off));
    return (int64_t)got;
}

static void *elf_lookup_interp_afs(const char *interp_path) {
    if (!interp_path || !interp_path[0]) return 0;
    void *h = posix_afs_lookup(interp_path, 1, 0, 0, 0, 0);
    if (h) return h;
    char cpath[208];
    posix_to_afs_path(interp_path, cpath, sizeof(cpath));
    h = afs_find_handle(cpath);
    if (h) return h;
    h = afs_find_handle(interp_path);
    if (h) return h;
    const char *p = (interp_path[0] == '/') ? interp_path + 1 : interp_path;
    return afs_find_handle(p);
}

static int elf_map_image(posix_proc_t *p, const posix_elf_src_t *src,
                         uint64_t cache_file_key, uint64_t pie_base,
                         elf64_ehdr_t *eh_out, uint64_t *load_bias_out,
                         uint64_t *phdr_va_out, uint64_t *max_end_out,
                         char *interp_out, size_t interp_cap, int *has_interp_out) {
    if (!p || !src || !src->read_at || src->size < sizeof(elf64_ehdr_t))
        return -ENOEXEC;

    if (cache_file_key)
        elf_cache_invalidate_stale(cache_file_key, src->size);

    elf64_ehdr_t eh;
    if (src->read_at(src->ctx, &eh, sizeof(eh), 0) != (int64_t)sizeof(eh))
        return -EIO;
    if (eh.e_ident[0] != 0x7F || eh.e_ident[1] != 'E' ||
        eh.e_ident[2] != 'L'  || eh.e_ident[3] != 'F' ||
        eh.e_ident[4] != 2    || eh.e_machine != 0x3Eu)
        return -ENOEXEC;
    if (eh.e_type != ET_EXEC && eh.e_type != ET_DYN) return -ENOEXEC;
    if (eh.e_phnum == 0 || eh.e_phnum > 128u ||
        eh.e_phentsize < sizeof(elf64_phdr_t) ||
        eh.e_phoff + (uint64_t)eh.e_phnum * eh.e_phentsize > src->size)
        return -ENOEXEC;

    /* Program baslik tablosunu kucuk gecici tampona oku */
    uint64_t ph_bytes = (uint64_t)eh.e_phnum * eh.e_phentsize;
    uint8_t *ph_buf = (uint8_t *)kmalloc((size_t)ph_bytes);
    if (!ph_buf) return -ENOMEM;
    if (src->read_at(src->ctx, ph_buf, ph_bytes, eh.e_phoff) != (int64_t)ph_bytes) {
        kfree(ph_buf);
        return -EIO;
    }

    /* Akisli kopya tamponu (256 KB, heap darsa 64 KB yedek) */
    uint64_t bounce_sz = ELF_STREAM_BUF_SZ;
    uint8_t *bounce = (uint8_t *)kmalloc((size_t)bounce_sz);
    if (!bounce) {
        bounce_sz = ELF_STREAM_BUF_MIN;
        bounce = (uint8_t *)kmalloc((size_t)bounce_sz);
        if (!bounce) {
            kfree(ph_buf);
            return -ENOMEM;
        }
    }

    uint64_t load_bias = (eh.e_type == ET_DYN) ? pie_base : 0ull;
    uint64_t max_end = 0;
    uint64_t phdr_va = 0;
    uint64_t nx = vmm_space_nx_ok() ? VMM_PTE_NX : 0ull;
    int rc = 0;

    if (has_interp_out) *has_interp_out = 0;

    elf_wrange_t wranges[16];
    int n_wr = 0;
    int wr_overflow = 0;
    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        elf64_phdr_t oph;
        memcpy(&oph, ph_buf + (uint64_t)i * eh.e_phentsize, sizeof(oph));
        if (oph.p_type != PT_LOAD || oph.p_memsz == 0 || !(oph.p_flags & PF_W)) continue;
        if (n_wr < 16) {
            wranges[n_wr].start = (load_bias + oph.p_vaddr) & PAGE_MASK;
            wranges[n_wr].end = PAGE_UP(load_bias + oph.p_vaddr + oph.p_memsz);
            n_wr++;
        } else {
            wr_overflow = 1;
            break;
        }
    }

    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        elf64_phdr_t ph;
        memcpy(&ph, ph_buf + (uint64_t)i * eh.e_phentsize, sizeof(ph));

        if (ph.p_type == PT_INTERP) {
            if (interp_out && interp_cap > 0 && has_interp_out && !*has_interp_out && ph.p_filesz > 0) {
                if (ph.p_offset > src->size || ph.p_filesz > src->size - ph.p_offset) {
                    rc = -ENOEXEC;
                    break;
                }
                uint64_t rlen = ph.p_filesz;
                if (rlen > interp_cap) rlen = interp_cap;
                if (src->read_at(src->ctx, interp_out, rlen, ph.p_offset) != (int64_t)rlen) {
                    rc = -EIO;
                    break;
                }
                interp_out[interp_cap - 1] = 0;
                if (rlen < interp_cap) interp_out[rlen] = 0;
                if (interp_out[0] != 0) *has_interp_out = 1;
            }
            continue;
        }
        if (ph.p_type == PT_PHDR) {
            phdr_va = load_bias + ph.p_vaddr;
            continue;
        }
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
        if (ph.p_filesz > ph.p_memsz || ph.p_offset > src->size ||
            ph.p_filesz > src->size - ph.p_offset) {
            rc = -ENOEXEC;
            break;
        }

        uint64_t seg_va = load_bias + ph.p_vaddr;
        uint64_t seg_end = seg_va + ph.p_memsz;
        uint64_t page_start = seg_va & PAGE_MASK;
        uint64_t page_end = PAGE_UP(seg_end);
        if (seg_va < load_bias || seg_end < seg_va || page_end < seg_end ||
            page_end <= page_start ||
            !vmm_space_user_range(page_start, page_end - page_start)) {
            rc = -ENOEXEC;
            break;
        }

        if (eh.e_phoff >= ph.p_offset && eh.e_phoff < ph.p_offset + ph.p_filesz && !phdr_va)
            phdr_va = seg_va + (eh.e_phoff - ph.p_offset);

        uint32_t prot = 0;
        if (ph.p_flags & PF_R) prot |= PROT_READ;
        if (ph.p_flags & PF_W) prot |= PROT_WRITE;
        if (ph.p_flags & PF_X) prot |= PROT_EXEC;

        uint64_t pflags = 0;
        if (prot & PROT_WRITE) pflags |= VMM_PTE_W;
        if (!(prot & PROT_EXEC)) pflags |= nx;

        int seg_ro_cacheable = (cache_file_key != 0) &&
                               ((ph.p_flags & PF_W) == 0) &&
                               ((seg_va & (PAGE_SZ - 1ull)) == 0) &&
                               ((ph.p_offset & (PAGE_SZ - 1ull)) == 0);
        int all_cached = seg_ro_cacheable && (ph.p_filesz > 0);

        for (uint64_t va = page_start; va < page_end; va += PAGE_SZ) {
            uint64_t existing = vmm_space_get_user_pte(p->space, va);
            if (!(existing & VMM_PTE_P)) {
                uint64_t pa = 0;
                uint64_t seg_off = va - seg_va;
                int page_cacheable = seg_ro_cacheable &&
                                     (seg_off < ph.p_filesz) &&
                                     !ro_page_overlaps_writable(ph_buf, eh.e_phnum,
                                                                eh.e_phentsize, load_bias, va,
                                                                wranges, n_wr, wr_overflow);
                if (page_cacheable) {
                    uint64_t avail = ph.p_filesz - seg_off;
                    uint32_t vbytes = (avail >= PAGE_SZ) ? (uint32_t)PAGE_SZ : (uint32_t)avail;
                    pa = elf_cache_lookup_ref(cache_file_key, src->size,
                                              ph.p_offset + seg_off, vbytes);
                }
                if (!pa) {
                    if (seg_off < ph.p_filesz) all_cached = 0;
                    pa = vmm_alloc_frame();
                    if (!pa) { rc = -ENOMEM; break; }
                }
                if (vmm_space_map_user(p->space, va, pa, pflags) != 0) {
                    vmm_free_frame(pa);
                    rc = -ENOMEM;
                    break;
                }
            } else {
                if (va - seg_va < ph.p_filesz) all_cached = 0;
                uint64_t merged = existing & (VMM_PTE_W | VMM_PTE_NX);
                if (pflags & VMM_PTE_W) merged |= VMM_PTE_W;
                if (!(pflags & VMM_PTE_NX)) merged &= ~VMM_PTE_NX;
                vmm_space_protect_user(p->space, va, merged);
            }
        }
        if (rc < 0) break;

        if (posix_vm_add_vma(p, page_start, page_end, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1) < 0) {
            rc = -ENOMEM;
            break;
        }

        /* PT_LOAD dosya icerigini bounce tamponu ile parcali olarak sayfalara akisli yaz.
         * Tum sayfalar RO onbellekten geldiyse disk okumasi tamamen atlanir. */
        if (!all_cached) {
            elf_cache_batch_item_t batch[ELF_CACHE_BATCH_CAP];
            uint32_t batch_n = 0;
            uint64_t done = 0;
            while (done < ph.p_filesz) {
                uint64_t chunk = ph.p_filesz - done;
                if (chunk > bounce_sz) chunk = bounce_sz;
                int64_t got = src->read_at(src->ctx, bounce, chunk, ph.p_offset + done);
                if (got != (int64_t)chunk) { rc = -EIO; break; }
                if (seg_ro_cacheable) {
                    for (uint64_t off_in = 0; off_in < chunk; off_in += PAGE_SZ) {
                        uint64_t p_va = seg_va + done + off_in;
                        uint32_t p_len = (chunk - off_in >= PAGE_SZ)
                                         ? (uint32_t)PAGE_SZ : (uint32_t)(chunk - off_in);
                        uint64_t pte = vmm_space_get_user_pte(p->space, p_va);
                        if (!(pte & VMM_PTE_P)) { rc = -EIO; break; }
                        uint64_t pa = pte & VMM_ADDR_MASK;
                        if (vmm_frame_refcount(pa) == 1u) {
                            memcpy((void *)(uintptr_t)pa, bounce + off_in, p_len);
                            if (!ro_page_overlaps_writable(ph_buf, eh.e_phnum,
                                                           eh.e_phentsize, load_bias, p_va,
                                                           wranges, n_wr, wr_overflow)) {
                                batch[batch_n].file_off = ph.p_offset + done + off_in;
                                batch[batch_n].phys = pa;
                                batch[batch_n].valid_bytes = p_len;
                                batch_n++;
                                if (batch_n == ELF_CACHE_BATCH_CAP) {
                                    elf_cache_insert_batch(cache_file_key, src->size, batch, batch_n);
                                    batch_n = 0;
                                }
                            }
                        }
                    }
                    if (rc < 0) break;
                } else {
                    if (write_to_space(p->space, seg_va + done, bounce, chunk) != 0) {
                        rc = -EIO;
                        break;
                    }
                }
                done += chunk;
            }
            if (rc == 0 && batch_n > 0) {
                elf_cache_insert_batch(cache_file_key, src->size, batch, batch_n);
            }
        }
        if (rc < 0) break;

        if (page_end > max_end) max_end = page_end;
    }

    kfree(bounce);
    kfree(ph_buf);
    if (rc < 0) return rc;
    if (max_end == 0) return -ENOEXEC;

    *eh_out = eh;
    *load_bias_out = load_bias;
    *phdr_va_out = phdr_va;
    *max_end_out = max_end;
    return 0;
}

static int elf_load_stream(posix_proc_t *p, const posix_elf_src_t *src,
                           uint64_t cache_file_key,
                           char *const argv[], int argc,
                           char *const envp[], int envc,
                           posix_elf_info_t *out) {
    if (!p || !src || !src->read_at || !out || src->size < sizeof(elf64_ehdr_t))
        return -ENOEXEC;

    uint64_t t0_ms = clock_ms();
    if (src->size > (4ull * 1024ull * 1024ull))
        serial_printf("[elf] stream load start size=%u KB\n", (unsigned)(src->size / 1024ull));

    elf64_ehdr_t eh;
    uint64_t load_bias = 0, phdr_va = 0, max_end = 0;
    char interp_path[128];
    int has_interp = 0;
    interp_path[0] = 0;

    int rc = elf_map_image(p, src, cache_file_key, POSIX_PIE_LOAD_BASE,
                           &eh, &load_bias, &phdr_va, &max_end,
                           interp_path, sizeof(interp_path), &has_interp);
    if (rc < 0) return rc;

    uint64_t main_entry = load_bias + eh.e_entry;
    if (main_entry < load_bias || !vmm_space_user_range(main_entry, 1))
        return -ENOEXEC;

    uint64_t entry_va = main_entry;
    uint64_t at_base = 0;

    if (has_interp) {
        void *interp_h = elf_lookup_interp_afs(interp_path);
        if (!interp_h) {
            serial_printf("[elf] PT_INTERP bulunamadi: %s\n", interp_path);
            return -ENOENT;
        }
        asi_stat_t iast;
        memset(&iast, 0, sizeof(iast));
        if (afs_stat_handle(interp_h, &iast) != 0 || iast.is_dir || iast.size < sizeof(elf64_ehdr_t))
            return -ENOEXEC;

        afs_src_ctx_t iactx = { interp_h, 0ull };
        posix_elf_src_t isrc = { afs_src_read_at, &iactx, (uint64_t)iast.size };
        elf64_ehdr_t interp_eh;
        uint64_t interp_bias = 0, interp_phdr = 0, interp_max_end = 0;
        rc = elf_map_image(p, &isrc, (uint64_t)(uintptr_t)interp_h, INTERP_LOAD_BASE,
                           &interp_eh, &interp_bias, &interp_phdr, &interp_max_end,
                           0, 0, 0);
        if (rc < 0) return rc;

        uint64_t interp_entry = interp_bias + interp_eh.e_entry;
        if (interp_entry < interp_bias || !vmm_space_user_range(interp_entry, 1))
            return -ENOEXEC;
        entry_va = interp_entry;
        at_base = interp_bias;
    }

    uint64_t nx = vmm_space_nx_ok() ? VMM_PTE_NX : 0ull;

    /* 4 MB kullanici yigini (RW + NX): ust 64 KB hemen eslenir, alt kisim
     * ilk erisimde demand-zeroed #PF ile tahsis edilir. */
    uint64_t stack_bot  = POSIX_USER_STACK_TOP - POSIX_USER_STACK_SZ;
    uint64_t stack_init = POSIX_USER_STACK_TOP - POSIX_USER_STACK_INIT;
    uint64_t stk_flags  = VMM_PTE_W | nx;
    for (uint64_t va = stack_init; va < POSIX_USER_STACK_TOP; va += PAGE_SZ) {
        uint64_t pa = vmm_alloc_frame();
        if (!pa) return -ENOMEM;
        if (vmm_space_map_user(p->space, va, pa, stk_flags) != 0) {
            vmm_free_frame(pa);
            return -ENOMEM;
        }
    }
    if (posix_vm_add_vma(p, stack_bot, POSIX_USER_STACK_TOP,
                         PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1) < 0)
        return -ENOMEM;

    /* System V AMD64 ABI ilk yigin yerlesimi */
    uint64_t sp = POSIX_USER_STACK_TOP;

    uint32_t rnd[4];
    for (int i = 0; i < 4; i++) rnd[i] = net_rand32();
    sp -= 16;
    uint64_t rand_va = sp;
    write_to_space(p->space, rand_va, rnd, 16);

    uint64_t env_vas[ELF_MAX_STACK_ENVS];
    if (envc > ELF_MAX_STACK_ENVS) envc = ELF_MAX_STACK_ENVS;
    for (int i = envc - 1; i >= 0; i--) {
        uint64_t n = strlen(envp[i]) + 1;
        sp -= n;
        env_vas[i] = sp;
        write_to_space(p->space, sp, envp[i], n);
    }

    uint64_t arg_vas[ELF_MAX_STACK_ARGS];
    if (argc > ELF_MAX_STACK_ARGS) argc = ELF_MAX_STACK_ARGS;
    for (int i = argc - 1; i >= 0; i--) {
        uint64_t n = strlen(argv[i]) + 1;
        sp -= n;
        arg_vas[i] = sp;
        write_to_space(p->space, sp, argv[i], n);
    }

    sp &= ~15ull;

    uint64_t auxv[][2] = {
        { AT_PHDR,   phdr_va },
        { AT_PHENT,  eh.e_phentsize },
        { AT_PHNUM,  eh.e_phnum },
        { AT_PAGESZ, PAGE_SZ },
        { AT_BASE,   at_base },
        { AT_FLAGS,  0 },
        { AT_ENTRY,  main_entry },
        { AT_UID,    (uint64_t)p->uid },
        { AT_EUID,   (uint64_t)p->euid },
        { AT_GID,    (uint64_t)p->gid },
        { AT_EGID,   (uint64_t)p->egid },
        { AT_SECURE, (uint64_t)((p->uid != p->euid || p->gid != p->egid) ? 1u : 0u) },
        { AT_RANDOM, rand_va },
        { AT_NULL,   0 },
    };
    int aux_n = (int)(sizeof(auxv) / sizeof(auxv[0]));

    int qwords = 1 + argc + 1 + envc + 1 + 2 * aux_n;
    if (qwords & 1) sp -= 8;

    uint64_t frame_bytes = (uint64_t)qwords * 8ull;
    sp -= frame_bytes;
    uint64_t cur = sp;

    uint64_t w;
    w = (uint64_t)argc; write_to_space(p->space, cur, &w, 8); cur += 8;
    for (int i = 0; i < argc; i++) {
        write_to_space(p->space, cur, &arg_vas[i], 8); cur += 8;
    }
    w = 0; write_to_space(p->space, cur, &w, 8); cur += 8;
    for (int i = 0; i < envc; i++) {
        write_to_space(p->space, cur, &env_vas[i], 8); cur += 8;
    }
    w = 0; write_to_space(p->space, cur, &w, 8); cur += 8;
    for (int i = 0; i < aux_n; i++) {
        write_to_space(p->space, cur, &auxv[i][0], 8); cur += 8;
        write_to_space(p->space, cur, &auxv[i][1], 8); cur += 8;
    }

    p->brk_base = PAGE_UP(max_end + PAGE_SZ);
    p->brk_cur  = p->brk_base;
    if (p->mmap_next < p->brk_base + (64ull * 1024ull * 1024ull))
        p->mmap_next = PAGE_UP(p->brk_base + (64ull * 1024ull * 1024ull));

    out->entry    = entry_va;
    out->user_rsp = sp;
    out->brk_base = p->brk_base;
    if (src->size > (4ull * 1024ull * 1024ull))
        serial_printf("[elf] stream load OK in %u ms entry=0x%X%08X rsp=0x%X%08X\n",
                      (unsigned)(clock_ms() - t0_ms),
                      (unsigned)(entry_va >> 32), (unsigned)entry_va,
                      (unsigned)(sp >> 32), (unsigned)sp);
    return 0;
}

typedef struct {
    const uint8_t *img;
    uint64_t       size;
} mem_src_ctx_t;

static int64_t mem_src_read_at(void *ctx, void *dst, uint64_t len, uint64_t off) {
    mem_src_ctx_t *m = (mem_src_ctx_t *)ctx;
    if (off >= m->size) return 0;
    uint64_t avail = m->size - off;
    if (len > avail) len = avail;
    memcpy(dst, m->img + off, (size_t)len);
    return (int64_t)len;
}

int posix_elf_load(posix_proc_t *p, const uint8_t *img, uint64_t size,
                   char *const argv[], int argc,
                   char *const envp[], int envc,
                   posix_elf_info_t *out) {
    if (!img) return -ENOEXEC;
    mem_src_ctx_t m = { img, size };
    posix_elf_src_t src = { mem_src_read_at, &m, size };
    return elf_load_stream(p, &src, 0ull, argv, argc, envp, envc, out);
}

int posix_elf_load_afs_off(posix_proc_t *p, void *afs_handle,
                           uint64_t base_offset, uint64_t size,
                           char *const argv[], int argc,
                           char *const envp[], int envc,
                           posix_elf_info_t *out) {
    if (!afs_handle) return -ENOENT;
    afs_src_ctx_t actx = { afs_handle, base_offset };
    posix_elf_src_t src = { afs_src_read_at, &actx, size };
    uint64_t key = ((uint64_t)(uintptr_t)afs_handle) ^ base_offset;
    return elf_load_stream(p, &src, key, argv, argc, envp, envc, out);
}

int posix_elf_load_afs(posix_proc_t *p, void *afs_handle, uint64_t size,
                       char *const argv[], int argc,
                       char *const envp[], int envc,
                       posix_elf_info_t *out) {
    return posix_elf_load_afs_off(p, afs_handle, 0ull, size,
                                  argv, argc, envp, envc, out);
}
