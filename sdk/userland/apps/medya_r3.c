/* Medya Oynatici (Ring-3 Standalone Desktop App)
 * Completely isolated in its own CR3 address space, using Arctian OS
 * native posix_gfx syscalls via arctian_ui.h and OSS /dev/dsp streaming.
 * Supports MP3 (dr_mp3.h) and WAV (dr_wav.h) audio playback.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "arctian_ui.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_SIMD
#define DR_WAV_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wshift-negative-value"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#include "../third_party/dr_mp3.h"
#include "../third_party/dr_wav.h"
#pragma GCC diagnostic pop

/* ---- OSS /dev/dsp ioctl Interface (matches kernel_plus/posix/posix_fd.c) ---- */
#define OSS_SNDCTL_DSP_RESET      0x00005000u
#define OSS_SNDCTL_DSP_SYNC       0x00005001u
#define OSS_SNDCTL_DSP_SPEED      0xC0045002u
#define OSS_SNDCTL_DSP_STEREO     0xC0045003u
#define OSS_SNDCTL_DSP_GETBLKSIZE 0xC0045004u
#define OSS_SNDCTL_DSP_SETFMT     0xC0045005u
#define OSS_SNDCTL_DSP_CHANNELS   0xC0045006u
#define OSS_SNDCTL_DSP_GETFMTS    0x8004500Bu
#define OSS_SNDCTL_DSP_GETOSPACE  0x8010500Cu
#define OSS_SNDCTL_DSP_GETODELAY  0x80045017u

#define OSS_AFMT_U8               0x00000008
#define OSS_AFMT_S16_LE           0x00000010

typedef struct {
    int fragments;
    int fragstotal;
    int fragsize;
    int bytes;
} oss_audio_buf_info_t;

/* ---- Constants ---- */
#define HDR_H         44
#define STATUS_H      26
#define ITEM_H        28
#define MAX_TRACKS    128
#define PATH_CAP      512
#define CHUNK_FRAMES  2048
#define VIS_BARS      28

typedef enum {
    AUDIO_NONE = 0,
    AUDIO_MP3,
    AUDIO_WAV
} audio_fmt_t;

typedef enum {
    PLAY_STOPPED = 0,
    PLAY_PLAYING,
    PLAY_PAUSED
} play_state_t;

typedef struct {
    audio_fmt_t fmt;
    int         open;
    drmp3       mp3;
    drwav       wav;
    uint32_t    sample_rate;
    uint32_t    src_channels;
    uint32_t    out_channels;
    uint64_t    total_frames;
    uint64_t    decoded_frames;
    char        err[128];
} decoder_t;

typedef struct {
    char         paths[MAX_TRACKS][PATH_CAP];
    int          count;
    int          index;
    int          scroll;

    decoder_t    dec;
    play_state_t state;

    int          dsp_fd;
    int          dsp_unavailable;
    char         dsp_msg[128];

    int16_t      pcm_buf[CHUNK_FRAMES * 2];
    int16_t      scratch_buf[CHUNK_FRAMES * 8];
    uint8_t      pending_bytes[CHUNK_FRAMES * 4];
    size_t       pending_off;
    size_t       pending_len;
    int          eof_reached;
    uint64_t     eof_since_ms;

    uint32_t     vis_level[VIS_BARS];   /* 0..1000 */
    uint32_t     vis_target[VIS_BARS];  /* 0..1000 */
    uint32_t     vis_peak[VIS_BARS];    /* 0..1000 */
    uint64_t     last_vis_ms;
    uint64_t     last_ui_ms;
} player_t;

typedef struct {
    aui_rect_t btn_rescan;
    aui_rect_t hdr_title;
    aui_rect_t sidebar;
    aui_rect_t list_area;
    aui_rect_t main_area;
    aui_rect_t info_card;
    aui_rect_t vis_card;
    aui_rect_t ctrl_card;
    aui_rect_t prog_bar;
    aui_rect_t btn_prev;
    aui_rect_t btn_play;
    aui_rect_t btn_stop;
    aui_rect_t btn_next;
} ui_layout_t;

/* ---- String & Path Helpers ---- */
static int str_ends_ci(const char *s, const char *ext) {
    if (!s || !ext) return 0;
    size_t sl = strlen(s);
    size_t el = strlen(ext);
    if (sl < el) return 0;
    const char *p = s + (sl - el);
    for (size_t i = 0; i < el; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)ext[i])) {
            return 0;
        }
    }
    return 1;
}

static int is_supported_audio_ext(const char *path) {
    return str_ends_ci(path, ".mp3") || str_ends_ci(path, ".wav");
}

static const char *path_basename(const char *path) {
    if (!path) return "";
    const char *slash = strrchr(path, '/');
    return (slash && slash[1]) ? (slash + 1) : path;
}

static void normalize_path(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0) return;
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < cap; i++) {
        if (in[i] == '/' && j > 0 && out[j - 1] == '/') continue;
        out[j++] = in[i];
    }
    out[j] = '\0';
}

static int cmp_paths_ci(const void *a, const void *b) {
    const char *sa = (const char *)a;
    const char *sb = (const char *)b;
    while (*sa && *sb) {
        int ca = tolower((unsigned char)*sa);
        int cb = tolower((unsigned char)*sb);
        if (ca != cb) return ca - cb;
        sa++;
        sb++;
    }
    return (unsigned char)*sa - (unsigned char)*sb;
}

static void format_mm_ss(uint64_t secs, char *buf, size_t cap) {
    uint64_t m = secs / 60ull;
    uint64_t s = secs % 60ull;
    if (m > 999ull) m = 999ull;
    snprintf(buf, cap, "%02llu:%02llu", (unsigned long long)m, (unsigned long long)s);
}

/* ---- Playlist Scanner ---- */
static void playlist_add_path(player_t *p, const char *raw_path) {
    if (!p || !raw_path || !raw_path[0] || p->count >= MAX_TRACKS) return;
    char norm[PATH_CAP];
    normalize_path(raw_path, norm, sizeof(norm));
    if (!norm[0]) return;

    for (int i = 0; i < p->count; i++) {
        if (strcmp(p->paths[i], norm) == 0) return;
    }

    struct stat st;
    if (stat(norm, &st) != 0 || !S_ISREG(st.st_mode)) return;

    snprintf(p->paths[p->count], PATH_CAP, "%s", norm);
    p->count++;
}

