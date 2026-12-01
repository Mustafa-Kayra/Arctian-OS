#include "diskcrypt.h"
#include "storage.h"
#include "afs.h"
#include "diskcrypt_hdr.h"
#include <stddef.h>
#include <stdint.h>

#include "mbedtls/aes.h"
#include "mbedtls/sha256.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/md.h"

extern int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);

#define DISKCRYPT_ITER      4096u
#define DISKCRYPT_RESERVE   2048u
#define DISKCRYPT_SECTOR    512u
#define DISKCRYPT_CHUNK     128u

#define DISKCRYPT_KEY_V1    32u
#define DISKCRYPT_KEY_V2    64u

#define DISKCRYPT_FL_XTS256 (1u << 0)  /* True AES-256-XTS (512-bit key) + HMAC-SHA256 verifier */
#define DISKCRYPT_FL_LBA64  (1u << 1)  /* 64-bit region_base64 / region_end64 / progress64 */
#define DISKCRYPT_FL_CRC    (1u << 2)  /* hdr_crc32 protects bytes [0..507] */

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    uint32_t region_base;
    uint32_t region_end;
    uint32_t iterations;
    uint8_t  salt[16];
    uint8_t  verifier[32];
    uint32_t state;        /* DISKCRYPT_ST_* */
    uint32_t progress;     /* yarida kalan isin sektoru (mutlak lba, 32-bit uyumu) */
    uint32_t hdr_flags;    /* DISKCRYPT_FL_* */
    uint64_t region_base64;
    uint64_t region_end64;
    uint64_t progress64;
    uint8_t  pad[404];
    uint32_t hdr_crc32;
} diskcrypt_hdr_t;

_Static_assert(sizeof(diskcrypt_hdr_t) == 512u, "diskcrypt_hdr_t must be 512 bytes");

static int      s_present = 0;
static int      s_unlocked = 0;
static int      s_xts256 = 0;
static uint32_t s_state = DISKCRYPT_ST_FINAL;
static uint64_t s_progress = 0;
static uint64_t s_region_base = 0;
static uint64_t s_region_end = 0;
static uint32_t s_iter = 0;
static uint8_t  s_salt[16];
static uint8_t  s_verifier[32];
static const char *s_status = "Sifreleme yok";

static mbedtls_aes_xts_context s_enc;
static mbedtls_aes_xts_context s_dec;
static uint8_t s_scratch[DISKCRYPT_CHUNK * DISKCRYPT_SECTOR];

static void secure_wipe(void *p, size_t n) {
    volatile uint8_t *vp = (volatile uint8_t *)p;
    while (n--) *vp++ = 0;
}

static uint32_t dlen(const char *s) {
    uint32_t n = 0;
    if (s) while (s[n]) n++;
    return n;
}

static uint32_t dc_crc32(const void *data, uint32_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
    }
    return ~c;
}

static uint32_t clamp32(uint64_t v) {
    return (v > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t)v;
}

static int xts_do(mbedtls_aes_xts_context *ctx, int mode, uint8_t *p, uint64_t lba) {
    uint8_t du[16];
    for (int i = 0; i < 8; i++) du[i] = (uint8_t)(lba >> (i * 8));
    for (int i = 8; i < 16; i++) du[i] = 0;
    return mbedtls_aes_crypt_xts(ctx, mode, DISKCRYPT_SECTOR, du, p, p);
}

static int dc_read(uint64_t lba, uint32_t count, void *buf) {
    if (storage_raw_read(lba, count, buf) != 0) return -1;
    uint8_t *p = (uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        if (xts_do(&s_dec, MBEDTLS_AES_DECRYPT, p + (size_t)i * DISKCRYPT_SECTOR, lba + i) != 0)
            return -1;
    }
    return 0;
}

