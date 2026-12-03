/**
 * Arctian Shield — Yerlesik Antivirus ve Ring-3 Siki Izin Onay Kapisi
 *
 * 1) Statik + sezgisel tarama:
 *    - EICAR standart antivirus test imzasi (68 bayt, iki parca halinde insa)
 *    - Yikici kabuk/betik kaliplari ("rm -rf / ", "dd if=/dev/zero of=/dev/")
 *    - ELF64 RWX sezgisi (PT_LOAD icinde PF_R|PF_W|PF_X = 0x7 bayragi)
 *      hem ham ELF64 hem de WLF_FLAG_RING3_ELF konteynerleri icin
 * 2) Karantina: C:/karantina/<dosya>.quar (mode 0400, calistirilamaz)
 * 3) Thread-safe Ring-3 Onay Posta Kutusu:
 *    Ring-3 syscall is parcaciklari dogrudan LVGL cagiramaz; istek posta
 *    kutusuna konur, desktop_main() dongusunde sec_consent_drain() ile LVGL
 *    baglaminda islenip sonuc geri yazilir.
 */
#include "av.h"
#include "afs.h"
#include "alloc.h"
#include "posix.h"
#include "sched.h"
#include "serial.h"
#include "wlf.h"
#include <string.h>

#define AV_SCAN_MAX_BYTES   (512u * 1024u)
#define AV_ELF_PEEK_BYTES   (64u * 1024u)
#define AV_QUAR_DIR         "C:/karantina"

#define ELF_PT_LOAD         1u
#define ELF_PF_X            1u
#define ELF_PF_W            2u
#define ELF_PF_R            4u
#define ELF_PF_RWX          (ELF_PF_R | ELF_PF_W | ELF_PF_X)

static volatile int s_av_enabled = 1;
static volatile int s_strict_enabled = 1;

static spinlock_t   s_alert_lock = { 0 };
static char         s_last_alert[192];

static void av_scpy(char *dst, int cap, const char *src) {
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = 0; return; }
    int i = 0;
    for (; src[i] && i < cap - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

static void av_scat(char *dst, int cap, const char *src) {
    if (!dst || cap <= 0 || !src) return;
    int i = 0;
    while (i < cap - 1 && dst[i]) i++;
    for (int j = 0; src[j] && i < cap - 1; j++, i++) dst[i] = src[j];
    dst[i] = 0;
}

static int av_streq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == *b;
}

int av_is_enabled(void) {
    return __atomic_load_n(&s_av_enabled, __ATOMIC_ACQUIRE) ? 1 : 0;
}

void av_set_enabled(int on) {
    __atomic_store_n(&s_av_enabled, on ? 1 : 0, __ATOMIC_RELEASE);
}

int sec_strict_is_enabled(void) {
    return __atomic_load_n(&s_strict_enabled, __ATOMIC_ACQUIRE) ? 1 : 0;
}

void sec_strict_set_enabled(int on) {
    __atomic_store_n(&s_strict_enabled, on ? 1 : 0, __ATOMIC_RELEASE);
}

void av_record_alert(const char *path, const char *threat) {
    uint64_t fl = sched_irq_save();
    spin_lock(&s_alert_lock);
    s_last_alert[0] = 0;
    av_scpy(s_last_alert, sizeof(s_last_alert), path ? path : "?");
    if (threat && threat[0]) {
        av_scat(s_last_alert, sizeof(s_last_alert), " (");
        av_scat(s_last_alert, sizeof(s_last_alert), threat);
        av_scat(s_last_alert, sizeof(s_last_alert), ")");
    }
    spin_unlock(&s_alert_lock);
    sched_irq_restore(fl);
}

const char *av_get_last_alert(void) {
    return s_last_alert;
}

static int av_find_sub(const uint8_t *buf, uint32_t len,
                       const uint8_t *pat, uint32_t pat_len, uint32_t *match_off) {
    if (!buf || !pat || pat_len == 0 || len < pat_len) return 0;
    uint32_t limit = len - pat_len;
    for (uint32_t i = 0; i <= limit; i++) {
        if (buf[i] != pat[0]) continue;
        uint32_t j = 1;
        while (j < pat_len && buf[i + j] == pat[j]) j++;
        if (j == pat_len) {
            if (match_off) *match_off = i;
            return 1;
        }
    }
    return 0;
}

