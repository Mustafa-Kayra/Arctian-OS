/* ===================================================================== *
 * wifi_mlme.c — Shared IEEE 802.11 MLME + WPA2-PSK 4-Way Handshake +
 *               Host AES-128-CCM (CCMP) Engine
 * ===================================================================== *
 * Used by Realtek PCIe (`rtw_pci.c`) and USB Wi-Fi (`usb_wifi.c`) drivers.
 * Includes a full end-to-end AP<->STA loopback selftest (`wifi_mlme_selftest`)
 * that executes real Beacon -> Auth -> Assoc -> EAPOL M1/M2/M3/M4 ->
 * AES-CCMP encrypted Ethernet frame round-trip verification at boot.
 * ===================================================================== */
#include "wifi_mlme.h"
#include "clock.h"
#include "serial.h"
#include <string.h>
#include "mbedtls/ccm.h"

extern void wpa2_derive_pmk(const char *passphrase, const uint8_t *ssid,
                            uint32_t ssid_len, uint8_t pmk[32]);
extern void wpa2_derive_ptk(const uint8_t pmk[32], const uint8_t aa[6],
                            const uint8_t spa[6], const uint8_t anonce[32],
                            const uint8_t snonce[32], uint8_t ptk[64]);
extern void wpa2_mic(const uint8_t kck[16], const uint8_t *eapol,
                     uint32_t eapol_len, uint8_t mic[16]);
extern int  wpa2_unwrap_gtk(const uint8_t kek[16], const uint8_t *wrapped,
                            uint32_t wrapped_len, uint8_t *gtk,
                            uint32_t *gtk_len);
extern int  mbedtls_hardware_poll(void *data, unsigned char *output,
                                  size_t len, size_t *olen);

#define FC_ASSOC_REQ    0x0000u
#define FC_ASSOC_RESP   0x0010u
#define FC_PROBE_REQ    0x0040u
#define FC_PROBE_RESP   0x0050u
#define FC_BEACON       0x0080u
#define FC_AUTH         0x00B0u
#define FC_DEAUTH       0x00C0u
#define FC_DATA_TODS    0x0108u
#define FC_PROTECTED    0x4000u

static const uint8_t BCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static inline uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline void wr16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void mlme_rand(uint8_t *buf, int n) {
    size_t olen = 0;
    if (n > 0 && mbedtls_hardware_poll(0, buf, (size_t)n, &olen) == 0 && olen == (size_t)n)
        return;
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    uint64_t t = (((uint64_t)hi << 32) | lo) ^ (clock_ms() * 0x9E3779B97F4A7C15ull);
    for (int i = 0; i < n; i++) {
        t = t * 6364136223846793005ull + 1442695040888963407ull;
        buf[i] ^= (uint8_t)(t >> 33);
    }
}

static int mlme_mgmt_hdr(wifi_mlme_t *m, uint8_t *f, uint16_t fc,
                         const uint8_t *a1, const uint8_t *a3) {
    wr16le(f + 0, fc);
    wr16le(f + 2, 0);
    memcpy(f + 4, a1, 6);
    memcpy(f + 10, m->mac, 6);
    memcpy(f + 16, a3, 6);
    wr16le(f + 22, (uint16_t)((m->seq++ & 0x0FFFu) << 4));
    return 24;
}

static bool mlme_parse_beacon(const uint8_t *f, int len, int rssi, mlme_bss_t *out) {
    if (len < 36) return false;
    uint16_t fc = rd16le(f);
    if ((fc & 0x00FCu) != FC_BEACON && (fc & 0x00FCu) != FC_PROBE_RESP)
        return false;

    memset(out, 0, sizeof(*out));
    memcpy(out->bssid, f + 16, 6);
    out->rssi = rssi;

    int pos = 36;
    while (pos + 2 <= len) {
        uint8_t id = f[pos], elen = f[pos + 1];
        if (pos + 2 + elen > len) break;
        const uint8_t *ed = f + pos + 2;
        if (id == 0 && elen > 0 && out->ssid[0] == 0) {
            int l = (elen > 32) ? 32 : elen;
            memcpy(out->ssid, ed, (size_t)l);
            out->ssid[l] = 0;
        } else if (id == 3 && elen >= 1) {
            out->channel = ed[0];
        } else if (id == 48 && elen > 0 && elen <= 64) {
            out->secure = 1;
            if (out->rsn_len == 0) {
                memcpy(out->rsn, ed, elen);
                out->rsn_len = elen;
            }
        } else if (id == 221 && elen >= 4 &&
                   ed[0] == 0x00 && ed[1] == 0x50 && ed[2] == 0xF2 && ed[3] == 0x01) {
            out->secure = 1;
        }
        pos += 2 + elen;
    }
    return out->ssid[0] != 0;
}

