/*
 * asi_linux.c — ASI (Arctian System Interface) v2'nin Linux gerçeklemesi.
 *
 * Masaüstü kabuğu (desktop/) çekirdek yerine bu tabloyu görür: dosya işlemleri
 * host dosya sistemine, zaman CLOCK_MONOTONIC/POSIX'e, süreçler fork/exec'e,
 * ağ BSD soketlerine eşlenir. SDL bağımlılıkları (gfx/input) main.c'dedir;
 * bu dosya onların struct'larını dışarıdan alır.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>
#include <unistd.h>

#include "asi.h"
#include "recover.h"

/* ---- recover (çökme koruma) ----
 * Kernel'de özel asm ile; host'ta sigsetjmp/siglongjmp ile eşlenir.
 * Kritik: sigsetjmp makro olarak ÇAĞIRICI çerçevesinde açılır (bkz.
 * include/arctian/recover.h); sıradan bir fonksiyona konursa longjmp ölü
 * çerçeveye döner. */
static struct {
    arctian_recover_t *ctx;
    volatile int       armed;
} s_recov;

int arctian_recover_arm(arctian_recover_t *ctx) {
    s_recov.ctx = ctx;
    s_recov.armed = 1;
    return 0;
}

void arctian_longjmp(arctian_recover_t *ctx, int code) {
    if (ctx) ctx->code = code;
    siglongjmp(arctian_recover_env, code ? code : 1);
}

/* İstisna sinyalleri: kurtarma noktası varsa oraya dön. */
static void crash_handler(int sig) {
    if (s_recov.armed && s_recov.ctx) {
        s_recov.ctx->code = 1;
        snprintf(s_recov.ctx->reason, sizeof(s_recov.ctx->reason),
                 "host sinyali %d", sig);
        siglongjmp(arctian_recover_env, 1);
    }
    _exit(70 + (sig & 15));
}

void asi_linux_install_crash_handler(void) {
    signal(SIGSEGV, crash_handler);
    signal(SIGFPE, crash_handler);
    signal(SIGBUS, crash_handler);
}

/* ================================================================== */
/* console                                                             */
/* ================================================================== */
static void con_clear(void) { fputs("\033[2J\033[H", stdout); }
static void con_putc(char c) { fputc(c, stdout); }
static void con_puts(const char *s) { fputs(s, stdout); }
static void con_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

static asi_console_t s_console = {
    .clear = con_clear, .putc = con_putc, .puts = con_puts, .printf = con_printf,
};

/* ================================================================== */
/* mem                                                                 */
/* ================================================================== */
static void *mem_alloc(size_t n) { return malloc(n); }
static void mem_free(void *p) { free(p); }
static void mem_memset(void *d, int c, size_t n) { memset(d, c, n); }
static void mem_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
static void mem_info(asi_meminfo_t *o) {
    memset(o, 0, sizeof(*o));
    o->total = 1ull << 31;
    o->free = 1ull << 30;
}

static asi_mem_t s_mem = {
    .alloc = mem_alloc, .free = mem_free,
    .memset = mem_memset, .memcpy = mem_memcpy, .info = mem_info,
};

/* ================================================================== */
/* time                                                                */
/* ================================================================== */
static int s_tz_minutes = 180;

__attribute__((weak)) void asi_host_tick_hook(void) {}

static uint64_t t_ticks_ms(void) {
    asi_host_tick_hook();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void t_sleep_ms(uint32_t ms) {
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, 0);
}

static int t_now(asi_datetime_t *o) {
    time_t utc = time(0) + (time_t)s_tz_minutes * 60;
    struct tm tmv;
    gmtime_r(&utc, &tmv);
    memset(o, 0, sizeof(*o));
    o->year = tmv.tm_year + 1900;
    o->month = tmv.tm_mon + 1;
    o->day = tmv.tm_mday;
    o->hour = tmv.tm_hour;
    o->minute = tmv.tm_min;
    o->second = tmv.tm_sec;
    o->weekday = tmv.tm_wday;
    return 1;
}

static int t_ntp_sync(uint32_t timeout_ms) { (void)timeout_ms; return -1; }
static uint64_t t_unix_now(void) { return (uint64_t)time(0); }
static void t_set_unix(uint32_t s) { (void)s; }
static void t_set_tz(int minutes) { s_tz_minutes = minutes; }

static asi_time_t s_time = {
    .ticks_ms = t_ticks_ms, .sleep_ms = t_sleep_ms, .now = t_now,
    .ntp_sync = t_ntp_sync, .unix_now = t_unix_now, .set_unix = t_set_unix,
    .set_tz_offset = t_set_tz,
};

/* ================================================================== */
/* storage (host'ta bölüm yok)                                         */
/* ================================================================== */
static int st_read_sectors(uint32_t lba, uint32_t count, void *buf) {
    (void)lba; (void)count; (void)buf; return -1;
}
static int st_write_sectors(uint32_t lba, uint32_t count, const void *buf) {
    (void)lba; (void)count; (void)buf; return -1;
}
static int st_present(void) { return 0; }

static asi_storage_t s_storage = {
    .read_sectors = st_read_sectors, .write_sectors = st_write_sectors,
    .present = st_present,
};

/* ================================================================== */
/* fs — host dosya sistemi köprüsü                                     */
/* AFS yolları ("C:/apps" gibi) $ARCTIAN_HOME/C/... altına eşlenir.     */
/* ================================================================== */
static const char *s_fs_root_dir;

static const char *fs_home(void) {
    if (s_fs_root_dir) return s_fs_root_dir;
    s_fs_root_dir = getenv("ARCTIAN_HOME");
    if (!s_fs_root_dir || !s_fs_root_dir[0]) {
        static char buf[512];
        const char *home = getenv("HOME") ? getenv("HOME") : "/tmp";
        snprintf(buf, sizeof(buf), "%s/.arctian-host", home);
        s_fs_root_dir = buf;
    }
    return s_fs_root_dir;
}

static void fs_host_path(const char *path, char *out, int cap) {
    if (path && (path[0] == '/' )) {
        snprintf(out, (size_t)cap, "%s", path);
        return;
    }
    snprintf(out, (size_t)cap, "%s/%s", fs_home(), path ? path : "");
    /* "/./" ve "//" sıkıştır */
    char *p;
    while ((p = strstr(out, "//"))) memmove(p, p + 1, strlen(p));
}

/* Tanıtıcı: dizin için yol, dosya için tembel FILE*. ASI'de close yok;
 * açık FILE* sayısı FP_MAX'ı aşınca en eski kapatılır (konumu saklanır,
 * erişimde yeniden açılır). */
#define FP_MAX 64
typedef struct fs_handle {
    int is_dir;
    char path[1024];
    FILE *fp;
    long pos;
    struct fs_handle *older, *newer;
} fs_handle_t;

