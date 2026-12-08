/*
 * Arctian OS Ring-3 HTTP/HTTPS Indirici (fetch)
 * mbedTLS 3.6.2 (TLS 1.2/1.3 + SNI + X.509) ile statik olarak derlenir.
 *
 * Kullanim:
 *   fetch [-o cikti_dosyasi] [-k] <http://... | https://...>
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>

#include "psa/crypto.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_ciphersuites.h"
#include "mbedtls/x509_crt.h"

#define FETCH_VERSION "1.0.0"
#define MAX_REDIRECTS 5
#define HDR_BUF_SIZE  16384
#define IO_BUF_SIZE   65536

typedef struct {
    int is_https;
    char host[256];
    char port[16];
    char path[2048];
} parsed_url_t;

typedef struct {
    int is_https;
    mbedtls_net_context *net;
    mbedtls_ssl_context *ssl;
    const unsigned char *pre_buf;
    size_t pre_len;
    size_t pre_pos;
    int nonblock;
    int eof;
    int pending_err;
} transport_t;

static void print_usage(const char *prog) {
    fprintf(stderr,
        "Arctian fetch %s - HTTP/HTTPS Indirici\n"
        "Kullanim: %s [-o cikti_dosyasi] [-k] <http://... | https://...>\n"
        "Secenekler:\n"
        "  -o <dosya>  Ciktiyi belirtilen dosyaya yaz ('-' = stdout)\n"
        "  -k          TLS sertifika dogrulamasini atla (insecure)\n"
        "  -h          Bu yardim mesajini goster\n"
        "  -v          Surum bilgisini goster\n",
        FETCH_VERSION, prog);
}

static void print_mbedtls_err(const char *prefix, int err) {
    char errbuf[160];
    mbedtls_strerror(err, errbuf, sizeof(errbuf));
    fprintf(stderr, "[fetch] %s: -0x%04x (%s)\n", prefix, (unsigned)(-err), errbuf);
}

static int parse_url(const char *url, parsed_url_t *out) {
    memset(out, 0, sizeof(*out));
    const char *p = url;
    if (strncasecmp(p, "https://", 8) == 0) {
        out->is_https = 1;
        p += 8;
        snprintf(out->port, sizeof(out->port), "443");
    } else if (strncasecmp(p, "http://", 7) == 0) {
        out->is_https = 0;
        p += 7;
        snprintf(out->port, sizeof(out->port), "80");
    } else {
        return -1;
    }

    const char *slash = strchr(p, '/');
    const char *qmark = strchr(p, '?');
    const char *host_end = slash;
    if (!host_end || (qmark && qmark < host_end)) {
        host_end = qmark;
    }

    size_t hostport_len = host_end ? (size_t)(host_end - p) : strlen(p);
    if (hostport_len == 0 || hostport_len >= sizeof(out->host) + sizeof(out->port)) {
        return -1;
    }

    char hostport[300];
    memcpy(hostport, p, hostport_len);
    hostport[hostport_len] = '\0';

    if (hostport[0] == '[') {
        char *rb = strchr(hostport, ']');
        if (!rb) return -1;
        size_t hlen = (size_t)(rb - (hostport + 1));
        if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
        memcpy(out->host, hostport + 1, hlen);
        out->host[hlen] = '\0';
        if (rb[1] == ':' && rb[2] != '\0') {
            snprintf(out->port, sizeof(out->port), "%s", rb + 2);
        }
    } else {
        char *colon = strchr(hostport, ':');
        if (colon) {
            *colon = '\0';
            if (colon[1] == '\0') return -1;
            snprintf(out->port, sizeof(out->port), "%s", colon + 1);
        }
        if (strlen(hostport) == 0 || strlen(hostport) >= sizeof(out->host)) return -1;
        snprintf(out->host, sizeof(out->host), "%s", hostport);
    }

    if (!host_end) {
        snprintf(out->path, sizeof(out->path), "/");
    } else if (*host_end == '?') {
        snprintf(out->path, sizeof(out->path), "/%s", host_end);
    } else {
        snprintf(out->path, sizeof(out->path), "%s", host_end);
    }

    char *hash = strchr(out->path, '#');
    if (hash) *hash = '\0';
    return 0;
}

static int resolve_redirect(const parsed_url_t *cur, const char *loc, char *dst, size_t dst_sz) {
    if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0) {
        snprintf(dst, dst_sz, "%s", loc);
        return 0;
    }
    const char *scheme = cur->is_https ? "https" : "http";
    int def_port = cur->is_https ? 443 : 80;
    char port_part[24] = "";
    if (atoi(cur->port) != def_port) {
        snprintf(port_part, sizeof(port_part), ":%s", cur->port);
    }
    if (strncmp(loc, "//", 2) == 0) {
        snprintf(dst, dst_sz, "%s:%s", scheme, loc);
        return 0;
    }
    if (loc[0] == '/') {
        snprintf(dst, dst_sz, "%s://%s%s%s", scheme, cur->host, port_part, loc);
        return 0;
    }
    /* Goreli yol */
    char base[2048];
    snprintf(base, sizeof(base), "%s", cur->path);
    char *q = strchr(base, '?');
    if (q) *q = '\0';
    char *last_slash = strrchr(base, '/');
    if (last_slash) {
        last_slash[1] = '\0';
    } else {
        snprintf(base, sizeof(base), "/");
    }
    snprintf(dst, dst_sz, "%s://%s%s%s%s", scheme, cur->host, port_part, base, loc);
    return 0;
}

