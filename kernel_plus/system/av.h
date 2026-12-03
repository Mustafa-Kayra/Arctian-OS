#ifndef ARCTIAN_AV_H
#define ARCTIAN_AV_H

#include <stdint.h>

/* Karar ve soru turleri (desktop/dsk.h PERM_* sabitleriyle birebir eslesir) */
#define SEC_PERM_ASK     0
#define SEC_PERM_ONCE    1
#define SEC_PERM_ALWAYS  2
#define SEC_PERM_DENY    3

#define SEC_T_PATH       10
#define SEC_T_EXEC       11
#define SEC_T_NET        12

struct posix_proc;

/* ---- Arctian Shield: Yerlesik Antivirus ---- */
int         av_is_enabled(void);
void        av_set_enabled(int on);
int         av_scan_buffer(const uint8_t *buf, uint32_t len, const char *name,
                           char *threat_out, int threat_cap);
int         av_scan_file(const char *afs_path, char *threat_out, int threat_cap);
int         av_quarantine_file(const char *afs_path);
int         av_scan_dir(const char *dir_path, int *files_scanned, int *threats_found,
                        char *first_threat_path, int path_cap,
                        char *first_threat_name, int name_cap);
const char *av_get_last_alert(void);
void        av_record_alert(const char *path, const char *threat);

/* ---- Ring-3 Siki Izin & Onay Kapisi (LVGL masaustu koprusu) ---- */
typedef int (*sec_consent_handler_t)(const char *app_name, int perm_type, const char *target);

int  sec_strict_is_enabled(void);
void sec_strict_set_enabled(int on);
void sec_consent_register(sec_consent_handler_t handler);
void sec_consent_drain(void);
int  sec_consent_request(const char *app_name, int perm_type, const char *target);
int  sec_consent_gate_proc(struct posix_proc *p, int perm_type, const char *target);

#endif /* ARCTIAN_AV_H */