static int dc_write(uint64_t lba, uint32_t count, const void *buf) {
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t done = 0;
    while (done < count) {
        uint32_t n = count - done;
        if (n > DISKCRYPT_CHUNK) n = DISKCRYPT_CHUNK;
        for (uint32_t i = 0; i < n * DISKCRYPT_SECTOR; i++)
            s_scratch[i] = src[(size_t)done * DISKCRYPT_SECTOR + i];
        for (uint32_t i = 0; i < n; i++) {
            if (xts_do(&s_enc, MBEDTLS_AES_ENCRYPT, s_scratch + (size_t)i * DISKCRYPT_SECTOR,
                       lba + done + i) != 0) {
                secure_wipe(s_scratch, sizeof(s_scratch));
                return -1;
            }
        }
        if (storage_raw_write(lba + done, n, s_scratch) != 0) {
            secure_wipe(s_scratch, sizeof(s_scratch));
            return -1;
        }
        done += n;
    }
    return 0;
}

static int derive_key(const char *pass, uint32_t iter, uint8_t *out, size_t key_len) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                         (const unsigned char *)pass, dlen(pass),
                                         s_salt, sizeof(s_salt), iter, key_len, out);
}

static int verifier_of(const uint8_t *key, size_t key_len, int xts256, uint8_t out[32]) {
    if (!xts256) {
        return mbedtls_sha256(key, 32, out, 0);
    }
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md) return -1;
    static const uint8_t label[13] = {
        'A','R','C','T','I','A','N','-','D','C','-','V','2'
    };
    uint8_t msg[sizeof(label) + sizeof(s_salt)];
    for (size_t i = 0; i < sizeof(label); i++) msg[i] = label[i];
    for (size_t i = 0; i < sizeof(s_salt); i++) msg[sizeof(label) + i] = s_salt[i];
    int rc = mbedtls_md_hmac(md, key, key_len, msg, sizeof(msg), out);
    secure_wipe(msg, sizeof(msg));
    return rc;
}

static int verifier_match(const uint8_t *key, size_t key_len, int xts256) {
    uint8_t ver[32];
    if (verifier_of(key, key_len, xts256, ver) != 0) {
        secure_wipe(ver, sizeof(ver));
        return 0;
    }
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= (uint8_t)(ver[i] ^ s_verifier[i]);
    secure_wipe(ver, sizeof(ver));
    return diff == 0;
}

/* Durum basligini diske yaz. Kurulum/kaldirma her adimdan ONCE bu baslik
 * guncellenir; boylece herhangi bir anda olacak bir cokme disk ya tam
 * sifreli ya tam duz halde bulunur. */
static int write_hdr(uint32_t state, uint64_t progress) {
    uint8_t sec[DISKCRYPT_SECTOR];
    for (uint32_t i = 0; i < DISKCRYPT_SECTOR; i++) sec[i] = 0;
    diskcrypt_hdr_t *h = (diskcrypt_hdr_t *)sec;
    h->magic = DISKCRYPT_MAGIC;
    h->version = DISKCRYPT_VERSION;
    h->region_base = clamp32(s_region_base);
    h->region_end = clamp32(s_region_end);
    h->iterations = s_iter;
    for (int i = 0; i < 16; i++) h->salt[i] = s_salt[i];
    for (int i = 0; i < 32; i++) h->verifier[i] = s_verifier[i];
    h->state = state;
    h->progress = clamp32(progress);
    h->hdr_flags = (s_xts256 ? DISKCRYPT_FL_XTS256 : 0u) |
                   DISKCRYPT_FL_LBA64 | DISKCRYPT_FL_CRC;
    h->region_base64 = s_region_base;
    h->region_end64 = s_region_end;
    h->progress64 = progress;
    h->hdr_crc32 = dc_crc32(sec, (uint32_t)sizeof(diskcrypt_hdr_t) - 4u);

    int rc = storage_raw_write(DISKCRYPT_HDR_LBA, 1, sec);
    secure_wipe(sec, sizeof(sec));
    if (rc != 0) return -1;
    storage_flush();
    s_state = state;
    s_progress = progress;
    return 0;
}