static void derive_default_filename(const parsed_url_t *u, char *dst, size_t dst_sz) {
    char tmp[2048];
    snprintf(tmp, sizeof(tmp), "%s", u->path);
    char *q = strchr(tmp, '?');
    if (q) *q = '\0';
    size_t len = strlen(tmp);
    if (len == 0 || tmp[len - 1] == '/') {
        snprintf(dst, dst_sz, "index.html");
        return;
    }
    const char *slash = strrchr(tmp, '/');
    const char *base = slash ? slash + 1 : tmp;
    if (*base == '\0') {
        snprintf(dst, dst_sz, "index.html");
    } else {
        snprintf(dst, dst_sz, "%s", base);
    }
}

static const char *ascii_strcasestr(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return hay;
    for (const char *p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return p;
        }
    }
    return NULL;
}

static int transport_write_all(transport_t *t, const unsigned char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int ret;
        if (t->is_https) {
            ret = mbedtls_ssl_write(t->ssl, buf + sent, len - sent);
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
                continue;
            }
        } else {
            ret = mbedtls_net_send(t->net, buf + sent, len - sent);
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
                continue;
            }
        }
        if (ret <= 0) {
            return ret == 0 ? -1 : ret;
        }
        sent += (size_t)ret;
    }
    return 0;
}

static int transport_wait(int fd, short events, int timeout_ms) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    while (1) {
        int r = poll(&pfd, 1, timeout_ms);
        if (r < 0 && errno == EINTR) {
            continue;
        }
        return r;
    }
}

static void transport_enable_nonblock(transport_t *t) {
    if (!t->nonblock && t->net && t->net->fd >= 0) {
        if (mbedtls_net_set_nonblock(t->net) == 0) {
            t->nonblock = 1;
        }
    }
}

static int transport_recv_step(transport_t *t, unsigned char *buf, size_t len) {
    return t->is_https
        ? mbedtls_ssl_read(t->ssl, buf, len)
        : mbedtls_net_recv(t->net, buf, len);
}

