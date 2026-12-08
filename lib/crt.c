/**
 * Freestanding CRT/mini-libm: tiny_ttf (stb_truetype) icin gerekli
 * memcpy/memset ve basit matematik fonksiyonlari.
 */
#include <stddef.h>
#include <stdint.h>

/* 64 bitlik sozler hizali olmak zorunda degil; x86-64 hizada olmayan
 * erisimi destekler. aligned(1)+may_alias ile hem hizada-olmayan hem de
 * strict-aliasing kurallarini bozmayan okuma/yazma yapilir. */
typedef uint64_t u64p __attribute__((aligned(1), may_alias));

/* Bu fonksiyonlar sistemin en sicak yoludur: LVGL dolumlari, blok onbellek
 * sektor kopyalari, tiny_ttf ve PNG cozucu hepsini cagirir. Bayt bayt
 * dongu yerine once hedefi 8'e hizalar, sonra 8 baytlik bloklarla calisir. */

void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (n >= 64u) {
        size_t cnt = n >> 6;
        __asm__ volatile(
            "1:\n\t"
            "movdqu (%1), %%xmm0\n\t"
            "movdqu 16(%1), %%xmm1\n\t"
            "movdqu 32(%1), %%xmm2\n\t"
            "movdqu 48(%1), %%xmm3\n\t"
            "movdqu %%xmm0, (%0)\n\t"
            "movdqu %%xmm1, 16(%0)\n\t"
            "movdqu %%xmm2, 32(%0)\n\t"
            "movdqu %%xmm3, 48(%0)\n\t"
            "addq $64, %0\n\t"
            "addq $64, %1\n\t"
            "decq %2\n\t"
            "jnz 1b"
            : "+r"(d), "+r"(s), "+r"(cnt)
            :
            : "memory", "cc", "xmm0", "xmm1", "xmm2", "xmm3"
        );
        n &= 63u;
    }
    while (n >= 8u) { *(u64p *)d = *(const u64p *)s; d += 8; s += 8; n -= 8; }
    while (n--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    unsigned char b = (unsigned char)c;
    if (n >= 64u) {
        uint64_t pat = (uint64_t)b * 0x0101010101010101ull;
        size_t cnt = n >> 6;
        __asm__ volatile(
            "movq %2, %%xmm0\n\t"
            "punpcklqdq %%xmm0, %%xmm0\n\t"
            "1:\n\t"
            "movdqu %%xmm0, (%0)\n\t"
            "movdqu %%xmm0, 16(%0)\n\t"
            "movdqu %%xmm0, 32(%0)\n\t"
            "movdqu %%xmm0, 48(%0)\n\t"
            "addq $64, %0\n\t"
            "decq %1\n\t"
            "jnz 1b"
            : "+r"(d), "+r"(cnt)
            : "r"(pat)
            : "memory", "cc", "xmm0"
        );
        n &= 63u;
    }
    if (n >= 8u) {
        uint64_t pat = (uint64_t)b * 0x0101010101010101ull;
        while (n >= 8u) { *(u64p *)d = pat; d += 8; n -= 8; }
    }
    while (n--) *d++ = b;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;
    /* Ileri veya cakismayan kopya: memcpy tum xmm0..xmm3 okumalarini yazmalardan
     * once yaptigi icin d < s cakismalarinda da guvenlidir. */
    if (d < s || (size_t)(d - s) >= n) {
        return memcpy(dst, src, n);
    }
    /* Geriden kopya (d > s ve cakisan): 64 baytlik SSE2 bloklariyla geri sar. */
    if (n >= 64u) {
        size_t cnt = n >> 6;
        unsigned char *dp = d + n;
        const unsigned char *sp = s + n;
        __asm__ volatile(
            "1:\n\t"
            "subq $64, %0\n\t"
            "subq $64, %1\n\t"
            "movdqu (%1), %%xmm0\n\t"
            "movdqu 16(%1), %%xmm1\n\t"
            "movdqu 32(%1), %%xmm2\n\t"
            "movdqu 48(%1), %%xmm3\n\t"
            "movdqu %%xmm0, (%0)\n\t"
            "movdqu %%xmm1, 16(%0)\n\t"
            "movdqu %%xmm2, 32(%0)\n\t"
            "movdqu %%xmm3, 48(%0)\n\t"
            "decq %2\n\t"
            "jnz 1b"
            : "+r"(dp), "+r"(sp), "+r"(cnt)
            :
            : "memory", "cc", "xmm0", "xmm1", "xmm2", "xmm3"
        );
        n &= 63u;
    }
    while (n >= 8u) { n -= 8; *(u64p *)(d + n) = *(const u64p *)(s + n); }
    while (n) { n--; d[n] = s[n]; }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    while (n >= 8) {
        uint64_t xa = *(const u64p *)x, ya = *(const u64p *)y;
        if (xa != ya) {
            /* Ilk farkli bayti bul (kucuk uc sonlu: dusuk bayt once). */
            unsigned diff = (unsigned)__builtin_ctzll(xa ^ ya) >> 3;
            return x[diff] < y[diff] ? -1 : 1;
        }
        x += 8; y += 8; n -= 8;
    }
    while (n--) { if (*x != *y) return *x < *y ? -1 : 1; x++; y++; }
    return 0;
}

int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

size_t strlen(const char *s) {
    const char *p = s;
    while (((uintptr_t)p & 7u) != 0u) {
        if (*p == '\0') return (size_t)(p - s);
        p++;
    }
    for (;;) {
        uint64_t v = *(const u64p *)p;
        if (((v - 0x0101010101010101ull) & ~v & 0x8080808080808080ull) != 0ull) {
            for (int i = 0; i < 8; i++) {
                if (p[i] == '\0') return (size_t)(p - s) + (size_t)i;
            }
        }
        p += 8;
    }
}

int strcmp(const char *a, const char *b) {
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    while (*x && *x == *y) { x++; y++; }
    return (int)*x - (int)*y;
}

double fabs(double x) { return x < 0 ? -x : x; }

double floor(double x) {
    double f = (double)(long long)x;
    if (x < 0 && f != x) f -= 1.0;
    return f;
}

double ceil(double x) {
    double f = (double)(long long)x;
    if (x > 0 && f != x) f += 1.0;
    return f;
}

double sqrt(double x) {
    if (x <= 0.0) return 0.0;
    double r;
    __asm__ volatile("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}

#define SVG_PI 3.14159265358979

double sin(double x) {
    while (x > SVG_PI) x -= 2.0 * SVG_PI;
    while (x < -SVG_PI) x += 2.0 * SVG_PI;
    double x2 = x * x;
    double term = x, s = x;
    for (int i = 1; i < 9; i++) {
        term *= -x2 / (double)((2 * i) * (2 * i + 1));
        s += term;
    }
    return s;
}

double cos(double x) { return sin(x + SVG_PI / 2.0); }
