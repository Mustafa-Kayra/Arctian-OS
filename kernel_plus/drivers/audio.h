#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

typedef enum {
    AUDIO_BACKEND_NONE = 0,
    AUDIO_BACKEND_HDA,
    AUDIO_BACKEND_VIRTIO_SND,
    AUDIO_BACKEND_AC97,
    AUDIO_BACKEND_PCSPK
} audio_backend_t;

int      audio_init(void);

int      audio_present(void);
int      audio_play_wav(const void *data, uint32_t len);
void     audio_stop(void);
int      audio_is_playing(void);
int      audio_set_volume(int percent);
int      audio_volume(void);
void     audio_service(void);
const char *audio_last_error(void);
uint32_t audio_sample_rate(void);

audio_backend_t audio_backend(void);
const char     *audio_backend_name(void);

/* Streaming PCM API (for /dev/dsp, WPE WebKit, games/players) */
int      audio_stream_open(uint32_t rate, int channels, int bits);
int      audio_stream_write(const void *data, uint32_t bytes);
void     audio_stream_close(void);
uint32_t audio_stream_free(void);
uint32_t audio_stream_buffered(void);
int      audio_stream_active(void);

/* Multi-stream software PCM mixer (up to AUDIO_MIX_SLOTS concurrent streams -> 48 kHz S16_LE stereo) */
#define AUDIO_MIX_SLOTS      8
#define AUDIO_MIX_RING_BYTES 32768u
#define AUDIO_MIX_OUT_RATE   48000u

typedef struct {
    uint8_t *ring;       /* 32 KB PCM ring buffer in slot input format */
    uint32_t head;       /* read byte offset */
    uint32_t tail;       /* write byte offset */
    uint32_t count;      /* buffered input bytes */
    uint32_t rate;       /* input sample rate (Hz) */
    uint8_t  channels;   /* 1 (mono) or 2 (stereo) */
    uint8_t  bits;       /* 8 (U8) or 16 (S16_LE) */
    uint8_t  active;     /* 1 if slot is allocated/open */
    uint8_t  started;    /* 1 once PCM data has been written */
    uint32_t phase_fp;   /* 16.16 fixed-point resampling phase */
    int16_t  cur_l;      /* current resampler frame L */
    int16_t  cur_r;      /* current resampler frame R */
    int16_t  next_l;     /* lookahead resampler frame L */
    int16_t  next_r;     /* lookahead resampler frame R */
    uint8_t  have_cur;   /* 1 if cur_l/cur_r valid */
    uint8_t  have_next;  /* 1 if next_l/next_r valid */
} audio_mix_slot_t;

int      audio_mix_open(uint32_t rate, uint8_t channels, uint8_t bits);
int      audio_mix_write(int slot_id, const void *data, uint32_t bytes);
void     audio_mix_close(int slot_id);
uint32_t audio_mix_buffered(int slot_id);
uint32_t audio_mix_free(int slot_id);
int      audio_mix_reconfig(int slot_id, uint32_t rate, uint8_t channels, uint8_t bits);

int      audio_power_v11_selftest(void);

#endif /* AUDIO_H */