static fs_handle_t *s_fp_lru_newest, *s_fp_lru_oldest;
static int s_fp_open;

static void fp_lru_unlink(fs_handle_t *h) {
    if (h->older) h->older->newer = h->newer; else s_fp_lru_oldest = h->newer;
    if (h->newer) h->newer->older = h->older; else s_fp_lru_newest = h->older;
    h->older = h->newer = 0;
}

static void fp_lru_push(fs_handle_t *h) {
    h->older = 0;
    h->newer = s_fp_lru_newest;
    if (s_fp_lru_newest) s_fp_lru_newest->older = h;
    s_fp_lru_newest = h;
    if (!s_fp_lru_oldest) s_fp_lru_oldest = h;
}

static void fp_maybe_close_oldest(void) {
    while (s_fp_open >= FP_MAX && s_fp_lru_oldest) {
        fs_handle_t *h = s_fp_lru_oldest;
        if (h->fp) {
            h->pos = ftell(h->fp);
            fclose(h->fp);
            h->fp = 0;
            s_fp_open--;
        }
        fp_lru_unlink(h);
    }
}

/* Erişimde: FILE*'ı aç (gerekirse), LRU başına taşı. */
static FILE *fp_ensure(fs_handle_t *h, const char *mode) {
    if (h->is_dir) return 0;
    if (!h->fp) {
        fp_maybe_close_oldest();
        h->fp = fopen(h->path, mode);
        if (!h->fp) return 0;
        s_fp_open++;
        fp_lru_push(h);
        fseek(h->fp, h->pos, SEEK_SET);
    } else {
        fp_lru_unlink(h);
        fp_lru_push(h);
    }
    return h->fp;
}

static void *fs_open_handle(const char *host_path, int is_dir, int create) {
    fs_handle_t *h = calloc(1, sizeof(*h));
    if (!h) return 0;
    h->is_dir = is_dir;
    snprintf(h->path, sizeof(h->path), "%s", host_path);
    if (!is_dir && create) {
        /* create istenmişse dosyayı burada kesin oluştur (0 uzunluk). */
        FILE *fp = fopen(host_path, "wb+");
        if (!fp) { free(h); return 0; }
        fclose(fp);
    }
    if (!is_dir) {
        struct stat st;
        if (stat(host_path, &st) != 0) { free(h); return 0; }
    }
    return h;
}

static void fs_ensure_dir(const char *host_dir) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", host_dir);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

static void *f_root(void) {
    char hp[1024];
    fs_host_path("", hp, sizeof(hp));
    fs_ensure_dir(hp);
    /* varsayılan kullanıcı klasörleri */
    static const char *dirs[] = { "C", "C/apps", "C/belgeler", "C/indirilenler", "C/masaustu", "C/logs" };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char sub[1024];
        snprintf(sub, sizeof(sub), "%s/%s", fs_home(), dirs[i]);
        fs_ensure_dir(sub);
    }
    return fs_open_handle(hp, 1, 0);
}

static void *f_create(void *dir, const char *name, int is_dir) {
    char hp[1100];
    if (!name || !name[0]) return 0;
    if (!dir) {
        /* NULL kök: yol tabanlı (lib/afs.c sarmalayıcıları gibi) */
        fs_host_path(name, hp, sizeof(hp));
    } else {
        fs_handle_t *d = dir;
        if (!d->is_dir) return 0;
        snprintf(hp, sizeof(hp), "%s/%s", d->path, name);
    }
    if (is_dir) {
        fs_ensure_dir(hp);
        return fs_open_handle(hp, 1, 0);
    }
    FILE *fp = fopen(hp, "wb+");
    if (!fp) return 0;
    fclose(fp);
    return fs_open_handle(hp, 0, 0);
}

static void *f_find(void *dir, const char *name) {
    char hp[1100];
    if (!name || !name[0]) return 0;
    if (!dir) {
        fs_host_path(name, hp, sizeof(hp));
    } else {
        fs_handle_t *d = dir;
        if (!d->is_dir) return 0;
        snprintf(hp, sizeof(hp), "%s/%s", d->path, name);
    }
    struct stat st;
    if (stat(hp, &st) != 0) return 0;
    return fs_open_handle(hp, S_ISDIR(st.st_mode), 0);
}

static int f_write(void *file, const void *data, uint32_t size) {
    fs_handle_t *h = file;
    if (!h || h->is_dir) return -1;
    /* ASI sözleşmesi: yazılan veri dosyanın TAMAMI olur. Önce aynı dizinde
     * geçici dosyaya yaz; fflush+fsync+fclose tamamen başarılıysa rename.
     * Herhangi bir adım başarısızsa eski içerik yerinde kalır ve -1 döner. */
    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s.arctmp", h->path);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return -1;
    size_t w = fwrite(data, 1, size, fp);
    int bad = (w != size);
    bad |= (fflush(fp) != 0);
    bad |= (fsync(fileno(fp)) != 0);
    bad |= (fclose(fp) == EOF);
    if (bad || rename(tmp, h->path) != 0) {
        unlink(tmp);
        return -1;
    }
    if (h->fp) { fclose(h->fp); h->fp = 0; h->pos = 0; s_fp_open--; fp_lru_unlink(h); }
    return 0;
}

static uint32_t f_read(void *file, void *buf, uint32_t size) {
    fs_handle_t *h = file;
    if (!h || h->is_dir) return 0;
    FILE *fp = fp_ensure(h, "rb");
    if (!fp) return 0;
    return (uint32_t)fread(buf, 1, size, fp);
}

static int f_count(void) {
    char hp[1024];
    fs_host_path("C", hp, sizeof(hp));
    DIR *d = opendir(hp);
    if (!d) return 0;
    int n = 0;
    while (readdir(d)) n++;
    closedir(d);
    return n > 2 ? n - 2 : 0;
}

static const char *f_name(int idx) {
    static char buf[256];
    char hp[1024];
    fs_host_path("C", hp, sizeof(hp));
    DIR *d = opendir(hp);
    if (!d) return "";
    int i = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (i++ == idx) {
            snprintf(buf, sizeof(buf), "%s", e->d_name);
            closedir(d);
            return buf;
        }
    }
    closedir(d);
    return "";
}

static uint32_t f_size(int idx) {
    char hp[1200];
    fs_host_path("C", hp, sizeof(hp));
    char full[1300];
    snprintf(full, sizeof(full), "%s/%s", hp, f_name(idx));
    struct stat st;
    return stat(full, &st) == 0 ? (uint32_t)st.st_size : 0;
}

static int f_remove(const char *name) {
    char hp[1100];
    fs_host_path(name, hp, sizeof(hp));
    struct stat st;
    if (stat(hp, &st) == 0 && S_ISDIR(st.st_mode)) return rmdir(hp);
    return unlink(hp);
}

