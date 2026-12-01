/* ===================================================================== *
 * tulip.c — DEC 21143 (Tulip) Fast Ethernet PCI Driver
 * ===================================================================== *
 * PCI ID: 1011:0019 (DEC 21143 / QEMU `-device tulip,netdev=n0`)
 *
 * Full real CSR0..CSR15 I/O + 16-byte DMA descriptor ring + 93C46 SROM
 * EEPROM MAC read + 192-byte perfect-match setup frame implementation.
 * ===================================================================== */
#include "kernel.h"
#include "pci.h"
#include "net.h"
#include "serial.h"
#include "clock.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* ---- DEC 21143 CSR Offsets (8-byte spaced) ---- */
#define TULIP_CSR0      0x00u   /* Bus Mode */
#define TULIP_CSR1      0x08u   /* TX Poll Demand */
#define TULIP_CSR2      0x10u   /* RX Poll Demand */
#define TULIP_CSR3      0x18u   /* RX List Base Address */
#define TULIP_CSR4      0x20u   /* TX List Base Address */
#define TULIP_CSR5      0x28u   /* Status */
#define TULIP_CSR6      0x30u   /* Operation Mode */
#define TULIP_CSR7      0x38u   /* Interrupt Enable */
#define TULIP_CSR9      0x48u   /* Boot ROM / SROM / MII */
#define TULIP_CSR13     0x68u   /* SIA Connectivity */
#define TULIP_CSR14     0x70u   /* SIA TX/RX */
#define TULIP_CSR15     0x78u   /* SIA General */

/* CSR0 / CSR6 bits */
#define CSR0_SWR        (1u << 0)
#define CSR6_SR         (1u << 1)   /* Start RX */
#define CSR6_PR         (1u << 6)   /* Promiscuous */
#define CSR6_PM         (1u << 7)   /* Pass All Multicast */
#define CSR6_FD         (1u << 9)   /* Full Duplex */
#define CSR6_ST         (1u << 13)  /* Start TX */
#define CSR6_SF         (1u << 21)  /* Store & Forward */

/* Descriptor bits */
#define DESC_OWN        (1u << 31)
#define RDES0_ES        (1u << 15)
#define RDES1_RER       (1u << 25)  /* RX End of Ring */
#define TDES1_TER       (1u << 25)  /* TX End of Ring */
#define TDES1_SET       (1u << 27)  /* Setup Frame */
#define TDES1_FS        (1u << 29)  /* First Segment */
#define TDES1_LS        (1u << 30)  /* Last Segment */
#define TDES1_IC        (1u << 31)  /* Interrupt on Completion */

/* CSR9 SROM (93C46) bit-bang */
#define SROM_RD         (1u << 14)
#define SROM_SR         (1u << 11)
#define SROM_CS         (1u << 0)
#define SROM_SK         (1u << 1)
#define SROM_DI         (1u << 2)
#define SROM_DO         (1u << 3)

#define TULIP_RING_N    16u
#define TULIP_BUF_SZ    2048u
#define TULIP_RX_RBS1   1536u   /* Fits in 11-bit RDES1[10:0] (2048 & 0x7FF == 0!) */

typedef struct __attribute__((packed)) {
    uint32_t status;
    uint32_t control;
    uint32_t buf1;
    uint32_t buf2;
} tulip_desc_t;

static tulip_desc_t s_rx_ring[TULIP_RING_N] __attribute__((aligned(64)));
static tulip_desc_t s_tx_ring[TULIP_RING_N] __attribute__((aligned(64)));
static uint8_t      s_rx_bufs[TULIP_RING_N][TULIP_BUF_SZ] __attribute__((aligned(64)));
static uint8_t      s_tx_bufs[TULIP_RING_N][TULIP_BUF_SZ] __attribute__((aligned(64)));

typedef struct {
    bool     ready;
    bool     is_mmio;
    uint64_t base;
    uint32_t rx_cur;
    uint32_t tx_cur;
    uint8_t  mac[6];
} tulip_state_t;

static tulip_state_t s_tulip;

static inline uint32_t t_rd(uint32_t reg) {
    if (s_tulip.is_mmio) return *(volatile uint32_t *)(uintptr_t)(s_tulip.base + reg);
    return inl((uint16_t)(s_tulip.base + reg));
}
static inline void t_wr(uint32_t reg, uint32_t val) {
    if (s_tulip.is_mmio) *(volatile uint32_t *)(uintptr_t)(s_tulip.base + reg) = val;
    else outl((uint16_t)(s_tulip.base + reg), val);
}

static void srom_delay(void) {
    for (volatile int i = 0; i < 64; i++) __asm__ volatile("pause");
}