static int transport_wait_ssl_err(transport_t *t, int err) {
    short ev = (err == MBEDTLS_ERR_SSL_WANT_WRITE) ? POLLOUT : POLLIN;
    int pr = transport_wait(t->net->fd, ev, 30000);
    if (pr <= 0) {
        return pr == 0 ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return 0;
}

static int transport_read_raw(transport_t *t, unsigned char *buf, size_t len) {
    if (t->eof) return 0;
    if (t->pending_err < 0) {
        int err = t->pending_err;
        t->pending_err = 0;
        return err;
    }
    while (1) {
        int ret = transport_recv_step(t, buf, len);
        if (ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            int werr = transport_wait_ssl_err(t, ret);
            if (werr != 0) return werr;
            continue;
        }
        if (ret == 0 || (t->is_https && ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)) {
            t->eof = 1;
            return 0;
        }
        return ret;
    }
}

static int transport_read(transport_t *t, unsigned char *buf, size_t len) {
    if (t->pre_pos < t->pre_len) {
        size_t avail = t->pre_len - t->pre_pos;
        size_t take = avail < len ? avail : len;
        memcpy(buf, t->pre_buf + t->pre_pos, take);
        t->pre_pos += take;
        return (int)take;
    }
    return transport_read_raw(t, buf, len);
}

/* Drain up to len bytes (e.g. 64 KiB) from mbedtls_ssl_read() / socket until
 * full, EOF, or WANT_READ to minimize user/kernel syscall round-trips. */
static int transport_read_drain(transport_t *t, unsigned char *buf, size_t len) {
    size_t got = 0;

    if (t->pre_pos < t->pre_len) {
        size_t avail = t->pre_len - t->pre_pos;
        size_t take = avail < len ? avail : len;
        memcpy(buf, t->pre_buf + t->pre_pos, take);
        t->pre_pos += take;
        got += take;
    }
    if (got == len || t->eof) {
        return (int)got;
    }
    if (t->pending_err < 0) {
        if (got > 0) return (int)got;
        int err = t->pending_err;
        t->pending_err = 0;
        return err;
    }

    transport_enable_nonblock(t);

    while (got < len) {
        int ret = transport_recv_step(t, buf + got, len - got);
        if (ret > 0) {
            got += (size_t)ret;
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
            continue;
        }
        if (ret == 0 || (t->is_https && ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)) {
            t->eof = 1;
            break;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (got > 0) {
                break;
            }
            int werr = transport_wait_ssl_err(t, ret);
            if (werr != 0) return werr;
            continue;
        }
        if (got > 0) {
            t->pending_err = ret;
            break;
        }
        return ret;
    }

    return (int)got;
}

static int transport_read_byte(transport_t *t, unsigned char *ch) {
    int r = transport_read(t, ch, 1);
    if (r == 1) return 1;
    return r == 0 ? 0 : -1;
}

static int transport_read_line(transport_t *t, char *line, size_t max_len) {
    size_t idx = 0;
    while (idx + 1 < max_len) {
        unsigned char c = 0;
        int r = transport_read_byte(t, &c);
        if (r <= 0) return -1;
        if (c == '\n') {
            if (idx > 0 && line[idx - 1] == '\r') idx--;
            line[idx] = '\0';
            return (int)idx;
        }
        line[idx++] = (char)c;
    }
    line[idx] = '\0';
    return (int)idx;
}

static int load_ca_certs(mbedtls_x509_crt *cacert) {
    static const char *const ca_paths[] = {
        "/cacert.pem",
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/ssl/cert.pem",
        "/usr/share/ca-certificates/cacert.pem",
        NULL
    };
    for (int i = 0; ca_paths[i] != NULL; i++) {
        int ret = mbedtls_x509_crt_parse_file(cacert, ca_paths[i]);
        if (ret >= 0) {
            return 0;
        }
    }
    return -1;
}

static long long fetch_now_ms(void) {
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0) return 0;
    return (long long)tv.tv_sec * 1000LL + (long long)(tv.tv_usec / 1000);
}

static void print_progress(long long downloaded, long long total, int final) {
    if (total > 0) {
        int pct = (int)((downloaded * 100LL) / total);
        if (pct > 100) pct = 100;
        fprintf(stderr, "\r[fetch] %lld / %lld bayt (%d%%)", downloaded, total, pct);
    } else {
        fprintf(stderr, "\r[fetch] %lld bayt indirildi", downloaded);
    }
    if (final) {
        fprintf(stderr, "\n");
    }
    fflush(stderr);
}

static void maybe_print_progress(long long downloaded, long long total,
                                 long long *last_ms, long long *last_bytes) {
    long long cur_ms = fetch_now_ms();
    if ((cur_ms > 0 && (cur_ms - *last_ms) >= 250) ||
        (cur_ms <= 0 && (downloaded - *last_bytes) >= 524288)) {
        print_progress(downloaded, total, 0);
        *last_ms = cur_ms;
        *last_bytes = downloaded;
    }
}