static void playlist_scan_dir(player_t *p, const char *dir_path) {
    if (!p || !dir_path || p->count >= MAX_TRACKS) return;
    DIR *d = opendir(dir_path);
    if (!d) return;

    char local[MAX_TRACKS][PATH_CAP];
    int lcount = 0;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && lcount < MAX_TRACKS) {
        if (ent->d_name[0] == '.') continue;
        if (!is_supported_audio_ext(ent->d_name)) continue;

        char joined[PATH_CAP];
        if (strcmp(dir_path, "/") == 0) {
            snprintf(joined, sizeof(joined), "/%.*s", (int)(PATH_CAP - 4), ent->d_name);
        } else {
            snprintf(joined, sizeof(joined), "%.*s/%.*s",
                     240, dir_path, 240, ent->d_name);
        }

        struct stat st;
        if (stat(joined, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(local[lcount], PATH_CAP, "%s", joined);
            lcount++;
        }
    }
    closedir(d);

    if (lcount > 1) {
        qsort(local, (size_t)lcount, PATH_CAP, cmp_paths_ci);
    }
    for (int i = 0; i < lcount; i++) {
        playlist_add_path(p, local[i]);
    }
}

static void playlist_scan_all(player_t *p, const char *arg1) {
    char prev_path[PATH_CAP];
    prev_path[0] = '\0';
    if (p->count > 0 && p->index >= 0 && p->index < p->count) {
        snprintf(prev_path, sizeof(prev_path), "%s", p->paths[p->index]);
    }

    p->count = 0;
    p->index = 0;

    if (arg1 && arg1[0]) {
        struct stat st;
        if (stat(arg1, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                playlist_scan_dir(p, arg1);
            } else if (S_ISREG(st.st_mode)) {
                playlist_add_path(p, arg1);
                const char *slash = strrchr(arg1, '/');
                if (slash) {
                    char parent[PATH_CAP];
                    size_t plen = (size_t)(slash - arg1);
                    if (plen == 0) {
                        snprintf(parent, sizeof(parent), "/");
                    } else {
                        if (plen >= sizeof(parent)) plen = sizeof(parent) - 1;
                        memcpy(parent, arg1, plen);
                        parent[plen] = '\0';
                    }
                    playlist_scan_dir(p, parent);
                }
            }
        }
    }

    playlist_scan_dir(p, "/");
    playlist_scan_dir(p, "/belgeler");
    playlist_scan_dir(p, "/indirilenler");
    playlist_scan_dir(p, "/masaustu");

    if (prev_path[0]) {
        for (int i = 0; i < p->count; i++) {
            if (strcmp(p->paths[i], prev_path) == 0) {
                p->index = i;
                break;
            }
        }
    }
}

/* ---- Decoder Management ---- */
static void decoder_close(decoder_t *dec) {
    if (!dec) return;
    if (dec->open) {
        if (dec->fmt == AUDIO_MP3) {
            drmp3_uninit(&dec->mp3);
        } else if (dec->fmt == AUDIO_WAV) {
            drwav_uninit(&dec->wav);
        }
    }
    memset(dec, 0, sizeof(*dec));
}

static int decoder_open(decoder_t *dec, const char *path) {
    decoder_close(dec);
    if (!path || !path[0]) {
        snprintf(dec->err, sizeof(dec->err), "Gecersiz dosya yolu");
        return -1;
    }

    if (str_ends_ci(path, ".mp3")) {
        if (!drmp3_init_file(&dec->mp3, path, NULL)) {
            snprintf(dec->err, sizeof(dec->err), "MP3 dosyasi acilamadi");
            return -1;
        }
        dec->fmt = AUDIO_MP3;
        dec->open = 1;
        dec->sample_rate = dec->mp3.sampleRate ? dec->mp3.sampleRate : 44100u;
        dec->src_channels = dec->mp3.channels ? dec->mp3.channels : 2u;
        dec->out_channels = (dec->src_channels <= 1u) ? 1u : 2u;
        dec->total_frames = (uint64_t)drmp3_get_pcm_frame_count(&dec->mp3);
        dec->decoded_frames = 0;
        return 0;
    }

    if (str_ends_ci(path, ".wav")) {
        if (!drwav_init_file(&dec->wav, path, NULL)) {
            snprintf(dec->err, sizeof(dec->err), "WAV dosyasi acilamadi");
            return -1;
        }
        dec->fmt = AUDIO_WAV;
        dec->open = 1;
        dec->sample_rate = dec->wav.sampleRate ? dec->wav.sampleRate : 44100u;
        dec->src_channels = dec->wav.channels ? dec->wav.channels : 2u;
        dec->out_channels = (dec->src_channels <= 1u) ? 1u : 2u;
        dec->total_frames = (uint64_t)dec->wav.totalPCMFrameCount;
        dec->decoded_frames = 0;
        return 0;
    }

    snprintf(dec->err, sizeof(dec->err), "Desteklenmeyen ses bicimi");
    return -1;
}

static uint64_t decoder_read_s16(decoder_t *dec, uint64_t frames_to_read,
                                 int16_t *out_pcm, int16_t *scratch, size_t scratch_samples) {
    if (!dec || !dec->open || frames_to_read == 0) return 0;

    uint64_t got = 0;
    if (dec->src_channels <= 2u) {
        if (dec->fmt == AUDIO_MP3) {
            got = (uint64_t)drmp3_read_pcm_frames_s16(&dec->mp3, (drmp3_uint64)frames_to_read, out_pcm);
        } else if (dec->fmt == AUDIO_WAV) {
            got = (uint64_t)drwav_read_pcm_frames_s16(&dec->wav, (drwav_uint64)frames_to_read, out_pcm);
        }
    } else {
        /* Downmix multi-channel audio (>2ch) to stereo */
        uint64_t max_frames = scratch_samples / dec->src_channels;
        if (frames_to_read > max_frames) frames_to_read = max_frames;
        if (frames_to_read == 0) return 0;
        if (dec->fmt == AUDIO_MP3) {
            got = (uint64_t)drmp3_read_pcm_frames_s16(&dec->mp3, (drmp3_uint64)frames_to_read, scratch);
        } else if (dec->fmt == AUDIO_WAV) {
            got = (uint64_t)drwav_read_pcm_frames_s16(&dec->wav, (drwav_uint64)frames_to_read, scratch);
        }
        for (uint64_t i = 0; i < got; i++) {
            out_pcm[i * 2u + 0] = scratch[i * dec->src_channels + 0];
            out_pcm[i * 2u + 1] = scratch[i * dec->src_channels + 1];
        }
    }

    dec->decoded_frames += got;
    return got;
}

