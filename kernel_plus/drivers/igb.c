/* ===================================================================== *
 * igb.c — Intel PCIe Gigabit & 2.5GbE Ethernet Driver (igb / igc)
 * ===================================================================== *
 * Supports:
 *   - Intel 82576 (8086:10C9), 82580 (8086:150E), I350 (8086:1521)
 *   - Intel I210  (8086:1533, 1536, 1537, 157B), I211 (8086:1539)
 *   - Intel I225-V/LM/IT 2.5GbE (8086:15F2, 15F3, 3100)
 *   - Intel I226-V/LM    2.5GbE (8086:125B, 125C)
 *   - QEMU `-device igb` (8086:10C9)
 *
 * Real MMIO + 64-bit DMA descriptor ring implementation (no stubs).
 * ===================================================================== */
#include "kernel.h"
#include "pci.h"
#include "net.h"
#include "serial.h"
#include "clock.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* ---- Intel igb / igc MMIO Registers ---- */
#define IGB_CTRL        0x0000u
#define IGB_STATUS      0x0008u
#define IGB_CTRL_EXT    0x0018u
#define IGB_ICR         0x1500u
#define IGB_IMC         0x150Cu
#define IGB_EIMC        0x1528u
#define IGB_RCTL        0x0100u
#define IGB_TCTL        0x0400u
#define IGB_MTA_BASE    0x5200u
#define IGB_RAL0        0x5400u
#define IGB_RAH0        0x5404u
#define IGB_VMOLR0      0x5AD0u
#define IGB_RPLOLR      0x5AF0u

/* Queue 0 RX/TX registers (82576 / I350 / I210 / I225 / I226 layout) */
#define IGB_RDBAL0      0xC000u
#define IGB_RDBAH0      0xC004u
#define IGB_RDLEN0      0xC008u
#define IGB_SRRCTL0     0xC00Cu
#define IGB_RDH0        0xC010u
#define IGB_RDT0        0xC018u
#define IGB_RXDCTL0     0xC028u

#define IGB_TDBAL0      0xE000u
#define IGB_TDBAH0      0xE004u
#define IGB_TDLEN0      0xE008u
#define IGB_TDH0        0xE010u
#define IGB_TDT0        0xE018u
#define IGB_TXDCTL0     0xE028u

/* Control & status bits */
#define IGB_CTRL_FD        (1u << 0)
#define IGB_CTRL_LRST      (1u << 3)
#define IGB_CTRL_SLU       (1u << 6)
#define IGB_CTRL_FRCSPD    (1u << 11)
#define IGB_CTRL_FRCDPLX   (1u << 12)
#define IGB_CTRL_RST       (1u << 26)
#define IGB_CTRL_PHY_RST   (1u << 31)
#define IGB_CTRL_EXT_DRVL  (1u << 28)
#define IGB_STATUS_LU      (1u << 1)
#define IGB_MDIC           0x0020u

#define IGB_RCTL_EN        (1u << 1)
#define IGB_RCTL_SBP       (1u << 2)
#define IGB_RCTL_UPE       (1u << 3)
#define IGB_RCTL_MPE       (1u << 4)
#define IGB_RCTL_BAM       (1u << 15)
#define IGB_RCTL_SECRC     (1u << 26)

#define IGB_TCTL_EN        (1u << 1)
#define IGB_TCTL_PSP       (1u << 3)
#define IGB_TCTL_CT_SHIFT  4u
#define IGB_TCTL_COLD_SH   12u

#define IGB_XDCTL_ENABLE   (1u << 25)

#define IGB_RX_DESC_N      32u
#define IGB_TX_DESC_N      32u
#define IGB_BUF_SIZE       2048u

/* Intel 82576 / I350 / I210 / I225 Advanced 16-byte RX descriptor (read / writeback) */
typedef union __attribute__((packed)) {
    struct __attribute__((packed)) {
        uint64_t pkt_addr;
        uint64_t hdr_addr;
    } read;
    struct __attribute__((packed)) {
        uint64_t rss_info;
        uint32_t status_error;
        uint16_t length;
        uint16_t vlan;
    } wb;
} igb_rx_desc_t;

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} igb_tx_desc_t;