static int av_is_cmd_boundary(uint8_t c) {
    return (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
            c == ';' || c == '&' || c == '|' || c == '\'' ||
            c == '"' || c == '*' || c == 0);
}

static int av_check_eicar(const uint8_t *buf, uint32_t len) {
    /* Host AV tarayicilarinin kendi kaynak kodumuzu yanlis pozitif olarak
     * isaretlememesi icin 68 baytlik EICAR dizesi calisma zamaninda iki
     * parcadan birlestirilir. */
    static const char p1[] = "X5O!P%@AP[4\\PZX54(P^)7CC)7}";
    static const char p2[] = "$EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*";
    uint8_t sig[72];
    uint32_t n = 0;
    for (uint32_t i = 0; p1[i] && n < sizeof(sig); i++) sig[n++] = (uint8_t)p1[i];
    for (uint32_t i = 0; p2[i] && n < sizeof(sig); i++) sig[n++] = (uint8_t)p2[i];
    return av_find_sub(buf, len, sig, n, 0);
}

static int av_check_destructive_cmd(const uint8_t *buf, uint32_t len) {
    static const char rm1[] = "rm -rf /";
    static const char rm2[] = "rm -fr /";
    static const char dd1[] = "dd if=/dev/zero of=/dev/";

    if (len >= sizeof(dd1) - 1u &&
        av_find_sub(buf, len, (const uint8_t *)dd1, (uint32_t)(sizeof(dd1) - 1u), 0)) {
        return 1;
    }

    const char *rms[2] = { rm1, rm2 };
    const uint32_t rmlen = 8u;
    for (int k = 0; k < 2; k++) {
        if (len < rmlen) continue;
        uint32_t limit = len - rmlen;
        for (uint32_t i = 0; i <= limit; i++) {
            if (memcmp(buf + i, rms[k], rmlen) != 0) continue;
            if (i + rmlen == len || av_is_cmd_boundary(buf[i + rmlen]))
                return 1;
        }
    }
    return 0;
}

typedef struct __attribute__((packed)) {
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
} av_elf64_ehdr_t;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} av_elf64_phdr_t;

static int av_check_elf64_rwx(const uint8_t *elf, uint32_t len) {
    if (!elf || len < sizeof(av_elf64_ehdr_t)) return 0;
    if (elf[0] != 0x7Fu || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F') return 0;
    if (elf[4] != 2u || elf[5] != 1u) return 0; /* ELFCLASS64 + ELFDATA2LSB */

    av_elf64_ehdr_t eh;
    memcpy(&eh, elf, sizeof(eh));
    if (eh.e_phentsize < sizeof(av_elf64_phdr_t) || eh.e_phentsize > 256u) return 0;
    if (eh.e_phnum == 0u || eh.e_phnum > 256u) return 0;
    if (eh.e_phoff > (uint64_t)len) return 0;
    uint64_t tbl_bytes = (uint64_t)eh.e_phnum * (uint64_t)eh.e_phentsize;
    if (tbl_bytes > (uint64_t)len - eh.e_phoff) return 0;

    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        av_elf64_phdr_t ph;
        uint64_t off = eh.e_phoff + (uint64_t)i * (uint64_t)eh.e_phentsize;
        memcpy(&ph, elf + off, sizeof(ph));
        if (ph.p_type == ELF_PT_LOAD && (ph.p_flags & ELF_PF_RWX) == ELF_PF_RWX) {
            return 1;
        }
    }
    return 0;
}