static int decoder_seek(decoder_t *dec, uint64_t frame_index) {
    if (!dec || !dec->open) return -1;
    if (dec->total_frames > 0 && frame_index > dec->total_frames) {
        frame_index = dec->total_frames;
    }

    int ok = 0;
    if (dec->fmt == AUDIO_MP3) {
        ok = drmp3_seek_to_pcm_frame(&dec->mp3, (drmp3_uint64)frame_index) ? 1 : 0;
    } else if (dec->fmt == AUDIO_WAV) {
        ok = drwav_seek_to_pcm_frame(&dec->wav, (drwav_uint64)frame_index) ? 1 : 0;
    }
    if (ok) {
        dec->decoded_frames = frame_index;
        return 0;
    }
    return -1;
}

/* ---- OSS /dev/dsp Helpers ---- */
static void dsp_close(player_t *p) {
    if (!p) return;
    if (p->dsp_fd >= 0) {
        close(p->dsp_fd);
        p->dsp_fd = -1;
    }
}

static int dsp_open_configured(uint32_t rate, uint32_t channels, int *out_errno) {
    int fd = open("/dev/dsp", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        if (out_errno) *out_errno = errno;
        return -1;
    }

    int fmt = OSS_AFMT_S16_LE;
    if (ioctl(fd, (int)OSS_SNDCTL_DSP_SETFMT, &fmt) < 0) {
        if (out_errno) *out_errno = errno;
        close(fd);
        return -1;
    }

    int ch = (channels <= 1u) ? 1 : 2;
    if (ioctl(fd, (int)OSS_SNDCTL_DSP_CHANNELS, &ch) < 0) {
        if (out_errno) *out_errno = errno;
        close(fd);
        return -1;
    }

    int spd = (int)rate;
    if (spd < 8000) spd = 8000;
    if (spd > 96000) spd = 96000;
    if (ioctl(fd, (int)OSS_SNDCTL_DSP_SPEED, &spd) < 0) {
        if (out_errno) *out_errno = errno;
        close(fd);
        return -1;
    }

    if (out_errno) *out_errno = 0;
    return fd;
}

static void dsp_probe_startup(player_t *p) {
    int fd = open("/dev/dsp", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        p->dsp_unavailable = 1;
        snprintf(p->dsp_msg, sizeof(p->dsp_msg), "Ses cihazi bulunamadi");
    } else {
        close(fd);
        p->dsp_unavailable = 0;
        p->dsp_msg[0] = '\0';
    }
}

/* ---- Playback Control ---- */
static uint64_t player_audible_frame(const player_t *p) {
    if (!p || !p->dec.open) return 0;
    uint64_t delay_frames = 0;
    if (p->dsp_fd >= 0) {
        int dbytes = 0;
        if (ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_GETODELAY, &dbytes) == 0 && dbytes > 0) {
            /* Kernel audio_stream ring buffer always stores stereo 16-bit frames (4 bytes/frame) */
            delay_frames = (uint64_t)dbytes / 4ull;
        }
    }
    uint64_t frame_bytes = (uint64_t)(p->dec.out_channels ? p->dec.out_channels : 2u) * 2ull;
    uint64_t pending_frames = p->pending_len / frame_bytes;
    uint64_t buffered = delay_frames + pending_frames;
    return (p->dec.decoded_frames > buffered) ? (p->dec.decoded_frames - buffered) : 0;
}

static void player_clear_buffers(player_t *p) {
    p->pending_off = 0;
    p->pending_len = 0;
    p->eof_reached = 0;
    p->eof_since_ms = 0;
    memset(p->vis_target, 0, sizeof(p->vis_target));
}

static void player_stop(player_t *p) {
    dsp_close(p);
    player_clear_buffers(p);
    p->state = PLAY_STOPPED;
    if (p->dec.open) {
        (void)decoder_seek(&p->dec, 0);
    }
}

static void player_pause(player_t *p) {
    if (p->state != PLAY_PLAYING) return;
    uint64_t cur = player_audible_frame(p);
    dsp_close(p);
    player_clear_buffers(p);
    if (p->dec.open) {
        (void)decoder_seek(&p->dec, cur);
    }
    p->state = PLAY_PAUSED;
}

static void player_start_play(player_t *p) {
    if (!p->dec.open) return;

    if (p->eof_reached ||
        (p->dec.total_frames > 0 && p->dec.decoded_frames >= p->dec.total_frames)) {
        (void)decoder_seek(&p->dec, 0);
        player_clear_buffers(p);
    }

    if (p->dsp_fd < 0) {
        int err = 0;
        int fd = dsp_open_configured(p->dec.sample_rate, p->dec.out_channels, &err);
        if (fd < 0) {
            p->dsp_unavailable = 1;
            snprintf(p->dsp_msg, sizeof(p->dsp_msg), "Ses cihazi bulunamadi");
            p->state = PLAY_PAUSED;
            return;
        }
        p->dsp_fd = fd;
        p->dsp_unavailable = 0;
        p->dsp_msg[0] = '\0';
    }

    p->state = PLAY_PLAYING;
}

static void player_toggle_play(player_t *p) {
    if (!p->dec.open) return;
    if (p->state == PLAY_PLAYING) {
        player_pause(p);
    } else {
        player_start_play(p);
    }
}

static void player_load_track(player_t *p, int idx, int auto_play) {
    dsp_close(p);
    player_clear_buffers(p);
    p->state = PLAY_STOPPED;
    decoder_close(&p->dec);

    if (p->count <= 0) {
        p->index = 0;
        return;
    }
    if (idx < 0) idx = 0;
    if (idx >= p->count) idx = p->count - 1;
    p->index = idx;

    if (decoder_open(&p->dec, p->paths[p->index]) == 0 && auto_play) {
        player_start_play(p);
    }
}

static void player_step_track(player_t *p, int delta, int auto_play) {
    if (p->count <= 0) return;
    if (p->count == 1) {
        player_load_track(p, 0, auto_play);
        return;
    }
    int next = (p->index + delta + p->count) % p->count;
    player_load_track(p, next, auto_play);
}