static int aes_prep(const uint8_t *key, size_t key_len) {
    unsigned int keybits = (key_len == DISKCRYPT_KEY_V2) ? 512u : 256u;
    mbedtls_aes_xts_init(&s_enc);
    mbedtls_aes_xts_init(&s_dec);
    if (mbedtls_aes_xts_setkey_enc(&s_enc, key, keybits) != 0 ||
        mbedtls_aes_xts_setkey_dec(&s_dec, key, keybits) != 0) {
        mbedtls_aes_xts_free(&s_enc);
        mbedtls_aes_xts_free(&s_dec);
        return -1;
    }
    return 0;
}

static int crypt_enable(const uint8_t *key, size_t key_len) {
    if (aes_prep(key, key_len) != 0) return -1;
    storage_crypt_t c;
    c.read = dc_read;
    c.write = dc_write;
    c.base_lba = s_region_base;
    c.end_lba = s_region_end;
    storage_set_crypt(&c);
    return 0;
}

/* [from, region_end) araligini kilit katmani ACIKKEN duz okuyup yerinde
 * sifreler; her parca oncesi ilerleme basliga yazilir. */
static int finish_encrypt(uint64_t from) {
    uint8_t sec[DISKCRYPT_SECTOR];
    uint64_t lba = from;
    while (lba < s_region_end) {
        uint64_t top = lba + DISKCRYPT_CHUNK;
        if (top > s_region_end) top = s_region_end;
        if (write_hdr(DISKCRYPT_ST_ENC, lba) != 0) {
            secure_wipe(sec, sizeof(sec));
            return -8;
        }
        for (uint64_t s = lba; s < top; s++) {
            if (storage_read(s, 1, sec) != 0) {
                secure_wipe(sec, sizeof(sec));
                return -6;
            }
            if (xts_do(&s_enc, MBEDTLS_AES_ENCRYPT, sec, s) != 0) {
                secure_wipe(sec, sizeof(sec));
                return -7;
            }
            if (storage_raw_write(s, 1, sec) != 0) {
                secure_wipe(sec, sizeof(sec));
                return -7;
            }
        }
        storage_flush();
        lba = top;
    }
    secure_wipe(sec, sizeof(sec));
    return 0;
}

