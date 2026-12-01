#include "kernel.h"
#include "usb.h"
#include "usb_net.h"
#include "net.h"
#include "ipv4.h"
#include "clock.h"
#include "serial.h"
#include <string.h>

extern bool net_register_usb(void *ctx,
                             bool (*send)(void *, const uint8_t *, uint16_t),
                             bool (*has)(void *),
                             bool (*recv)(void *, uint8_t *, uint16_t *),
                             const uint8_t mac[6]);
extern bool net_is_ready(void);

#define USB_CLASS_COMM         0x02
#define USB_SUBCLASS_ACM       0x02
#define USB_SUBCLASS_ECM       0x06
#define USB_CLASS_CDC_DATA     0x0A
#define USB_CLASS_WIRELESS     0xE0
#define USB_CLASS_MISC         0xEF

#define USB_DESC_CS_INTERFACE  0x24
#define CDC_SUBTYPE_UNION      0x06
#define CDC_SUBTYPE_ETHERNET   0x0F

#define CDC_SEND_ENCAP_CMD     0x00
#define CDC_GET_ENCAP_RESP     0x01
#define CDC_SET_ETH_PKT_FILTER 0x43

/* RNDIS sabitleri */
#define RNDIS_MSG_PACKET       0x00000001u
#define RNDIS_MSG_INIT         0x00000002u
#define RNDIS_MSG_INIT_C       0x80000002u
#define RNDIS_MSG_QUERY        0x00000004u
#define RNDIS_MSG_QUERY_C      0x80000004u
#define RNDIS_MSG_SET          0x00000005u
#define RNDIS_MSG_SET_C        0x80000005u
#define RNDIS_OID_CURRENT_ADDR 0x01010102u
#define RNDIS_OID_PKT_FILTER   0x0001010Eu
#define RNDIS_HDR_LEN          44u

#define USB_NET_RXQ_LEN        8

typedef struct {
    bool          active;
    bool          is_rndis;
    usb_device_t *dev;
    int           dev_idx;
    uint8_t       comm_iface;
    uint8_t       data_iface;
    uint8_t       data_alt;
    int           ep_in;
    int           ep_out;
    uint8_t       mac[6];
    uint32_t      rndis_req_id;
    uint16_t      rx_head;
    uint16_t      rx_tail;
    uint16_t      rx_count;
    uint8_t       rx_q[USB_NET_RXQ_LEN][NET_PKT_MAX];
    uint16_t      rx_len[USB_NET_RXQ_LEN];
} usb_net_dev_t;

static usb_net_dev_t s_unet;
static uint8_t s_usb_tx_buf[2048] __attribute__((aligned(64)));
static uint8_t s_usb_rx_buf[2048] __attribute__((aligned(64)));