static void player_seek_frame(player_t *p, uint64_t target_frame) {
    if (!p->dec.open) return;
    player_clear_buffers(p);
    if (p->dsp_fd >= 0) {
        (void)ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_RESET, 0);
    }
    (void)decoder_seek(&p->dec, target_frame);
}

static void player_seek_delta_sec(player_t *p, int delta_sec) {
    if (!p->dec.open || p->dec.sample_rate == 0) return;
    uint64_t cur = player_audible_frame(p);
    int64_t delta_frames = (int64_t)delta_sec * (int64_t)p->dec.sample_rate;
    int64_t target = (int64_t)cur + delta_frames;
    if (target < 0) target = 0;
    if (p->dec.total_frames > 0 && (uint64_t)target > p->dec.total_frames) {
        target = (int64_t)p->dec.total_frames;
    }
    player_seek_frame(p, (uint64_t)target);
}

/* ---- Visualizer & PCM Pumping ---- */
static void update_vis_from_pcm(player_t *p, const int16_t *pcm, uint64_t frames, uint32_t ch) {
    if (!pcm || frames == 0 || ch == 0) return;
    uint64_t step = frames / VIS_BARS;
    if (step == 0) step = 1;

    for (int b = 0; b < VIS_BARS; b++) {
        uint64_t start = (uint64_t)b * frames / VIS_BARS;
        uint64_t end = (uint64_t)(b + 1) * frames / VIS_BARS;
        if (end <= start) end = start + 1;
        if (end > frames) end = frames;

        uint32_t peak = 0;
        uint64_t sum = 0;
        uint64_t cnt = 0;
        for (uint64_t f = start; f < end; f++) {
            int32_t s = pcm[f * ch];
            if (ch >= 2u) {
                int32_t s2 = pcm[f * ch + 1u];
                s = (s + s2) / 2;
            }
            uint32_t abs_s = (uint32_t)(s < 0 ? -s : s);
            if (abs_s > peak) peak = abs_s;
            sum += abs_s;
            cnt++;
        }
        uint32_t avg = cnt ? (uint32_t)(sum / cnt) : 0u;
        uint32_t mix = (avg * 7u + peak * 3u) / 10u;
        uint32_t scaled = (mix * 1000u) / 20000u;
        if (scaled > 1000u) scaled = 1000u;
        p->vis_target[b] = scaled;
    }
}

static void step_visualizer(player_t *p, uint64_t now_ms) {
    if (now_ms < p->last_vis_ms + 25ull) return;
    p->last_vis_ms = now_ms;

    for (int b = 0; b < VIS_BARS; b++) {
        uint32_t tgt = (p->state == PLAY_PLAYING) ? p->vis_target[b] : 0u;
        uint32_t cur = p->vis_level[b];
        if (tgt > cur) {
            cur = cur + ((tgt - cur) * 2u + 2u) / 3u;
        } else if (cur > tgt) {
            uint32_t drop = (cur - tgt) / 4u + 18u;
            cur = (cur > drop + tgt) ? (cur - drop) : tgt;
        }
        p->vis_level[b] = cur;

        if (cur >= p->vis_peak[b]) {
            p->vis_peak[b] = cur;
        } else if (p->vis_peak[b] > 14u) {
            p->vis_peak[b] -= 14u;
        } else {
            p->vis_peak[b] = 0u;
        }
    }
}

static void pump_audio(player_t *p, uint64_t now_ms) {
    if (p->state != PLAY_PLAYING || !p->dec.open) return;

    if (p->dsp_fd < 0) {
        p->dsp_unavailable = 1;
        snprintf(p->dsp_msg, sizeof(p->dsp_msg), "Ses cihazi bulunamadi");
        p->state = PLAY_PAUSED;
        return;
    }

    uint32_t ch = p->dec.out_channels ? p->dec.out_channels : 2u;
    size_t frame_bytes = (size_t)ch * 2u;

    for (int iter = 0; iter < 2; iter++) {
        oss_audio_buf_info_t osp;
        memset(&osp, 0, sizeof(osp));
        if (ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_GETOSPACE, &osp) < 0) {
            dsp_close(p);
            p->dsp_unavailable = 1;
            snprintf(p->dsp_msg, sizeof(p->dsp_msg), "Ses cihazi bulunamadi");
            p->state = PLAY_PAUSED;
            return;
        }

        if (p->pending_len == 0 && !p->eof_reached) {
            uint64_t got = decoder_read_s16(&p->dec, CHUNK_FRAMES, p->pcm_buf,
                                            p->scratch_buf,
                                            sizeof(p->scratch_buf) / sizeof(p->scratch_buf[0]));
            if (got == 0) {
                p->eof_reached = 1;
                p->eof_since_ms = now_ms;
            } else {
                size_t bytes = (size_t)got * frame_bytes;
                memcpy(p->pending_bytes, p->pcm_buf, bytes);
                p->pending_off = 0;
                p->pending_len = bytes;
                update_vis_from_pcm(p, p->pcm_buf, got, ch);
            }
        }

        if (p->pending_len > 0) {
            if (osp.bytes <= 0) {
                (void)ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_SYNC, 0);
                break;
            }
            size_t to_write = p->pending_len;
            if ((size_t)osp.bytes < to_write) {
                to_write = ((size_t)osp.bytes / frame_bytes) * frame_bytes;
            }
            if (to_write == 0) {
                (void)ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_SYNC, 0);
                break;
            }
            ssize_t wr = write(p->dsp_fd, p->pending_bytes + p->pending_off, to_write);
            if (wr > 0) {
                p->pending_off += (size_t)wr;
                p->pending_len -= (size_t)wr;
                if (p->pending_len == 0) {
                    p->pending_off = 0;
                }
            } else if (wr < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else {
                dsp_close(p);
                p->dsp_unavailable = 1;
                snprintf(p->dsp_msg, sizeof(p->dsp_msg), "Ses yazma hatasi");
                p->state = PLAY_PAUSED;
                return;
            }
        }

        if (p->eof_reached && p->pending_len == 0) {
            (void)ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_SYNC, 0);
            int dbytes = 0;
            if (ioctl(p->dsp_fd, (int)OSS_SNDCTL_DSP_GETODELAY, &dbytes) < 0 ||
                dbytes <= 256 ||
                (now_ms > p->eof_since_ms + 1500ull)) {
                if (p->count > 1 && p->index + 1 < p->count) {
                    player_load_track(p, p->index + 1, 1);
                } else {
                    player_stop(p);
                }
            }
            break;
        }
    }
}

