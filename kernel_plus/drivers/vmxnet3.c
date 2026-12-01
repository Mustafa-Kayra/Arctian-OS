/* ===================================================================== *
 * vmxnet3.c — VMware VMXNET3 10GbE Paravirtual Ethernet Driver
 * ===================================================================== *
 * PCI ID: 15AD:07B0 (VMware Workstation / ESXi / VirtualBox / QEMU)
 *
 * Full real hardware implementation matching VMware VMXNET3 Rev 1 ABI:
 *   - BAR0 (PT): TXPROD (0x600), RXPROD (0x800), RXPROD2 (0xA00)
 *   - BAR1 (VD): VRRS (0x00), UVRS (0x08), DSAL (0x10), DSAH (0x18),
 *                CMD (0x20), MACL (0x28), MACH (0x30)
 *   - Real DriverShared, TxQueueDesc, RxQueueDesc, TxDesc, TxComp,
 *     RxDesc, RxComp rings with generation-bit tracking & DMA buffers.
 * ===================================================================== */
#include "kernel.h"
#include "pci.h"
#include "net.h"
#include "serial.h"
#include "clock.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

/* ---- BAR0 (PT) & BAR1 (VD) Register Offsets ---- */
#define VMX3_PT_IMR         0x0000u
#define VMX3_PT_TXPROD      0x0600u
#define VMX3_PT_RXPROD      0x0800u
#define VMX3_PT_RXPROD2     0x0A00u

#define VMX3_VD_VRRS        0x0000u
#define VMX3_VD_UVRS        0x0008u
#define VMX3_VD_DSAL        0x0010u
#define VMX3_VD_DSAH        0x0018u
#define VMX3_VD_CMD         0x0020u
#define VMX3_VD_MACL        0x0028u
#define VMX3_VD_MACH        0x0030u
#define VMX3_VD_ICR         0x0038u
#define VMX3_VD_ECR         0x0040u

/* ---- Commands ---- */
#define VMX3_CMD_FIRST_SET      0xCAFE0000u
#define VMX3_CMD_ACTIVATE_DEV   (VMX3_CMD_FIRST_SET + 0u)
#define VMX3_CMD_QUIESCE_DEV    (VMX3_CMD_FIRST_SET + 1u)
#define VMX3_CMD_RESET_DEV      (VMX3_CMD_FIRST_SET + 2u)
#define VMX3_CMD_UPDATE_RX_MODE (VMX3_CMD_FIRST_SET + 3u)
#define VMX3_CMD_UPDATE_MAC_FILT (VMX3_CMD_FIRST_SET + 4u)

#define VMX3_CMD_FIRST_GET      0xF00D0000u
#define VMX3_CMD_GET_QUEUE_ST   (VMX3_CMD_FIRST_GET + 0u)
#define VMX3_CMD_GET_STATS      (VMX3_CMD_FIRST_GET + 1u)
#define VMX3_CMD_GET_LINK       (VMX3_CMD_FIRST_GET + 2u)
#define VMX3_CMD_GET_MAC_LO     (VMX3_CMD_FIRST_GET + 3u)
#define VMX3_CMD_GET_MAC_HI     (VMX3_CMD_FIRST_GET + 4u)

#define VMX3_REV1_MAGIC         0xBABEFEE1u
#define VMX3_RXM_UCAST          0x01u
#define VMX3_RXM_MCAST          0x02u
#define VMX3_RXM_BCAST          0x04u
#define VMX3_RXM_ALL_MULTI      0x08u

#define VMX3_RING_SIZE          32u
#define VMX3_BUF_SIZE           2048u

/* ---- VMXNET3 ABI Structures (exact packed layout) ---- */

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint32_t dword2;   /* len[13:0], gen[14], rsvd[15], dtype[16], ext1[17], msscof[31:18] */
    uint32_t dword3;   /* hlen[9:0], om[11:10], eop[12], cq[13], ext2[14], ti[15], tci[31:16] */
} vmx3_tx_desc_t;