static int f_mkdir(const char *path) {
    char hp[1024];
    fs_host_path(path, hp, sizeof(hp));
    fs_ensure_dir(hp);
    return 0;
}

static void *f_create_in(const char *path, const char *name, int is_dir) {
    char hp[1024], full[1200];
    fs_host_path(path, hp, sizeof(hp));
    fs_ensure_dir(hp);
    snprintf(full, sizeof(full), "%s/%s", hp, name);
    struct stat st;
    if (is_dir) {
        fs_ensure_dir(full);
        return fs_open_handle(full, 1, 0);
    }
    if (stat(full, &st) != 0) {
        FILE *fp = fopen(full, "wb+");
        if (!fp) return 0;
        fclose(fp);
    }
    return fs_open_handle(full, 0, 0);
}

static void *f_find_in(const char *path, const char *name) {
    char hp[1024], full[1200];
    fs_host_path(path, hp, sizeof(hp));
    snprintf(full, sizeof(full), "%s/%s", hp, name);
    struct stat st;
    if (stat(full, &st) != 0) return 0;
    return fs_open_handle(full, S_ISDIR(st.st_mode), 0);
}

static uint32_t f_read_path(const char *path, void *buf, uint32_t size) {
    char hp[1024];
    fs_host_path(path, hp, sizeof(hp));
    FILE *fp = fopen(hp, "rb");
    if (!fp) return 0;
    uint32_t n = (uint32_t)fread(buf, 1, size, fp);
    fclose(fp);
    return n;
}

static int f_count_dir(const char *path) {
    char hp[1024];
    fs_host_path(path, hp, sizeof(hp));
    DIR *d = opendir(hp);
    if (!d) return 0;
    int n = 0;
    while (readdir(d)) n++;
    closedir(d);
    return n > 2 ? n - 2 : 0;
}

static int f_list_dir(const char *path, int idx, char *out, int cap, int *is_dir) {
    char hp[1024];
    fs_host_path(path, hp, sizeof(hp));
    DIR *d = opendir(hp);
    if (!d) return -1;
    int i = 0;
    struct dirent *e;
    int found = -1;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (i++ == idx) {
            snprintf(out, (size_t)cap, "%s", e->d_name);
            char full[1200];
            snprintf(full, sizeof(full), "%s/%s", hp, e->d_name);
            struct stat st;
            if (is_dir) *is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
            found = 0;
            break;
        }
    }
    closedir(d);
    return found;
}

static int f_stat(const char *path, asi_stat_t *o) {
    char hp[1024];
    fs_host_path(path, hp, sizeof(hp));
    struct stat st;
    if (stat(hp, &st) != 0) return -1;
    memset(o, 0, sizeof(*o));
    o->uid = 1000; o->gid = 1000;
    o->mode = (uint32_t)st.st_mode & 0xFFFu;
    o->is_dir = S_ISDIR(st.st_mode);
    o->size = (uint32_t)st.st_size;
    return 0;
}

static int f_stat_handle(void *file, asi_stat_t *o) {
    fs_handle_t *h = file;
    if (!h) return -1;
    return f_stat(h->path, o);
}

static int f_chmod(const char *path, uint32_t mode) {
    char hp[1024];
    fs_host_path(path, hp, sizeof(hp));
    return chmod(hp, (mode_t)(mode & 0xFFFu));
}

static int f_chown(const char *path, int uid, int gid) {
    (void)path; (void)uid; (void)gid;
    return 0;
}

static void f_set_subject(int uid, int gid) { (void)uid; (void)gid; }

static int f_rename(const char *from, const char *to) {
    char a[1024], b[1024];
    fs_host_path(from, a, sizeof(a));
    fs_host_path(to, b, sizeof(b));
    return rename(a, b);
}

static int f_fsck(int fix, int *problems, int *fixed) {
    (void)fix; *problems = 0; *fixed = 0;
    return 0;
}

static asi_fs_t s_fs = {
    .root = f_root, .create = f_create, .find = f_find,
    .write = f_write, .read = f_read,
    .count = f_count, .name = f_name, .size = f_size, .remove = f_remove,
    .mkdir = f_mkdir, .create_in = f_create_in, .find_in = f_find_in,
    .read_path = f_read_path, .count_dir = f_count_dir, .list_dir = f_list_dir,
    .stat = f_stat, .stat_handle = f_stat_handle, .chmod = f_chmod,
    .chown = f_chown, .set_subject = f_set_subject, .rename = f_rename,
    .fsck = f_fsck,
};

/* ================================================================== */
/* net — BSD soketleri                                                 */
/* ================================================================== */
static int n_present(void) { return 1; }
static int n_send(const void *d, uint32_t l) { (void)d; (void)l; return -1; }
static int n_recv(void *b, uint32_t m) { (void)b; (void)m; return -1; }
static int n_has(void) { return 0; }
static void n_mac(uint8_t out[6]) {
    out[0] = 0x52; out[1] = 0x54; out[2] = 0x00;
    out[3] = 0x12; out[4] = 0x34; out[5] = 0x56;
}
static int n_link_type(void) { return ASI_LINK_ETHERNET; }
static int n_link_up(void) { return 1; }
static void n_ip(uint8_t o[4]) { o[0] = 10; o[1] = 0; o[2] = 2; o[3] = 15; }
static void n_netmask(uint8_t o[4]) { o[0] = 255; o[1] = 255; o[2] = 255; o[3] = 0; }
static void n_gateway(uint8_t o[4]) { o[0] = 10; o[1] = 0; o[2] = 2; o[3] = 2; }
static void n_dns(uint8_t o[4]) { o[0] = 10; o[1] = 0; o[2] = 2; o[3] = 3; }
static int n_configured(void) { return 1; }
static int n_autoconfig(void) { return 0; }
static int n_wifi_hw(void) { return 0; }
static int n_wifi_scan(asi_wifi_net_t *o, int m) { (void)o; (void)m; return 0; }
static int n_wifi_connect(const char *s, const char *p) { (void)s; (void)p; return -1; }
static int n_wifi_disconnect(void) { return 0; }
static int n_wifi_state(void) { return ASI_WIFI_OFF; }
static const char *n_wifi_ssid(void) { return ""; }
static void n_poll(void) {}

static int n_dns_resolve(const char *host, uint8_t out[4]) {
    struct addrinfo hints = { .ai_family = AF_INET }, *res = 0;
    if (getaddrinfo(host, 0, &hints, &res) != 0 || !res) return -1;
    struct sockaddr_in *a = (struct sockaddr_in *)res->ai_addr;
    memcpy(out, &a->sin_addr, 4);
    freeaddrinfo(res);
    return 0;
}