/* ---- UI Layout & Rendering ---- */
static ui_layout_t compute_layout(const aui_win_t *win) {
    ui_layout_t L;
    int32_t w = (int32_t)win->w;
    int32_t h = (int32_t)win->h;

    L.btn_rescan = (aui_rect_t){w - 82, 8, 72, 28};
    L.hdr_title  = (aui_rect_t){12, 8, (w > 120) ? (w - 104) : 40, 28};

    int32_t body_y = HDR_H;
    int32_t body_h = h - HDR_H - STATUS_H;
    if (body_h < 120) body_h = 120;

    int32_t sb_w = (w >= 620) ? 248 : ((w >= 440) ? 180 : 140);
    L.sidebar   = (aui_rect_t){0, body_y, sb_w, body_h};
    L.list_area = (aui_rect_t){8, body_y + 34, sb_w - 16, body_h - 42};

    int32_t mx = sb_w + 14;
    int32_t mw = w - mx - 14;
    if (mw < 180) mw = 180;
    L.main_area = (aui_rect_t){mx, body_y + 12, mw, body_h - 24};

    int32_t info_h = 98;
    int32_t ctrl_h = 104;
    int32_t vis_y  = L.main_area.y + info_h + 10;
    int32_t vis_h  = L.main_area.h - info_h - ctrl_h - 20;
    if (vis_h < 60) vis_h = 60;

    L.info_card = (aui_rect_t){mx, L.main_area.y, mw, info_h};
    L.vis_card  = (aui_rect_t){mx, vis_y, mw, vis_h};
    L.ctrl_card = (aui_rect_t){mx, vis_y + vis_h + 10, mw, ctrl_h};

    int32_t pb_x = L.ctrl_card.x + 62;
    int32_t pb_w = L.ctrl_card.w - 124;
    if (pb_w < 40) pb_w = 40;
    L.prog_bar = (aui_rect_t){pb_x, L.ctrl_card.y + 18, pb_w, 12};

    int32_t bw_prev = 86;
    int32_t bw_play = 104;
    int32_t bw_stop = 84;
    int32_t bw_next = 86;
    int32_t gap = 8;
    int32_t tot_bw = bw_prev + bw_play + bw_stop + bw_next + gap * 3;
    int32_t bx = L.ctrl_card.x + (L.ctrl_card.w - tot_bw) / 2;
    if (bx < L.ctrl_card.x + 8) bx = L.ctrl_card.x + 8;
    int32_t by = L.ctrl_card.y + 52;
    int32_t bh = 34;

    L.btn_prev = (aui_rect_t){bx, by, bw_prev, bh};
    L.btn_play = (aui_rect_t){bx + bw_prev + gap, by, bw_play, bh};
    L.btn_stop = (aui_rect_t){bx + bw_prev + bw_play + gap * 2, by, bw_stop, bh};
    L.btn_next = (aui_rect_t){bx + bw_prev + bw_play + bw_stop + gap * 3, by, bw_next, bh};
    return L;
}

static void render_sidebar(aui_win_t *win, const player_t *p, const ui_layout_t *L) {
    aui_fill_rect(win, L->sidebar.x, L->sidebar.y, L->sidebar.w, L->sidebar.h, AUI_COL_SURFACE);
    aui_draw_vline(win, L->sidebar.x + L->sidebar.w - 1, L->sidebar.y, L->sidebar.h, AUI_COL_BORDER);

    char hdr[64];
    snprintf(hdr, sizeof(hdr), "Oynatma Listesi (%d)", p->count);
    aui_draw_text_clipped(win, L->sidebar.x + 12, L->sidebar.y + 10,
                          L->sidebar.w - 24, hdr, AUI_COL_TEXT_DIM);
    aui_draw_hline(win, L->sidebar.x + 8, L->sidebar.y + 30, L->sidebar.w - 16, AUI_COL_BORDER);

    if (p->count == 0) {
        aui_draw_text_clipped(win, L->list_area.x + 4, L->list_area.y + 12,
                              L->list_area.w - 8, "Ses dosyasi yok.", AUI_COL_TEXT_DIM);
        aui_draw_text_clipped(win, L->list_area.x + 4, L->list_area.y + 34,
                              L->list_area.w - 8, "MP3 / WAV bekleniyor", AUI_COL_TEXT_MUTED);
        return;
    }

    int vis_rows = L->list_area.h / ITEM_H;
    if (vis_rows < 1) vis_rows = 1;

    for (int row = 0; row < vis_rows; row++) {
        int idx = p->scroll + row;
        if (idx >= p->count) break;

        aui_rect_t ir = {
            L->list_area.x,
            L->list_area.y + row * ITEM_H,
            L->list_area.w,
            ITEM_H - 2
        };
        int active = (idx == p->index);
        int hover = aui_rect_contains(ir, win->mouse_x, win->mouse_y);

        if (active) {
            aui_fill_round_rect(win, ir.x, ir.y, ir.w, ir.h, 4, AUI_COL_ACCENT_BG);
            aui_fill_rect(win, ir.x, ir.y + 3, 3, ir.h - 6, AUI_COL_ACCENT);
        } else if (hover) {
            aui_fill_round_rect(win, ir.x, ir.y, ir.w, ir.h, 4, AUI_COL_SURFACE3);
        }

        char label[256];
        snprintf(label, sizeof(label), "%d. %s", idx + 1, path_basename(p->paths[idx]));
        uint32_t fg = active ? AUI_COL_WHITE : AUI_COL_TEXT;
        aui_draw_text_clipped(win, ir.x + 10, ir.y + (ir.h - AUI_FONT_H) / 2,
                              ir.w - 14, label, fg);
    }
}