typedef struct __attribute__((packed)) {
    uint32_t dword0;   /* txdIdx[11:0], ext1[31:12] */
    uint32_t dword1;
    uint32_t dword2;
    uint32_t dword3;   /* rsvd[23:0], type[30:24], gen[31] */
} vmx3_tx_comp_t;

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint32_t dword2;   /* len[13:0], btype[14], dtype[15], rsvd[30:16], gen[31] */
    uint32_t dword3;
} vmx3_rx_desc_t;

typedef struct __attribute__((packed)) {
    uint32_t dword0;   /* rxdIdx[11:0], ext1[13:12], eop[14], sop[15], qid[25:16], rssType[29:26], cnc[30], ext2[31] */
    uint32_t rss_hash;
    uint32_t dword2;   /* len[13:0], error[14], vlan[15], tci[31:16] */
    uint32_t dword3;   /* csum[15:0], tuc[16], udp[17], tcp[18], ipc[19], v6[20], v4[21], frg[22], fcs[23], type[30:24], gen[31] */
} vmx3_rx_comp_t;

typedef struct __attribute__((packed)) {
    uint32_t stopped;
    uint32_t error;
    uint64_t reserved;
} vmx3_q_status_t;

typedef struct __attribute__((packed)) {
    uint32_t tx_num_deferred;
    uint32_t tx_threshold;
    uint64_t reserved;
} vmx3_txq_ctrl_t;

typedef struct __attribute__((packed)) {
    uint64_t tx_ring_base_pa;
    uint64_t data_ring_base_pa;
    uint64_t comp_ring_base_pa;
    uint64_t dd_pa;
    uint64_t reserved;
    uint32_t tx_ring_size;
    uint32_t data_ring_size;
    uint32_t comp_ring_size;
    uint32_t dd_len;
    uint8_t  intr_idx;
    uint8_t  pad[7];
} vmx3_txq_conf_t;

typedef struct __attribute__((packed)) {
    uint64_t tso_pkts;
    uint64_t tso_bytes;
    uint64_t ucast_pkts;
    uint64_t ucast_bytes;
    uint64_t mcast_pkts;
    uint64_t mcast_bytes;
    uint64_t bcast_pkts;
    uint64_t bcast_bytes;
    uint64_t pkts_err;
    uint64_t pkts_discard;
} vmx3_tx_stats_t;

typedef struct __attribute__((packed)) {
    vmx3_txq_ctrl_t ctrl;
    vmx3_txq_conf_t conf;
    vmx3_q_status_t status;
    vmx3_tx_stats_t stats;
    uint8_t         pad[80];
} vmx3_txq_desc_t;     /* 256 bytes */

typedef struct __attribute__((packed)) {
    uint8_t  update_rx_prod;
    uint8_t  pad[7];
    uint64_t reserved;
} vmx3_rxq_ctrl_t;

typedef struct __attribute__((packed)) {
    uint64_t rx_ring_base_pa[2];
    uint64_t comp_ring_base_pa;
    uint64_t dd_pa;
    uint64_t reserved;
    uint32_t rx_ring_size[2];
    uint32_t comp_ring_size;
    uint32_t dd_len;
    uint8_t  intr_idx;
    uint8_t  pad[7];
} vmx3_rxq_conf_t;

typedef struct __attribute__((packed)) {
    uint64_t lro_pkts;
    uint64_t lro_bytes;
    uint64_t ucast_pkts;
    uint64_t ucast_bytes;
    uint64_t mcast_pkts;
    uint64_t mcast_bytes;
    uint64_t bcast_pkts;
    uint64_t bcast_bytes;
    uint64_t pkts_out_of_buf;
    uint64_t pkts_err;
} vmx3_rx_stats_t;

typedef struct __attribute__((packed)) {
    vmx3_rxq_ctrl_t ctrl;
    vmx3_rxq_conf_t conf;
    vmx3_q_status_t status;
    vmx3_rx_stats_t stats;
    uint8_t         pad[80];
} vmx3_rxq_desc_t;     /* 256 bytes */

