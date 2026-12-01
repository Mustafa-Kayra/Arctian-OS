#ifndef WIFI_MLME_H
#define WIFI_MLME_H

#include <stdint.h>
#include <stdbool.h>
#include "asi.h"

#define MLME_MAX_BSS 24

typedef struct {
    uint8_t bssid[6];
    char    ssid[33];
    int     rssi;
    int     secure;
    int     channel;
    uint8_t rsn[64];
    uint8_t rsn_len;
} mlme_bss_t;

typedef struct {
    void *ctx;
    bool (*tx_raw)(void *ctx, const uint8_t *frame, uint16_t len);
    int  (*rx_raw)(void *ctx, uint8_t *buf, uint16_t cap, int *out_rssi);
    int  (*set_channel)(void *ctx, int ch);
    void (*set_bssid)(void *ctx, const uint8_t bssid[6], uint16_t aid);
} mlme_ops_t;

typedef struct {
    mlme_ops_t ops;
    uint8_t    mac[6];
    uint8_t    bssid[6];
    char       ssid[33];
    int        state;
    uint16_t   seq;
    uint16_t   aid;

    /* WPA2-PSK / AES-CCMP key state */
    bool       wpa2_active;
    uint8_t    pmk[32];
    uint8_t    ptk[64];     /* KCK[0..15], KEK[16..31], TK[32..47] */
    uint8_t    tk[16];
    uint8_t    gtk[16];
    bool       have_gtk;
    uint64_t   tx_pn;
    uint64_t   rx_pn_tk;
    uint64_t   rx_pn_gtk;

    /* Scan cache */
    mlme_bss_t bss[MLME_MAX_BSS];
    int        bss_n;
} wifi_mlme_t;

void wifi_mlme_init(wifi_mlme_t *m, const mlme_ops_t *ops, const uint8_t mac[6]);
int  wifi_mlme_scan(wifi_mlme_t *m, asi_wifi_net_t *out, int max);
int  wifi_mlme_connect(wifi_mlme_t *m, const char *ssid, const char *pass);
int  wifi_mlme_disconnect(wifi_mlme_t *m);
bool wifi_mlme_send_eth(wifi_mlme_t *m, const uint8_t *eth, uint16_t len);
bool wifi_mlme_recv_eth(wifi_mlme_t *m, uint8_t *eth_out, uint16_t *len_io);
int  wifi_mlme_selftest(void);

#endif /* WIFI_MLME_H */