void diskcrypt_init(void) {
    uint8_t sec[DISKCRYPT_SECTOR];
    s_present = 0;
    s_unlocked = 0;
    s_xts256 = 0;
    s_state = DISKCRYPT_ST_FINAL;
    s_progress = 0;
    if (storage_raw_read(DISKCRYPT_HDR_LBA, 1, sec) != 0) {
        s_status = "Disk okunamadi";
        return;
    }
    diskcrypt_hdr_t *h = (diskcrypt_hdr_t *)sec;
    if (h->magic != DISKCRYPT_MAGIC ||
        (h->version != DISKCRYPT_VERSION && h->version != 1u)) {
        secure_wipe(sec, sizeof(sec));
        s_status = "Sifreleme yok";
        return;
    }
    if (h->version == DISKCRYPT_VERSION &&
        ((h->hdr_flags & DISKCRYPT_FL_CRC) || h->hdr_crc32 != 0u)) {
        uint32_t want_crc = dc_crc32(sec, (uint32_t)sizeof(diskcrypt_hdr_t) - 4u);
        if (want_crc != h->hdr_crc32) {
            secure_wipe(sec, sizeof(sec));
            s_status = "Sifreleme bozuk";
            return;
        }
    }

    uint64_t rbase, rend, rprog;
    if (h->version == DISKCRYPT_VERSION && (h->hdr_flags & DISKCRYPT_FL_LBA64)) {
        rbase = h->region_base64;
        rend  = h->region_end64;
        rprog = h->progress64;
    } else {
        rbase = (uint64_t)h->region_base;
        rend  = (uint64_t)h->region_end;
        rprog = (h->version == 1u) ? 0ull : (uint64_t)h->progress;
    }

    uint64_t secs = storage_sector_count();
    uint32_t detected_base = afs_get_base_lba();
    int base_ok = (rbase == AFS_BASE_LBA ||
                   rbase == AFS_BASE_LEGACY_LBA ||
                   (detected_base != 0 && rbase == (uint64_t)detected_base));
    if (!base_ok || rend <= rbase || rend > secs || h->iterations == 0) {
        secure_wipe(sec, sizeof(sec));
        s_status = "Sifreleme bozuk";
        return;
    }

    s_xts256 = (h->version == DISKCRYPT_VERSION && (h->hdr_flags & DISKCRYPT_FL_XTS256)) ? 1 : 0;
    s_region_base = rbase;
    s_region_end = rend;
    s_iter = h->iterations;
    for (int i = 0; i < 16; i++) s_salt[i] = h->salt[i];
    for (int i = 0; i < 32; i++) s_verifier[i] = h->verifier[i];
    s_state = (h->version == 1u) ? DISKCRYPT_ST_FINAL : h->state;
    s_progress = rprog;
    if (s_state > DISKCRYPT_ST_DEC) s_state = DISKCRYPT_ST_FINAL;
    secure_wipe(sec, sizeof(sec));

    /* Kaldirma yarida kalmis: [base,progress) ham halde duz, gerisi hala
     * sifreli. progress <= base ise bolge tumuyle duzlasmistir; basligi
     * silip duz dis olarak devam et. */
    if (s_state == DISKCRYPT_ST_DEC && s_progress <= s_region_base) {
        for (uint32_t i = 0; i < DISKCRYPT_SECTOR; i++) sec[i] = 0;
        storage_raw_write(DISKCRYPT_HDR_LBA, 1, sec);
        storage_flush();
        s_state = DISKCRYPT_ST_FINAL;
        s_status = "Sifreleme yok";
        return;
    }
    s_present = 1;
    if (s_state == DISKCRYPT_ST_ENC) {
        s_status = "Kurulum yarida - parola gerekli";
        afs_set_locked(1);
        return;
    }
    s_status = "Kilitli";
    afs_set_locked(1);
}

int diskcrypt_present(void)  { return s_present; }
int diskcrypt_unlocked(void) { return s_unlocked; }
const char *diskcrypt_status(void) { return s_status; }
uint32_t diskcrypt_region_base(void) { return clamp32(s_region_base); }
uint32_t diskcrypt_region_end(void)  { return clamp32(s_region_end); }
uint64_t diskcrypt_region_base64(void) { return s_region_base; }
uint64_t diskcrypt_region_end64(void)  { return s_region_end; }