typedef struct __attribute__((packed)) {
    uint32_t driver_info_version;
    uint32_t gos_bits_type;
    uint32_t vmxnet3_rev_spt;
    uint32_t upt_ver_spt;
    uint64_t upt_features;
    uint64_t dd_pa;
    uint64_t queue_desc_pa;
    uint32_t dd_len;
    uint32_t queue_desc_len;
    uint32_t mtu;
    uint16_t max_num_rx_sg;
    uint8_t  num_tx_queues;
    uint8_t  num_rx_queues;
    uint32_t reserved[4];
} vmx3_misc_conf_t;

typedef struct __attribute__((packed)) {
    uint8_t  auto_mask;
    uint8_t  num_intrs;
    uint8_t  event_intr_idx;
    uint8_t  mod_levels[25];
    uint32_t ictrl;
    uint32_t reserved[2];
} vmx3_intr_conf_t;

typedef struct __attribute__((packed)) {
    uint32_t rx_mode;
    uint16_t mf_table_len;
    uint16_t pad;
    uint64_t mf_table_pa;
    uint32_t vf_table[128];
} vmx3_rx_filter_conf_t;

typedef struct __attribute__((packed)) {
    uint32_t version;
    uint32_t len;
    uint64_t pa;
} vmx3_var_len_conf_t;

typedef struct __attribute__((packed)) {
    uint32_t              magic;
    uint32_t              pad1;
    vmx3_misc_conf_t      misc;
    vmx3_intr_conf_t      intr;
    vmx3_rx_filter_conf_t rx_filter;
    vmx3_var_len_conf_t   rss;
    vmx3_var_len_conf_t   pm;
    vmx3_var_len_conf_t   plugin;
    uint32_t              ecr;
    uint32_t              pad2;
    uint64_t              reserved[2];
} vmx3_driver_shared_t;

typedef struct __attribute__((packed)) {
    vmx3_txq_desc_t txq;
    vmx3_rxq_desc_t rxq;
} vmx3_queue_descs_t;

/* ---- Static DMA-Aligned Driver State ---- */
static vmx3_driver_shared_t s_ds      __attribute__((aligned(512)));
static vmx3_queue_descs_t   s_qdescs  __attribute__((aligned(512)));
static vmx3_tx_desc_t       s_tx_ring[VMX3_RING_SIZE] __attribute__((aligned(512)));
static uint8_t              s_tx_data[VMX3_RING_SIZE][128] __attribute__((aligned(512)));
static vmx3_tx_comp_t       s_tx_comp[VMX3_RING_SIZE] __attribute__((aligned(512)));
static vmx3_rx_desc_t       s_rx_ring0[VMX3_RING_SIZE] __attribute__((aligned(512)));
static vmx3_rx_desc_t       s_rx_ring1[VMX3_RING_SIZE] __attribute__((aligned(512)));
static vmx3_rx_comp_t       s_rx_comp[VMX3_RING_SIZE] __attribute__((aligned(512)));
static uint8_t              s_tx_bufs[VMX3_RING_SIZE][VMX3_BUF_SIZE] __attribute__((aligned(64)));
static uint8_t              s_rx_bufs[VMX3_RING_SIZE][VMX3_BUF_SIZE] __attribute__((aligned(64)));
static uint8_t              s_rx_bufs1[VMX3_RING_SIZE][VMX3_BUF_SIZE] __attribute__((aligned(64)));

typedef struct {
    bool     ready;
    uint64_t pt_base;   /* BAR0 */
    uint64_t vd_base;   /* BAR1 */
    uint32_t tx_prod;
    uint32_t tx_gen;
    uint32_t tx_comp_idx;
    uint32_t tx_comp_gen;
    uint32_t tx_cons;
    uint32_t tx_inflight;
    uint32_t rx_comp_idx;
    uint32_t rx_comp_gen;
    uint32_t rx_fill_idx;
    uint32_t rx_fill_gen;
    uint8_t  mac[6];
} vmx3_state_t;