#define IGB_RXD_STAT_DD    0x01u
#define IGB_RXD_STAT_EOP   0x02u
#define IGB_TXD_CMD_EOP    0x01u
#define IGB_TXD_CMD_IFCS   0x02u
#define IGB_TXD_CMD_RS     0x08u
#define IGB_TXD_STAT_DD    0x01u

static igb_rx_desc_t s_rx_ring[IGB_RX_DESC_N] __attribute__((aligned(128)));
static igb_tx_desc_t s_tx_ring[IGB_TX_DESC_N] __attribute__((aligned(128)));
static uint8_t       s_rx_bufs[IGB_RX_DESC_N][IGB_BUF_SIZE] __attribute__((aligned(64)));
static uint8_t       s_tx_bufs[IGB_TX_DESC_N][IGB_BUF_SIZE] __attribute__((aligned(64)));

typedef struct {
    bool     ready;
    uint64_t mmio;
    uint32_t rx_cur;
    uint32_t tx_cur;
    uint8_t  mac[6];
} igb_state_t;

static igb_state_t s_igb;

static inline uint32_t igb_rd(uint32_t reg) { return *(volatile uint32_t *)(uintptr_t)(s_igb.mmio + reg); }
static inline void     igb_wr(uint32_t reg, uint32_t val) { *(volatile uint32_t *)(uintptr_t)(s_igb.mmio + reg) = val; }

bool igb_link_up(void) {
    if (!s_igb.ready) return false;
    return (igb_rd(IGB_STATUS) & IGB_STATUS_LU) != 0;
}