int diskcrypt_unlock(const char *pass) {
    if (!s_present) return -1;
    if (!pass || !pass[0]) return -2;

    size_t klen = s_xts256 ? DISKCRYPT_KEY_V2 : DISKCRYPT_KEY_V1;
    uint8_t key[DISKCRYPT_KEY_V2];
    secure_wipe(key, sizeof(key));

    if (derive_key(pass, s_iter, key, klen) != 0) {
        secure_wipe(key, sizeof(key));
        return -3;
    }
    if (!verifier_match(key, klen, s_xts256)) {
        secure_wipe(key, sizeof(key));
        s_status = "Parola hatali";
        return -4;
    }

    /* Kurulum yarida kalmis: once sifrelenmis kismi kilit katmaninin
     * altindan gecerek duz oku, sonra kaldigi yerden kurulumu surdur. */
    if (s_state == DISKCRYPT_ST_ENC) {
        if (aes_prep(key, klen) != 0) {
            secure_wipe(key, sizeof(key));
            return -5;
        }
        uint64_t p = s_progress;
        if (p < s_region_base) p = s_region_base;
        if (p > s_region_end) p = s_region_end;
        uint8_t sec[DISKCRYPT_SECTOR];
        for (uint64_t lba = s_region_base; lba < p; lba++) {
            if (storage_raw_read(lba, 1, sec) != 0) {
                secure_wipe(sec, sizeof(sec));
                secure_wipe(key, sizeof(key));
                return -6;
            }
            if (xts_do(&s_dec, MBEDTLS_AES_DECRYPT, sec, lba) != 0 ||
                storage_raw_write(lba, 1, sec) != 0) {
                secure_wipe(sec, sizeof(sec));
                secure_wipe(key, sizeof(key));
                return -7;
            }
        }
        secure_wipe(sec, sizeof(sec));
        s_progress = s_region_base;

        s_status = "Kurulum surduruluyor";
        int rc = finish_encrypt(s_progress);
        if (rc != 0) {
            secure_wipe(key, sizeof(key));
            s_status = "Kurulum tamamlanamadi - tekrar deneyin";
            return rc;
        }
        if (crypt_enable(key, klen) != 0) {
            secure_wipe(key, sizeof(key));
            return -5;
        }
        secure_wipe(key, sizeof(key));
        if (write_hdr(DISKCRYPT_ST_FINAL, 0) != 0) return -8;
        s_unlocked = 1;
        s_status = "Acik";
        afs_set_locked(0);
        return 0;
    }

    if (crypt_enable(key, klen) != 0) {
        secure_wipe(key, sizeof(key));
        return -5;
    }
    secure_wipe(key, sizeof(key));
    s_unlocked = 1;
    s_status = "Acik";
    afs_set_locked(0);
    return 0;
}

int diskcrypt_setup(const char *pass) {
    if (s_present || storage_crypt_active()) return -1;
    if (!pass || dlen(pass) < 4) return -2;
    uint64_t secs = storage_sector_count();
    uint32_t base = afs_get_base_lba();
    if (base == 0) base = AFS_BASE_LBA;
    if (secs < (uint64_t)base + 4096u) return -3;
    uint64_t cap64 = secs - DISKCRYPT_RESERVE;
    if (cap64 <= (uint64_t)base) cap64 = secs;

    uint8_t salt[16];
    size_t olen = 0;
    mbedtls_hardware_poll(0, salt, sizeof(salt), &olen);
    if (olen != sizeof(salt)) {
        secure_wipe(salt, sizeof(salt));
        return -4;
    }

    /* Gercek AFS tabanindan basla (v6/v7'de 65536); OTA Slot B (32768..65535)
     * bolgesi boylece hicbir zaman sifrelenip ezilmez. Yeni kurulumlar
     * gercek 64-bayt AES-256-XTS + HMAC-SHA256 + 64-bit LBA + CRC32 kullanir. */
    s_xts256 = 1;
    s_region_base = (uint64_t)base;
    s_region_end = cap64;
    s_iter = DISKCRYPT_ITER;
    for (int i = 0; i < 16; i++) s_salt[i] = salt[i];
    secure_wipe(salt, sizeof(salt));

    uint8_t key[DISKCRYPT_KEY_V2];
    secure_wipe(key, sizeof(key));
    if (derive_key(pass, s_iter, key, DISKCRYPT_KEY_V2) != 0) {
        secure_wipe(key, sizeof(key));
        return -5;
    }
    if (verifier_of(key, DISKCRYPT_KEY_V2, 1, s_verifier) != 0) {
        secure_wipe(key, sizeof(key));
        return -5;
    }

    if (write_hdr(DISKCRYPT_ST_ENC, s_region_base) != 0) {
        secure_wipe(key, sizeof(key));
        return -8;
    }

    if (aes_prep(key, DISKCRYPT_KEY_V2) != 0) {
        secure_wipe(key, sizeof(key));
        return -5;
    }
    int rc = finish_encrypt(s_region_base);
    if (rc != 0) {
        secure_wipe(key, sizeof(key));
        s_status = "Kurulum yarida - tekrar deneyin";
        return rc;
    }

    if (crypt_enable(key, DISKCRYPT_KEY_V2) != 0) {
        secure_wipe(key, sizeof(key));
        return -5;
    }
    secure_wipe(key, sizeof(key));
    if (write_hdr(DISKCRYPT_ST_FINAL, 0) != 0) return -8;
    s_present = 1;
    s_unlocked = 1;
    s_status = "Acik";
    afs_set_locked(0);
    return 0;
}