static void render_visualizer(aui_win_t *win, const player_t *p, const ui_layout_t *L) {
    aui_rect_t vc = L->vis_card;
    aui_fill_round_rect(win, vc.x, vc.y, vc.w, vc.h, 8, AUI_COL_SURFACE);
    aui_draw_round_rect(win, vc.x, vc.y, vc.w, vc.h, 8, AUI_COL_BORDER);

    const char *st_label = "Haz\xc4\xb1r";
    uint32_t st_col = AUI_COL_TEXT_DIM;
    if (p->dsp_unavailable) {
        st_label = "Ses cihazi bulunamadi";
        st_col = AUI_COL_RED;
    } else if (p->state == PLAY_PLAYING) {
        st_label = "Oynat\xc4\xb1l\xc4\xb1yor";
        st_col = AUI_COL_GREEN;
    } else if (p->state == PLAY_PAUSED) {
        st_label = "Duraklat\xc4\xb1ld\xc4\xb1";
        st_col = AUI_COL_YELLOW;
    } else if (p->dec.open) {
        st_label = "Durduruldu";
    }

    aui_draw_text_clipped(win, vc.x + 14, vc.y + 10, vc.w - 28, st_label, st_col);

    int32_t pad_x = 16;
    int32_t top_y = vc.y + 32;
    int32_t bot_y = vc.y + vc.h - 14;
    int32_t avail_w = vc.w - pad_x * 2;
    int32_t avail_h = bot_y - top_y;
    if (avail_w < VIS_BARS * 3 || avail_h < 20) return;

    int32_t gap = 4;
    int32_t bar_w = (avail_w - (VIS_BARS - 1) * gap) / VIS_BARS;
    if (bar_w < 2) {
        gap = 2;
        bar_w = (avail_w - (VIS_BARS - 1) * gap) / VIS_BARS;
    }
    if (bar_w < 2) bar_w = 2;

    int32_t total_w = VIS_BARS * bar_w + (VIS_BARS - 1) * gap;
    int32_t x0 = vc.x + (vc.w - total_w) / 2;

    for (int b = 0; b < VIS_BARS; b++) {
        int32_t bx = x0 + b * (bar_w + gap);
        /* Subtle baseline track */
        aui_fill_round_rect(win, bx, top_y, bar_w, avail_h, 2, AUI_COL_SURFACE2);

        uint32_t lvl = p->vis_level[b];
        int32_t bh = (int32_t)(((uint64_t)lvl * (uint64_t)avail_h) / 1000ull);
        if (bh < 3 && p->state == PLAY_PLAYING) bh = 3;
        if (bh > avail_h) bh = avail_h;

        if (bh > 0) {
            int32_t by = bot_y - bh;
            uint32_t col = AUI_COL_ACCENT;
            if (lvl > 720u) col = AUI_COL_GREEN;
            else if (lvl > 420u) col = AUI_COL_CYAN;
            aui_fill_round_rect(win, bx, by, bar_w, bh, 2, col);
        }

        uint32_t pk = p->vis_peak[b];
        if (pk > 40u) {
            int32_t ph = (int32_t)(((uint64_t)pk * (uint64_t)avail_h) / 1000ull);
            if (ph > avail_h) ph = avail_h;
            int32_t py = bot_y - ph;
            if (py < top_y) py = top_y;
            aui_fill_rect(win, bx, py, bar_w, 2, AUI_COL_ACCENT_HI);
        }
    }
}