static int stream_chunked(transport_t *t, FILE *out_fp) {
    unsigned char buf[IO_BUF_SIZE];
    char line[128];
    long long total_written = 0;
    long long last_report_ms = fetch_now_ms();
    long long last_report_bytes = 0;

    while (1) {
        if (transport_read_line(t, line, sizeof(line)) < 0) {
            fprintf(stderr, "\n[fetch] Chunked baslik okunamadi.\n");
            return -1;
        }
        char *semi = strchr(line, ';');
        if (semi) *semi = '\0';
        errno = 0;
        char *endp = NULL;
        unsigned long long chunk_sz = strtoull(line, &endp, 16);
        if (errno != 0 || endp == line) {
            fprintf(stderr, "\n[fetch] Gecersiz chunk boyutu: '%s'\n", line);
            return -1;
        }
        if (chunk_sz == 0) {
            /* Trailing headers / CRLF tuket */
            while (1) {
                int l = transport_read_line(t, line, sizeof(line));
                if (l <= 0) break;
            }
            print_progress(total_written, -1, 1);
            return 0;
        }

        unsigned long long rem = chunk_sz;
        while (rem > 0) {
            size_t want = rem > sizeof(buf) ? sizeof(buf) : (size_t)rem;
            int r = transport_read_drain(t, buf, want);
            if (r <= 0) {
                fprintf(stderr, "\n[fetch] Chunked veri okunurken baglanti kesildi.\n");
                return -1;
            }
            if (fwrite(buf, 1, (size_t)r, out_fp) != (size_t)r) {
                fprintf(stderr, "\n[fetch] Dosya yazma hatasi.\n");
                return -1;
            }
            rem -= (unsigned long long)r;
            total_written += r;
            maybe_print_progress(total_written, -1, &last_report_ms, &last_report_bytes);
        }
        /* Chunk sonundaki \r\n */
        if (transport_read_line(t, line, sizeof(line)) < 0) {
            fprintf(stderr, "\n[fetch] Chunk sonu okunamadi.\n");
            return -1;
        }
    }
}

static int stream_plain(transport_t *t, FILE *out_fp, long long content_length) {
    unsigned char buf[IO_BUF_SIZE];
    long long total_written = 0;
    long long last_report_ms = fetch_now_ms();
    long long last_report_bytes = 0;

    while (content_length < 0 || total_written < content_length) {
        size_t want = sizeof(buf);
        if (content_length >= 0) {
            long long rem = content_length - total_written;
            if (rem < (long long)want) want = (size_t)rem;
        }
        int r = transport_read_drain(t, buf, want);
        if (r == 0) {
            break;
        }
        if (r < 0) {
            print_mbedtls_err("Okuma hatasi", r);
            return -1;
        }
        if (fwrite(buf, 1, (size_t)r, out_fp) != (size_t)r) {
            fprintf(stderr, "\n[fetch] Dosya yazma hatasi.\n");
            return -1;
        }
        total_written += r;
        maybe_print_progress(total_written, content_length, &last_report_ms, &last_report_bytes);
    }

    if (content_length >= 0 && total_written < content_length) {
        fprintf(stderr, "\n[fetch] Eksik veri: %lld / %lld bayt alindi.\n",
                total_written, content_length);
        return -1;
    }

    print_progress(total_written, content_length, 1);
    return 0;
}