static int n_tcp_connect(const uint8_t ip[4], uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    memcpy(&a.sin_addr, ip, 4);
    a.sin_port = htons(port);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

static int n_tcp_send(int c, const void *d, uint32_t l) {
    /* ASI sözleşmesi (kernel_plus/init.c uyarınca): 0 = tümü gönderildi. */
    if (c < 0) return -1;
    const char *p = d;
    uint32_t left = l;
    /* Tek UI ipliğinde bloklamamak için kısa sınır: tipik istekler send()
     * tamponuna anında sığar; takılan akışta çağrı hızlıca -1 döner. */
    uint64_t deadline = t_ticks_ms() + 250;
    while (left > 0) {
        ssize_t n = send(c, p, left, MSG_DONTWAIT);
        if (n > 0) { p += n; left -= (uint32_t)n; continue; }
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return -1;
        if (t_ticks_ms() > deadline) return -1;
        t_sleep_ms(1);
    }
    return 0;
}

static int n_tcp_recv(int c, void *b, uint32_t m) {
    if (c < 0) return -1;
    ssize_t n = recv(c, b, m, MSG_DONTWAIT);
    if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    return (int)n;
}

static int n_tcp_close(int c) { if (c >= 0) close(c); return 0; }
static int n_tcp_state(int c) {
    if (c < 0) return -1;
    int err = 0;
    socklen_t l = sizeof(err);
    return getsockopt(c, SOL_SOCKET, SO_ERROR, &err, &l) == 0 && err == 0 ? 2 : -1;
}

static const char *n_http_get(const char *u, uint32_t *l) { (void)u; if (l) *l = 0; return 0; }
static const char *n_https_get(const char *u, uint32_t *l) { (void)u; if (l) *l = 0; return 0; }
static int n_download(const char *u, void *d, uint32_t c, uint32_t *l) {
    (void)u; (void)d; (void)c; if (l) *l = 0; return -1;
}
static int n_submit(void (*fn)(void *), asi_net_done_t done, void *u) {
    (void)fn; (void)done; (void)u; return -1;
}
static int n_busy(void) { return 0; }
static void n_service(void) {}
static const char *n_last_url(void) { return ""; }
static void n_cookie_set(const char *h, const char *n2, const char *v) { (void)h; (void)n2; (void)v; }
static int n_sock_socket(int type) {
    int fd = socket(AF_INET, type == ASI_SOCK_DGRAM ? SOCK_DGRAM : SOCK_STREAM, 0);
    return fd;
}
static int n_sock_bind(int fd, const uint8_t ip[4], uint16_t port) {
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    memcpy(&a.sin_addr, ip, 4);
    a.sin_port = htons(port);
    return bind(fd, (struct sockaddr *)&a, sizeof(a));
}
static int n_sock_listen(int fd) { return listen(fd, 8); }
static int n_sock_accept(int fd) { return accept(fd, 0, 0); }
static int n_sock_connect(int fd, const uint8_t ip[4], uint16_t port) {
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    memcpy(&a.sin_addr, ip, 4);
    a.sin_port = htons(port);
    return connect(fd, (struct sockaddr *)&a, sizeof(a));
}
static int n_sock_send(int fd, const void *d, uint32_t l) {
    return (int)send(fd, d, l, MSG_DONTWAIT);
}
static int n_sock_recv(int fd, void *b, uint32_t m) {
    return (int)recv(fd, b, m, MSG_DONTWAIT);
}
static int n_sock_close(int fd) { return close(fd); }
static int n_sock_state(int fd) { return n_tcp_state(fd); }
static int n_sock_port(int fd) {
    struct sockaddr_in a;
    socklen_t l = sizeof(a);
    if (getsockname(fd, (struct sockaddr *)&a, &l) != 0) return -1;
    return ntohs(a.sin_port);
}
static void n_cookie_set2(const char *h, const char *n2, const char *v, int s) {
    (void)h; (void)n2; (void)v; (void)s;
}
static int n_dl_size(const char *u, uint32_t *s) { (void)u; if (s) *s = 0; return -1; }
static int n_download_raw(const char *u, uint32_t lba, uint32_t *sz, uint32_t *crc) {
    (void)u; (void)lba; if (sz) *sz = 0; if (crc) *crc = 0; return -1;
}
static const char *n_http_request(const char *m, const char *u, const char *ct,
                                  const char *eh, const void *b, uint32_t bl,
                                  int *st, uint32_t *l) {
    (void)m; (void)u; (void)ct; (void)eh; (void)b; (void)bl;
    if (st) *st = 0;
    if (l) *l = 0;
    return 0;
}
static uint32_t n_cookie_export(char *o, uint32_t c) { (void)o; (void)c; return 0; }
static int n_ws_open(const char *u) { (void)u; return -1; }
static int n_ws_send(int i, const void *d, uint32_t l, int b) { (void)i; (void)d; (void)l; (void)b; return -1; }
static int n_ws_recv(int i, void *b, uint32_t c, int *bo) { (void)i; (void)b; (void)c; if (bo) *bo = 0; return -1; }
static int n_ws_state(int i) { (void)i; return -1; }
static void n_ws_close(int i) { (void)i; }

static asi_net_t s_net = {
    .present = n_present, .send = n_send, .recv = n_recv, .has = n_has, .mac = n_mac,
    .link_type = n_link_type, .link_up = n_link_up, .ip = n_ip, .netmask = n_netmask,
    .gateway = n_gateway, .dns = n_dns, .configured = n_configured,
    .autoconfig = n_autoconfig, .wifi_hw = n_wifi_hw, .wifi_scan = n_wifi_scan,
    .wifi_connect = n_wifi_connect, .wifi_disconnect = n_wifi_disconnect,
    .wifi_state = n_wifi_state, .wifi_ssid = n_wifi_ssid, .poll = n_poll,
    .dns_resolve = n_dns_resolve, .tcp_connect = n_tcp_connect,
    .tcp_send = n_tcp_send, .tcp_recv = n_tcp_recv, .tcp_close = n_tcp_close,
    .tcp_state = n_tcp_state, .http_get = n_http_get, .https_get = n_https_get,
    .download = n_download, .submit = n_submit, .busy = n_busy, .service = n_service,
    .last_url = n_last_url, .cookie_set = n_cookie_set,
    .sock_socket = n_sock_socket, .sock_bind = n_sock_bind, .sock_listen = n_sock_listen,
    .sock_accept = n_sock_accept, .sock_connect = n_sock_connect,
    .sock_send = n_sock_send, .sock_recv = n_sock_recv, .sock_close = n_sock_close,
    .sock_state = n_sock_state, .sock_port = n_sock_port, .cookie_set2 = n_cookie_set2,
    .dl_size = n_dl_size, .download_raw = n_download_raw,
    .http_request = n_http_request, .cookie_export = n_cookie_export,
    .ws_open = n_ws_open, .ws_send = n_ws_send, .ws_recv = n_ws_recv,
    .ws_state = n_ws_state, .ws_close = n_ws_close,
};

/* ================================================================== */
/* proc — host süreçleri (kendi sürecimiz + posix çocuklar)            */
/* ================================================================== */
static int p_spawn(const char *name, void (*entry)(void *), void *arg) {
    (void)name; (void)arg;
    if (entry) entry(arg);
    return 1;
}
static int p_fork(const char *name, void (*entry)(void *), void *arg) {
    (void)name; (void)arg; return -1;
}
static int p_exec(void (*entry)(void *), void *arg) {
    if (entry) entry(arg);
    return 0;
}
static void p_exit(int code) { exit(code); }
static int p_wait(int pid, int *code) {
    int st;
    if (waitpid(pid, &st, WNOHANG) == pid) {
        if (code) *code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        return pid;
    }
    return 0;
}
static int p_kill(int pid) { return kill((pid_t)pid, SIGKILL); }
static int p_getpid(void) { return (int)getpid(); }
static int p_getppid(void) { return (int)getppid(); }
static int p_count(void) { return 2; }
static int p_info(int i, int *pid, char *name, int cap, int *state, int *ppid, int *code) {
    if (i > 1) return -1;
    *pid = (int)getpid();
    snprintf(name, (size_t)cap, "arctian-desktop");
    *state = 1;
    *ppid = (int)getppid();
    *code = 0;
    return 0;
}
static int p_app_open(const char *title) { (void)title; return (int)getpid(); }
static void p_app_close(int pid, int c) {
    if (pid != (int)getpid()) kill((pid_t)pid, SIGTERM);
    (void)c;
}
static int p_reap(int *code) { (void)code; return 0; }
static int p_app_open_caps(const char *t, uint32_t c) { (void)c; return p_app_open(t); }
static uint32_t p_caps_of(int pid) { (void)pid; return CAP_ALL; }
static int p_info_ex(int i, asi_proc_info_t *o) {
    if (i > 1) return -1;
    memset(o, 0, sizeof(*o));
    o->pid = (int)getpid();
    o->ppid = (int)getppid();
    o->state = 1;
    o->caps = CAP_ALL;
    o->uid = 1000;
    o->gid = 1000;
    snprintf(o->name, sizeof(o->name), "arctian-desktop");
    o->flags = ASI_PROC_FLAG_APP;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f) {
        long rss = 0;
        if (fscanf(f, "%*s %ld", &rss) == 1) o->ram_kb = (uint32_t)rss * 4u;
        fclose(f);
    }
    return 0;
}
static uint32_t p_sys_ticks(void) { return (uint32_t)(t_ticks_ms() & 0xFFFFFFFFu); }
static int p_oom_state(void) { return ASI_OOM_OK; }
static void p_oom_freeze_apps(void) {}
static void p_oom_thaw_apps(void) {}
static int p_oom_list_apps(asi_oom_app_t *o, int m) { (void)o; (void)m; return 0; }
static int p_oom_kill_app(int pid) { (void)pid; return -1; }