int av_scan_buffer(const uint8_t *buf, uint32_t len, const char *name,
                   char *threat_out, int threat_cap) {
    (void)name;
    if (threat_out && threat_cap > 0) threat_out[0] = 0;
    if (!buf || len == 0) return 0;

    /* Kontrol 1: Standart EICAR test imzasi */
    if (av_check_eicar(buf, len)) {
        av_scpy(threat_out, threat_cap, "EICAR.Test.Signature");
        return 1;
    }

    /* Kontrol 2: Yikici kabuk / betik kaliplari */
    if (av_check_destructive_cmd(buf, len)) {
        av_scpy(threat_out, threat_cap, "Trojan.Destructive.Cmd");
        return 1;
    }

    /* Kontrol 3: ELF64 RWX sezgisi (ham ELF64 veya WLF_FLAG_RING3_ELF konteyneri) */
    const uint8_t *elf_ptr = 0;
    uint32_t elf_len = 0;
    if (len >= 4u && buf[0] == 0x7Fu && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F') {
        elf_ptr = buf;
        elf_len = len;
    } else if (len >= WLF_HEADER_SIZE) {
        wlf_header_t wh;
        memcpy(&wh, buf, sizeof(wh));
        if (wh.magic == WLF_MAGIC && wh.version == WLF_VERSION &&
            (wh.flags & WLF_FLAG_RING3_ELF) &&
            wh.payload_off >= WLF_HEADER_SIZE && wh.payload_off < len) {
            uint32_t avail = len - wh.payload_off;
            elf_ptr = buf + wh.payload_off;
            elf_len = (wh.payload_len > 0u && wh.payload_len < avail) ? wh.payload_len : avail;
        }
    }
    if (elf_ptr && av_check_elf64_rwx(elf_ptr, elf_len)) {
        av_scpy(threat_out, threat_cap, "Heuristic.ELF64.RWX");
        return 1;
    }

    return 0;
}

static void *av_find_afs(const char *path, char *norm_out, int norm_cap) {
    if (!path || !path[0]) return 0;
    void *h = afs_find_handle(path);
    if (h) {
        av_scpy(norm_out, norm_cap, path);
        return h;
    }
    const char *p = path;
    while (*p == '/') p++;
    if (!p[0]) return 0;
    h = afs_find_handle(p);
    if (h) {
        av_scpy(norm_out, norm_cap, p);
        return h;
    }
    char cpath[260];
    av_scpy(cpath, sizeof(cpath), "C:/");
    av_scat(cpath, sizeof(cpath), p);
    h = afs_find_handle(cpath);
    if (h) {
        av_scpy(norm_out, norm_cap, cpath);
        return h;
    }
    return 0;
}

int av_scan_file(const char *afs_path, char *threat_out, int threat_cap) {
    if (threat_out && threat_cap > 0) threat_out[0] = 0;
    if (!afs_path || !afs_path[0]) return 0;

    char norm[260];
    void *h = av_find_afs(afs_path, norm, sizeof(norm));
    if (!h) return 0;

    asi_stat_t ast;
    memset(&ast, 0, sizeof(ast));
    if (afs_stat_handle(h, &ast) != 0 || ast.is_dir || ast.size == 0) return 0;

    uint32_t to_read = (ast.size > AV_SCAN_MAX_BYTES) ? AV_SCAN_MAX_BYTES : ast.size;
    uint8_t *buf = (uint8_t *)kmalloc(to_read);
    if (!buf) return 0;

    uint32_t got = afs_read_at(h, buf, to_read, 0);
    int hit = 0;
    if (got > 0) {
        hit = av_scan_buffer(buf, got, norm, threat_out, threat_cap);
        /* Buyuk ikonlu WLF_FLAG_RING3_ELF paketinde ELF govdesi 512 KB sonrasindaysa */
        if (!hit && got >= WLF_HEADER_SIZE) {
            wlf_header_t wh;
            memcpy(&wh, buf, sizeof(wh));
            if (wh.magic == WLF_MAGIC && wh.version == WLF_VERSION &&
                (wh.flags & WLF_FLAG_RING3_ELF) &&
                wh.payload_off >= got && wh.payload_off < ast.size) {
                uint32_t rem = ast.size - wh.payload_off;
                uint32_t elf_rd = (rem > AV_ELF_PEEK_BYTES) ? AV_ELF_PEEK_BYTES : rem;
                uint8_t *ebuf = (uint8_t *)kmalloc(elf_rd);
                if (ebuf) {
                    uint32_t egot = afs_read_at(h, ebuf, elf_rd, wh.payload_off);
                    if (egot > 0) {
                        hit = av_scan_buffer(ebuf, egot, norm, threat_out, threat_cap);
                    }
                    kfree(ebuf);
                }
            }
        }
    }
    kfree(buf);
    return hit;
}