static void parse_headers(const char *hdr, int *status_code, long long *content_length,
                          int *is_chunked, char *location, size_t loc_sz) {
    *status_code = 0;
    *content_length = -1;
    *is_chunked = 0;
    if (loc_sz > 0) location[0] = '\0';

    const char *line = hdr;
    int first = 1;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        while (len > 0 && line[len - 1] == '\r') len--;

        if (len == 0) break;

        if (first) {
            first = 0;
            const char *sp = memchr(line, ' ', len);
            if (sp) {
                *status_code = atoi(sp + 1);
            }
        } else {
            const char *colon = memchr(line, ':', len);
            if (colon) {
                size_t klen = (size_t)(colon - line);
                const char *val = colon + 1;
                size_t vlen = len - klen - 1;
                while (vlen > 0 && (*val == ' ' || *val == '\t')) {
                    val++;
                    vlen--;
                }
                while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) {
                    vlen--;
                }

                if (klen == 14 && strncasecmp(line, "Content-Length", 14) == 0) {
                    char num[32];
                    size_t n = vlen < sizeof(num) - 1 ? vlen : sizeof(num) - 1;
                    memcpy(num, val, n);
                    num[n] = '\0';
                    *content_length = strtoll(num, NULL, 10);
                } else if (klen == 17 && strncasecmp(line, "Transfer-Encoding", 17) == 0) {
                    char te[128];
                    size_t n = vlen < sizeof(te) - 1 ? vlen : sizeof(te) - 1;
                    memcpy(te, val, n);
                    te[n] = '\0';
                    if (ascii_strcasestr(te, "chunked") != NULL) {
                        *is_chunked = 1;
                    }
                } else if (klen == 8 && strncasecmp(line, "Location", 8) == 0) {
                    size_t n = vlen < loc_sz - 1 ? vlen : loc_sz - 1;
                    memcpy(location, val, n);
                    location[n] = '\0';
                }
            }
        }

        if (!eol) break;
        line = eol + 1;
    }
}