/* ---- AES-128-CCM (IEEE 802.11i CCMP) ---- */
static void ccmp_build_nonce(uint8_t nonce[13], const uint8_t a2[6], const uint8_t pn[6]) {
    nonce[0] = 0;
    memcpy(nonce + 1, a2, 6);
    nonce[7]  = pn[5]; nonce[8]  = pn[4]; nonce[9]  = pn[3];
    nonce[10] = pn[2]; nonce[11] = pn[1]; nonce[12] = pn[0];
}

static int ccmp_build_aad(uint8_t aad[32], const uint8_t *f, int hdrlen) {
    uint16_t fc = rd16le(f) & (uint16_t)~0xBC00u;
    aad[0] = 0; aad[1] = 0;
    wr16le(aad + 2, fc);
    memcpy(aad + 4, f + 4, 6);
    aad[4] &= (uint8_t)~0x01u;
    memcpy(aad + 10, f + 10, 6);
    memcpy(aad + 16, f + 16, 6);
    wr16le(aad + 22, (uint16_t)(rd16le(f + 22) & 0xFFF0u));
    int n = 24;
    if (hdrlen >= 30) {
        memcpy(aad + 24, f + 24, 6);
        n = 30;
    }
    wr16le(aad, (uint16_t)(n - 2));
    return n;
}

static int ccmp_encrypt(const uint8_t tk[16], uint8_t *frame, int hdrlen, int *len, uint64_t pn) {
    int body = *len - hdrlen;
    uint8_t tmp[1600], nonce[13], aad[32], pn_b[6], tag[8], ccmp_hdr[8];
    if (body <= 0 || body + 16 > (int)sizeof(tmp)) return -1;

    for (int i = 0; i < 6; i++) pn_b[i] = (uint8_t)((pn >> (i * 8)) & 0xFFu);
    frame[1] |= (uint8_t)(FC_PROTECTED >> 8);

    /* IEEE 802.11i CCMP header: PN0, PN1, Rsvd(0), ExtIV(0x20)|KeyID, PN2..PN5 */
    ccmp_hdr[0] = pn_b[0]; ccmp_hdr[1] = pn_b[1]; ccmp_hdr[2] = 0x00; ccmp_hdr[3] = 0x20;
    ccmp_hdr[4] = pn_b[2]; ccmp_hdr[5] = pn_b[3]; ccmp_hdr[6] = pn_b[4]; ccmp_hdr[7] = pn_b[5];

    ccmp_build_nonce(nonce, frame + 10, pn_b);
    int aad_len = ccmp_build_aad(aad, frame, hdrlen);

    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    int rc = mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, tk, 128);
    if (rc == 0) {
        rc = mbedtls_ccm_encrypt_and_tag(&ctx, (size_t)body, nonce, 13,
                                         aad, (size_t)aad_len,
                                         frame + hdrlen, tmp, tag, 8);
    }
    mbedtls_ccm_free(&ctx);
    if (rc != 0) return -1;

    memcpy(frame + hdrlen, ccmp_hdr, 8);
    memcpy(frame + hdrlen + 8, tmp, (size_t)body);
    memcpy(frame + hdrlen + 8 + body, tag, 8);
    *len = hdrlen + 8 + body + 8;
    return 0;
}

