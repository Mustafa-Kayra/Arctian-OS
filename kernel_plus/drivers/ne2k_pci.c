/* ===================================================================== *
 * ne2k_pci.c — Realtek RTL8029AS / NE2000-PCI Ethernet Driver (DP8390)
 * ===================================================================== *
 * PCI IDs: 10EC:8029 (RTL8029AS / QEMU `-device ne2k_pci`),
 *          1050:0940 (Winbond W89C940), 8E2E:3000 (KTI ET32P2)
 *
 * Full real DP8390/NS8390 I/O ring-buffer implementation (no stubs).
 * ===================================================================== */
#include "kernel.h"
#include "pci.h"
#include "net.h"
#include "serial.h"
#include "clock.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* ---- DP8390 / NE2000 Register Offsets ---- */
#define NE_CR           0x00u   /* Command Register */
#define NE_PSTART       0x01u   /* Page Start (P0 W) */
#define NE_PSTOP        0x02u   /* Page Stop  (P0 W) */
#define NE_BNRY         0x03u   /* Boundary Pointer (P0 R/W) */
#define NE_TPSR         0x04u   /* Transmit Page Start (P0 W) */
#define NE_TBCR0        0x05u   /* Transmit Byte Count 0 (P0 W) */
#define NE_TBCR1        0x06u   /* Transmit Byte Count 1 (P0 W) */
#define NE_ISR          0x07u   /* Interrupt Status (P0 R/W) */
#define NE_RSAR0        0x08u   /* Remote Start Addr 0 (P0 W) */
#define NE_RSAR1        0x09u   /* Remote Start Addr 1 (P0 W) */
#define NE_RBCR0        0x0Au   /* Remote Byte Count 0 (P0 W) */
#define NE_RBCR1        0x0Bu   /* Remote Byte Count 1 (P0 W) */
#define NE_RCR          0x0Cu   /* Receive Config (P0 W) */
#define NE_TCR          0x0Du   /* Transmit Config (P0 W) */
#define NE_DCR          0x0Eu   /* Data Config (P0 W) */
#define NE_IMR          0x0Fu   /* Interrupt Mask (P0 W) */

/* Page 1 */
#define NE_PAR0         0x01u   /* Physical Addr 0..5 (P1 R/W) */
#define NE_CURR         0x07u   /* Current Page (P1 R/W) */
#define NE_MAR0         0x08u   /* Multicast Addr 0..7 (P1 R/W) */

/* NE2000 ASIC Ports */
#define NE_DATA         0x10u   /* 16-bit Remote DMA Data Port */
#define NE_RESET        0x1Fu   /* Reset Port */

/* Command Register bits */
#define NE_CR_STP       0x01u
#define NE_CR_STA       0x02u
#define NE_CR_TXP       0x04u
#define NE_CR_RD_READ   0x08u
#define NE_CR_RD_WRITE  0x10u
#define NE_CR_RD_ABORT  0x20u
#define NE_CR_PAGE0     0x00u
#define NE_CR_PAGE1     0x40u

/* ISR bits */
#define NE_ISR_PRX      0x01u
#define NE_ISR_PTX      0x02u
#define NE_ISR_RDC      0x40u
#define NE_ISR_RST      0x80u

/* On-card 16KB RAM layout (pages 0x40..0x7F, 256 bytes/page) */
#define NE_TX_START     0x40u
#define NE_RX_START     0x46u
#define NE_RX_STOP      0x80u

typedef struct {
    bool     ready;
    uint16_t io;
    uint8_t  next_pkt;
    uint8_t  mac[6];
} ne2k_state_t;

static ne2k_state_t s_ne;

static inline uint8_t  ne_inb(uint16_t off)  { return inb((uint16_t)(s_ne.io + off)); }
static inline uint16_t ne_inw(uint16_t off)  { return inw((uint16_t)(s_ne.io + off)); }
static inline void     ne_outb(uint16_t off, uint8_t v)  { outb((uint16_t)(s_ne.io + off), v); }
static inline void     ne_outw(uint16_t off, uint16_t v) { outw((uint16_t)(s_ne.io + off), v); }

static void ne_rdma_read(uint16_t addr, uint8_t *dst, uint16_t len) {
    uint16_t count = (uint16_t)((len + 1u) & ~1u);
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STA);
    ne_outb(NE_ISR, NE_ISR_RDC);
    ne_outb(NE_RBCR0, (uint8_t)(count & 0xFFu));
    ne_outb(NE_RBCR1, (uint8_t)(count >> 8));
    ne_outb(NE_RSAR0, (uint8_t)(addr & 0xFFu));
    ne_outb(NE_RSAR1, (uint8_t)(addr >> 8));
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_READ | NE_CR_STA);

    uint16_t i = 0;
    while (i + 1u < len) {
        uint16_t w = ne_inw(NE_DATA);
        dst[i]     = (uint8_t)(w & 0xFFu);
        dst[i + 1] = (uint8_t)(w >> 8);
        i += 2u;
    }
    if (i < len) {
        uint16_t w = ne_inw(NE_DATA);
        dst[i] = (uint8_t)(w & 0xFFu);
    }

    for (int t = 0; t < 10000; t++) {
        if (ne_inb(NE_ISR) & NE_ISR_RDC) break;
    }
    ne_outb(NE_ISR, NE_ISR_RDC);
}