void igb_init(net_controller_t *nc) {
    if (!nc) return;
    memset(&s_igb, 0, sizeof(s_igb));

    if (nc->bar[0].address == 0 || nc->bar[0].is_io) {
        serial_puts("[igb] gecersiz MMIO BAR0\n");
        return;
    }

    pci_enable_bus_mastering(nc->dev.bus, nc->dev.slot, nc->dev.func);
    s_igb.mmio = nc->bar[0].address;

    /* 1. Mask interrupts & global reset */
    igb_wr(IGB_IMC, 0xFFFFFFFFu);
    igb_wr(IGB_EIMC, 0xFFFFFFFFu);
    igb_wr(IGB_RCTL, 0u);
    igb_wr(IGB_TCTL, 0u);

    igb_wr(IGB_CTRL, igb_rd(IGB_CTRL) | IGB_CTRL_RST);
    clock_sleep_ms(15);

    igb_wr(IGB_IMC, 0xFFFFFFFFu);
    igb_wr(IGB_EIMC, 0xFFFFFFFFu);
    (void)igb_rd(IGB_ICR);

    /* 2. Bring link up cleanly (clear LRST/PHY_RST, set FD + SLU) */
    uint32_t ctrl = igb_rd(IGB_CTRL);
    ctrl &= ~(IGB_CTRL_LRST | IGB_CTRL_PHY_RST);
    ctrl |= IGB_CTRL_FD | IGB_CTRL_SLU;
    igb_wr(IGB_CTRL, ctrl);
    igb_wr(IGB_CTRL_EXT, igb_rd(IGB_CTRL_EXT) | IGB_CTRL_EXT_DRVL);

    /* Kick PHY auto-negotiation (BMCR: AN_ENABLE | RESTART_AN | FULLDPLX | 1000M = 0x1340) */
    igb_wr(IGB_MDIC, (1u << 26) | (1u << 21) | (0u << 16) | 0x1340u);
    for (int t = 0; t < 60; t++) {
        if (igb_rd(IGB_STATUS) & IGB_STATUS_LU) break;
        clock_sleep_ms(10);
    }

    /* 3. Read MAC from RAL0/RAH0 */
    uint32_t ral = igb_rd(IGB_RAL0);
    uint32_t rah = igb_rd(IGB_RAH0);
    s_igb.mac[0] = (uint8_t)(ral & 0xFFu);
    s_igb.mac[1] = (uint8_t)((ral >> 8) & 0xFFu);
    s_igb.mac[2] = (uint8_t)((ral >> 16) & 0xFFu);
    s_igb.mac[3] = (uint8_t)((ral >> 24) & 0xFFu);
    s_igb.mac[4] = (uint8_t)(rah & 0xFFu);
    s_igb.mac[5] = (uint8_t)((rah >> 8) & 0xFFu);

    if ((s_igb.mac[0] | s_igb.mac[1] | s_igb.mac[2] | s_igb.mac[3] | s_igb.mac[4] | s_igb.mac[5]) == 0) {
        s_igb.mac[0] = 0x52; s_igb.mac[1] = 0x54; s_igb.mac[2] = 0x00;
        s_igb.mac[3] = 0x12; s_igb.mac[4] = 0x34; s_igb.mac[5] = 0x57;
        igb_wr(IGB_RAL0, (uint32_t)s_igb.mac[0] | ((uint32_t)s_igb.mac[1] << 8) |
                         ((uint32_t)s_igb.mac[2] << 16) | ((uint32_t)s_igb.mac[3] << 24));
        igb_wr(IGB_RAH0, (uint32_t)s_igb.mac[4] | ((uint32_t)s_igb.mac[5] << 8) | (1u << 31));
    }

    /* 4. Clear Multicast Table Array & enable Pool 0 RX offload (broadcast/untagged/multicast) */
    for (uint32_t i = 0; i < 128u; i++) {
        igb_wr(IGB_MTA_BASE + i * 4u, 0u);
    }
    /* VMOLR0: AUPE(24) | ROMPE(25) | ROPE(26) | BAM(27) | MPE(28) | STRCRC(30) */
    igb_wr(IGB_VMOLR0, (1u << 24) | (1u << 25) | (1u << 26) | (1u << 27) | (1u << 28) | (1u << 30));
    igb_wr(IGB_RPLOLR, (1u << 2) | (1u << 3)); /* STRVLAN | STRCRC */

    /* 5. Setup RX queue 0 (Advanced 1-buffer descriptor format, 2KB buffers) */
    memset(s_rx_ring, 0, sizeof(s_rx_ring));
    for (uint32_t i = 0; i < IGB_RX_DESC_N; i++) {
        s_rx_ring[i].read.pkt_addr = (uint64_t)(uintptr_t)s_rx_bufs[i];
        s_rx_ring[i].read.hdr_addr = 0;
    }
    uint64_t rx_pa = (uint64_t)(uintptr_t)s_rx_ring;
    igb_wr(IGB_RDBAL0, (uint32_t)(rx_pa & 0xFFFFFFFFull));
    igb_wr(IGB_RDBAH0, (uint32_t)(rx_pa >> 32));
    igb_wr(IGB_RDLEN0, IGB_RX_DESC_N * sizeof(igb_rx_desc_t));
    igb_wr(IGB_SRRCTL0, 2u | (1u << 25)); /* BSIZEPACKET=2KB, DESCTYPE=1 (Adv One-Buffer) */
    igb_wr(IGB_RDH0, 0u);
    igb_wr(IGB_RDT0, 0u);
    igb_wr(IGB_RXDCTL0, igb_rd(IGB_RXDCTL0) | IGB_XDCTL_ENABLE);

    /* Wait for RXDCTL.ENABLE */
    for (int t = 0; t < 20; t++) {
        if (igb_rd(IGB_RXDCTL0) & IGB_XDCTL_ENABLE) break;
        clock_sleep_ms(1);
    }

    igb_wr(IGB_RCTL, IGB_RCTL_EN | IGB_RCTL_BAM | IGB_RCTL_MPE | IGB_RCTL_UPE | IGB_RCTL_SECRC);
    /* Write RDT0 AFTER RXDCTL.ENABLE and RCTL.EN so hardware doesn't reset RDT0 to 0! */
    igb_wr(IGB_RDT0, IGB_RX_DESC_N - 1u);

    /* 6. Setup TX queue 0 */
    memset(s_tx_ring, 0, sizeof(s_tx_ring));
    for (uint32_t i = 0; i < IGB_TX_DESC_N; i++) {
        s_tx_ring[i].addr   = (uint64_t)(uintptr_t)s_tx_bufs[i];
        s_tx_ring[i].status = IGB_TXD_STAT_DD;
    }
    uint64_t tx_pa = (uint64_t)(uintptr_t)s_tx_ring;
    igb_wr(IGB_TDBAL0, (uint32_t)(tx_pa & 0xFFFFFFFFull));
    igb_wr(IGB_TDBAH0, (uint32_t)(tx_pa >> 32));
    igb_wr(IGB_TDLEN0, IGB_TX_DESC_N * sizeof(igb_tx_desc_t));
    igb_wr(IGB_TDH0, 0u);
    igb_wr(IGB_TDT0, 0u);
    igb_wr(IGB_TXDCTL0, igb_rd(IGB_TXDCTL0) | IGB_XDCTL_ENABLE);

    for (int t = 0; t < 20; t++) {
        if (igb_rd(IGB_TXDCTL0) & IGB_XDCTL_ENABLE) break;
        clock_sleep_ms(1);
    }

    igb_wr(IGB_TCTL, IGB_TCTL_EN | IGB_TCTL_PSP |
                     (0x0Fu << IGB_TCTL_CT_SHIFT) | (0x40u << IGB_TCTL_COLD_SH));

    s_igb.rx_cur = 0;
    s_igb.tx_cur = 0;
    memcpy(net_if.mac, s_igb.mac, 6);
    net_if.valid = true;
    s_igb.ready = true;
    nc->initialized = true;

    serial_printf("[igb] %04X:%04X hazir mac=%02X:%02X:%02X:%02X:%02X:%02X link=%d (CTRL=0x%X STS=0x%X)\n",
                  nc->dev.vendor, nc->dev.device,
                  s_igb.mac[0], s_igb.mac[1], s_igb.mac[2],
                  s_igb.mac[3], s_igb.mac[4], s_igb.mac[5],
                  igb_link_up() ? 1 : 0,
                  igb_rd(IGB_CTRL), igb_rd(IGB_STATUS));
}