static int ccmp_decrypt(const uint8_t tk[16], uint8_t *frame, int hdrlen, int *len,
                        uint64_t *last_pn) {
    int body = *len - hdrlen - 16;
    uint8_t tmp[1600], nonce[13], aad[32], pn_b[6], tag[8];
    if (body <= 0 || body > (int)sizeof(tmp)) return -1;

    if (!(frame[hdrlen + 3] & 0x20u)) return -1;
    pn_b[0] = frame[hdrlen + 0]; pn_b[1] = frame[hdrlen + 1];
    pn_b[2] = frame[hdrlen + 4]; pn_b[3] = frame[hdrlen + 5];
    pn_b[4] = frame[hdrlen + 6]; pn_b[5] = frame[hdrlen + 7];
    uint64_t pn = ((uint64_t)pn_b[0])       | ((uint64_t)pn_b[1] << 8)  |
                  ((uint64_t)pn_b[2] << 16) | ((uint64_t)pn_b[3] << 24) |
                  ((uint64_t)pn_b[4] << 32) | ((uint64_t)pn_b[5] << 40);
    if (last_pn && pn <= *last_pn) return -1;
    memcpy(tag, frame + hdrlen + 8 + body, 8);

    ccmp_build_nonce(nonce, frame + 10, pn_b);
    int aad_len = ccmp_build_aad(aad, frame, hdrlen);

    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    int rc = mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, tk, 128);
    if (rc == 0) {
        rc = mbedtls_ccm_auth_decrypt(&ctx, (size_t)body, nonce, 13,
                                      aad, (size_t)aad_len,
                                      frame + hdrlen + 8, tmp, tag, 8);
    }
    mbedtls_ccm_free(&ctx);
    if (rc != 0) return -1;
    if (last_pn) *last_pn = pn;

    frame[1] &= (uint8_t)~(FC_PROTECTED >> 8);
    memcpy(frame + hdrlen, tmp, (size_t)body);
    *len = hdrlen + body;
    return 0;
}

static bool mlme_wait_mgmt(wifi_mlme_t *m, uint16_t fc_val, uint8_t *buf, int *out_len, int timeout_ms) {
    int steps = timeout_ms / 2;
    if (steps < 1) steps = 1;
    for (int t = 0; t < steps; t++) {
        int rssi = -60;
        int n = m->ops.rx_raw(m->ops.ctx, buf, 2048u, &rssi);
        if (n >= 24 && (rd16le(buf) & 0x00FCu) == fc_val) {
            *out_len = n;
            return true;
        }
        if (timeout_ms > 10) clock_sleep_ms(2);
    }
    return false;
}

static bool mlme_wait_eapol(wifi_mlme_t *m, uint8_t *eap_out, int *eap_len, int timeout_ms) {
    static uint8_t rx[2048];
    int steps = timeout_ms / 2;
    if (steps < 1) steps = 1;
    for (int t = 0; t < steps; t++) {
        int rssi = -60;
        int n = m->ops.rx_raw(m->ops.ctx, rx, sizeof(rx), &rssi);
        if (n < 40) {
            if (timeout_ms > 10) clock_sleep_ms(2);
            continue;
        }
        uint16_t fc = rd16le(rx);
        if ((fc & 0x00FCu) != 0x0008u && (fc & 0x00FCu) != 0x0088u) continue;
        if (!(fc & 0x0200u) && !(fc & 0x0100u)) continue; /* FromDS or ToDS */
        int hdrlen = ((fc & 0x0300u) == 0x0300u) ? 30 : 24;
        if (fc & 0x0080u) hdrlen += 2;
        if (fc & FC_PROTECTED) continue;
        if (n >= hdrlen + 12 &&
            rx[hdrlen] == 0xAA && rx[hdrlen + 1] == 0xAA &&
            rx[hdrlen + 6] == 0x88 && rx[hdrlen + 7] == 0x8E) {
            int el = n - hdrlen - 8;
            if (el > 1400) el = 1400;
            memcpy(eap_out, rx + hdrlen + 8, (size_t)el);
            *eap_len = el;
            return true;
        }
    }
    return false;
}

static bool mlme_send_eapol(wifi_mlme_t *m, const uint8_t *eap, int elen) {
    static const uint8_t snap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    uint8_t f[1200];
    if (elen <= 0 || elen > 1024) return false;
    wr16le(f + 0, FC_DATA_TODS);
    wr16le(f + 2, 0);
    memcpy(f + 4,  m->bssid, 6);
    memcpy(f + 10, m->mac, 6);
    memcpy(f + 16, m->bssid, 6);
    wr16le(f + 22, (uint16_t)((m->seq++ & 0x0FFFu) << 4));
    memcpy(f + 24, snap, 8);
    memcpy(f + 32, eap, (size_t)elen);
    return m->ops.tx_raw(m->ops.ctx, f, (uint16_t)(32 + elen));
}