static asi_proc_t s_proc = {
    .spawn = p_spawn, .fork = p_fork, .exec = p_exec, .exit = p_exit,
    .wait = p_wait, .kill = p_kill, .getpid = p_getpid, .getppid = p_getppid,
    .count = p_count, .info = p_info, .app_open = p_app_open,
    .app_close = p_app_close, .reap = p_reap, .app_open_caps = p_app_open_caps,
    .caps_of = p_caps_of, .info_ex = p_info_ex, .sys_ticks = p_sys_ticks,
    .oom_state = p_oom_state, .oom_freeze_apps = p_oom_freeze_apps,
    .oom_thaw_apps = p_oom_thaw_apps, .oom_list_apps = p_oom_list_apps,
    .oom_kill_app = p_oom_kill_app,
};

/* ================================================================== */
/* lab / sandbox / crypt / firewall                                    */
/* ================================================================== */
static int l_selftest(void) { return 0; }
static int l_thread_count(void) { return 1; }
static int l_shm_count(void) { return 0; }
static int l_pipe_test(void) { return 0; }

static asi_lab_t s_lab = { .selftest = l_selftest, .thread_count = l_thread_count,
                           .shm_count = l_shm_count, .pipe_test = l_pipe_test };

static void sb_enter(int pid) { (void)pid; }
static void sb_leave(void) {}
static uint32_t sb_current(void) { return CAP_ALL; }
static int sb_check(uint32_t cap) { (void)cap; return 1; }
static int sb_last_error(void) { return 0; }
static void sb_set_uid(int u, int g) { (void)u; (void)g; }
static uint32_t sb_uid(void) { return 1000; }
static uint32_t sb_gid(void) { return 1000; }
static const char *sb_subject_id = "arctian";
static void sb_subject_begin(const char *id, const char *title, const char *home, int trusted) {
    (void)id; (void)title; (void)home; (void)trusted;
}
static void sb_subject_end(void) {}
static const char *sb_subject_id_fn(void) { return sb_subject_id; }
static const char *sb_subject_title_fn(void) { return "arctian"; }
static const char *sb_subject_home_fn(void) { return "C:"; }
static int sb_subject_trusted(void) { return 1; }
static int sb_subject_active(void) { return 1; }
static void sb_dispatch_begin(void) {}
static void sb_dispatch_end(void) {}
static int sb_dispatch_active(void) { return 0; }
static int sb_set_policy(int (*fn)(const char *, int)) { (void)fn; return 0; }
static void sb_set_user(uint16_t u, uint16_t g) { (void)u; (void)g; }

static asi_sandbox_t s_sandbox = {
    .enter = sb_enter, .leave = sb_leave, .current = sb_current, .check = sb_check,
    .last_error = sb_last_error, .selftest = l_selftest, .set_uid = sb_set_uid,
    .uid = sb_uid, .gid = sb_gid, .subject_begin = sb_subject_begin,
    .subject_end = sb_subject_end, .subject_id = sb_subject_id_fn,
    .subject_title = sb_subject_title_fn, .subject_home = sb_subject_home_fn,
    .subject_trusted = sb_subject_trusted, .subject_active = sb_subject_active,
    .dispatch_begin = sb_dispatch_begin, .dispatch_end = sb_dispatch_end,
    .dispatch_active = sb_dispatch_active, .set_policy = sb_set_policy,
    .set_user = sb_set_user,
};

static int cr_present(void) { return 0; }
static int cr_unlocked(void) { return 1; }
static int cr_unlock(const char *p) { (void)p; return 1; }
static int cr_setup(const char *p) { (void)p; return -1; }
static int cr_disable(const char *p) { (void)p; return -1; }
static const char *cr_status(void) { return "yok"; }