static vmx3_state_t s_v3;

static inline uint32_t v3_pt_rd(uint32_t off) { return *(volatile uint32_t *)(uintptr_t)(s_v3.pt_base + off); }
static inline void     v3_pt_wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(uintptr_t)(s_v3.pt_base + off) = v; }
static inline uint32_t v3_vd_rd(uint32_t off) { return *(volatile uint32_t *)(uintptr_t)(s_v3.vd_base + off); }
static inline void     v3_vd_wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(uintptr_t)(s_v3.vd_base + off) = v; }

static uint32_t v3_cmd(uint32_t cmd) {
    v3_vd_wr(VMX3_VD_CMD, cmd);
    return v3_vd_rd(VMX3_VD_CMD);
}

bool vmxnet3_link_up(void) {
    if (!s_v3.ready) return false;
    uint32_t st = v3_cmd(VMX3_CMD_GET_LINK);
    return (st & 1u) != 0;
}

void vmxnet3_init(net_controller_t *nc) {
    if (!nc) return;
    memset(&s_v3, 0, sizeof(s_v3));

    if (nc->bar[0].address == 0 || nc->bar[0].is_io ||
        nc->bar[1].address == 0 || nc->bar[1].is_io) {
        serial_puts("[vmxnet3] gecersiz BAR0/BAR1\n");
        return;
    }

    pci_enable_bus_mastering(nc->dev.bus, nc->dev.slot, nc->dev.func);
    s_v3.pt_base = nc->bar[0].address;
    s_v3.vd_base = nc->bar[1].address;

    /* 1. Version negotiation (Rev 1, UPT Rev 1) */
    uint32_t ver = v3_vd_rd(VMX3_VD_VRRS);
    if ((ver & 1u) == 0) {
        serial_printf("[vmxnet3] desteklenmeyen VRRS=0x%X\n", ver);
        return;
    }
    v3_vd_wr(VMX3_VD_VRRS, 1u);

    uint32_t uver = v3_vd_rd(VMX3_VD_UVRS);
    if ((uver & 1u) == 0) {
        serial_printf("[vmxnet3] desteklenmeyen UVRS=0x%X\n", uver);
        return;
    }
    v3_vd_wr(VMX3_VD_UVRS, 1u);

    /* 2. Reset device */
    v3_cmd(VMX3_CMD_RESET_DEV);
    clock_sleep_ms(5);

    /* 3. Read MAC address */
    uint32_t mac_lo = v3_cmd(VMX3_CMD_GET_MAC_LO);
    uint32_t mac_hi = v3_cmd(VMX3_CMD_GET_MAC_HI);
    s_v3.mac[0] = (uint8_t)(mac_lo & 0xFFu);
    s_v3.mac[1] = (uint8_t)((mac_lo >> 8) & 0xFFu);
    s_v3.mac[2] = (uint8_t)((mac_lo >> 16) & 0xFFu);
    s_v3.mac[3] = (uint8_t)((mac_lo >> 24) & 0xFFu);
    s_v3.mac[4] = (uint8_t)(mac_hi & 0xFFu);
    s_v3.mac[5] = (uint8_t)((mac_hi >> 8) & 0xFFu);
    v3_vd_wr(VMX3_VD_MACL, mac_lo);
    v3_vd_wr(VMX3_VD_MACH, mac_hi & 0xFFFFu);

    /* 4. Zero & initialize TX/RX rings */
    memset(&s_ds, 0, sizeof(s_ds));
    memset(&s_qdescs, 0, sizeof(s_qdescs));
    memset(s_tx_ring, 0, sizeof(s_tx_ring));
    memset(s_tx_comp, 0, sizeof(s_tx_comp));
    memset(s_rx_ring0, 0, sizeof(s_rx_ring0));
    memset(s_rx_ring1, 0, sizeof(s_rx_ring1));
    memset(s_rx_comp, 0, sizeof(s_rx_comp));

    s_v3.tx_prod     = 0;
    s_v3.tx_gen      = 1u;
    s_v3.tx_comp_idx = 0;
    s_v3.tx_comp_gen = 1u;
    s_v3.tx_cons     = 0;
    s_v3.tx_inflight = 0;
    s_v3.rx_comp_idx = 0;
    s_v3.rx_comp_gen = 1u;
    s_v3.rx_fill_idx = 0;
    s_v3.rx_fill_gen = 1u;

    for (uint32_t i = 0; i < VMX3_RING_SIZE; i++) {
        uint32_t gen = (i < VMX3_RING_SIZE - 1u) ? 1u : 0u;
        s_rx_ring0[i].addr   = (uint64_t)(uintptr_t)s_rx_bufs[i];
        s_rx_ring0[i].dword2 = (VMX3_BUF_SIZE & 0x3FFFu) | (gen << 31); /* btype=0(head) */
        s_rx_ring0[i].dword3 = 0;

        s_rx_ring1[i].addr   = (uint64_t)(uintptr_t)s_rx_bufs1[i];
        s_rx_ring1[i].dword2 = (VMX3_BUF_SIZE & 0x3FFFu) | (1u << 14) | (gen << 31); /* btype=1(body) */
        s_rx_ring1[i].dword3 = 0;
    }

    /* 5. Configure queue descriptors */
    memset(s_tx_data, 0, sizeof(s_tx_data));
    s_qdescs.txq.conf.tx_ring_base_pa   = (uint64_t)(uintptr_t)s_tx_ring;
    s_qdescs.txq.conf.data_ring_base_pa = (uint64_t)(uintptr_t)s_tx_data;
    s_qdescs.txq.conf.comp_ring_base_pa = (uint64_t)(uintptr_t)s_tx_comp;
    s_qdescs.txq.conf.tx_ring_size      = VMX3_RING_SIZE;
    s_qdescs.txq.conf.data_ring_size    = VMX3_RING_SIZE;
    s_qdescs.txq.conf.comp_ring_size    = VMX3_RING_SIZE;
    s_qdescs.txq.conf.intr_idx          = 0;

    s_qdescs.rxq.ctrl.update_rx_prod     = 1;
    s_qdescs.rxq.conf.rx_ring_base_pa[0] = (uint64_t)(uintptr_t)s_rx_ring0;
    s_qdescs.rxq.conf.rx_ring_base_pa[1] = (uint64_t)(uintptr_t)s_rx_ring1;
    s_qdescs.rxq.conf.comp_ring_base_pa  = (uint64_t)(uintptr_t)s_rx_comp;
    s_qdescs.rxq.conf.rx_ring_size[0]    = VMX3_RING_SIZE;
    s_qdescs.rxq.conf.rx_ring_size[1]    = VMX3_RING_SIZE;
    s_qdescs.rxq.conf.comp_ring_size     = VMX3_RING_SIZE;
    s_qdescs.rxq.conf.intr_idx           = 0;

    /* 6. Configure DriverShared */
    s_ds.magic = VMX3_REV1_MAGIC;
    s_ds.misc.driver_info_version = 0x00010000u;
    s_ds.misc.gos_bits_type       = (2u << 0) | (1u << 2); /* 64-bit Linux-like */
    s_ds.misc.vmxnet3_rev_spt     = 1u;
    s_ds.misc.upt_ver_spt         = 1u;
    s_ds.misc.queue_desc_pa       = (uint64_t)(uintptr_t)&s_qdescs;
    s_ds.misc.queue_desc_len      = (uint32_t)sizeof(s_qdescs);
    s_ds.misc.mtu                 = 1500u;
    s_ds.misc.max_num_rx_sg       = 0u;
    s_ds.misc.num_tx_queues       = 1u;
    s_ds.misc.num_rx_queues       = 1u;

    s_ds.intr.auto_mask      = 0;
    s_ds.intr.num_intrs      = 1u;
    s_ds.intr.event_intr_idx = 0;
    s_ds.intr.ictrl          = 1u; /* disable all interrupts (polling mode) */

    s_ds.rx_filter.rx_mode = VMX3_RXM_UCAST | VMX3_RXM_BCAST | VMX3_RXM_ALL_MULTI | 0x10u;

    /* 7. Pass DriverShared PA to device & activate */
    uint64_t dspa = (uint64_t)(uintptr_t)&s_ds;
    __asm__ volatile("mfence" ::: "memory");
    v3_vd_wr(VMX3_VD_DSAL, (uint32_t)(dspa & 0xFFFFFFFFull));
    v3_vd_wr(VMX3_VD_DSAH, (uint32_t)(dspa >> 32));

    uint32_t act = v3_cmd(VMX3_CMD_ACTIVATE_DEV);
    if (act != 0) {
        serial_printf("[vmxnet3] ACTIVATE_DEV basarisiz rc=0x%X\n", act);
        return;
    }

    /* 8. Update RX filter & arm RX ring 0 + ring 1 producers */
    v3_vd_wr(VMX3_VD_CMD, VMX3_CMD_UPDATE_RX_MODE);
    s_v3.rx_fill_idx = VMX3_RING_SIZE - 1u;
    v3_pt_wr(VMX3_PT_RXPROD, s_v3.rx_fill_idx);
    v3_pt_wr(VMX3_PT_RXPROD2, s_v3.rx_fill_idx);
    (void)v3_pt_rd(VMX3_PT_IMR);

    memcpy(net_if.mac, s_v3.mac, 6);
    net_if.valid = true;
    s_v3.ready = true;
    nc->initialized = true;

    serial_printf("[vmxnet3] hazir mac=%02X:%02X:%02X:%02X:%02X:%02X link=%d\n",
                  s_v3.mac[0], s_v3.mac[1], s_v3.mac[2],
                  s_v3.mac[3], s_v3.mac[4], s_v3.mac[5],
                  vmxnet3_link_up() ? 1 : 0);
}