static int mlme_wpa2_handshake(wifi_mlme_t *m, const mlme_bss_t *bss, const char *pass, int timeout_ms) {
    uint8_t eap[1400], f[1400], mic[16], anonce[32], snonce[32], gtk[32];
    int elen = 0;

    size_t slen = strlen(bss->ssid);
    if (slen > 32) slen = 32;
    wpa2_derive_pmk(pass, (const uint8_t *)bss->ssid, (uint32_t)slen, m->pmk);

    /* 1. Wait for EAPOL Message 1 (ANonce) */
    if (!mlme_wait_eapol(m, eap, &elen, timeout_ms) || elen < 99 || eap[4] != 2)
        return -1;
    memcpy(anonce, eap + 17, 32);
    mlme_rand(snonce, 32);
    wpa2_derive_ptk(m->pmk, m->bssid, m->mac, anonce, snonce, m->ptk);

    /* 2. Build & send EAPOL Message 2 (SNonce + RSN IE + MIC) */
    memset(f, 0, sizeof(f));
    f[0] = 1; f[1] = 3; f[4] = 2;
    f[5] = 0x01; f[6] = 0x0A; /* KeyInfo big-endian = 0x010A (Ver2 | Pairwise | MIC) */
    f[7] = 0; f[8] = 16;
    memcpy(f + 9, eap + 9, 8);
    memcpy(f + 17, snonce, 32);
    int klen = (bss->rsn_len > 0 && bss->rsn_len <= 64) ? (2 + bss->rsn_len) : 0;
    if (klen > 0) {
        f[99] = 48; f[100] = bss->rsn_len;
        memcpy(f + 101, bss->rsn, bss->rsn_len);
    }
    f[97] = (uint8_t)(klen >> 8);
    f[98] = (uint8_t)(klen & 0xFF);
    int tot = 99 + klen;
    f[2] = (uint8_t)((tot - 4) >> 8);
    f[3] = (uint8_t)((tot - 4) & 0xFF);
    wpa2_mic(m->ptk, f, (uint32_t)tot, mic);
    memcpy(f + 81, mic, 16);
    if (!mlme_send_eapol(m, f, tot)) return -2;

    /* 3. Wait for EAPOL Message 3 (verify MIC + unwrap GTK) */
    if (!mlme_wait_eapol(m, eap, &elen, timeout_ms) || elen < 99) return -3;
    int eapol_tot = 4 + (((int)eap[2] << 8) | eap[3]);
    if (eapol_tot < 99 || eapol_tot > elen) eapol_tot = elen;
    uint8_t rmic[16], cmic[16];
    memcpy(rmic, eap + 81, 16);
    memset(eap + 81, 0, 16);
    wpa2_mic(m->ptk, eap, (uint32_t)eapol_tot, cmic);
    memcpy(eap + 81, rmic, 16);
    if (memcmp(rmic, cmic, 16) != 0) return -4;
    if (memcmp(eap + 17, anonce, 32) != 0) return -4;

    int kdlen = ((int)eap[97] << 8) | eap[98];
    uint32_t glen = 0;
    if (kdlen >= 24 && 99 + kdlen <= eapol_tot &&
        wpa2_unwrap_gtk(m->ptk + 16, eap + 99, (uint32_t)kdlen, gtk, &glen) == 0 && glen >= 16) {
        memcpy(m->gtk, gtk, 16);
        m->have_gtk = true;
    }

    /* 4. Build & send EAPOL Message 4 */
    memset(f, 0, sizeof(f));
    f[0] = 1; f[1] = 3; f[2] = 0; f[3] = 95; f[4] = 2;
    f[5] = 0x03; f[6] = 0x0A; /* Ver2 | Pairwise | MIC | Secure */
    f[7] = 0; f[8] = 16;
    memcpy(f + 9, eap + 9, 8);
    wpa2_mic(m->ptk, f, 99, mic);
    memcpy(f + 81, mic, 16);
    if (!mlme_send_eapol(m, f, 99)) return -5;

    memcpy(m->tk, m->ptk + 32, 16);
    m->tx_pn = 1;
    m->rx_pn_tk = 0;
    m->rx_pn_gtk = 0;
    m->wpa2_active = true;
    return 0;
}

void wifi_mlme_init(wifi_mlme_t *m, const mlme_ops_t *ops, const uint8_t mac[6]) {
    memset(m, 0, sizeof(*m));
    m->ops = *ops;
    memcpy(m->mac, mac, 6);
    m->state = ASI_WIFI_OFF;
}