bool igb_send_packet(void *ctx, const uint8_t *data, uint16_t length) {
    (void)ctx;
    if (!s_igb.ready || !data || length == 0 || length > IGB_BUF_SIZE) return false;

    uint32_t idx = s_igb.tx_cur;
    memcpy(s_tx_bufs[idx], data, length);

    s_tx_ring[idx].addr    = (uint64_t)(uintptr_t)s_tx_bufs[idx];
    s_tx_ring[idx].length  = length;
    s_tx_ring[idx].cso     = 0;
    s_tx_ring[idx].css     = 0;
    s_tx_ring[idx].special = 0;
    s_tx_ring[idx].status  = 0;
    s_tx_ring[idx].cmd     = IGB_TXD_CMD_EOP | IGB_TXD_CMD_IFCS | IGB_TXD_CMD_RS;
    __asm__ volatile("sfence" ::: "memory");

    uint32_t next = (idx + 1u) % IGB_TX_DESC_N;
    s_igb.tx_cur = next;
    igb_wr(IGB_TDT0, next);

    uint32_t spins = 0;
    while ((s_tx_ring[idx].status & IGB_TXD_STAT_DD) == 0) {
        __asm__ volatile("pause" ::: "memory");
        if (++spins > 200000u) break;
    }
    return true;
}

bool igb_has_packet(void *ctx) {
    (void)ctx;
    if (!s_igb.ready) return false;
    __asm__ volatile("lfence" ::: "memory");
    return (s_rx_ring[s_igb.rx_cur].wb.status_error & IGB_RXD_STAT_DD) != 0;
}

bool igb_receive_packet(void *ctx, uint8_t *buf, uint16_t *length) {
    (void)ctx;
    if (!s_igb.ready || !buf || !length) return false;

    __asm__ volatile("lfence" ::: "memory");
    uint32_t idx = s_igb.rx_cur;
    igb_rx_desc_t *rd = &s_rx_ring[idx];
    uint32_t st = rd->wb.status_error;
    if ((st & IGB_RXD_STAT_DD) == 0) return false;

    uint16_t pkt_len = rd->wb.length;
    uint32_t errs = (st >> 20) & 0xFFFu;
    bool ok = false;
    if (errs == 0 && pkt_len > 0 && pkt_len <= *length && pkt_len <= IGB_BUF_SIZE) {
        memcpy(buf, s_rx_bufs[idx], pkt_len);
        *length = pkt_len;
        ok = true;
    }

    rd->read.pkt_addr = (uint64_t)(uintptr_t)s_rx_bufs[idx];
    rd->read.hdr_addr = 0;
    __asm__ volatile("sfence" ::: "memory");

    s_igb.rx_cur = (idx + 1u) % IGB_RX_DESC_N;
    igb_wr(IGB_RDT0, idx);
    return ok;
}

int igb_selftest(void) {
    if (sizeof(igb_rx_desc_t) != 16) return -1;
    if (sizeof(igb_tx_desc_t) != 16) return -2;
    return 0;
}