static inline uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int hex_nibble(uint16_t ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static bool usb_net_read_mac_string(usb_device_t *dev, uint8_t str_idx, uint8_t mac[6]) {
    if (!dev || str_idx == 0) return false;
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    usb_setup_packet_t setup;
    setup.bmRequestType = (USB_DIR_IN << 7) | (USB_REQTYPE_STANDARD << 5) | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (uint16_t)((USB_DESC_STRING << 8) | str_idx);
    setup.wIndex = 0x0409;
    setup.wLength = sizeof(buf);
    if (usb_control_transfer(dev, &setup, buf, USB_DIR_IN) != 0) return false;
    if (buf[0] < 26 || buf[1] != USB_DESC_STRING) return false;
    for (int i = 0; i < 6; i++) {
        uint16_t c0 = (uint16_t)(buf[2 + i * 4] | (buf[3 + i * 4] << 8));
        uint16_t c1 = (uint16_t)(buf[4 + i * 4] | (buf[5 + i * 4] << 8));
        int hi = hex_nibble(c0), lo = hex_nibble(c1);
        if (hi < 0 || lo < 0) return false;
        mac[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static void usb_net_fallback_mac(usb_device_t *dev, int dev_idx, uint8_t mac[6]) {
    mac[0] = 0x02;
    mac[1] = 0x55;
    mac[2] = (uint8_t)(dev->vendor_id >> 8);
    mac[3] = (uint8_t)(dev->vendor_id & 0xFFu);
    mac[4] = (uint8_t)(dev->product_id & 0xFFu);
    mac[5] = (uint8_t)(0x10 + (dev_idx & 0x7F));
}

static int rndis_send_cmd(usb_net_dev_t *u, const uint8_t *cmd, uint16_t len) {
    usb_setup_packet_t setup;
    setup.bmRequestType = (USB_DIR_OUT << 7) | (USB_REQTYPE_CLASS << 5) | USB_RECIP_INTERFACE;
    setup.bRequest = CDC_SEND_ENCAP_CMD;
    setup.wValue = 0;
    setup.wIndex = u->comm_iface;
    setup.wLength = len;
    return usb_control_transfer(u->dev, &setup, (uint8_t *)cmd, USB_DIR_OUT);
}

static int rndis_recv_resp(usb_net_dev_t *u, uint8_t *resp, uint16_t max_len) {
    usb_setup_packet_t setup;
    setup.bmRequestType = (USB_DIR_IN << 7) | (USB_REQTYPE_CLASS << 5) | USB_RECIP_INTERFACE;
    setup.bRequest = CDC_GET_ENCAP_RESP;
    setup.wValue = 0;
    setup.wIndex = u->comm_iface;
    setup.wLength = max_len;
    for (int t = 0; t < 20; t++) {
        memset(resp, 0, max_len);
        if (usb_control_transfer(u->dev, &setup, resp, USB_DIR_IN) == 0 &&
            rd32le(resp) != 0u) {
            return 0;
        }
        clock_sleep_ms(10);
    }
    return -1;
}

static bool rndis_init_device(usb_net_dev_t *u, int dev_idx) {
    uint8_t msg[64];
    uint8_t resp[128];

    /* 1. RNDIS_INITIALIZE_MSG */
    memset(msg, 0, sizeof(msg));
    wr32le(msg + 0, RNDIS_MSG_INIT);
    wr32le(msg + 4, 24u);
    wr32le(msg + 8, ++u->rndis_req_id);
    wr32le(msg + 12, 1u);     /* MajorVersion */
    wr32le(msg + 16, 0u);     /* MinorVersion */
    wr32le(msg + 20, 4096u);  /* MaxTransferSize */
    if (rndis_send_cmd(u, msg, 24u) != 0 ||
        rndis_recv_resp(u, resp, sizeof(resp)) != 0 ||
        rd32le(resp) != RNDIS_MSG_INIT_C ||
        rd32le(resp + 12) != 0u) {
        serial_printf("[usb_net] RNDIS INITIALIZE fail\n");
        return false;
    }

    /* 2. Query OID_802_3_CURRENT_ADDRESS for MAC */
    memset(msg, 0, sizeof(msg));
    wr32le(msg + 0, RNDIS_MSG_QUERY);
    wr32le(msg + 4, 28u);
    wr32le(msg + 8, ++u->rndis_req_id);
    wr32le(msg + 12, RNDIS_OID_CURRENT_ADDR);
    wr32le(msg + 16, 0u);
    wr32le(msg + 20, 20u);
    if (rndis_send_cmd(u, msg, 28u) == 0 &&
        rndis_recv_resp(u, resp, sizeof(resp)) == 0 &&
        rd32le(resp) == RNDIS_MSG_QUERY_C &&
        rd32le(resp + 12) == 0u &&
        rd32le(resp + 16) >= 6u) {
        uint32_t off = rd32le(resp + 20);
        if (8u + off + 6u <= sizeof(resp)) {
            memcpy(u->mac, resp + 8u + off, 6);
        } else {
            usb_net_fallback_mac(u->dev, dev_idx, u->mac);
        }
    } else {
        usb_net_fallback_mac(u->dev, dev_idx, u->mac);
    }

    /* 3. Set OID_GEN_CURRENT_PACKET_FILTER = DIRECTED | MULTICAST | ALL_MULTICAST | BROADCAST */
    memset(msg, 0, sizeof(msg));
    wr32le(msg + 0, RNDIS_MSG_SET);
    wr32le(msg + 4, 32u);
    wr32le(msg + 8, ++u->rndis_req_id);
    wr32le(msg + 12, RNDIS_OID_PKT_FILTER);
    wr32le(msg + 16, 4u);
    wr32le(msg + 20, 20u);
    wr32le(msg + 28, 0x0000000Fu);
    if (rndis_send_cmd(u, msg, 32u) == 0) {
        rndis_recv_resp(u, resp, sizeof(resp));
    }
    return true;
}

static bool cdc_ecm_init_device(usb_net_dev_t *u, uint8_t mac_str_idx, int dev_idx) {
    usb_setup_packet_t setup;
    if (u->data_alt != 0) {
        setup.bmRequestType = (USB_DIR_OUT << 7) | (USB_REQTYPE_STANDARD << 5) | USB_RECIP_INTERFACE;
        setup.bRequest = USB_REQ_SET_INTERFACE;
        setup.wValue = u->data_alt;
        setup.wIndex = u->data_iface;
        setup.wLength = 0;
        usb_control_transfer(u->dev, &setup, 0, USB_DIR_OUT);
    }

    /* SET_ETHERNET_PACKET_FILTER: Directed + Broadcast + All Multicast (0x000E) */
    setup.bmRequestType = (USB_DIR_OUT << 7) | (USB_REQTYPE_CLASS << 5) | USB_RECIP_INTERFACE;
    setup.bRequest = CDC_SET_ETH_PKT_FILTER;
    setup.wValue = 0x000Eu;
    setup.wIndex = u->comm_iface;
    setup.wLength = 0;
    usb_control_transfer(u->dev, &setup, 0, USB_DIR_OUT);

    if (!usb_net_read_mac_string(u->dev, mac_str_idx, u->mac)) {
        usb_net_fallback_mac(u->dev, dev_idx, u->mac);
    }
    return true;
}

static void usb_net_rx_push(usb_net_dev_t *u, const uint8_t *eth, uint16_t len) {
    if (!u || !eth || len < 14 || len > NET_PKT_MAX) return;
    if (u->rx_count >= USB_NET_RXQ_LEN) return;
    memcpy(u->rx_q[u->rx_tail], eth, len);
    u->rx_len[u->rx_tail] = len;
    u->rx_tail = (uint16_t)((u->rx_tail + 1u) % USB_NET_RXQ_LEN);
    u->rx_count++;
}

void usb_net_probe_device(int dev_idx) {
    if (dev_idx < 0 || dev_idx >= usb_device_count) return;
    usb_device_t *dev = &usb_devices[dev_idx];
    if (dev->state != USB_DEVSTATE_CONFIGURED) return;
    if (dev->class_code == USB_CLASS_HID || dev->class_code == 0x08 /* MSD */) return;

    /* Tam yapilandirma tanimlayicisini oku (tum arayuzler + alt ayarlar) */
    uint8_t cfg9[9];
    memset(cfg9, 0, sizeof(cfg9));
    usb_setup_packet_t setup;
    setup.bmRequestType = (USB_DIR_IN << 7) | (USB_REQTYPE_STANDARD << 5) | USB_RECIP_DEVICE;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (USB_DESC_CONFIG << 8);
    setup.wIndex = 0;
    setup.wLength = 9;
    if (usb_control_transfer(dev, &setup, cfg9, USB_DIR_IN) != 0) return;

    uint16_t total_len = (uint16_t)(cfg9[2] | (cfg9[3] << 8));
    if (total_len < 9) total_len = 9;
    if (total_len > 512) total_len = 512;

    uint8_t cfg[512];
    memset(cfg, 0, sizeof(cfg));
    setup.wLength = total_len;
    if (usb_control_transfer(dev, &setup, cfg, USB_DIR_IN) != 0) return;

    bool found_ecm = false;
    bool found_rndis = false;
    uint8_t comm_iface = 0;
    uint8_t slave_iface = 0xFF;
    uint8_t mac_str_idx = 0;

    uint8_t data_iface = 0;
    uint8_t data_alt = 0;
    int ep_in = -1, ep_out = -1;

    int cur_iface = -1;
    int cur_alt = 0;
    uint8_t cur_cls = 0;
    int cand_in = -1, cand_out = -1;

    uint8_t *p = cfg + 9;
    uint8_t *end = cfg + total_len;
    while (p + 2 <= end) {
        uint8_t dlen = p[0];
        uint8_t dtype = p[1];
        if (dlen < 2 || p + dlen > end) break;

        if (dtype == USB_DESC_INTERFACE && dlen >= 9) {
            if (cur_cls == USB_CLASS_CDC_DATA && cand_in >= 0 && cand_out >= 0 &&
                (ep_in < 0 || cur_iface == (int)slave_iface)) {
                data_iface = (uint8_t)cur_iface;
                data_alt   = (uint8_t)cur_alt;
                ep_in      = cand_in;
                ep_out     = cand_out;
            }
            cur_iface = p[2];
            cur_alt   = p[3];
            cur_cls   = p[5];
            uint8_t sub = p[6];
            uint8_t pro = p[7];
            cand_in = -1;
            cand_out = -1;

            if (cur_cls == USB_CLASS_COMM && sub == USB_SUBCLASS_ECM) {
                found_ecm = true;
                comm_iface = (uint8_t)cur_iface;
            } else if ((cur_cls == USB_CLASS_WIRELESS && sub == 0x01 && pro == 0x03) ||
                       (cur_cls == USB_CLASS_COMM && sub == USB_SUBCLASS_ACM && pro == 0xFF) ||
                       (cur_cls == USB_CLASS_MISC && sub == 0x04 && pro == 0x01)) {
                found_rndis = true;
                comm_iface = (uint8_t)cur_iface;
            }
        } else if (dtype == USB_DESC_CS_INTERFACE && dlen >= 4 &&
                   (cur_cls == USB_CLASS_COMM || cur_cls == USB_CLASS_WIRELESS || cur_cls == USB_CLASS_MISC)) {
            if (p[2] == CDC_SUBTYPE_UNION && dlen >= 5) {
                slave_iface = p[4];
            } else if (p[2] == CDC_SUBTYPE_ETHERNET && dlen >= 4) {
                mac_str_idx = p[3];
            }
        } else if (dtype == USB_DESC_ENDPOINT && dlen >= 7 && cur_cls == USB_CLASS_CDC_DATA) {
            uint8_t ea = p[2];
            uint8_t attr = p[3] & 0x03u;
            if (attr == USB_EP_TYPE_BULK) {
                if (ea & 0x80u) cand_in = ea;
                else cand_out = ea;
            }
        }
        p += dlen;
    }
    if (cur_cls == USB_CLASS_CDC_DATA && cand_in >= 0 && cand_out >= 0 &&
        (ep_in < 0 || cur_iface == (int)slave_iface)) {
        data_iface = (uint8_t)cur_iface;
        data_alt   = (uint8_t)cur_alt;
        ep_in      = cand_in;
        ep_out     = cand_out;
    }

    /* Tek arayuzlu ya da dogrudan device endpoint'li durumlar icin yedek */
    if ((found_ecm || found_rndis) && (ep_in < 0 || ep_out < 0)) {
        for (int e = 0; e < dev->endpoint_count; e++) {
            uint8_t ea = dev->endpoints[e].bEndpointAddress;
            uint8_t attr = dev->endpoints[e].bmAttributes & 0x03u;
            if (attr != USB_EP_TYPE_BULK) continue;
            if (ea & 0x80u) ep_in = ea;
            else ep_out = ea;
        }
    }

    if (!found_ecm && !found_rndis) return;
    if (ep_in < 0 || ep_out < 0) {
        serial_printf("[usb_net] bulk endpoint yok (dev=%d ecm=%d rndis=%d)\n",
                      dev_idx, found_ecm, found_rndis);
        return;
    }

    memset(&s_unet, 0, sizeof(s_unet));
    s_unet.dev        = dev;
    s_unet.dev_idx    = dev_idx;
    s_unet.is_rndis   = found_rndis;
    s_unet.comm_iface = comm_iface;
    s_unet.data_iface = data_iface;
    s_unet.data_alt   = data_alt;
    s_unet.ep_in      = ep_in;
    s_unet.ep_out     = ep_out;

    bool ok = found_rndis
            ? rndis_init_device(&s_unet, dev_idx)
            : cdc_ecm_init_device(&s_unet, mac_str_idx, dev_idx);
    if (!ok) return;

    s_unet.active = true;
    serial_printf("[usb_net] %s hazir dev=%d ep_in=0x%02X ep_out=0x%02X mac=%02X:%02X:%02X:%02X:%02X:%02X\n",
                  s_unet.is_rndis ? "RNDIS" : "CDC-ECM",
                  dev_idx, ep_in, ep_out,
                  s_unet.mac[0], s_unet.mac[1], s_unet.mac[2],
                  s_unet.mac[3], s_unet.mac[4], s_unet.mac[5]);

    bool promoted = net_register_usb(&s_unet, usb_net_send_packet,
                                     usb_net_has_packet, usb_net_receive_packet,
                                     s_unet.mac);
    if (promoted && net_is_ready() && !ipv4_config.configured) {
        ipv4_config_dhcp();
    }
}

void usb_net_scan(void) {
    if (s_unet.active && s_unet.dev && s_unet.dev->state == USB_DEVSTATE_CONFIGURED) {
        net_register_usb(&s_unet, usb_net_send_packet,
                         usb_net_has_packet, usb_net_receive_packet,
                         s_unet.mac);
        return;
    }
    for (int i = 0; i < usb_device_count; i++) {
        usb_net_probe_device(i);
        if (s_unet.active) break;
    }
}

bool usb_net_present(void) {
    return s_unet.active && s_unet.dev && s_unet.dev->state == USB_DEVSTATE_CONFIGURED;
}

bool usb_net_link_up(void) {
    return usb_net_present();
}

const uint8_t *usb_net_mac(void) {
    return usb_net_present() ? s_unet.mac : 0;
}

bool usb_net_send_packet(void *ctx, const uint8_t *data, uint16_t length) {
    usb_net_dev_t *u = (usb_net_dev_t *)ctx;
    if (!u || !u->active || !u->dev || u->dev->state != USB_DEVSTATE_CONFIGURED)
        return false;
    if (!data || length < 14 || length > 1514) return false;

    if (u->is_rndis) {
        uint32_t total = RNDIS_HDR_LEN + length;
        if (total > sizeof(s_usb_tx_buf)) return false;
        memset(s_usb_tx_buf, 0, RNDIS_HDR_LEN);
        wr32le(s_usb_tx_buf + 0, RNDIS_MSG_PACKET);
        wr32le(s_usb_tx_buf + 4, total);
        wr32le(s_usb_tx_buf + 8, 36u);     /* DataOffset (from byte 8) */
        wr32le(s_usb_tx_buf + 12, length); /* DataLength */
        memcpy(s_usb_tx_buf + RNDIS_HDR_LEN, data, length);
        return usb_bulk_transfer(u->dev, u->ep_out, s_usb_tx_buf, (int)total, USB_DIR_OUT) == 0;
    }

    memcpy(s_usb_tx_buf, data, length);
    return usb_bulk_transfer(u->dev, u->ep_out, s_usb_tx_buf, (int)length, USB_DIR_OUT) == 0;
}

bool usb_net_has_packet(void *ctx) {
    usb_net_dev_t *u = (usb_net_dev_t *)ctx;
    if (!u || !u->active || !u->dev || u->dev->state != USB_DEVSTATE_CONFIGURED)
        return false;
    return u->rx_count > 0;
}

static uint16_t ecm_guess_eth_len(const uint8_t *eth, uint16_t max_len) {
    if (max_len < 14) return 0;
    uint16_t et = (uint16_t)(((uint16_t)eth[12] << 8) | eth[13]);
    if (et == ETHER_TYPE_IPV4 && max_len >= 34) {
        uint16_t iplen = (uint16_t)(((uint16_t)eth[16] << 8) | eth[17]);
        uint16_t tot = (uint16_t)(14u + iplen);
        if (iplen >= 20 && tot <= max_len) return tot;
    } else if (et == ETHER_TYPE_ARP && max_len >= 42) {
        return 42u;
    } else if (et == ETHER_TYPE_IPV6 && max_len >= 54) {
        uint16_t p6 = (uint16_t)(((uint16_t)eth[18] << 8) | eth[19]);
        uint32_t tot = 14u + 40u + p6;
        if (tot <= max_len) return (uint16_t)tot;
    }
    uint16_t trim = max_len;
    while (trim > 60 && eth[trim - 1] == 0) trim--;
    return trim;
}

bool usb_net_receive_packet(void *ctx, uint8_t *buf, uint16_t *length) {
    usb_net_dev_t *u = (usb_net_dev_t *)ctx;
    if (!u || !u->active || !u->dev || u->dev->state != USB_DEVSTATE_CONFIGURED)
        return false;
    if (!buf || !length) return false;

    if (u->rx_count > 0) {
        uint16_t l = u->rx_len[u->rx_head];
        if (*length < l) { *length = l; return false; }
        memcpy(buf, u->rx_q[u->rx_head], l);
        u->rx_head = (uint16_t)((u->rx_head + 1u) % USB_NET_RXQ_LEN);
        u->rx_count--;
        *length = l;
        return true;
    }

    memset(s_usb_rx_buf, 0, sizeof(s_usb_rx_buf));
    if (usb_bulk_transfer(u->dev, u->ep_in, s_usb_rx_buf, sizeof(s_usb_rx_buf), USB_DIR_IN) != 0)
        return false;

    if (u->is_rndis) {
        uint32_t off = 0;
        while (off + RNDIS_HDR_LEN <= sizeof(s_usb_rx_buf)) {
            uint32_t mtype = rd32le(s_usb_rx_buf + off + 0);
            uint32_t mlen  = rd32le(s_usb_rx_buf + off + 4);
            if (mtype != RNDIS_MSG_PACKET || mlen < RNDIS_HDR_LEN ||
                off + mlen > sizeof(s_usb_rx_buf))
                break;
            uint32_t doff = rd32le(s_usb_rx_buf + off + 8);
            uint32_t dlen = rd32le(s_usb_rx_buf + off + 12);
            if (8u + doff + dlen <= mlen && dlen >= 14u && dlen <= NET_PKT_MAX) {
                usb_net_rx_push(u, s_usb_rx_buf + off + 8u + doff, (uint16_t)dlen);
            }
            off += mlen;
        }
        if (u->rx_count == 0) return false;
        uint16_t l = u->rx_len[u->rx_head];
        if (*length < l) { *length = l; return false; }
        memcpy(buf, u->rx_q[u->rx_head], l);
        u->rx_head = (uint16_t)((u->rx_head + 1u) % USB_NET_RXQ_LEN);
        u->rx_count--;
        *length = l;
        return true;
    }

    uint16_t flen = ecm_guess_eth_len(s_usb_rx_buf, (uint16_t)sizeof(s_usb_rx_buf));
    if (flen < 14 || flen > *length) {
        if (flen > *length) *length = flen;
        return false;
    }
    memcpy(buf, s_usb_rx_buf, flen);
    *length = flen;
    return true;
}