static void render_ui(aui_win_t *win, const player_t *p) {
    ui_layout_t L = compute_layout(win);
    aui_clear(win, AUI_COL_BG);

    /* Top Header */
    aui_fill_rect(win, 0, 0, (int32_t)win->w, HDR_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, HDR_H - 1, (int32_t)win->w, AUI_COL_BORDER);
    aui_draw_text_clipped(win, L.hdr_title.x, L.hdr_title.y + 6, L.hdr_title.w,
                          "Medya Oynat\xc4\xb1" "c\xc4\xb1 (MP3 / WAV)", AUI_COL_TEXT);
    aui_draw_button(win, L.btn_rescan, "Tara", 0,
                    aui_rect_contains(L.btn_rescan, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    /* Left Playlist Sidebar */
    render_sidebar(win, p, &L);

    /* Right Info Card */
    aui_fill_round_rect(win, L.info_card.x, L.info_card.y, L.info_card.w, L.info_card.h, 8, AUI_COL_SURFACE);
    aui_draw_round_rect(win, L.info_card.x, L.info_card.y, L.info_card.w, L.info_card.h, 8,
                        p->dsp_unavailable ? AUI_COL_RED : AUI_COL_BORDER);

    if (p->count == 0) {
        aui_draw_text_clipped(win, L.info_card.x + 16, L.info_card.y + 16, L.info_card.w - 32,
                              "Ses dosyas\xc4\xb1 bulunamad\xc4\xb1.", AUI_COL_TEXT);
        aui_draw_text_clipped(win, L.info_card.x + 16, L.info_card.y + 40, L.info_card.w - 32,
                              "Taranan: /, /belgeler, /indirilenler, /masaustu", AUI_COL_TEXT_DIM);
        aui_draw_text_clipped(win, L.info_card.x + 16, L.info_card.y + 64, L.info_card.w - 32,
                              p->dsp_unavailable ? "Ses cihazi bulunamadi" : "Kullan\xc4\xb1m: medya_r3.elf <dosya.mp3|dosya.wav>",
                              p->dsp_unavailable ? AUI_COL_RED : AUI_COL_ACCENT_HI);
    } else {
        const char *path = p->paths[p->index];
        const char *name = path_basename(path);
        const char *badge = (p->dec.fmt == AUDIO_MP3) ? "MP3" :
                            ((p->dec.fmt == AUDIO_WAV) ? "WAV" : "---");

        aui_rect_t b_rect = {L.info_card.x + 14, L.info_card.y + 14, 42, 22};
        aui_fill_round_rect(win, b_rect.x, b_rect.y, b_rect.w, b_rect.h, 4, AUI_COL_ACCENT_BG);
        aui_draw_round_rect(win, b_rect.x, b_rect.y, b_rect.w, b_rect.h, 4, AUI_COL_ACCENT);
        aui_draw_text_clipped(win, b_rect.x + 9, b_rect.y + 3, b_rect.w - 12, badge, AUI_COL_ACCENT_HI);

        aui_draw_text_clipped(win, b_rect.x + b_rect.w + 10, L.info_card.y + 17,
                              L.info_card.w - b_rect.w - 36, name, AUI_COL_WHITE);

        if (p->dec.open) {
            char meta[160];
            snprintf(meta, sizeof(meta), "%u Hz  |  %s  |  16-bit PCM",
                     p->dec.sample_rate,
                     (p->dec.src_channels == 1u) ? "Mono" : "Stereo");
            aui_draw_text_clipped(win, L.info_card.x + 14, L.info_card.y + 44,
                                  L.info_card.w - 28, meta, AUI_COL_TEXT_DIM);
        } else {
            aui_draw_text_clipped(win, L.info_card.x + 14, L.info_card.y + 44,
                                  L.info_card.w - 28,
                                  p->dec.err[0] ? p->dec.err : "Parca acilamadi",
                                  AUI_COL_RED);
        }

        if (p->dsp_unavailable) {
            aui_draw_text_clipped(win, L.info_card.x + 14, L.info_card.y + 68,
                                  L.info_card.w - 28,
                                  p->dsp_msg[0] ? p->dsp_msg : "Ses cihazi bulunamadi",
                                  AUI_COL_RED);
        } else {
            aui_draw_text_clipped(win, L.info_card.x + 14, L.info_card.y + 68,
                                  L.info_card.w - 28, path, AUI_COL_TEXT_MUTED);
        }
    }

    /* Visualizer Card */
    render_visualizer(win, p, &L);

    /* Controls Card */
    aui_fill_round_rect(win, L.ctrl_card.x, L.ctrl_card.y, L.ctrl_card.w, L.ctrl_card.h, 8, AUI_COL_SURFACE);
    aui_draw_round_rect(win, L.ctrl_card.x, L.ctrl_card.y, L.ctrl_card.w, L.ctrl_card.h, 8, AUI_COL_BORDER);

    uint64_t cur_sec = 0;
    uint64_t tot_sec = 0;
    int32_t fill_w = 0;

    if (p->dec.open && p->dec.sample_rate > 0) {
        uint64_t cur_f = player_audible_frame(p);
        cur_sec = cur_f / p->dec.sample_rate;
        if (p->dec.total_frames > 0) {
            tot_sec = p->dec.total_frames / p->dec.sample_rate;
            if (cur_f > p->dec.total_frames) cur_f = p->dec.total_frames;
            fill_w = (int32_t)((cur_f * (uint64_t)L.prog_bar.w) / p->dec.total_frames);
        }
    }

    char cur_ts[16], tot_ts[16];
    format_mm_ss(cur_sec, cur_ts, sizeof(cur_ts));
    format_mm_ss(tot_sec, tot_ts, sizeof(tot_ts));

    aui_draw_text_clipped(win, L.ctrl_card.x + 14, L.prog_bar.y - 2, 46, cur_ts, AUI_COL_TEXT);
    aui_draw_text_clipped(win, L.prog_bar.x + L.prog_bar.w + 8, L.prog_bar.y - 2, 46, tot_ts, AUI_COL_TEXT_DIM);

    aui_fill_round_rect(win, L.prog_bar.x, L.prog_bar.y, L.prog_bar.w, L.prog_bar.h, 5, AUI_COL_SURFACE3);
    if (fill_w > 0) {
        if (fill_w > L.prog_bar.w) fill_w = L.prog_bar.w;
        aui_fill_round_rect(win, L.prog_bar.x, L.prog_bar.y, fill_w, L.prog_bar.h, 5, AUI_COL_ACCENT);
    }
    if (p->dec.open && p->dec.total_frames > 0) {
        int32_t kx = L.prog_bar.x + fill_w - 4;
        if (kx < L.prog_bar.x) kx = L.prog_bar.x;
        if (kx + 8 > L.prog_bar.x + L.prog_bar.w) kx = L.prog_bar.x + L.prog_bar.w - 8;
        aui_fill_round_rect(win, kx, L.prog_bar.y - 2, 8, L.prog_bar.h + 4, 3, AUI_COL_WHITE);
    }

    aui_draw_button(win, L.btn_prev, "|< \xc3\x96nce", 0,
                    aui_rect_contains(L.btn_prev, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_play,
                    (p->state == PLAY_PLAYING) ? "Duraklat" : "Oynat",
                    (p->state == PLAY_PLAYING),
                    aui_rect_contains(L.btn_play, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);
    aui_draw_button(win, L.btn_stop, "Durdur", 0,
                    aui_rect_contains(L.btn_stop, win->mouse_x, win->mouse_y), AUI_COL_RED);
    aui_draw_button(win, L.btn_next, "Sonra >|", 0,
                    aui_rect_contains(L.btn_next, win->mouse_x, win->mouse_y), AUI_COL_ACCENT);

    /* Bottom Status Bar */
    int32_t sy = (int32_t)win->h - STATUS_H;
    aui_fill_rect(win, 0, sy, (int32_t)win->w, STATUS_H, AUI_COL_SURFACE);
    aui_draw_hline(win, 0, sy, (int32_t)win->w, AUI_COL_BORDER);

    char left_st[384];
    if (p->dsp_unavailable) {
        snprintf(left_st, sizeof(left_st), "Ses cihazi bulunamadi (/dev/dsp)");
    } else if (p->count > 0) {
        snprintf(left_st, sizeof(left_st), "[%d/%d] %.*s",
                 p->index + 1, p->count, 200, p->paths[p->index]);
    } else {
        snprintf(left_st, sizeof(left_st), "0 parca  |  /, /belgeler, /indirilenler, /masaustu");
    }

    const char *right_st = "Bosluk: Oynat  |  <-/->: Sar";
    int32_t rw = (int32_t)aui_utf8_cols(right_st) * AUI_FONT_W;
    int32_t rx = (int32_t)win->w - rw - 10;
    if (rx < 200) rx = 200;
    int32_t ty = sy + (STATUS_H - AUI_FONT_H) / 2;

    aui_draw_text_clipped(win, 10, ty, rx - 20, left_st,
                          p->dsp_unavailable ? AUI_COL_RED : AUI_COL_TEXT_DIM);
    aui_draw_text_clipped(win, rx, ty, (int32_t)win->w - rx - 8, right_st, AUI_COL_ACCENT_HI);
}

static void clamp_sidebar_scroll(player_t *p, const ui_layout_t *L) {
    int vis_rows = L->list_area.h / ITEM_H;
    if (vis_rows < 1) vis_rows = 1;
    int max_sc = p->count - vis_rows;
    if (max_sc < 0) max_sc = 0;
    if (p->scroll < 0) p->scroll = 0;
    if (p->scroll > max_sc) p->scroll = max_sc;
}

static void ensure_selected_visible(player_t *p, const ui_layout_t *L) {
    int vis_rows = L->list_area.h / ITEM_H;
    if (vis_rows < 1) vis_rows = 1;
    if (p->index < p->scroll) p->scroll = p->index;
    if (p->index >= p->scroll + vis_rows) p->scroll = p->index - vis_rows + 1;
    clamp_sidebar_scroll(p, L);
}

int main(int argc, char **argv) {
    const char *arg1 = (argc >= 2) ? argv[1] : NULL;

    aui_win_t win;
    if (aui_open(&win, "Medya Oynat\xc4\xb1" "c\xc4\xb1 (Ring-3)", 780, 480) < 0) {
        fprintf(stderr, "[medya_r3] aui_open failed\n");
        return 1;
    }

    player_t *p = (player_t *)calloc(1, sizeof(player_t));
    if (!p) {
        aui_close(&win);
        return 1;
    }
    p->dsp_fd = -1;

    dsp_probe_startup(p);
    playlist_scan_all(p, arg1);
    if (p->count > 0) {
        int auto_play = (arg1 && arg1[0] && !p->dsp_unavailable) ? 1 : 0;
        player_load_track(p, 0, auto_play);
    }

    render_ui(&win, p);
    aui_present(&win);

    while (win.open) {
        arctian_gfx_event_t ev;
        int timeout_ms = (p->state == PLAY_PLAYING) ? 12 : 32;
        int rc = aui_poll(&win, &ev, timeout_ms);
        int need_redraw = 0;

        if (rc > 0) {
            for (int n = 0; n < 32; n++) {
                ui_layout_t L = compute_layout(&win);
                switch (ev.type) {
                    case ARCTIAN_EV_RESIZE:
                        clamp_sidebar_scroll(p, &L);
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_MOVE:
                        need_redraw = 1;
                        break;

                    case ARCTIAN_EV_MOUSE_WHEEL:
                        if (aui_rect_contains(L.sidebar, ev.x, ev.y) && ev.delta != 0) {
                            p->scroll += (ev.delta > 0) ? -2 : 2;
                            clamp_sidebar_scroll(p, &L);
                            need_redraw = 1;
                        }
                        break;

                    case ARCTIAN_EV_MOUSE_DOWN:
                        if (ev.delta == 1) {
                            if (aui_rect_contains(L.btn_rescan, ev.x, ev.y)) {
                                playlist_scan_all(p, arg1);
                                if (p->count > 0 && !p->dec.open) {
                                    player_load_track(p, 0, 0);
                                }
                                ensure_selected_visible(p, &L);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_prev, ev.x, ev.y)) {
                                player_step_track(p, -1, 1);
                                ensure_selected_visible(p, &L);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_play, ev.x, ev.y)) {
                                player_toggle_play(p);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_stop, ev.x, ev.y)) {
                                player_stop(p);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.btn_next, ev.x, ev.y)) {
                                player_step_track(p, +1, 1);
                                ensure_selected_visible(p, &L);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.prog_bar, ev.x, ev.y) &&
                                       p->dec.open && p->dec.total_frames > 0) {
                                int32_t rel = ev.x - L.prog_bar.x;
                                if (rel < 0) rel = 0;
                                if (rel > L.prog_bar.w) rel = L.prog_bar.w;
                                uint64_t tgt = ((uint64_t)rel * p->dec.total_frames) / (uint64_t)L.prog_bar.w;
                                player_seek_frame(p, tgt);
                                need_redraw = 1;
                            } else if (aui_rect_contains(L.list_area, ev.x, ev.y) && p->count > 0) {
                                int row = (ev.y - L.list_area.y) / ITEM_H;
                                int idx = p->scroll + row;
                                if (idx >= 0 && idx < p->count) {
                                    player_load_track(p, idx, 1);
                                    ensure_selected_visible(p, &L);
                                    need_redraw = 1;
                                }
                            }
                        }
                        break;

                    case ARCTIAN_EV_KEY_DOWN: {
                        uint32_t low = (ev.key >= 'A' && ev.key <= 'Z') ? (ev.key + 32u) : ev.key;
                        if (low == 'q' || ev.key == AUI_KEY_ESC) {
                            win.open = 0;
                        } else if (ev.key == ' ') {
                            player_toggle_play(p);
                            need_redraw = 1;
                        } else if (low == 's') {
                            player_stop(p);
                            need_redraw = 1;
                        } else if (low == 'p' || ev.key == AUI_KEY_UP) {
                            player_step_track(p, -1, (p->state == PLAY_PLAYING));
                            ensure_selected_visible(p, &L);
                            need_redraw = 1;
                        } else if (low == 'n' || ev.key == AUI_KEY_DOWN) {
                            player_step_track(p, +1, (p->state == PLAY_PLAYING));
                            ensure_selected_visible(p, &L);
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_LEFT) {
                            player_seek_delta_sec(p, -5);
                            need_redraw = 1;
                        } else if (ev.key == AUI_KEY_RIGHT) {
                            player_seek_delta_sec(p, +5);
                            need_redraw = 1;
                        } else if (low == 'r') {
                            playlist_scan_all(p, arg1);
                            ensure_selected_visible(p, &L);
                            need_redraw = 1;
                        }
                        break;
                    }

                    default:
                        break;
                }
                if (!win.open) break;
                if (aui_poll(&win, &ev, 0) <= 0) break;
            }
        }

        if (!win.open) break;

        uint64_t now_ms = aui_now_ms();
        pump_audio(p, now_ms);
        step_visualizer(p, now_ms);

        if (p->state == PLAY_PLAYING && now_ms >= p->last_ui_ms + 33ull) {
            need_redraw = 1;
        } else if (p->state != PLAY_PLAYING) {
            for (int b = 0; b < VIS_BARS; b++) {
                if (p->vis_level[b] > 0 || p->vis_peak[b] > 0) {
                    need_redraw = 1;
                    break;
                }
            }
        }

        if (need_redraw) {
            p->last_ui_ms = now_ms;
            render_ui(&win, p);
            aui_present(&win);
        }
    }

    dsp_close(p);
    decoder_close(&p->dec);
    free(p);
    aui_close(&win);
    return 0;
}