static void av_basename(const char *path, char *out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!path) return;
    const char *last = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') last = p + 1;
    }
    av_scpy(out, cap, last);
}

int av_quarantine_file(const char *afs_path) {
    if (!afs_path || !afs_path[0]) return -1;

    int prev_u = 0, prev_g = 0;
    afs_get_subject(&prev_u, &prev_g);
    afs_set_current_uid(0, 0);

    char norm[260];
    void *h = av_find_afs(afs_path, norm, sizeof(norm));
    if (!h) {
        afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
        return -1;
    }

    asi_stat_t ast;
    memset(&ast, 0, sizeof(ast));
    if (afs_stat_handle(h, &ast) != 0 || ast.is_dir) {
        afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
        return -1;
    }

    if (afs_ensure_dir(AV_QUAR_DIR) != 0) {
        afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
        return -1;
    }

    char base[128];
    av_basename(norm, base, sizeof(base));
    if (!base[0]) {
        afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
        return -1;
    }

    char dst[256];
    av_scpy(dst, sizeof(dst), AV_QUAR_DIR "/");
    /* ".quar" icin 5 bayt yer birak */
    int dlen = 0;
    while (dst[dlen]) dlen++;
    int max_base = (int)sizeof(dst) - dlen - 6;
    if (max_base <= 0) {
        afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
        return -1;
    }
    for (int i = 0; base[i] && i < max_base; i++) dst[dlen++] = base[i];
    dst[dlen] = 0;
    av_scat(dst, sizeof(dst), ".quar");

    int rc = afs_rename_replace(norm, dst);
    if (rc != 0) {
        /* Yedek yol: icerigi kopyala, kaldir ve 0400 yap */
        uint32_t sz = ast.size;
        if (sz <= 8u * 1024u * 1024u) {
            uint8_t *buf = sz ? (uint8_t *)kmalloc(sz) : 0;
            if (!sz || buf) {
                uint32_t got = sz ? afs_read_at(h, buf, sz, 0) : 0;
                if (got == sz) {
                    void *dh = afs_create_handle(dst);
                    if (dh && afs_write_handle(dh, buf ? (const void *)buf : "", sz) == 0) {
                        (void)afs_remove(norm);
                        rc = 0;
                    }
                }
                if (buf) kfree(buf);
            }
        }
    }

    if (rc == 0) {
        (void)afs_chmod(dst, 0400u);
    }

    afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
    return rc == 0 ? 0 : -1;
}

static void av_join_dir(const char *dir, const char *name, char *out, int cap) {
    av_scpy(out, cap, dir);
    int n = 0;
    while (out[n]) n++;
    if (n > 0 && out[n - 1] != '/' && n < cap - 1) {
        out[n++] = '/';
        out[n] = 0;
    }
    av_scat(out, cap, name);
}

static void av_scan_dir_rec(const char *dir_path, int depth,
                            int *files_scanned, int *threats_found,
                            char *first_threat_path, int path_cap,
                            char *first_threat_name, int name_cap) {
    if (!dir_path || !dir_path[0] || depth > 4) return;
    if (av_streq_ci(dir_path, AV_QUAR_DIR) || av_streq_ci(dir_path, AV_QUAR_DIR "/"))
        return;

    int count = afs_count_dir(dir_path);
    for (int i = 0; i < count; i++) {
        char entry[AFS_PATH_MAX];
        int is_dir = 0;
        if (afs_list_dir(dir_path, i, entry, (int)sizeof(entry), &is_dir) != 0)
            continue;
        if (!entry[0] || strcmp(entry, ".") == 0 || strcmp(entry, "..") == 0)
            continue;

        char full[AFS_PATH_MAX];
        av_join_dir(dir_path, entry, full, (int)sizeof(full));

        if (is_dir) {
            av_scan_dir_rec(full, depth + 1, files_scanned, threats_found,
                            first_threat_path, path_cap,
                            first_threat_name, name_cap);
            continue;
        }

        if (files_scanned) (*files_scanned)++;
        char threat[64];
        if (av_scan_file(full, threat, sizeof(threat))) {
            if (threats_found) (*threats_found)++;
            if (first_threat_path && path_cap > 0 && !first_threat_path[0])
                av_scpy(first_threat_path, path_cap, full);
            if (first_threat_name && name_cap > 0 && !first_threat_name[0])
                av_scpy(first_threat_name, name_cap, threat);
        }
    }
}