static asi_crypt_t s_crypt = { .present = cr_present, .unlocked = cr_unlocked,
                               .unlock = cr_unlock, .setup = cr_setup,
                               .disable = cr_disable, .status = cr_status };

static int fw_enabled(void) { return 0; }
static int fw_set_enabled(int on) { (void)on; return 0; }
static int fw_count(void) { return 0; }
static int fw_rule(int i, asi_fw_rule_t *o) { (void)i; (void)o; return -1; }
static int fw_add(const asi_fw_rule_t *r) { (void)r; return -1; }
static int fw_remove(int i) { (void)i; return -1; }
static int fw_clear(void) { return 0; }
static int fw_save(void) { return 0; }
static int fw_load(void) { return 0; }
static int fw_selftest(void) { return 0; }

static asi_firewall_t s_firewall = {
    .enabled = fw_enabled, .set_enabled = fw_set_enabled, .count = fw_count,
    .rule = fw_rule, .add = fw_add, .remove = fw_remove, .clear = fw_clear,
    .save = fw_save, .load = fw_load, .selftest = fw_selftest,
};

/* ================================================================== */
/* audio — henüz kapalı (A5'te PipeWire köprüsü)                       */
/* ================================================================== */
static int au_present(void) { return 0; }
static int au_play_wav(const void *d, uint32_t l) { (void)d; (void)l; return -1; }
static void au_stop(void) {}
static int au_is_playing(void) { return 0; }
static int au_set_volume(int p) { (void)p; return -1; }
static int au_volume(void) { return 0; }
static void au_service(void) {}
static const char *au_last_error(void) { return "host portunda ses henüz etkin değil"; }
static uint32_t au_sample_rate(void) { return 48000; }

static asi_audio_t s_audio = {
    .present = au_present, .play_wav = au_play_wav, .stop = au_stop,
    .is_playing = au_is_playing, .set_volume = au_set_volume, .volume = au_volume,
    .service = au_service, .last_error = au_last_error, .sample_rate = au_sample_rate,
};

/* ================================================================== */
/* power / spool / log / dev                                           */
/* ================================================================== */
static int pw_source(void) { return ASI_POWER_AC; }
static int pw_percent(void) { return -1; }
static int pw_present(void) { return 0; }
static int pw_charging(void) { return 0; }
static int pw_minutes(void) { return -1; }
static int pw_acpi(void) { return 0; }
static void pw_sleep(void) {}
static int pw_bright_get(void) { return 80; }
static int pw_bright_set(int p) { (void)p; return 0; }

static asi_power_t s_power = {
    .source = pw_source, .percent = pw_percent, .present = pw_present,
    .charging = pw_charging, .minutes = pw_minutes, .acpi = pw_acpi,
    .sleep = pw_sleep, .brightness_get = pw_bright_get, .brightness_set = pw_bright_set,
};

static int sp_submit(const char *n, const void *d, uint32_t l) { (void)n; (void)d; (void)l; return -1; }
static int sp_count(void) { return 0; }
static int sp_info(int i, int *id, char *n, int c, uint32_t *l) { (void)i; (void)id; (void)n; (void)c; (void)l; return -1; }
static int sp_cancel(int i) { (void)i; return -1; }
static int sp_process(void) { return 0; }
static int sp_last_path(char *o, int c) { (void)o; (void)c; return -1; }

static asi_spool_t s_spool = { .submit = sp_submit, .count = sp_count, .info = sp_info,
                               .cancel = sp_cancel, .process = sp_process,
                               .last_path = sp_last_path };

#define LOG_MAX 512
static struct { int level; char tag[24]; char msg[160]; } s_logbuf[LOG_MAX];
static int s_logn;

static void lg_write(int level, const char *tag, const char *msg) {
    int i = s_logn < LOG_MAX ? s_logn++ : LOG_MAX - 1;
    s_logbuf[i].level = level;
    snprintf(s_logbuf[i].tag, sizeof(s_logbuf[i].tag), "%s", tag ? tag : "");
    snprintf(s_logbuf[i].msg, sizeof(s_logbuf[i].msg), "%s", msg ? msg : "");
}
static int lg_count(void) { return s_logn; }
static int lg_get(int i, klog_entry_t *o) {
    if (i < 0 || i >= s_logn || !o) return -1;
    o->level = s_logbuf[i].level;
    snprintf(o->tag, sizeof(o->tag), "%s", s_logbuf[i].tag);
    snprintf(o->msg, sizeof(o->msg), "%s", s_logbuf[i].msg);
    return 0;
}
static void lg_clear(void) { s_logn = 0; }
static int lg_flush(void) { return 0; }

static asi_log_t s_log = { .write = lg_write, .count = lg_count, .get = lg_get,
                           .clear = lg_clear, .flush = lg_flush };

static int dv_count(void) { return 2; }
static const char *dv_name(int i) {
    static const char *names[] = { "fpsg", "kbd" };
    return (i >= 0 && i < 2) ? names[i] : "";
}
static const char *dv_status(int i) {
    static const char *ok[] = { "hazir", "hazir" };
    return (i >= 0 && i < 2) ? ok[i] : "";
}

static asi_dev_t s_dev = { .count = dv_count, .name = dv_name, .status = dv_status };

/* ================================================================== */
/* wlf — izole .wlf yürütücü (A4'te gelecek; nazikçe reddeder)         */
/* ================================================================== */
static int w_run_image(const void *im, uint32_t sz) { (void)im; (void)sz; return -1; }
static int w_run_image_body(const void *im, uint32_t sz, void *b) { (void)im; (void)sz; (void)b; return -1; }
static int w_event_push(void *b, uint64_t cb, uint64_t u, int64_t wi, int64_t k) {
    (void)b; (void)cb; (void)u; (void)wi; (void)k; return 0;
}
static void w_broker_drain(void) {}
static void w_app_exited(void *b) { (void)b; }

static asi_wlf_t s_wlf = {
    .run_image = w_run_image, .run_image_body = w_run_image_body,
    .event_push = w_event_push, .broker_drain = w_broker_drain,
    .app_exited = w_app_exited,
};

/* ================================================================== */
/* posix — gerçek ELF64 çalıştırma (fork/exec) + panosuz grafik köprüsü */
/* ================================================================== */
static int px_spawn_elf_path(const char *path, char *const argv[], int argc) {
    (void)argc;
    char resolved[1200];
    if (path && !(path[0] == '/')) {
        /* ASI yolu (ör. "C:/apps/tool.elf") → host dosya sistemi */
        fs_host_path(path, resolved, sizeof(resolved));
        path = resolved;
    }
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execv(path, argv);
        _exit(127);
    }
    return (int)pid;
}

