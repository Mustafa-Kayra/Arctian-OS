#ifndef USB_NET_H
#define USB_NET_H

#include <stdint.h>
#include <stdbool.h>

#define NET_TYPE_USB 6

void usb_net_probe_device(int dev_idx);
void usb_net_scan(void);
bool usb_net_link_up(void);
bool usb_net_present(void);
const uint8_t *usb_net_mac(void);
bool usb_net_send_packet(void *ctx, const uint8_t *data, uint16_t length);
bool usb_net_has_packet(void *ctx);
bool usb_net_receive_packet(void *ctx, uint8_t *buf, uint16_t *length);

#endif
