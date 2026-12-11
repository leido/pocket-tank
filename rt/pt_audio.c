/* pt_audio.c - the mixer's output to an ALSA device.
 *
 * common/audio.c mixes: the tank's side calls audio_play under a lock, and
 * here a thread asks the simulator's callback for frames (it renders them into
 * the stream) and writes them to the device. 16 kHz mono s16; PipeWire, behind
 * the "default" pcm, resamples it for the WM8962.
 *
 * The device is let go after 5 s of silence, as the ES8311 port powers its
 * codec down: PipeWire suspends the sink. While it is down a period is mixed
 * now and then to hear whether a cue began, and put back when none did.
 *
 * PT_RT_AUDIO_DEVICE names another pcm; PT_RT_AUDIO=off is silence.
 */
#define _GNU_SOURCE

#include "pt_internal.h"

#include <alsa/asoundlib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RING_FRAMES 16384
#define IDLE_MS     5000
#define MIX_MAX     512      /* frames a mix is asked for at most */
#define REOPEN_TRIES 20

struct SDL_AudioStream {
    SDL_AudioSpec spec;
    SDL_AudioStreamCallback cb;
    void *ud;
    pthread_mutex_t mx;      /* held across the callback and audio_play: the mixer's own rule */
    int16_t *ring;           /* what the callback put and the thread has not written */
    int rd, wr;              /* frames, round the ring */
    pthread_t th;
    bool threaded;
};

static int g_period = 256;   /* frames a mix is asked for: SDL's sample-frames hint, 16 ms at 16 kHz */

void pt_audio_period(int frames) { if (frames >= 64 && frames <= MIX_MAX) g_period = frames; }

SDL_AudioStream *pt_audio_open(const SDL_AudioSpec *spec, SDL_AudioStreamCallback cb, void *ud) {
    const char *off = getenv("PT_RT_AUDIO");
    if (off && !strcmp(off, "off")) return NULL;
    struct SDL_AudioStream *st = calloc(1, sizeof *st);
    if (!st) return NULL;
    st->spec = *spec; st->cb = cb; st->ud = ud;
    st->ring = malloc(RING_FRAMES * 2);
    if (!st->ring || pthread_mutex_init(&st->mx, NULL)) { free(st->ring); free(st); return NULL; }
    return st;
}

void pt_audio_lock(SDL_AudioStream *st) { if (st) pthread_mutex_lock(&st->mx); }
void pt_audio_unlock(SDL_AudioStream *st) { if (st) pthread_mutex_unlock(&st->mx); }

bool pt_audio_put(SDL_AudioStream *st, const void *buf, int len) {
    if (!st || !st->ring || len <= 0) return false;
    const int16_t *s = buf;
    for (int n = len / 2; n > 0; n--, s++) {              /* a full ring drops its oldest frame, never the cue */
        st->ring[st->wr] = *s; st->wr = (st->wr + 1) % RING_FRAMES;
        if (st->wr == st->rd) st->rd = (st->rd + 1) % RING_FRAMES;
    }
    return true;
}

/* the simulator's callback mixes up to `need` frames; they are taken out into out (zeros where it put none).
   Says whether any of them has sound. */
static bool mix(SDL_AudioStream *st, int need, int16_t *out) {
    pthread_mutex_lock(&st->mx);
    int before = st->rd;
    st->cb(st->ud, st, need * 2, 0);
    int have = (st->wr - before + RING_FRAMES) % RING_FRAMES, take = have < need ? have : need;
    bool loud = false;
    for (int i = 0; i < take; i++) { int16_t s = st->ring[(before + i) % RING_FRAMES]; out[i] = s; loud |= s != 0; }
    for (int i = take; i < need; i++) out[i] = 0;
    st->rd = (before + take) % RING_FRAMES;
    pthread_mutex_unlock(&st->mx);
    return loud;
}

static void *audio_main(void *arg) {
    struct SDL_AudioStream *st = arg;
    const char *dev = getenv("PT_RT_AUDIO_DEVICE");
    if (!dev || !*dev) dev = "default";
    int rate = st->spec.freq > 0 ? st->spec.freq : 16000;
    int chunk = g_period * 2 < MIX_MAX ? g_period * 2 : MIX_MAX;   /* two periods: a full buffer's worth at a time */
    int16_t *out = malloc(MIX_MAX * 2);
    if (!out) return NULL;
    for (int tries = 0; tries < REOPEN_TRIES; tries++) {
        snd_pcm_t *pcm = NULL;
        int err = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_PLAYBACK, 0);
        if (err < 0) { fprintf(stderr, "pt: sound off: ALSA '%s': %s\n", dev, snd_strerror(err)); break; }
        err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, chunk * 1000000 / rate);
        if (err < 0) { fprintf(stderr, "pt: sound off: '%s': %s\n", dev, snd_strerror(err)); snd_pcm_close(pcm); break; }
        fprintf(stderr, "pt: sound: %s, %d Hz mono s16\n", dev, rate);
        bool up = false;           /* prepared or running: frames may be written */
        int idle_ms = 0;           /* the silence since the last cue */
        for (;;) {
            if (up) {
                int ready = snd_pcm_wait(pcm, 20);
                if (ready < 0 && snd_pcm_recover(pcm, ready, 1) < 0) break;
                snd_pcm_sframes_t avail = snd_pcm_avail(pcm);
                if (avail < 0) { if (snd_pcm_recover(pcm, avail, 1) < 0) break; continue; }
                int n = avail < chunk ? (int)avail : chunk;
                if (n <= 0) continue;
                bool loud = mix(st, n, out);
                idle_ms = loud ? 0 : idle_ms + n * 1000 / rate;
                snd_pcm_sframes_t wrote = snd_pcm_writei(pcm, out, (snd_pcm_uframes_t)n);
                if (wrote < 0 && snd_pcm_recover(pcm, wrote, 1) < 0) break;
                if (!loud && idle_ms >= IDLE_MS && snd_pcm_drop(pcm) == 0) { up = false; idle_ms = 0; }
            } else {
                /* the device is down: a mix is made to hear whether a cue began; silence is put back */
                int probe = g_period < MIX_MAX ? g_period : MIX_MAX;
                if (mix(st, probe, out)) {
                    if (snd_pcm_prepare(pcm) < 0) break;
                    if (snd_pcm_writei(pcm, out, (snd_pcm_uframes_t)probe) < 0) break;
                    up = true; idle_ms = 0;
                } else usleep(4000);
            }
        }
        fprintf(stderr, "pt: sound: '%s' lost (%s), opening it again\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        usleep(300000);
    }
    free(out);
    return NULL;
}

void pt_audio_resume(SDL_AudioStream *st) {
    if (!st || st->threaded) return;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);   /* ALSA's configuration and PipeWire's plugin work on it */
    st->threaded = pthread_create(&st->th, &attr, audio_main, st) == 0;
    pthread_attr_destroy(&attr);
}