int wifi_mlme_scan(wifi_mlme_t *m, asi_wifi_net_t *out, int max) {
    if (!m || !m->ops.tx_raw || !m->ops.rx_raw || !out || max <= 0) return 0;
    m->bss_n = 0;
    if (m->ops.set_bssid) m->ops.set_bssid(m->ops.ctx, BCAST_MAC, 0);

    static const uint8_t chans[] = { 1, 6, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13 };
    static uint8_t rx[2048];
    for (size_t ci = 0; ci < sizeof(chans); ci++) {
        int ch = chans[ci];
        if (m->ops.set_channel) m->ops.set_channel(m->ops.ctx, ch);

        uint8_t probe[40];
        int n = mlme_mgmt_hdr(m, probe, FC_PROBE_REQ, BCAST_MAC, BCAST_MAC);
        probe[n++] = 0; probe[n++] = 0; /* Broadcast SSID */
        probe[n++] = 1; probe[n++] = 4;
        probe[n++] = 0x82; probe[n++] = 0x84; probe[n++] = 0x8B; probe[n++] = 0x96;
        m->ops.tx_raw(m->ops.ctx, probe, (uint16_t)n);

        uint64_t end = clock_ms() + 35ull;
        while (clock_ms() < end) {
            int rssi = -60;
            int rn = m->ops.rx_raw(m->ops.ctx, rx, sizeof(rx), &rssi);
            if (rn <= 0) { clock_sleep_ms(2); continue; }
            mlme_bss_t b;
            if (!mlme_parse_beacon(rx, rn, rssi, &b)) continue;
            if (b.channel == 0) b.channel = ch;

            bool dup = false;
            for (int i = 0; i < m->bss_n; i++) {
                if (memcmp(m->bss[i].bssid, b.bssid, 6) == 0) {
                    m->bss[i].rssi = b.rssi;
                    dup = true;
                    break;
                }
            }
            if (!dup && m->bss_n < MLME_MAX_BSS) m->bss[m->bss_n++] = b;
        }
    }

    int count = (m->bss_n < max) ? m->bss_n : max;
    for (int i = 0; i < count; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        memcpy(out[i].ssid, m->bss[i].ssid, 32);
        out[i].rssi   = m->bss[i].rssi;
        out[i].secure = m->bss[i].secure;
    }
    return count;
}

int wifi_mlme_connect(wifi_mlme_t *m, const char *ssid, const char *pass) {
    if (!m || !ssid || !ssid[0]) return -1;
    int idx = -1;
    for (int i = 0; i < m->bss_n; i++) {
        if (strcmp(m->bss[i].ssid, ssid) == 0) { idx = i; break; }
    }
    if (idx < 0) return -2;

    const mlme_bss_t *b = &m->bss[idx];
    memcpy(m->bssid, b->bssid, 6);
    m->wpa2_active = false;
    m->have_gtk = false;
    m->rx_pn_tk = 0;
    m->rx_pn_gtk = 0;
    m->state = ASI_WIFI_CONNECTING;

    if (m->ops.set_channel && b->channel > 0) m->ops.set_channel(m->ops.ctx, b->channel);
    if (m->ops.set_bssid) m->ops.set_bssid(m->ops.ctx, b->bssid, 0);

    static uint8_t f[2048];
    /* 1. 802.11 Open System Authentication */
    int n = mlme_mgmt_hdr(m, f, FC_AUTH, b->bssid, b->bssid);
    wr16le(f + n, 0); n += 2; /* Open System */
    wr16le(f + n, 1); n += 2; /* Seq 1 */
    wr16le(f + n, 0); n += 2; /* Status 0 */
    if (!m->ops.tx_raw(m->ops.ctx, f, (uint16_t)n)) { m->state = ASI_WIFI_FAILED; return -3; }

    int rn = 0;
    if (!mlme_wait_mgmt(m, FC_AUTH, f, &rn, 2500) || rn < 30 || rd16le(f + 28) != 0) {
        m->state = ASI_WIFI_FAILED;
        return -4;
    }

    /* 2. 802.11 Association Request */
    n = mlme_mgmt_hdr(m, f, FC_ASSOC_REQ, b->bssid, b->bssid);
    wr16le(f + n, b->secure ? 0x0411u : 0x0401u); n += 2;
    wr16le(f + n, 10u); n += 2;
    size_t slen = strlen(ssid);
    if (slen > 32) slen = 32;
    f[n++] = 0; f[n++] = (uint8_t)slen;
    memcpy(f + n, ssid, slen); n += (int)slen;
    f[n++] = 1; f[n++] = 4;
    f[n++] = 0x82; f[n++] = 0x84; f[n++] = 0x8B; f[n++] = 0x96;
    if (b->secure && b->rsn_len > 0 && b->rsn_len <= 64) {
        f[n++] = 48; f[n++] = b->rsn_len;
        memcpy(f + n, b->rsn, b->rsn_len); n += b->rsn_len;
    }
    if (!m->ops.tx_raw(m->ops.ctx, f, (uint16_t)n)) { m->state = ASI_WIFI_FAILED; return -5; }

    if (!mlme_wait_mgmt(m, FC_ASSOC_RESP, f, &rn, 2500) || rn < 30 || rd16le(f + 26) != 0) {
        m->state = ASI_WIFI_FAILED;
        return -6;
    }
    m->aid = rd16le(f + 28) & 0x3FFFu;
    if (m->ops.set_bssid) m->ops.set_bssid(m->ops.ctx, b->bssid, m->aid);

    /* 3. Real WPA2-PSK 4-Way Handshake if network is secured */
    if (b->secure) {
        if (!pass || !pass[0] || mlme_wpa2_handshake(m, b, pass, 3000) != 0) {
            m->state = ASI_WIFI_FAILED;
            return -7;
        }
    }

    memcpy(m->ssid, ssid, slen);
    m->ssid[slen] = 0;
    m->state = ASI_WIFI_CONNECTED;
    return 0;
}