int av_scan_dir(const char *dir_path, int *files_scanned, int *threats_found,
                char *first_threat_path, int path_cap,
                char *first_threat_name, int name_cap) {
    if (files_scanned) *files_scanned = 0;
    if (threats_found) *threats_found = 0;
    if (first_threat_path && path_cap > 0) first_threat_path[0] = 0;
    if (first_threat_name && name_cap > 0) first_threat_name[0] = 0;
    if (!dir_path || !dir_path[0]) return -1;

    int prev_u = 0, prev_g = 0;
    afs_get_subject(&prev_u, &prev_g);
    afs_set_current_uid(0, 0);

    av_scan_dir_rec(dir_path, 0, files_scanned, threats_found,
                    first_threat_path, path_cap,
                    first_threat_name, name_cap);

    afs_set_current_uid((uint16_t)prev_u, (uint16_t)prev_g);
    return 0;
}

/* ================================================================== */
/* Ring-3 Onay Posta Kutusu (Syscall <-> Desktop LVGL Thread Koprusu) */
/* ================================================================== */

static sec_consent_handler_t s_consent_handler = 0;
static spinlock_t            s_cbox_lock = { 0 };

static struct {
    volatile int busy;
    volatile int done;
    int          perm_type;
    int          verdict;
    char         app_name[48];
    char         target[192];
} s_cbox;

void sec_consent_register(sec_consent_handler_t handler) {
    uint64_t fl = sched_irq_save();
    spin_lock(&s_cbox_lock);
    s_consent_handler = handler;
    spin_unlock(&s_cbox_lock);
    sched_irq_restore(fl);
}

void sec_consent_drain(void) {
    sec_consent_handler_t handler = 0;
    char app_name[48];
    char target[192];
    int  perm_type = 0;
    int  have = 0;

    uint64_t fl = sched_irq_save();
    spin_lock(&s_cbox_lock);
    if (s_cbox.busy && !s_cbox.done && s_consent_handler) {
        handler = s_consent_handler;
        perm_type = s_cbox.perm_type;
        av_scpy(app_name, sizeof(app_name), s_cbox.app_name);
        av_scpy(target, sizeof(target), s_cbox.target);
        have = 1;
    }
    spin_unlock(&s_cbox_lock);
    sched_irq_restore(fl);

    if (!have || !handler) return;

    int verdict = handler(app_name, perm_type, target);

    fl = sched_irq_save();
    spin_lock(&s_cbox_lock);
    s_cbox.verdict = verdict;
    __atomic_store_n(&s_cbox.done, 1, __ATOMIC_RELEASE);
    spin_unlock(&s_cbox_lock);
    sched_irq_restore(fl);
}