static int px_spawn_elf_mem(const char *name, const uint8_t *elf, uint64_t size,
                            char *const argv[], int argc) {
    char tmpl[256];
    snprintf(tmpl, sizeof(tmpl), "/tmp/arctian-%s.XXXXXX", name ? name : "app");
    int fd = mkstemp(tmpl);
    if (fd < 0) return -1;
    ssize_t w = write(fd, elf, (size_t)size);
    close(fd);
    if (w < 0 || (uint64_t)w != size) { unlink(tmpl); return -1; }
    if (chmod(tmpl, 0700) != 0) { unlink(tmpl); return -1; }
    int pid = px_spawn_elf_path(tmpl, argv, argc);
    return pid;
}

static int px_wait_pid(int pid, int *code) { return p_wait(pid, code); }

static void px_gfx_register_desktop(
        void *(*on_open)(int, const char *, uint32_t, uint32_t),
        void (*on_blit)(void *, int, int32_t, int32_t, int32_t, int32_t),
        void (*on_close)(void *)) {
    /* A3 Wayland köprüsünde gerçeklenecek; şimdilik pencere açılışlarını
     * sessizce yoksay (kayıt yapılmış sayılır). */
    (void)on_open; (void)on_blit; (void)on_close;
}

static int px_gfx_copy_rect(int win, uint32_t *dst, uint32_t stride, int32_t x,
                            int32_t y, int32_t w, int32_t h) {
    (void)win; (void)dst; (void)stride; (void)x; (void)y; (void)w; (void)h;
    return -1;
}

static void px_gfx_push_event(int win, const arctian_gfx_event_t *ev) { (void)win; (void)ev; }
static void px_gfx_drain(void) {}
static int px_gfx_resize(int win, uint32_t w, uint32_t h) { (void)win; (void)w; (void)h; return -1; }
static uint32_t px_clip_seq(void) { return 0; }
static int px_clip_get(char *o, uint32_t c) { (void)o; (void)c; return -1; }
static void px_clip_set(const char *s, uint32_t l, uint32_t *seq) { (void)s; (void)l; if (seq) *seq = 0; }
static void px_gfx_register_set_flags(void (*fn)(void *, uint32_t)) { (void)fn; }

/* ---- Gerçek komut çalıştırma: /bin/sh -c, arka planda + çıktı halkası ----
 * Okuma, ayrı iplikte yapılır; UI ipliği yalnızca poll ile halkayı boşaltır.
 * Böylece uzun süreli komutlar (apt, ping, tail -f) masaüstünü kilitlemez. */
#define CAP_RING (256 * 1024)
static struct {
    int        active;
    int        done;             /* çocuk süreç çıktı */
    int        eof_polls;        /* çocuk öldükten sonra EOF bekleyen yoklama */
    int        exit_code;
    int        out_fd;           /* okuma ucu (O_NONBLOCK) */
    char      *ring;
    size_t     head, tail;
} s_cap;

static pid_t s_cap_child;

static void cap_push(const char *buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        s_cap.ring[s_cap.head] = buf[i];
        s_cap.head = (s_cap.head + 1) % CAP_RING;
        if (s_cap.head == s_cap.tail)              /* dolu: en eski bayt düşer */
            s_cap.tail = (s_cap.tail + 1) % CAP_RING;
    }
}

static int px_spawn_capture_start(const char *cmdline, const char *stdin_data,
                                  const char *cwd_asi) {
    if (!cmdline || !cmdline[0]) return -1;
    if (s_cap.active) return -2;                   /* aynı anda tek iş */

    char resolved[1200];
    const char *host_cwd = 0;
    if (cwd_asi && cwd_asi[0]) {
        fs_host_path(cwd_asi, resolved, sizeof(resolved));
        struct stat st;
        if (stat(resolved, &st) == 0 && S_ISDIR(st.st_mode)) host_cwd = resolved;
    }
    if (!host_cwd) host_cwd = fs_home();

    int inp[2], outp[2];
    if (pipe(inp) != 0) return -1;
    if (pipe(outp) != 0) { close(inp[0]); close(inp[1]); return -1; }

    pid_t pid = fork();
    if (pid < 0) { close(inp[0]); close(inp[1]); close(outp[0]); close(outp[1]); return -1; }
    if (pid == 0) {
        dup2(outp[1], STDOUT_FILENO);
        dup2(outp[1], STDERR_FILENO);
        dup2(inp[0], STDIN_FILENO);
        close(outp[0]); close(outp[1]); close(inp[0]); close(inp[1]);
        /* Kurulan uygulamaların (node, npm, python, derleme araçları...)
         * sorunsuz çalışması için tam ve öngörülebilir ortam: */
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        setenv("HOME", fs_home(), 1);
        setenv("USER", "arctian", 1);
        setenv("LOGNAME", "arctian", 1);
        setenv("SHELL", "/bin/sh", 1);
        setenv("LANG", "C.UTF-8", 1);
        setenv("TERM", "dumb", 1);
        setenv("TMPDIR", "/tmp", 1);
        /* apt/dpkg etkileşimli soru sormasın (UI'yi kilitler) */
        setenv("DEBIAN_FRONTEND", "noninteractive", 1);
        setenv("DEBCONF_NONINTERACTIVE_SEEN", "true", 1);
        chdir(host_cwd);
        execl("/bin/sh", "sh", "-c", cmdline, (char *)0);
        _exit(127);
    }
    close(outp[1]);
    close(inp[0]);

    /* girdi: varsa yaz, sonra EOF */
    if (stdin_data && stdin_data[0]) {
        size_t len = strlen(stdin_data);
        size_t off = 0;
        while (off < len) {
            ssize_t w = write(inp[1], stdin_data + off, len - off);
            if (w < 0) { if (errno == EINTR) continue; break; }
            off += (size_t)w;
        }
    }
    close(inp[1]);

    if (!s_cap.ring) s_cap.ring = malloc(CAP_RING);
    if (!s_cap.ring) { close(outp[0]); kill(pid, SIGKILL); waitpid(pid, 0, 0); return -1; }
    fcntl(outp[0], F_SETFL, O_NONBLOCK);
    s_cap.head = s_cap.tail = 0;
    s_cap.done = 0;
    s_cap.eof_polls = 0;
    s_cap.exit_code = 0;
    s_cap.out_fd = outp[0];
    s_cap_child = pid;
    s_cap.active = 1;
    return (int)pid;
}