bool vmxnet3_send_packet(void *ctx, const uint8_t *data, uint16_t length) {
    (void)ctx;
    if (!s_v3.ready || !data || length == 0 || length > VMX3_BUF_SIZE) return false;

    /* Drain completed TX entries before enqueueing to avoid overwriting in-flight DMA buffers */
    __asm__ volatile("lfence" ::: "memory");
    for (uint32_t drained = 0; drained < VMX3_RING_SIZE; drained++) {
        uint32_t d3 = s_tx_comp[s_v3.tx_comp_idx].dword3;
        if (((d3 >> 31) & 1u) != (s_v3.tx_comp_gen & 1u))
            break;
        uint32_t txd_idx = s_tx_comp[s_v3.tx_comp_idx].dword0 & 0xFFFu;
        if (txd_idx < VMX3_RING_SIZE) {
            uint32_t new_cons = (txd_idx + 1u) % VMX3_RING_SIZE;
            uint32_t freed = (new_cons + VMX3_RING_SIZE - s_v3.tx_cons) % VMX3_RING_SIZE;
            if (freed == 0 && s_v3.tx_inflight > 0) freed = 1u;
            if (freed > s_v3.tx_inflight) s_v3.tx_inflight = 0;
            else s_v3.tx_inflight -= freed;
            s_v3.tx_cons = new_cons;
        } else if (s_v3.tx_inflight > 0) {
            s_v3.tx_inflight--;
        }
        s_v3.tx_comp_idx++;
        if (s_v3.tx_comp_idx >= VMX3_RING_SIZE) {
            s_v3.tx_comp_idx = 0;
            s_v3.tx_comp_gen ^= 1u;
        }
        __asm__ volatile("lfence" ::: "memory");
    }

    if (s_v3.tx_inflight >= VMX3_RING_SIZE - 1u)
        return false;

    uint32_t idx = s_v3.tx_prod;
    memcpy(s_tx_bufs[idx], data, length);

    s_tx_ring[idx].addr   = (uint64_t)(uintptr_t)s_tx_bufs[idx];
    s_tx_ring[idx].dword3 = (1u << 12) | (1u << 13); /* EOP | CQ */
    __asm__ volatile("sfence" ::: "memory");
    s_tx_ring[idx].dword2 = ((uint32_t)length & 0x3FFFu) | ((s_v3.tx_gen & 1u) << 14);
    __asm__ volatile("sfence" ::: "memory");

    idx++;
    if (idx >= VMX3_RING_SIZE) {
        idx = 0;
        s_v3.tx_gen ^= 1u;
    }
    s_v3.tx_prod = idx;
    s_v3.tx_inflight++;
    v3_pt_wr(VMX3_PT_TXPROD, idx);
    return true;
}