int sec_consent_request(const char *app_name, int perm_type, const char *target) {
    if (!sec_strict_is_enabled()) return SEC_PERM_ONCE;

    /* Masaustu isleyicisi henuz kaydedilmediyse (erken acilis) izin ver */
    sec_consent_handler_t handler = __atomic_load_n(&s_consent_handler, __ATOMIC_ACQUIRE);
    if (!handler) return SEC_PERM_ONCE;

    /* Guvenlik: masaustu is parcaciginin kendisi burada bloklanmamali */
    if (sched_current() == 0) {
        return handler(app_name ? app_name : "Uygulama", perm_type, target ? target : "");
    }

    for (;;) {
        uint64_t fl = sched_irq_save();
        spin_lock(&s_cbox_lock);
        if (!s_consent_handler) {
            spin_unlock(&s_cbox_lock);
            sched_irq_restore(fl);
            return SEC_PERM_ONCE;
        }
        if (!s_cbox.busy) {
            s_cbox.busy = 1;
            __atomic_store_n(&s_cbox.done, 0, __ATOMIC_RELEASE);
            s_cbox.perm_type = perm_type;
            s_cbox.verdict = SEC_PERM_DENY;
            av_scpy(s_cbox.app_name, sizeof(s_cbox.app_name),
                    (app_name && app_name[0]) ? app_name : "Uygulama");
            av_scpy(s_cbox.target, sizeof(s_cbox.target), target ? target : "");
            spin_unlock(&s_cbox_lock);
            sched_irq_restore(fl);
            break;
        }
        spin_unlock(&s_cbox_lock);
        sched_irq_restore(fl);
        sched_sleep_ms(5);
    }

    while (!__atomic_load_n(&s_cbox.done, __ATOMIC_ACQUIRE)) {
        if (!__atomic_load_n(&s_consent_handler, __ATOMIC_ACQUIRE)) break;
        sched_sleep_ms(5);
    }

    uint64_t fl = sched_irq_save();
    spin_lock(&s_cbox_lock);
    int verdict = s_cbox.done ? s_cbox.verdict : SEC_PERM_ONCE;
    s_cbox.busy = 0;
    s_cbox.done = 0;
    spin_unlock(&s_cbox_lock);
    sched_irq_restore(fl);

    return verdict;
}

int sec_consent_gate_proc(posix_proc_t *p, int perm_type, const char *target) {
    if (!sec_strict_is_enabled()) return 0;
    if (!p || p->is_system) return 0;
    if (!__atomic_load_n(&s_consent_handler, __ATOMIC_ACQUIRE)) return 0;

    const char *tgt = target ? target : "";

    /* 1) Surec ici izin onbellegine bak */
    uint64_t fl = sched_irq_save();
    spin_lock(&p->lock);
    for (int i = 0; i < p->sec_cache_n && i < POSIX_SEC_CACHE_MAX; i++) {
        if (p->sec_cache[i].type == (uint8_t)perm_type &&
            strcmp(p->sec_cache[i].target, tgt) == 0) {
            uint8_t v = p->sec_cache[i].verdict;
            spin_unlock(&p->lock);
            sched_irq_restore(fl);
            return (v == SEC_PERM_DENY) ? -EACCES : 0;
        }
    }
    spin_unlock(&p->lock);
    sched_irq_restore(fl);

    /* 2) Masaustu LVGL onay penceresine koprule */
    const char *aname = p->app_name[0] ? p->app_name : (p->name[0] ? p->name : "Uygulama");
    int verdict = sec_consent_request(aname, perm_type, tgt);
    uint8_t cached_v = (verdict == SEC_PERM_ONCE || verdict == SEC_PERM_ALWAYS)
                       ? (uint8_t)verdict : (uint8_t)SEC_PERM_DENY;

    /* 3) Karari surec onbellegine kaydet (her karede tekrar sormasin) */
    fl = sched_irq_save();
    spin_lock(&p->lock);
    int found = 0;
    for (int i = 0; i < p->sec_cache_n && i < POSIX_SEC_CACHE_MAX; i++) {
        if (p->sec_cache[i].type == (uint8_t)perm_type &&
            strcmp(p->sec_cache[i].target, tgt) == 0) {
            p->sec_cache[i].verdict = cached_v;
            found = 1;
            break;
        }
    }
    if (!found && p->sec_cache_n < POSIX_SEC_CACHE_MAX) {
        int idx = p->sec_cache_n++;
        p->sec_cache[idx].type = (uint8_t)perm_type;
        p->sec_cache[idx].verdict = cached_v;
        av_scpy(p->sec_cache[idx].target, sizeof(p->sec_cache[idx].target), tgt);
    }
    spin_unlock(&p->lock);
    sched_irq_restore(fl);

    return (cached_v == SEC_PERM_DENY) ? -EACCES : 0;
}
