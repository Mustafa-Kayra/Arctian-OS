/**
 * Arctian modul yukleyici
 * Modul imaji: 512 byte AMOD basligi + duz binary.
 *
 * Buyuk moduller (orn. desktop ~4 MB) tek bir dev okuma yerine sektor
 * gruplari halinde, hata durumunda tekrar denenerek okunur. Bu, gercek
 * donanimda buyuk tek parca okumalarda olusan zaman asimi/hata sorunlarini
 * onler. Donus: 0 basarili, -1 baslik okunamadi, -2 gecersiz baslik,
 * -3 govde okunamadi.
 */
#include "loader.h"
#include "amod.h"
#include "media.h"
#include "kernel.h"
#include "paging.h"
#include "alloc.h"

#define MODULE_CHUNK_SECTORS 256
#define MODULE_RETRIES       4
#define AMOD_MAX_UNCOMP      (64u * 1024u * 1024u)

static int read_sectors_chunked(uint32_t start_lba, uint32_t sectors, uint8_t *dst) {
    uint32_t done = 0;
    while (done < sectors) {
        uint32_t chunk = sectors - done;
        if (chunk > MODULE_CHUNK_SECTORS) chunk = MODULE_CHUNK_SECTORS;
        int ok = 0;
        for (int attempt = 0; attempt < MODULE_RETRIES && !ok; attempt++) {
            if (media_read(start_lba + done, chunk, dst + (size_t)done * 512u) == 0)
                ok = 1;
        }
        if (!ok) return -1;
        done += chunk;
    }
    return 0;
}

static int lz4_decompress_block(const uint8_t *src, uint32_t src_len,
                                uint8_t *dst, uint32_t dst_cap,
                                uint32_t *out_len) {
    uint32_t ip = 0, op = 0;
    while (ip < src_len) {
        uint8_t tok = src[ip++];
        uint32_t lit = (uint32_t)(tok >> 4);
        if (lit == 15u) {
            uint8_t b;
            do {
                if (ip >= src_len) return -1;
                b = src[ip++];
                if (lit > dst_cap - op) return -1;
                lit += b;
            } while (b == 255u);
        }
        if (lit > src_len - ip || lit > dst_cap - op) return -1;
        for (uint32_t i = 0; i < lit; i++) dst[op++] = src[ip++];
        if (ip == src_len) {
            *out_len = op;
            return 0;
        }
        if (src_len - ip < 2u) return -1;
        uint32_t off = (uint32_t)src[ip] | ((uint32_t)src[ip + 1] << 8);
        ip += 2u;
        if (off == 0u || off > op) return -1;
        uint32_t mlen = (uint32_t)(tok & 0x0Fu) + 4u;
        if ((tok & 0x0Fu) == 15u) {
            uint8_t b;
            do {
                if (ip >= src_len) return -1;
                b = src[ip++];
                if (mlen > dst_cap - op) return -1;
                mlen += b;
            } while (b == 255u);
        }
        if (mlen > dst_cap - op) return -1;
        const uint8_t *m = dst + op - off;
        for (uint32_t i = 0; i < mlen; i++) dst[op++] = m[i];
    }
    *out_len = op;
    return 0;
}

int module_find_by_name(const char *name, module_entry_t *out) {
    return media_find_module(name, out);
}

int module_load(const module_entry_t *entry) {
    uint8_t hdr[512];
    if (media_read(entry->image_lba, 1, hdr) != 0) return -1;

    const amod_header_t *h = (const amod_header_t *)hdr;
    if (h->magic != AMOD_MAGIC) return -2;

    uint32_t size = h->image_size;
    uint32_t sectors = (size + 511u) / 512u;
    uint8_t *dst = (uint8_t *)(uintptr_t)entry->load_addr;

    if (h->flags & AMOD_FLAG_LZ4) {
        if (size <= 4u || size > AMOD_MAX_UNCOMP) return -2;
        uint8_t *scratch = (uint8_t *)kmalloc((size_t)sectors * 512u);
        if (!scratch) return -4;
        if (read_sectors_chunked(entry->image_lba + 1u, sectors, scratch) != 0) {
            kfree(scratch);
            return -3;
        }
        uint32_t raw_size = (uint32_t)scratch[0] |
                            ((uint32_t)scratch[1] << 8) |
                            ((uint32_t)scratch[2] << 16) |
                            ((uint32_t)scratch[3] << 24);
        if (raw_size == 0u || raw_size > AMOD_MAX_UNCOMP) {
            kfree(scratch);
            return -2;
        }
        uint32_t gap = (0x1000u - (raw_size & 0xFFFu)) & 0xFFFu;
        vmm_map_kernel_range((uint64_t)(uintptr_t)entry->load_addr,
                             (uint64_t)raw_size + (uint64_t)h->bss_size + gap);
        uint32_t out_len = 0;
        int drc = lz4_decompress_block(scratch + 4, size - 4u, dst, raw_size, &out_len);
        kfree(scratch);
        if (drc != 0 || out_len != raw_size) return -5;
        if (amod_checksum(dst, raw_size) != h->checksum) return -6;
        if (h->bss_size) {
            memset(dst + raw_size, 0, (size_t)h->bss_size + gap);
        }
        return 0;
    }

    /* .bss linker'da ALIGN(4K) ile baslar: dosya sonu ile bss baslangici
     * arasindaki bosluk da SIFIRLANMALI. Yoksa bss'in son ~4 KB'i onceki
     * icerikle kalir (cop static'ler -> sessiz serial, sporatik kayiplar). */
    uint32_t gap = (0x1000u - (size & 0xFFFu)) & 0xFFFu;

    vmm_map_kernel_range((uint64_t)(uintptr_t)entry->load_addr,
                         (uint64_t)size + (uint64_t)h->bss_size + gap);

    if (read_sectors_chunked(entry->image_lba + 1u, sectors, dst) != 0) return -3;

    if (h->bss_size) {
        memset(dst + size, 0, (size_t)h->bss_size + gap);
    }
    return 0;
}