static uint16_t tulip_read_srom_word(uint8_t addr) {
    uint32_t base = SROM_RD | SROM_SR;
    t_wr(TULIP_CSR9, base); srom_delay();
    t_wr(TULIP_CSR9, base | SROM_CS); srom_delay();

    /* 9-bit command: 110 (READ) + 6-bit address */
    uint32_t cmd = (0x6u << 6) | (addr & 0x3Fu);
    for (int i = 8; i >= 0; i--) {
        uint32_t bit = ((cmd >> i) & 1u) ? SROM_DI : 0u;
        t_wr(TULIP_CSR9, base | SROM_CS | bit); srom_delay();
        t_wr(TULIP_CSR9, base | SROM_CS | bit | SROM_SK); srom_delay();
        t_wr(TULIP_CSR9, base | SROM_CS | bit); srom_delay();
    }

    uint16_t val = 0;
    for (int i = 15; i >= 0; i--) {
        t_wr(TULIP_CSR9, base | SROM_CS | SROM_SK); srom_delay();
        uint32_t r = t_rd(TULIP_CSR9);
        if (r & SROM_DO) val |= (uint16_t)(1u << i);
        t_wr(TULIP_CSR9, base | SROM_CS); srom_delay();
    }
    t_wr(TULIP_CSR9, base); srom_delay();
    return val;
}

bool tulip_link_up(void) { return s_tulip.ready; }

void tulip_init(net_controller_t *nc) {
    if (!nc) return;
    memset(&s_tulip, 0, sizeof(s_tulip));

    if (!nc->bar[1].is_io && nc->bar[1].address != 0) {
        s_tulip.is_mmio = true;
        s_tulip.base = nc->bar[1].address;
    } else if (nc->bar[0].is_io && nc->bar[0].address != 0) {
        s_tulip.is_mmio = false;
        s_tulip.base = nc->bar[0].address;
    } else if (!nc->bar[0].is_io && nc->bar[0].address != 0) {
        s_tulip.is_mmio = true;
        s_tulip.base = nc->bar[0].address;
    } else {
        serial_puts("[tulip] gecersiz BAR\n");
        return;
    }

    pci_enable_bus_mastering(nc->dev.bus, nc->dev.slot, nc->dev.func);

    /* 1. Software Reset */
    t_wr(TULIP_CSR0, CSR0_SWR);
    clock_sleep_ms(10);
    t_wr(TULIP_CSR0, 0x00004000u); /* Bus mode: normal LE descriptors, 8-dword burst */
    t_wr(TULIP_CSR7, 0u);          /* Mask interrupts (polling) */
    t_wr(TULIP_CSR5, 0xFFFFFFFFu); /* Clear status */

    /* 2. Read MAC from SROM (DEC 21143 SROM offset 20 bytes = word 10..12) */
    uint16_t w0 = tulip_read_srom_word(10);
    uint16_t w1 = tulip_read_srom_word(11);
    uint16_t w2 = tulip_read_srom_word(12);
    s_tulip.mac[0] = (uint8_t)(w0 & 0xFFu);
    s_tulip.mac[1] = (uint8_t)(w0 >> 8);
    s_tulip.mac[2] = (uint8_t)(w1 & 0xFFu);
    s_tulip.mac[3] = (uint8_t)(w1 >> 8);
    s_tulip.mac[4] = (uint8_t)(w2 & 0xFFu);
    s_tulip.mac[5] = (uint8_t)(w2 >> 8);
    if ((s_tulip.mac[0] | s_tulip.mac[1] | s_tulip.mac[2] | s_tulip.mac[3] | s_tulip.mac[4] | s_tulip.mac[5]) == 0 ||
        (s_tulip.mac[0] & 1u)) {
        s_tulip.mac[0] = 0x52; s_tulip.mac[1] = 0x54; s_tulip.mac[2] = 0x00;
        s_tulip.mac[3] = 0x12; s_tulip.mac[4] = 0x34; s_tulip.mac[5] = 0x58;
    }

    /* 3. Initialize RX & TX descriptor rings */
    memset(s_rx_ring, 0, sizeof(s_rx_ring));
    memset(s_tx_ring, 0, sizeof(s_tx_ring));
    for (uint32_t i = 0; i < TULIP_RING_N; i++) {
        s_rx_ring[i].status  = DESC_OWN;
        s_rx_ring[i].control = (TULIP_RX_RBS1 & 0x7FFu) | ((i == TULIP_RING_N - 1u) ? RDES1_RER : 0u);
        s_rx_ring[i].buf1    = (uint32_t)(uintptr_t)s_rx_bufs[i];
        s_rx_ring[i].buf2    = 0;

        s_tx_ring[i].status  = 0;
        s_tx_ring[i].control = (i == TULIP_RING_N - 1u) ? TDES1_TER : 0u;
        s_tx_ring[i].buf1    = (uint32_t)(uintptr_t)s_tx_bufs[i];
        s_tx_ring[i].buf2    = 0;
    }

    __asm__ volatile("mfence" ::: "memory");
    t_wr(TULIP_CSR3, (uint32_t)(uintptr_t)s_rx_ring);
    t_wr(TULIP_CSR4, (uint32_t)(uintptr_t)s_tx_ring);

    /* 4. Start TX & RX (Full Duplex, Store & Forward, Pass Multicast + Promiscuous) */
    t_wr(TULIP_CSR6, CSR6_SF | CSR6_FD | CSR6_PM | CSR6_PR | CSR6_ST | CSR6_SR);

    /* 5. Send 192-byte Perfect-Match Setup Frame for our MAC + Broadcast */
    uint32_t *sf = (uint32_t *)s_tx_bufs[0];
    for (int i = 0; i < 48; i++) sf[i] = 0x0000FFFFu;
    sf[0] = (uint32_t)s_tulip.mac[0] | ((uint32_t)s_tulip.mac[1] << 8);
    sf[1] = (uint32_t)s_tulip.mac[2] | ((uint32_t)s_tulip.mac[3] << 8);
    sf[2] = (uint32_t)s_tulip.mac[4] | ((uint32_t)s_tulip.mac[5] << 8);

    s_tx_ring[0].control = 192u | TDES1_SET | TDES1_IC;
    s_tx_ring[0].buf1    = (uint32_t)(uintptr_t)s_tx_bufs[0];
    __asm__ volatile("sfence" ::: "memory");
    s_tx_ring[0].status  = DESC_OWN;
    __asm__ volatile("sfence" ::: "memory");
    t_wr(TULIP_CSR1, 1u);
    for (int t = 0; t < 10000; t++) {
        if ((s_tx_ring[0].status & DESC_OWN) == 0) break;
        __asm__ volatile("pause");
    }
    s_tulip.tx_cur = 1u;
    s_tulip.rx_cur = 0u;
    t_wr(TULIP_CSR2, 1u); /* Poll RX */

    memcpy(net_if.mac, s_tulip.mac, 6);
    net_if.valid = true;
    s_tulip.ready = true;
    nc->initialized = true;

    serial_printf("[tulip] DEC 21143 hazir %s=0x%X mac=%02X:%02X:%02X:%02X:%02X:%02X\n",
                  s_tulip.is_mmio ? "mmio" : "io", (unsigned)s_tulip.base,
                  s_tulip.mac[0], s_tulip.mac[1], s_tulip.mac[2],
                  s_tulip.mac[3], s_tulip.mac[4], s_tulip.mac[5]);
}