int diskcrypt_disable(const char *pass) {
    if (!s_present) return -1;
    if (!pass || !pass[0]) return -2;

    size_t klen = s_xts256 ? DISKCRYPT_KEY_V2 : DISKCRYPT_KEY_V1;
    unsigned int keybits = s_xts256 ? 512u : 256u;
    uint8_t key[DISKCRYPT_KEY_V2];
    secure_wipe(key, sizeof(key));

    if (derive_key(pass, s_iter, key, klen) != 0) {
        secure_wipe(key, sizeof(key));
        return -3;
    }
    if (!verifier_match(key, klen, s_xts256)) {
        secure_wipe(key, sizeof(key));
        return -4;
    }

    mbedtls_aes_xts_context dec;
    mbedtls_aes_xts_init(&dec);
    if (mbedtls_aes_xts_setkey_dec(&dec, key, keybits) != 0) {
        secure_wipe(key, sizeof(key));
        mbedtls_aes_xts_free(&dec);
        return -5;
    }
    secure_wipe(key, sizeof(key));

    uint64_t p = (s_state == DISKCRYPT_ST_DEC && s_progress >= s_region_base &&
                  s_progress <= s_region_end) ? s_progress : s_region_base;
    if (write_hdr(DISKCRYPT_ST_DEC, p) != 0) { mbedtls_aes_xts_free(&dec); return -7; }
    storage_set_crypt(0);
    s_unlocked = 0;

    uint8_t sec[DISKCRYPT_SECTOR];
    while (p < s_region_end) {
        uint64_t top = p + DISKCRYPT_CHUNK;
        if (top > s_region_end) top = s_region_end;
        if (write_hdr(DISKCRYPT_ST_DEC, p) != 0) {
            secure_wipe(sec, sizeof(sec));
            mbedtls_aes_xts_free(&dec);
            return -5;
        }
        for (uint64_t lba = p; lba < top; lba++) {
            if (storage_raw_read(lba, 1, sec) != 0) {
                s_status = "Kaldirma yarida - tekrar deneyin";
                secure_wipe(sec, sizeof(sec));
                mbedtls_aes_xts_free(&dec);
                return -5;
            }
            if (xts_do(&dec, MBEDTLS_AES_DECRYPT, sec, lba) != 0 ||
                storage_raw_write(lba, 1, sec) != 0) {
                s_status = "Kaldirma yarida - tekrar deneyin";
                secure_wipe(sec, sizeof(sec));
                mbedtls_aes_xts_free(&dec);
                return -6;
            }
        }
        storage_flush();
        p = top;
    }
    mbedtls_aes_xts_free(&dec);
    mbedtls_aes_xts_free(&s_enc);
    mbedtls_aes_xts_free(&s_dec);
    secure_wipe(s_scratch, sizeof(s_scratch));
    secure_wipe(s_salt, sizeof(s_salt));
    secure_wipe(s_verifier, sizeof(s_verifier));

    for (uint32_t i = 0; i < DISKCRYPT_SECTOR; i++) sec[i] = 0;
    storage_raw_write(DISKCRYPT_HDR_LBA, 1, sec);
    storage_flush();

    s_present = 0;
    s_unlocked = 0;
    s_xts256 = 0;
    s_state = DISKCRYPT_ST_FINAL;
    s_progress = 0;
    s_status = "Sifreleme yok";
    afs_set_locked(0);
    return 0;
}