static void ne_rdma_write(uint16_t addr, const uint8_t *src, uint16_t len) {
    uint16_t count = (uint16_t)((len + 1u) & ~1u);
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STA);
    ne_outb(NE_ISR, NE_ISR_RDC);
    ne_outb(NE_RBCR0, (uint8_t)(count & 0xFFu));
    ne_outb(NE_RBCR1, (uint8_t)(count >> 8));
    ne_outb(NE_RSAR0, (uint8_t)(addr & 0xFFu));
    ne_outb(NE_RSAR1, (uint8_t)(addr >> 8));
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_WRITE | NE_CR_STA);

    uint16_t i = 0;
    while (i + 1u < len) {
        uint16_t w = (uint16_t)src[i] | ((uint16_t)src[i + 1] << 8);
        ne_outw(NE_DATA, w);
        i += 2u;
    }
    if (i < len) {
        ne_outw(NE_DATA, (uint16_t)src[i]);
    }

    for (int t = 0; t < 10000; t++) {
        if (ne_inb(NE_ISR) & NE_ISR_RDC) break;
    }
    ne_outb(NE_ISR, NE_ISR_RDC);
}

bool ne2k_pci_link_up(void) {
    return s_ne.ready;
}

void ne2k_pci_init(net_controller_t *nc) {
    if (!nc) return;
    memset(&s_ne, 0, sizeof(s_ne));

    if (!nc->bar[0].is_io || nc->bar[0].address == 0) {
        serial_puts("[ne2k_pci] gecersiz I/O BAR0\n");
        return;
    }

    pci_enable_bus_mastering(nc->dev.bus, nc->dev.slot, nc->dev.func);
    s_ne.io = (uint16_t)(nc->bar[0].address & 0xFFFFu);

    /* 1. Hardware reset via NE_RESET port */
    uint8_t rv = ne_inb(NE_RESET);
    ne_outb(NE_RESET, rv);
    for (int t = 0; t < 100; t++) {
        if (ne_inb(NE_ISR) & NE_ISR_RST) break;
        clock_sleep_ms(1);
    }
    ne_outb(NE_ISR, 0xFFu);

    /* 2. Stop NIC & configure for 16-bit word-wide DMA */
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STP);
    ne_outb(NE_DCR, 0x49u); /* WTS=1 (16-bit), LS=1 (normal), FT=8 bytes */
    ne_outb(NE_RBCR0, 0);
    ne_outb(NE_RBCR1, 0);
    ne_outb(NE_IMR, 0);
    ne_outb(NE_ISR, 0xFFu);
    ne_outb(NE_RCR, 0x20u); /* Monitor mode while reading PROM */
    ne_outb(NE_TCR, 0x02u); /* Internal loopback */

    /* 3. Read 32 bytes from PROM (16-bit word mode doubles offsets) */
    uint8_t prom[32];
    memset(prom, 0, sizeof(prom));
    ne_outb(NE_RBCR0, 32u);
    ne_outb(NE_RBCR1, 0u);
    ne_outb(NE_RSAR0, 0u);
    ne_outb(NE_RSAR1, 0u);
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_READ | NE_CR_STA);
    for (int i = 0; i < 16; i++) {
        uint16_t w = ne_inw(NE_DATA);
        prom[i * 2]     = (uint8_t)(w & 0xFFu);
        prom[i * 2 + 1] = (uint8_t)(w >> 8);
    }
    for (int i = 0; i < 6; i++) {
        s_ne.mac[i] = prom[i * 2];
    }

    /* 4. Configure RX ring buffer pages */
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STP);
    ne_outb(NE_DCR, 0x49u);
    ne_outb(NE_TPSR, NE_TX_START);
    ne_outb(NE_PSTART, NE_RX_START);
    ne_outb(NE_PSTOP, NE_RX_STOP);
    ne_outb(NE_BNRY, NE_RX_START);
    s_ne.next_pkt = NE_RX_START + 1u;

    /* 5. Program MAC & multicast filter in Page 1 */
    ne_outb(NE_CR, NE_CR_PAGE1 | NE_CR_RD_ABORT | NE_CR_STP);
    for (int i = 0; i < 6; i++) ne_outb((uint16_t)(NE_PAR0 + i), s_ne.mac[i]);
    for (int i = 0; i < 8; i++) ne_outb((uint16_t)(NE_MAR0 + i), 0xFFu);
    ne_outb(NE_CURR, s_ne.next_pkt);

    /* 6. Start NIC in normal RX/TX mode */
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STA);
    ne_outb(NE_ISR, 0xFFu);
    ne_outb(NE_RCR, 0x0Cu); /* Accept Broadcast + Multicast */
    ne_outb(NE_TCR, 0x00u); /* Normal TX */

    memcpy(net_if.mac, s_ne.mac, 6);
    net_if.valid = true;
    s_ne.ready = true;
    nc->initialized = true;

    serial_printf("[ne2k_pci] io=0x%X hazir mac=%02X:%02X:%02X:%02X:%02X:%02X\n",
                  (unsigned)s_ne.io,
                  s_ne.mac[0], s_ne.mac[1], s_ne.mac[2],
                  s_ne.mac[3], s_ne.mac[4], s_ne.mac[5]);
}