bool vmxnet3_has_packet(void *ctx) {
    (void)ctx;
    if (!s_v3.ready) return false;
    __asm__ volatile("lfence" ::: "memory");
    uint32_t d3 = s_rx_comp[s_v3.rx_comp_idx].dword3;
    return ((d3 >> 31) & 1u) == (s_v3.rx_comp_gen & 1u);
}

bool vmxnet3_receive_packet(void *ctx, uint8_t *buf, uint16_t *length) {
    (void)ctx;
    if (!s_v3.ready || !buf || !length) return false;

    __asm__ volatile("lfence" ::: "memory");
    vmx3_rx_comp_t *rc = &s_rx_comp[s_v3.rx_comp_idx];
    if (((rc->dword3 >> 31) & 1u) != (s_v3.rx_comp_gen & 1u))
        return false;

    uint32_t rxd_idx = rc->dword0 & 0xFFFu;
    uint32_t pkt_len = rc->dword2 & 0x3FFFu;
    bool err = ((rc->dword2 >> 14) & 1u) != 0;

    bool copied = false;
    if (!err && rxd_idx < VMX3_RING_SIZE && pkt_len > 0 && pkt_len <= *length && pkt_len <= VMX3_BUF_SIZE) {
        memcpy(buf, s_rx_bufs[rxd_idx], pkt_len);
        *length = (uint16_t)pkt_len;
        copied = true;
    }

    /* Advance completion ring */
    s_v3.rx_comp_idx++;
    if (s_v3.rx_comp_idx >= VMX3_RING_SIZE) {
        s_v3.rx_comp_idx = 0;
        s_v3.rx_comp_gen ^= 1u;
    }

    /* Refill RX ring 0 at fill producer index */
    uint32_t fi = s_v3.rx_fill_idx;
    s_rx_ring0[fi].addr   = (uint64_t)(uintptr_t)s_rx_bufs[fi];
    s_rx_ring0[fi].dword3 = 0;
    __asm__ volatile("sfence" ::: "memory");
    s_rx_ring0[fi].dword2 = (VMX3_BUF_SIZE & 0x3FFFu) | ((s_v3.rx_fill_gen & 1u) << 31);
    __asm__ volatile("sfence" ::: "memory");
    fi++;
    if (fi >= VMX3_RING_SIZE) {
        fi = 0;
        s_v3.rx_fill_gen ^= 1u;
    }
    s_v3.rx_fill_idx = fi;
    v3_pt_wr(VMX3_PT_RXPROD, fi);

    return copied;
}

int vmxnet3_selftest(void) {
    if (sizeof(vmx3_tx_desc_t) != 16) return -1;
    if (sizeof(vmx3_tx_comp_t) != 16) return -2;
    if (sizeof(vmx3_rx_desc_t) != 16) return -3;
    if (sizeof(vmx3_rx_comp_t) != 16) return -4;
    if (sizeof(vmx3_txq_desc_t) != 256) return -5;
    if (sizeof(vmx3_rxq_desc_t) != 256) return -6;
    return 0;
}