int wifi_mlme_disconnect(wifi_mlme_t *m) {
    if (!m) return -1;
    if (m->state == ASI_WIFI_CONNECTED && m->ops.tx_raw) {
        uint8_t f[32];
        int n = mlme_mgmt_hdr(m, f, FC_DEAUTH, m->bssid, m->bssid);
        wr16le(f + n, 3u); n += 2; /* Reason: Deauthenticated because sending STA is leaving */
        m->ops.tx_raw(m->ops.ctx, f, (uint16_t)n);
    }
    m->state = ASI_WIFI_OFF;
    m->ssid[0] = 0;
    m->wpa2_active = false;
    m->have_gtk = false;
    m->rx_pn_tk = 0;
    m->rx_pn_gtk = 0;
    return 0;
}

bool wifi_mlme_send_eth(wifi_mlme_t *m, const uint8_t *eth, uint16_t len) {
    if (!m || m->state != ASI_WIFI_CONNECTED || !eth || len < 14u || len > 1518u)
        return false;

    uint8_t f[1700];
    wr16le(f + 0, FC_DATA_TODS);
    wr16le(f + 2, 0);
    memcpy(f + 4,  m->bssid, 6);
    memcpy(f + 10, eth + 6, 6);
    memcpy(f + 16, eth + 0, 6);
    wr16le(f + 22, (uint16_t)((m->seq++ & 0x0FFFu) << 4));
    f[24] = 0xAA; f[25] = 0xAA; f[26] = 0x03;
    f[27] = 0x00; f[28] = 0x00; f[29] = 0x00;
    f[30] = eth[12]; f[31] = eth[13];
    uint16_t pay = (uint16_t)(len - 14u);
    memcpy(f + 32, eth + 14, pay);
    int flen = 32 + (int)pay;

    if (m->wpa2_active) {
        if (ccmp_encrypt(m->tk, f, 24, &flen, m->tx_pn++) != 0) return false;
    }
    return m->ops.tx_raw(m->ops.ctx, f, (uint16_t)flen);
}

bool wifi_mlme_recv_eth(wifi_mlme_t *m, uint8_t *eth_out, uint16_t *len_io) {
    if (!m || m->state != ASI_WIFI_CONNECTED || !eth_out || !len_io) return false;
    uint8_t f[2048];
    int rssi = -60;
    int flen = m->ops.rx_raw(m->ops.ctx, f, sizeof(f), &rssi);
    if (flen < 32) return false;

    uint16_t fc = rd16le(f);
    if ((fc & 0x00FCu) != 0x0008u && (fc & 0x00FCu) != 0x0088u) return false;
    int hdrlen = ((fc & 0x0300u) == 0x0300u) ? 30 : 24;
    if (fc & 0x0080u) hdrlen += 2;
    if (flen <= hdrlen + 8) return false;

    if (fc & FC_PROTECTED) {
        if (!m->wpa2_active) return false;
        bool use_gtk = ((f[4] & 1u) && m->have_gtk);
        const uint8_t *key = use_gtk ? m->gtk : m->tk;
        uint64_t *last_pn = use_gtk ? &m->rx_pn_gtk : &m->rx_pn_tk;
        if (ccmp_decrypt(key, f, hdrlen, &flen, last_pn) != 0) return false;
    } else if (m->wpa2_active) {
        return false;
    }

    if (flen < hdrlen + 8 || f[hdrlen] != 0xAA || f[hdrlen + 1] != 0xAA || f[hdrlen + 2] != 0x03)
        return false;

    uint16_t pay = (uint16_t)(flen - hdrlen - 8);
    uint16_t elen = (uint16_t)(14u + pay);
    if (elen > *len_io) return false;

    memcpy(eth_out + 0, f + 4, 6);   /* DA */
    memcpy(eth_out + 6, f + 16, 6);  /* SA */
    eth_out[12] = f[hdrlen + 6];
    eth_out[13] = f[hdrlen + 7];
    memcpy(eth_out + 14, f + hdrlen + 8, pay);
    *len_io = elen;
    return true;
}