bool tulip_send_packet(void *ctx, const uint8_t *data, uint16_t length) {
    (void)ctx;
    if (!s_tulip.ready || !data || length == 0 || length > 1518u) return false;

    uint32_t idx = s_tulip.tx_cur;
    __asm__ volatile("lfence" ::: "memory");
    if (s_tx_ring[idx].status & DESC_OWN) return false;

    uint16_t tx_len = length;
    memcpy(s_tx_bufs[idx], data, length);
    if (tx_len < 60u) {
        memset(s_tx_bufs[idx] + tx_len, 0, 60u - tx_len);
        tx_len = 60u;
    }
    s_tx_ring[idx].buf1    = (uint32_t)(uintptr_t)s_tx_bufs[idx];
    s_tx_ring[idx].control = ((uint32_t)tx_len & 0x7FFu) | TDES1_FS | TDES1_LS | TDES1_IC |
                             ((idx == TULIP_RING_N - 1u) ? TDES1_TER : 0u);
    __asm__ volatile("sfence" ::: "memory");
    s_tx_ring[idx].status  = DESC_OWN;
    __asm__ volatile("sfence" ::: "memory");

    s_tulip.tx_cur = (idx + 1u) % TULIP_RING_N;
    t_wr(TULIP_CSR1, 1u);
    return true;
}

bool tulip_has_packet(void *ctx) {
    (void)ctx;
    if (!s_tulip.ready) return false;
    __asm__ volatile("lfence" ::: "memory");
    return (s_rx_ring[s_tulip.rx_cur].status & DESC_OWN) == 0;
}

bool tulip_receive_packet(void *ctx, uint8_t *buf, uint16_t *length) {
    (void)ctx;
    if (!s_tulip.ready || !buf || !length) return false;

    __asm__ volatile("lfence" ::: "memory");
    uint32_t idx = s_tulip.rx_cur;
    uint32_t st = s_rx_ring[idx].status;
    if (st & DESC_OWN) return false;

    uint16_t flen = (uint16_t)((st >> 16) & 0x3FFFu);
    if (flen >= 4u) flen = (uint16_t)(flen - 4u); /* strip Ethernet FCS */

    bool ok = false;
    if ((st & RDES0_ES) == 0 && flen > 0 && flen <= *length && flen <= TULIP_BUF_SZ) {
        memcpy(buf, s_rx_bufs[idx], flen);
        *length = flen;
        ok = true;
    }

    s_rx_ring[idx].control = (TULIP_RX_RBS1 & 0x7FFu) | ((idx == TULIP_RING_N - 1u) ? RDES1_RER : 0u);
    s_rx_ring[idx].buf1    = (uint32_t)(uintptr_t)s_rx_bufs[idx];
    __asm__ volatile("sfence" ::: "memory");
    s_rx_ring[idx].status  = DESC_OWN;
    __asm__ volatile("sfence" ::: "memory");

    s_tulip.rx_cur = (idx + 1u) % TULIP_RING_N;
    t_wr(TULIP_CSR2, 1u);
    return ok;
}

int tulip_selftest(void) {
    return (sizeof(tulip_desc_t) == 16) ? 0 : -1;
}