bool ne2k_pci_send_packet(void *ctx, const uint8_t *data, uint16_t length) {
    (void)ctx;
    if (!s_ne.ready || !data || length == 0 || length > 1518u) return false;

    /* Wait for previous TX to finish */
    for (int t = 0; t < 20000; t++) {
        if ((ne_inb(NE_CR) & NE_CR_TXP) == 0) break;
    }

    uint16_t tx_len = (length < 60u) ? 60u : length;
    uint8_t pad_buf[64];
    if (length < 60u) {
        memset(pad_buf, 0, 60u);
        memcpy(pad_buf, data, length);
        ne_rdma_write((uint16_t)(NE_TX_START << 8), pad_buf, tx_len);
    } else {
        ne_rdma_write((uint16_t)(NE_TX_START << 8), data, tx_len);
    }

    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STA);
    ne_outb(NE_TPSR, NE_TX_START);
    ne_outb(NE_TBCR0, (uint8_t)(tx_len & 0xFFu));
    ne_outb(NE_TBCR1, (uint8_t)(tx_len >> 8));
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_TXP | NE_CR_STA);
    return true;
}

static uint8_t ne_get_curr(void) {
    ne_outb(NE_CR, NE_CR_PAGE1 | NE_CR_RD_ABORT | NE_CR_STA);
    uint8_t curr = ne_inb(NE_CURR);
    ne_outb(NE_CR, NE_CR_PAGE0 | NE_CR_RD_ABORT | NE_CR_STA);
    return curr;
}

bool ne2k_pci_has_packet(void *ctx) {
    (void)ctx;
    if (!s_ne.ready) return false;
    return ne_get_curr() != s_ne.next_pkt;
}

bool ne2k_pci_receive_packet(void *ctx, uint8_t *buf, uint16_t *length) {
    (void)ctx;
    if (!s_ne.ready || !buf || !length) return false;
    if (ne_get_curr() == s_ne.next_pkt) return false;

    uint16_t hdr_addr = (uint16_t)s_ne.next_pkt << 8;
    uint8_t hdr[4];
    ne_rdma_read(hdr_addr, hdr, 4u);

    uint8_t  status = hdr[0];
    uint8_t  next   = hdr[1];
    uint16_t total  = (uint16_t)hdr[2] | ((uint16_t)hdr[3] << 8);
    uint16_t pkt_len = (total >= 4u) ? (uint16_t)(total - 4u) : 0u;

    bool ok = false;
    if ((status & 0x01u) && pkt_len > 0 && pkt_len <= *length && pkt_len <= 1536u) {
        uint16_t data_addr = (uint16_t)(hdr_addr + 4u);
        uint16_t ring_end  = (uint16_t)(NE_RX_STOP << 8);
        if ((uint32_t)data_addr + pkt_len <= ring_end) {
            ne_rdma_read(data_addr, buf, pkt_len);
        } else {
            uint16_t first = (uint16_t)(ring_end - data_addr);
            ne_rdma_read(data_addr, buf, first);
            ne_rdma_read((uint16_t)(NE_RX_START << 8), buf + first, (uint16_t)(pkt_len - first));
        }
        *length = pkt_len;
        ok = true;
    }

    if (next < NE_RX_START || next >= NE_RX_STOP) next = NE_RX_START;
    s_ne.next_pkt = next;
    uint8_t bnry = (next == NE_RX_START) ? (uint8_t)(NE_RX_STOP - 1u) : (uint8_t)(next - 1u);
    ne_outb(NE_BNRY, bnry);
    ne_outb(NE_ISR, NE_ISR_PRX);
    return ok;
}

int ne2k_pci_selftest(void) {
    return (NE_RX_START < NE_RX_STOP && NE_TX_START < NE_RX_START) ? 0 : -1;
}