int main(int argc, char *argv[]) {
    const char *out_path = NULL;
    const char *url_arg = NULL;
    int insecure = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("Arctian fetch %s (mbedTLS %s)\n", FETCH_VERSION, MBEDTLS_VERSION_STRING);
            return 0;
        } else if (strcmp(argv[i], "-k") == 0) {
            insecure = 1;
        } else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "[fetch] -o secenegi dosya adi gerektirir.\n");
                return 2;
            }
            out_path = argv[++i];
        } else if (strncmp(argv[i], "-o", 2) == 0) {
            out_path = argv[i] + 2;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "[fetch] Bilinmeyen secenek: %s\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        } else {
            url_arg = argv[i];
        }
    }

    if (!url_arg) {
        print_usage(argv[0]);
        return 2;
    }

    if (psa_crypto_init() != PSA_SUCCESS) {
        fprintf(stderr, "[fetch] PSA crypto baslatilamadi.\n");
        return 1;
    }

    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt cacert;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_x509_crt_init(&cacert);

    int rc = 1;
    int ca_loaded = 0;
    const char *pers = "arctian_fetch";
    int ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                                    (const unsigned char *)pers, strlen(pers));
    if (ret != 0) {
        print_mbedtls_err("DRBG baslatma hatasi", ret);
        goto cleanup_global;
    }

    char current_url[2560];
    snprintf(current_url, sizeof(current_url), "%s", url_arg);

    char derived_out[256] = "";
    parsed_url_t init_u;
    if (parse_url(current_url, &init_u) != 0) {
        fprintf(stderr, "[fetch] Gecersiz URL (yalnizca http:// veya https:// desteklenir): %s\n",
                current_url);
        goto cleanup_global;
    }
    if (!out_path) {
        derive_default_filename(&init_u, derived_out, sizeof(derived_out));
        out_path = derived_out;
    }

    for (int redir = 0; redir <= MAX_REDIRECTS; redir++) {
        parsed_url_t u;
        if (parse_url(current_url, &u) != 0) {
            fprintf(stderr, "[fetch] Gecersiz yonlendirme URL: %s\n", current_url);
            goto cleanup_global;
        }

        if (u.is_https && !insecure && !ca_loaded) {
            if (load_ca_certs(&cacert) != 0) {
                fprintf(stderr,
                    "[fetch] Kok CA sertifikasi bulunamadi (/cacert.pem veya "
                    "/etc/ssl/certs/ca-certificates.crt). Atlamak icin -k kullanin.\n");
                goto cleanup_global;
            }
            ca_loaded = 1;
        }

        fprintf(stderr, "[fetch] Baglaniliyor: %s://%s:%s%s\n",
                u.is_https ? "https" : "http", u.host, u.port, u.path);

        mbedtls_net_context net;
        mbedtls_ssl_context ssl;
        mbedtls_ssl_config conf;
        mbedtls_net_init(&net);
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);

        ret = mbedtls_net_connect(&net, u.host, u.port, MBEDTLS_NET_PROTO_TCP);
        if (ret != 0) {
            print_mbedtls_err("Baglanti hatasi", ret);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_net_free(&net);
            goto cleanup_global;
        }

        struct timeval tv;
        tv.tv_sec = 30;
        tv.tv_usec = 0;
        (void)setsockopt(net.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)setsockopt(net.fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        transport_t tr;
        memset(&tr, 0, sizeof(tr));
        tr.is_https = u.is_https;
        tr.net = &net;
        tr.ssl = &ssl;

        if (u.is_https) {
            ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                              MBEDTLS_SSL_TRANSPORT_STREAM,
                                              MBEDTLS_SSL_PRESET_DEFAULT);
            if (ret != 0) {
                print_mbedtls_err("SSL config hatasi", ret);
                goto cleanup_conn;
            }
            mbedtls_ssl_conf_authmode(&conf, insecure ? MBEDTLS_SSL_VERIFY_NONE
                                                      : MBEDTLS_SSL_VERIFY_REQUIRED);
            if (!insecure) {
                mbedtls_ssl_conf_ca_chain(&conf, &cacert, NULL);
            }
            mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);

            /* Prioritize ChaCha20-Poly1305 first (fast in software / QEMU TCG
             * without AES-NI, and matches native AES-NI servers). */
            static const int fetch_ciphersuites[] = {
                MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256,
                MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
                MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
                MBEDTLS_TLS1_3_AES_128_GCM_SHA256,
                MBEDTLS_TLS1_3_AES_256_GCM_SHA384,
                MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
                MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
                MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
                MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256,
                MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256,
                MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA,
                MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA,
                MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA,
                MBEDTLS_TLS_RSA_WITH_AES_128_GCM_SHA256,
                MBEDTLS_TLS_RSA_WITH_AES_256_GCM_SHA384,
                0
            };
            mbedtls_ssl_conf_ciphersuites(&conf, fetch_ciphersuites);

            ret = mbedtls_ssl_setup(&ssl, &conf);
            if (ret != 0) {
                print_mbedtls_err("SSL setup hatasi", ret);
                goto cleanup_conn;
            }
            ret = mbedtls_ssl_set_hostname(&ssl, u.host);
            if (ret != 0) {
                print_mbedtls_err("SNI hatasi", ret);
                goto cleanup_conn;
            }
            mbedtls_ssl_set_bio(&ssl, &net, mbedtls_net_send, mbedtls_net_recv, NULL);

            while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
                if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
                    print_mbedtls_err("TLS el sikisma hatasi", ret);
                    if (!insecure) {
                        uint32_t flags = mbedtls_ssl_get_verify_result(&ssl);
                        if (flags != 0) {
                            char vrfy[256];
                            mbedtls_x509_crt_verify_info(vrfy, sizeof(vrfy), "  ! ", flags);
                            fprintf(stderr, "%s", vrfy);
                        }
                    }
                    goto cleanup_conn;
                }
            }
        }

        /* HTTP/1.1 GET istegi olustur */
        char host_hdr[280];
        int def_port = u.is_https ? 443 : 80;
        if (atoi(u.port) != def_port) {
            snprintf(host_hdr, sizeof(host_hdr), "%s:%s", u.host, u.port);
        } else {
            snprintf(host_hdr, sizeof(host_hdr), "%s", u.host);
        }

        char req[3072];
        int req_len = snprintf(req, sizeof(req),
            "GET %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: Arctian-Fetch/%s\r\n"
            "Accept: */*\r\n"
            "Accept-Encoding: identity\r\n"
            "Connection: close\r\n\r\n",
            u.path, host_hdr, FETCH_VERSION);
        if (req_len <= 0 || req_len >= (int)sizeof(req)) {
            fprintf(stderr, "[fetch] Istek cok uzun.\n");
            goto cleanup_conn;
        }

        ret = transport_write_all(&tr, (const unsigned char *)req, (size_t)req_len);
        if (ret != 0) {
            print_mbedtls_err("HTTP istek gonderme hatasi", ret);
            goto cleanup_conn;
        }

        /* HTTP yanit basliklarini oku */
        unsigned char hdr_buf[HDR_BUF_SIZE];
        size_t hdr_used = 0;
        size_t hdr_end = 0;
        int found_hdr_end = 0;

        while (hdr_used + 1 < sizeof(hdr_buf)) {
            int r = transport_read_raw(&tr, hdr_buf + hdr_used, sizeof(hdr_buf) - 1 - hdr_used);
            if (r == 0) break;
            if (r < 0) {
                print_mbedtls_err("HTTP yanit okuma hatasi", r);
                goto cleanup_conn;
            }
            hdr_used += (size_t)r;
            hdr_buf[hdr_used] = '\0';

            char *sep = strstr((char *)hdr_buf, "\r\n\r\n");
            if (sep) {
                hdr_end = (size_t)(sep - (char *)hdr_buf) + 4;
                found_hdr_end = 1;
                break;
            }
            sep = strstr((char *)hdr_buf, "\n\n");
            if (sep) {
                hdr_end = (size_t)(sep - (char *)hdr_buf) + 2;
                found_hdr_end = 1;
                break;
            }
        }

        if (!found_hdr_end) {
            fprintf(stderr, "[fetch] Gecerli HTTP yanit basligi alinamadi.\n");
            goto cleanup_conn;
        }

        /* Baslik sonuna gecici NUL koy, kalan govde baytlarini koru */
        char saved_ch = (char)hdr_buf[hdr_end];
        hdr_buf[hdr_end] = '\0';

        int status_code = 0;
        long long content_length = -1;
        int is_chunked = 0;
        char location[2048];
        parse_headers((const char *)hdr_buf, &status_code, &content_length,
                      &is_chunked, location, sizeof(location));
        hdr_buf[hdr_end] = (unsigned char)saved_ch;

        if ((status_code == 301 || status_code == 302 || status_code == 303 ||
             status_code == 307 || status_code == 308) && location[0] != '\0') {
            fprintf(stderr, "[fetch] HTTP %d -> %s\n", status_code, location);
            if (redir == MAX_REDIRECTS) {
                fprintf(stderr, "[fetch] Cok fazla yonlendirme (maksimum %d).\n", MAX_REDIRECTS);
                goto cleanup_conn;
            }
            resolve_redirect(&u, location, current_url, sizeof(current_url));
            if (u.is_https) (void)mbedtls_ssl_close_notify(&ssl);
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            mbedtls_net_free(&net);
            continue;
        }

        if (status_code < 200 || status_code >= 300) {
            fprintf(stderr, "[fetch] HTTP hata kodu: %d\n", status_code);
            goto cleanup_conn;
        }

        FILE *out_fp = NULL;
        int close_out = 0;
        if (strcmp(out_path, "-") == 0) {
            out_fp = stdout;
        } else {
            out_fp = fopen(out_path, "wb");
            if (!out_fp) {
                fprintf(stderr, "[fetch] Dosya acilamadi (%s): %s\n", out_path, strerror(errno));
                goto cleanup_conn;
            }
            (void)setvbuf(out_fp, NULL, _IOFBF, IO_BUF_SIZE);
            close_out = 1;
        }

        tr.pre_buf = hdr_buf + hdr_end;
        tr.pre_len = hdr_used - hdr_end;
        tr.pre_pos = 0;

        int stream_ok;
        if (is_chunked) {
            stream_ok = stream_chunked(&tr, out_fp);
        } else {
            stream_ok = stream_plain(&tr, out_fp, content_length);
        }

        if (close_out) {
            fclose(out_fp);
        } else {
            fflush(out_fp);
        }

        if (stream_ok == 0) {
            fprintf(stderr, "[fetch] Kaydedildi: %s\n", out_path);
            rc = 0;
        }

cleanup_conn:
        if (tr.nonblock) (void)mbedtls_net_set_block(&net);
        if (u.is_https) (void)mbedtls_ssl_close_notify(&ssl);
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        mbedtls_net_free(&net);
        break;
    }

cleanup_global:
    mbedtls_x509_crt_free(&cacert);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    return rc;
}