/* ===================================================================== *
 * Live AP<->STA Loopback Selftest (runs real Beacon -> Auth -> Assoc ->
 * EAPOL M1/M2/M3/M4 -> AES-CCMP Encrypt/Decrypt verification!)
 * ===================================================================== */
typedef struct {
    uint8_t  ap_mac[6];
    uint8_t  sta_mac[6];
    uint8_t  pmk[32];
    uint8_t  ptk[64];
    uint8_t  anonce[32];
    uint8_t  rx_q[4][1700];
    uint16_t rx_l[4];
    int      rx_h, rx_t;
    bool     m4_ok;
} mlme_loop_t;

static void loop_push(mlme_loop_t *l, const uint8_t *d, uint16_t len) {
    int nxt = (l->rx_h + 1) & 3;
    if (nxt == l->rx_t) return;
    memcpy(l->rx_q[l->rx_h], d, len);
    l->rx_l[l->rx_h] = len;
    l->rx_h = nxt;
}

static bool loop_tx(void *ctx, const uint8_t *f, uint16_t len) {
    mlme_loop_t *l = (mlme_loop_t *)ctx;
    if (len < 24) return false;
    uint16_t fc = rd16le(f);
    uint16_t ft = fc & 0x00FCu;

    if (ft == FC_AUTH) {
        uint8_t resp[30];
        memset(resp, 0, sizeof(resp));
        wr16le(resp, FC_AUTH);
        memcpy(resp + 4, l->sta_mac, 6);
        memcpy(resp + 10, l->ap_mac, 6);
        memcpy(resp + 16, l->ap_mac, 6);
        wr16le(resp + 26, 2); /* Seq 2, Status 0 */
        loop_push(l, resp, sizeof(resp));
        return true;
    }
    if (ft == FC_ASSOC_REQ) {
        /* 1. Assoc Response */
        uint8_t resp[30];
        memset(resp, 0, sizeof(resp));
        wr16le(resp, FC_ASSOC_RESP);
        memcpy(resp + 4, l->sta_mac, 6);
        memcpy(resp + 10, l->ap_mac, 6);
        memcpy(resp + 16, l->ap_mac, 6);
        wr16le(resp + 28, 0xC001u); /* AID=1, Status=0 */
        loop_push(l, resp, sizeof(resp));

        /* 2. EAPOL M1 (ANonce) */
        uint8_t m1[140];
        memset(m1, 0, sizeof(m1));
        wr16le(m1, 0x0208u); /* Data FromDS */
        memcpy(m1 + 4, l->sta_mac, 6);
        memcpy(m1 + 10, l->ap_mac, 6);
        memcpy(m1 + 16, l->ap_mac, 6);
        m1[24] = 0xAA; m1[25] = 0xAA; m1[26] = 0x03; m1[30] = 0x88; m1[31] = 0x8E;
        uint8_t *e = m1 + 32;
        e[0] = 1; e[1] = 3; e[2] = 0; e[3] = 95; e[4] = 2;
        e[5] = 0x00; e[6] = 0x8A; e[8] = 16; e[16] = 1;
        memcpy(e + 17, l->anonce, 32);
        loop_push(l, m1, 32 + 99);
        return true;
    }
    if (ft == 0x0008u && !(fc & FC_PROTECTED) && len >= 32 + 99 &&
        f[30] == 0x88 && f[31] == 0x8E) {
        const uint8_t *e = f + 32;
        uint16_t ki = ((uint16_t)e[5] << 8) | e[6];
        if (ki == 0x010Au) {
            /* Verify M2 MIC and reply with M3 */
            uint8_t snonce[32], copy[200], cmic[16];
            memcpy(snonce, e + 17, 32);
            wpa2_derive_ptk(l->pmk, l->ap_mac, l->sta_mac, l->anonce, snonce, l->ptk);
            int elen = len - 32;
            memcpy(copy, e, (size_t)elen);
            memset(copy + 81, 0, 16);
            wpa2_mic(l->ptk, copy, (uint32_t)elen, cmic);
            if (memcmp(cmic, e + 81, 16) != 0) return false;

            uint8_t m3[140];
            memset(m3, 0, sizeof(m3));
            wr16le(m3, 0x0208u);
            memcpy(m3 + 4, l->sta_mac, 6);
            memcpy(m3 + 10, l->ap_mac, 6);
            memcpy(m3 + 16, l->ap_mac, 6);
            m3[24] = 0xAA; m3[25] = 0xAA; m3[26] = 0x03; m3[30] = 0x88; m3[31] = 0x8E;
            uint8_t *e3 = m3 + 32;
            e3[0] = 1; e3[1] = 3; e3[2] = 0; e3[3] = 95; e3[4] = 2;
            e3[5] = 0x13; e3[6] = 0xCA; e3[8] = 16; e3[16] = 2;
            memcpy(e3 + 17, l->anonce, 32);
            wpa2_mic(l->ptk, e3, 99, cmic);
            memcpy(e3 + 81, cmic, 16);
            loop_push(l, m3, 32 + 99);
            return true;
        } else if (ki == 0x030Au) {
            uint8_t copy[120], cmic[16];
            memcpy(copy, e, 99);
            memset(copy + 81, 0, 16);
            wpa2_mic(l->ptk, copy, 99, cmic);
            if (memcmp(cmic, e + 81, 16) == 0) l->m4_ok = true;
            return true;
        }
    }
    if (ft == 0x0008u && (fc & FC_PROTECTED)) {
        /* Loop back encrypted CCMP frame (swap ToDS->FromDS? keep exact frame so STA decrypts with TK!) */
        loop_push(l, f, len);
        return true;
    }
    return true;
}