static int px_spawn_capture_poll(void (*on_data)(const char *, uint32_t, void *),
                                 void *user, int *exit_code) {
    if (!s_cap.active) return -1;
    char tmp[8192];
    ssize_t n;

    /* Non-blocking boşaltma: UI ipliği asla engellenmez. */
    while ((n = read(s_cap.out_fd, tmp, sizeof(tmp))) > 0)
        cap_push(tmp, (size_t)n);

    if (!s_cap.done) {
        int st = 0;
        pid_t r = waitpid(s_cap_child, &st, WNOHANG);
        if (r == s_cap_child) {
            s_cap.exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
            s_cap.done = 1;
        } else if (r < 0 && errno == ECHILD) {
            s_cap.done = 1;
        }
    }

    if (s_cap.done) {
        /* Çocuk bitti: yazıcılar kapandığında read 0 döner. Torun süreç
         * boruyu tutuyorsa (nadir) 30 yoklama (~3 sn) sonra kapatalım. */
        n = read(s_cap.out_fd, tmp, sizeof(tmp));
        if (n > 0) cap_push(tmp, (size_t)n);
        if (n == 0 || ++s_cap.eof_polls > 30) {
            close(s_cap.out_fd);
            s_cap.out_fd = -1;
            s_cap.active = 0;
            if (exit_code) *exit_code = s_cap.exit_code;
        }
    }

    /* Halkadaki bekleyen baytları çağırana aktar (bitmiş veya sürüyor). */
    if (on_data) {
        size_t avail = (s_cap.head + CAP_RING - s_cap.tail) % CAP_RING;
        if (avail > sizeof(tmp)) avail = sizeof(tmp);
        size_t got = 0;
        while (got < avail) {
            size_t contig = (s_cap.tail <= s_cap.head)
                            ? (s_cap.head - s_cap.tail)
                            : (CAP_RING - s_cap.tail);
            if (contig > avail - got) contig = avail - got;
            if (contig == 0) break;
            memcpy(tmp, s_cap.ring + s_cap.tail, contig);
            s_cap.tail = (s_cap.tail + contig) % CAP_RING;
            on_data(tmp, (uint32_t)contig, user);
            got += contig;
        }
    }

    if (!s_cap.active) return 1;   /* iş bitti + halka boşaltıldı */
    return 0;
}

static void px_spawn_capture_cancel(int job) {
    (void)job;
    if (!s_cap.active) return;
    kill(s_cap_child, SIGKILL);
    int st;
    waitpid(s_cap_child, &st, 0);
    if (s_cap.out_fd >= 0) { close(s_cap.out_fd); s_cap.out_fd = -1; }
    s_cap.active = 0;
}

static asi_posix_t s_posix = {
    .spawn_elf_path = px_spawn_elf_path, .spawn_elf_mem = px_spawn_elf_mem,
    .wait_pid = px_wait_pid, .gfx_register_desktop = px_gfx_register_desktop,
    .gfx_copy_rect = px_gfx_copy_rect, .gfx_push_event = px_gfx_push_event,
    .gfx_drain = px_gfx_drain, .gfx_resize = px_gfx_resize, .clip_seq = px_clip_seq,
    .clip_get = px_clip_get, .clip_set = px_clip_set,
    .gfx_register_set_flags = px_gfx_register_set_flags,
    .spawn_capture_start = px_spawn_capture_start,
    .spawn_capture_poll = px_spawn_capture_poll,
    .spawn_capture_cancel = px_spawn_capture_cancel,
};

/* ================================================================== */
/* system                                                              */
/* ================================================================== */
static volatile int s_recover_armed;
static void sys_shutdown(void) { fflush(stdout); _exit(0); }
static void sys_reboot(void) { fflush(stdout); _exit(1); }
static void sys_writeback(void) {}
static void sys_recover_begin(arctian_recover_t *ctx, uint32_t timeout_ms) {
    (void)timeout_ms;
    s_recover_armed = 1;
    s_recov.armed = 1;
    s_recov.ctx = ctx;
}
static void sys_recover_end(void) {
    s_recover_armed = 0;
    s_recov.armed = 0;
    s_recov.ctx = 0;
}
static int sys_esp_update_kernel(const void *d, uint32_t s) { (void)d; (void)s; return -1; }
static int sys_av_is_enabled(void) { return 0; }
static void sys_av_set_enabled(int on) { (void)on; }
static int sys_av_scan_file(const char *p, char *t, int c) { (void)p; (void)t; (void)c; return 0; }
static int sys_av_scan_dir(const char *p, int *fs, int *tf, char *fp, int pc, char *fn, int nc) {
    (void)p; (void)fp; (void)fn; (void)pc; (void)nc;
    *fs = 0; *tf = 0;
    return 0;
}
static int sys_av_quarantine_file(const char *p) { (void)p; return -1; }
static const char *sys_av_get_last_alert(void) { return ""; }
static int sys_sec_strict_is_enabled(void) { return 0; }
static void sys_sec_strict_set_enabled(int on) { (void)on; }
static int s_consent_handler_state;
static void sys_sec_consent_register(int (*h)(const char *, int, const char *)) {
    (void)h;
    s_consent_handler_state = 1;
}
static void sys_sec_consent_drain(void) {}

static asi_system_t s_system = {
    .shutdown = sys_shutdown, .reboot = sys_reboot, .writeback = sys_writeback,
    .recover_begin = sys_recover_begin, .recover_end = sys_recover_end,
    .esp_update_kernel = sys_esp_update_kernel,
    .av_is_enabled = sys_av_is_enabled, .av_set_enabled = sys_av_set_enabled,
    .av_scan_file = sys_av_scan_file, .av_scan_dir = sys_av_scan_dir,
    .av_quarantine_file = sys_av_quarantine_file, .av_get_last_alert = sys_av_get_last_alert,
    .sec_strict_is_enabled = sys_sec_strict_is_enabled,
    .sec_strict_set_enabled = sys_sec_strict_set_enabled,
    .sec_consent_register = sys_sec_consent_register,
    .sec_consent_drain = sys_sec_consent_drain,
};

/* ================================================================== */
/* kurulum                                                             */
/* ================================================================== */
sigjmp_buf arctian_recover_env;

asi_t *asi_linux_create(int width, int height) {
    asi_t *asi = calloc(1, sizeof(asi_t));
    if (!asi) return 0;
    asi->version = ASI_VERSION;
    asi->console = &s_console;
    asi->mem = &s_mem;
    asi->storage = &s_storage;
    asi->time = &s_time;
    asi->fs = &s_fs;
    asi->net = &s_net;
    asi->proc = &s_proc;
    asi->lab = &s_lab;
    asi->sandbox = &s_sandbox;
    asi->audio = &s_audio;
    asi->crypt = &s_crypt;
    asi->firewall = &s_firewall;
    asi->power = &s_power;
    asi->spool = &s_spool;
    asi->log = &s_log;
    asi->dev = &s_dev;
    asi->wlf = &s_wlf;
    asi->posix = &s_posix;
    asi->system = &s_system;
    (void)width;
    (void)height;
    return asi;
}

void asi_linux_set_root(const char *dir) { s_fs_root_dir = dir; }
int asi_linux_recover_armed(void) { return s_recover_armed; }