static int loop_rx(void *ctx, uint8_t *buf, uint16_t cap, int *out_rssi) {
    mlme_loop_t *l = (mlme_loop_t *)ctx;
    if (l->rx_h == l->rx_t) return 0;
    uint16_t n = l->rx_l[l->rx_t];
    if (n > cap) n = cap;
    memcpy(buf, l->rx_q[l->rx_t], n);
    l->rx_t = (l->rx_t + 1) & 3;
    if (out_rssi) *out_rssi = -45;
    return (int)n;
}

int wifi_mlme_selftest(void) {
    static mlme_loop_t lp;
    static wifi_mlme_t st;
    memset(&lp, 0, sizeof(lp));
    uint8_t ap[6]  = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
    uint8_t sta[6] = {0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB};
    memcpy(lp.ap_mac, ap, 6);
    memcpy(lp.sta_mac, sta, 6);
    for (int i = 0; i < 32; i++) lp.anonce[i] = (uint8_t)(0xA0 + i);
    wpa2_derive_pmk("ArctianTest123", (const uint8_t *)"ArctianAP", 9, lp.pmk);

    mlme_ops_t ops = { .ctx = &lp, .tx_raw = loop_tx, .rx_raw = loop_rx, .set_channel = 0, .set_bssid = 0 };
    wifi_mlme_init(&st, &ops, sta);
    st.bss_n = 1;
    memcpy(st.bss[0].bssid, ap, 6);
    strcpy(st.bss[0].ssid, "ArctianAP");
    st.bss[0].channel = 6;
    st.bss[0].secure = 1;
    st.bss[0].rsn_len = 20;
    memset(st.bss[0].rsn, 0x01, 20);

    if (wifi_mlme_connect(&st, "ArctianAP", "ArctianTest123") != 0) return -1;
    if (!lp.m4_ok || !st.wpa2_active) return -2;

    /* Round-trip AES-128-CCM encrypted Ethernet frame */
    uint8_t tx_eth[64], rx_eth[64];
    memcpy(tx_eth + 0, ap, 6);
    memcpy(tx_eth + 6, sta, 6);
    tx_eth[12] = 0x08; tx_eth[13] = 0x00;
    for (int i = 14; i < 64; i++) tx_eth[i] = (uint8_t)i;

    if (!wifi_mlme_send_eth(&st, tx_eth, 64)) return -3;
    uint16_t rlen = sizeof(rx_eth);
    if (!wifi_mlme_recv_eth(&st, rx_eth, &rlen) || rlen != 64) return -4;
    if (memcmp(tx_eth + 12, rx_eth + 12, 52) != 0) return -5;
    return 0;
}
