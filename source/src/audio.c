#include "audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fifo_reset(GbaFifo *f) {
    f->head = 0;
    f->tail = 0;
    f->count = 0;
    f->current_sample = 0;
}

static void fifo_push_word(GbaFifo *f, uint32_t word) {
    for (int i = 0; i < 4; ++i) {
        if (f->count < GBA_FIFO_CAP) {
            f->buf[f->tail] = (int8_t)((word >> (i * 8)) & 0xFFu);
            f->tail = (f->tail + 1) % GBA_FIFO_CAP;
            f->count++;
        }
    }
}

static void fifo_pop_sample(GbaFifo *f) {
    if (f->count > 0) {
        f->current_sample = f->buf[f->head];
        f->head = (f->head + 1) % GBA_FIFO_CAP;
        f->count--;
    }
}

static void on_audio_timer_overflow(void *ctx, int timer_id) {
    GbaAudio *audio = (GbaAudio *)ctx;
    uint16_t soundcnt_h = gba_io_read16(audio->bus, 0x082u);

    for (int ch = 0; ch < 2; ++ch) {
        int assigned_timer = (ch == 0) ? ((soundcnt_h >> 10) & 1u) : ((soundcnt_h >> 14) & 1u);
        if (assigned_timer == timer_id) {
            if (getenv("GBAEMU_DMA_TRACE")) {
                fprintf(stderr, "fifo pop ch=%d timer_id=%d count_before=%d SOUNDCNT_H=0x%04X\n",
                        ch, timer_id, audio->fifo[ch].count,
                        gba_io_read16(audio->bus, 0x082u));
            }
            if (audio->fifo[ch].count == 0) {
                audio->fifo_underruns[ch]++;
            }
            fifo_pop_sample(&audio->fifo[ch]);
            if (audio->fifo[ch].count <= 16) {
                gba_hw_dma_on_fifo(audio->hw, ch);
            }
        }
    }
}

static void on_fifo_write(void *ctx, int fifo_id, uint32_t word) {
    GbaAudio *audio = (GbaAudio *)ctx;
    if (fifo_id == 0 || fifo_id == 1) {
        fifo_push_word(&audio->fifo[fifo_id], word);
    }
}

static void on_soundcnt_h_write(void *ctx, uint16_t val) {
    GbaAudio *audio = (GbaAudio *)ctx;
    if (val & (1u << 11)) fifo_reset(&audio->fifo[0]);
    if (val & (1u << 15)) fifo_reset(&audio->fifo[1]);
}

/* 16-bit writes to the PSG trigger registers latch a pending trigger, so a
   trigger bit set and cleared again between two audio samples is not lost.
   Trigger registers: SOUND1CNT_X=0x064, SOUND2CNT_H=0x06C,
   SOUND3CNT_X=0x074, SOUND4CNT_H=0x07C. */
static void on_sound_write(void *ctx, uint32_t offset, uint16_t val) {
    static const uint32_t trig_off[4] = {0x064u, 0x06Cu, 0x074u, 0x07Cu};
    GbaAudio *audio = (GbaAudio *)ctx;
    if (!(val & 0x8000u)) return;
    for (int ch = 0; ch < 4; ++ch) {
        if (offset == trig_off[ch]) {
            audio->psg[ch].pending_trigger = true;
            return;
        }
    }
}

void gba_audio_init(GbaAudio *audio, GbaBus *bus, GbaHw *hw) {
    if (!audio) {
        return;
    }
    memset(audio, 0, sizeof(*audio));
    audio->bus = bus;
    audio->hw = hw;
    hw->audio_ctx = audio;
    hw->audio_timer_cb = on_audio_timer_overflow;
    bus->audio_ctx = audio;
    bus->fifo_write = on_fifo_write;
    bus->soundcnt_h_write = on_soundcnt_h_write;
    bus->sound_write = on_sound_write;
    audio->volume = 100;
    audio->vol_music = 100;
    audio->vol_sfx = 100;
}

void gba_audio_reset(GbaAudio *audio) {
    if (!audio) {
        return;
    }
    fifo_reset(&audio->fifo[0]);
    fifo_reset(&audio->fifo[1]);
    memset(audio->psg, 0, sizeof(audio->psg));
    audio->sample_cycles = 0;
    audio->frame_samples = 0;
    audio->hp_x_l = audio->hp_x_r = 0.0f;
    audio->hp_y_l = audio->hp_y_r = 0.0f;
    audio->lp_l = audio->lp_r = 0.0f;
    audio->lp2_l = audio->lp2_r = 0.0f;
    if (audio->stream) {
        SDL_FlushAudioStream(audio->stream);
    }
}

void gba_audio_open_sdl(GbaAudio *audio) {
    if (!audio) {
        return;
    }
    SDL_AudioSpec spec;
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = GBA_AUDIO_SAMPLE_RATE;
    audio->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (audio->stream) {
        if (!SDL_ResumeAudioStreamDevice(audio->stream)) {
            fprintf(stderr, "Audio: could not resume stream: %s\n", SDL_GetError());
        }
    } else {
        fprintf(stderr, "Audio: could not open playback device: %s\n", SDL_GetError());
    }
}

void gba_audio_close_sdl(GbaAudio *audio) {
    if (audio && audio->stream) {
        SDL_DestroyAudioStream(audio->stream);
        audio->stream = NULL;
    }
}

static uint16_t io16(const GbaAudio *audio, uint32_t off) {
    return gba_io_read16(audio->bus, off);
}

/* SOUNDCNT_L master volume: 0=mute, 1=100%, 2=50%, 3=25%.
   4..7 are reserved; several games write 7, so treat those as 100%. */
static int psg_master_percent(int v) {
    switch (v) {
        case 0: return 0;
        case 2: return 50;
        case 3: return 25;
        default: return 100;
    }
}

/* SOUND3CNT_H wave volume: 0=mute, 1=100%, 2=50%, 3=25%. */
static int wave_percent(int code) {
    switch (code & 3) {
        case 0: return 0;
        case 2: return 50;
        case 3: return 25;
        default: return 100;
    }
}

/* Advances all four PSG channels by one output sample (512 CPU cycles) and
   mixes them into the L/R outputs. Channel registers are read live from I/O so
   8/16/32-bit game writes all take effect; trigger writes are additionally
   latched through the bus sound_write callback. */
static void psg_step_sample(GbaAudio *audio, int32_t *outL, int32_t *outR) {
    /* Trigger registers: SOUND1CNT_X, SOUND2CNT_H, SOUND3CNT_X, SOUND4CNT_H.
       Envelope/length registers: NR12, NR22, none (wave), NR42. */
    static const uint32_t trig_off[4] = {0x064u, 0x06Cu, 0x074u, 0x07Cu};
    static const int env_off[4] = {0x062, 0x068, -1, 0x078};
    /* Noise clock period in CPU cycles: 16777216 / (524288 / r / 2^s)
       with r = 8,16,32,48,64,80,96,112.  Using the raw r values here used
       to run the LFSR 8x too fast, which is exactly the harsh "buzz" heard
       whenever a noise-based sound effect played. */
    static const int noise_div[8] = {256, 512, 1024, 1536, 2048, 2560, 3072, 3584};
    static const int duty_high[4] = {1, 2, 4, 6};

    uint16_t cntL = io16(audio, 0x080u);
    uint16_t cntH = io16(audio, 0x082u);
    uint16_t cntX = io16(audio, 0x084u);
    bool master = (cntX & 0x80u) != 0;

    int masterR = psg_master_percent((int)(cntL & 7u));
    int masterL = psg_master_percent((int)((cntL >> 4) & 7u));
    int psgPct;
    switch (cntH & 3u) {
        case 0: psgPct = 25; break;
        case 1: psgPct = 50; break;
        default: psgPct = 100; break;
    }

    int enR = (int)((cntL >> 8) & 0xFu);
    int enL = (int)((cntL >> 12) & 0xFu);

    if (master && getenv("GBAEMU_AUDIO_TRACE")) {
        static int traced = 0;
        if (!traced) {
            traced = 1;
            FILE *f = fopen("audio_trace.txt", "a");
            if (f) {
                fprintf(f, "SOUNDCNT_L=0x%04X SOUNDCNT_H=0x%04X SOUNDCNT_X=0x%04X\n",
                        cntL, cntH, cntX);
                fclose(f);
            }
        }
    }

    int status = 0;
    for (int ch = 0; ch < 4; ++ch) {
        GbaPsgChannel *c = &audio->psg[ch];
        uint16_t trigReg = io16(audio, trig_off[ch]);
        int trig = (trigReg >> 15) & 1;
        bool triggered = c->pending_trigger || (trig && !c->prev_trigger);
        c->pending_trigger = false;
        c->prev_trigger = trig;

        uint16_t envReg = (env_off[ch] >= 0) ? io16(audio, (uint32_t)env_off[ch]) : 0u;

        int lenLoad;
        int lenMax;
        if (ch == 2) {
            lenLoad = (int)audio->bus->io[0x071u];              /* NR31, 8 bit */
            lenMax = 256;
        } else {
            lenLoad = (int)(envReg & 0x3Fu);                    /* NRx1, 6 bit */
            lenMax = 64;
        }
        if (lenLoad != c->prev_length_load) {
            c->prev_length_load = lenLoad;
            c->length_counter = lenMax - lenLoad;
        }

        if (triggered) {
            c->active = true;
            c->duty_step = 0;
            c->phase_cycles = 0;
            c->length_acc = 0;
            c->env_acc = 0;
            c->sweep_acc = 0;
            c->length_counter = lenMax - lenLoad;
            if (ch == 2) {
                /* Wave channel: DAC enable is bit 7 of SOUND3CNT_L. */
                c->env_vol = 15;
                if ((audio->bus->io[0x070u] & 0x80u) == 0u) c->active = false;
            } else {
                c->env_vol = (int)((envReg >> 12) & 0xFu);
                /* DAC is off when volume and envelope bits are all zero. */
                if ((envReg & 0xF8u) == 0u) c->active = false;
            }
            if (ch == 3) c->lfsr = 0x7FFFu;
        }
        if (!c->active) {
            continue;
        }
        /* The game can silence a channel by turning its DAC off (NRx2 upper
           five bits = 0, or NR30 bit 7 for wave) without retriggering it.
           Re-check every sample so a sound never gets stuck on. */
        if (ch == 2) {
            if ((audio->bus->io[0x070u] & 0x80u) == 0u) {
                c->active = false;
                continue;
            }
        } else if ((envReg & 0xF8u) == 0u) {
            c->active = false;
            continue;
        }
        status |= (1 << ch);

        bool lenEn = ((trigReg >> 14) & 1) != 0;
        c->length_acc += 512;
        while (c->length_acc >= 65536) {
            c->length_acc -= 65536;
            if (lenEn && c->length_counter > 0) {
                c->length_counter--;
                if (c->length_counter == 0) {
                    c->active = false;
                    status &= ~(1 << ch);
                }
            }
        }
        if (!c->active) {
            continue;
        }

        if (ch != 2) {
            /* Envelope lives in NR12/NR22/NR42, not in the trigger register. */
            int period = (int)((envReg >> 8) & 7u);
            int dir = (int)((envReg >> 11) & 1u);
            if (period > 0) {
                c->env_acc += 512;
                int interval = period * 262144;
                while (c->env_acc >= interval) {
                    c->env_acc -= interval;
                    if (dir) { if (c->env_vol < 15) c->env_vol++; }
                    else if (c->env_vol > 0) c->env_vol--;
                }
            }
        }

        if (ch == 0) {
            uint16_t sctl = io16(audio, 0x060u);
            int shift = (int)(sctl & 7u);
            int sdir = (int)((sctl >> 3) & 1u);
            int stime = (int)((sctl >> 4) & 7u);
            if (shift > 0 && stime > 0) {
                c->sweep_acc += 512;
                int interval = stime * 131072;
                while (c->sweep_acc >= interval && c->active) {
                    c->sweep_acc -= interval;
                    int freq = (int)(io16(audio, 0x064u) & 0x7FFu);
                    int delta = freq >> shift;
                    int nf = sdir ? freq - delta : freq + delta;
                    if (nf < 0 || nf > 2047) {
                        c->active = false;
                        status &= ~(1 << ch);
                        break;
                    }
                    uint16_t cur = io16(audio, 0x064u);
                    gba_io_write16_raw(audio->bus, 0x064u,
                                       (uint16_t)((cur & ~0x7FFu) | (uint16_t)nf));
                }
            }
            if (!c->active) {
                continue;
            }
        }

        int32_t value = 0;
        if (ch == 0 || ch == 1) {
            int freq = (int)(trigReg & 0x7FFu);
            int step = (2048 - freq) * 16;
            if (step < 16) step = 16;
            c->phase_cycles += 512;
            while (c->phase_cycles >= step) {
                c->phase_cycles -= step;
                c->duty_step = (c->duty_step + 1) & 7;
            }
            uint16_t dutyReg = (ch == 0) ? io16(audio, 0x062u) : io16(audio, 0x068u);
            int duty = (int)((dutyReg >> 6) & 3u);
            value = (c->duty_step < duty_high[duty]) ? c->env_vol : -c->env_vol;
        } else if (ch == 2) {
            /* Frequency is split between NR33 (0x073) and NR34 (0x074). */
            int freq = (int)audio->bus->io[0x073u] | (((int)trigReg & 7) << 8);
            int step = (2048 - freq) * 8;
            if (step < 16) step = 16;
            c->phase_cycles += 512;
            while (c->phase_cycles >= step) {
                c->phase_cycles -= step;
                c->duty_step = (c->duty_step + 1) & 31;
            }
            /* Wave bank select is bit 6 of SOUND3CNT_L (0x070). */
            int bank = (audio->bus->io[0x070u] >> 6) & 1;
            uint8_t byte = audio->bus->io[0x090u + (uint32_t)(bank * 16) + (uint32_t)(c->duty_step >> 1)];
            int nib = (c->duty_step & 1) ? (int)(byte & 0xFu) : (int)((byte >> 4) & 0xFu);
            int volPct = wave_percent(audio->bus->io[0x072u] >> 5);
            value = ((nib - 8) * 2 * volPct) / 100;
        } else {
            int step = noise_div[trigReg & 7u] << ((trigReg >> 4) & 0xFu);
            if (step < 8) step = 8;
            c->phase_cycles += 512;
            while (c->phase_cycles >= step) {
                c->phase_cycles -= step;
                if ((trigReg >> 3) & 1u) {
                    /* 7-bit mode: taps are bit 0 and bit 6. */
                    int fb = (int)((c->lfsr ^ (c->lfsr >> 6)) & 1u);
                    c->lfsr = ((c->lfsr >> 1) | ((uint32_t)fb << 6)) & 0x7Fu;
                } else {
                    /* 15-bit mode: taps are bit 0 and bit 1. A single-tap
                       shift register would loop with a short period and sound
                       like a buzz instead of white noise. */
                    int fb = (int)((c->lfsr ^ (c->lfsr >> 1)) & 1u);
                    c->lfsr = ((c->lfsr >> 1) | ((uint32_t)fb << 14)) & 0x7FFFu;
                }
            }
            value = (c->lfsr & 1u) ? -c->env_vol : c->env_vol;
        }

        if (master && value != 0) {
            /* PSG gain: the 4-bit channels need a boost so sound effects are
               not buried under DirectSound music, while four channels at full
               volume still fit the limiter knee with headroom to spare. */
            int32_t scaled = value * 512;
            int32_t common = (int32_t)psgPct * audio->vol_sfx / 100;
            if (enR & (1 << ch)) *outR += scaled * masterR * common / 10000;
            if (enL & (1 << ch)) *outL += scaled * masterL * common / 10000;
        }
    }

    if (!master) status = 0;
    audio->bus->io[0x084u] = (uint8_t)((audio->bus->io[0x084u] & 0x80u) | (uint8_t)status);
}

/* Gentle knee limiter: leaves normal levels untouched and rounds off loud
   peaks instead of digitally clipping (which sounds like harsh buzz). */
static inline int32_t soft_limit(int32_t x) {
    const int32_t knee = 24000;
    const int32_t range = 8000;
    if (x > knee) {
        x = knee + (x - knee) * range / (x - knee + range);
    } else if (x < -knee) {
        x = -knee + (x + knee) * range / (-knee - x + range);
    }
    return x;
}

void gba_audio_step(GbaAudio *audio, int cycles, bool fast_forward) {
    if (!audio->stream || fast_forward) {
        return;
    }
    audio->sample_cycles += (uint32_t)cycles;
    /* 16777216 Hz / 32768 Hz = 512 cicli per campione */
    while (audio->sample_cycles >= 512u) {
        audio->sample_cycles -= 512u;

        uint16_t soundcnt_x = gba_io_read16(audio->bus, 0x084u);
        int32_t left = 0;
        int32_t right = 0;

        if (soundcnt_x & 0x80u) {
            uint16_t cnt_h = gba_io_read16(audio->bus, 0x082u);
            /* DirectSound A/B master volume: bit 2 (A) / bit 3 (B):
               0 = 50%, 1 = 100%. 8-bit signed samples scaled to full range. */
            int32_t gainA = (cnt_h & (1u << 2)) ? 256 : 128;
            int32_t gainB = (cnt_h & (1u << 3)) ? 256 : 128;
            int32_t a = (int32_t)audio->fifo[0].current_sample * gainA;
            int32_t b = (int32_t)audio->fifo[1].current_sample * gainB;
            int32_t ds_l = 0;
            int32_t ds_r = 0;

            if (cnt_h & (1u << 8))  ds_r += a;
            if (cnt_h & (1u << 9))  ds_l += a;
            if (cnt_h & (1u << 12)) ds_r += b;
            if (cnt_h & (1u << 13)) ds_l += b;

            /* DirectSound is the soundtrack on the GBA. Its volume is a plain
               linear multiplier: any dynamic processing here makes the slider
               unpredictable and adds a buzzing amplitude modulation. */
            left += ds_l * audio->vol_music / 100;
            right += ds_r * audio->vol_music / 100;
        }

        psg_step_sample(audio, &left, &right);

        /* User volume. */
        left = (left * audio->volume) / 100;
        right = (right * audio->volume) / 100;

        /* DC blocker (~20 Hz high-pass) removes the constant offset that
           otherwise makes the output hum and eats headroom. */
        float xl = (float)left;
        float hp_l = xl - audio->hp_x_l + 0.996f * audio->hp_y_l;
        audio->hp_x_l = xl;
        audio->hp_y_l = hp_l;
        float xr = (float)right;
        float hp_r = xr - audio->hp_x_r + 0.996f * audio->hp_y_r;
        audio->hp_x_r = xr;
        audio->hp_y_r = hp_r;

        /* Two-stage low-pass (~8 kHz, -12 dB/oct) softens the aliased
           square/noise edges that otherwise sound like a buzz. */
        audio->lp_l += 0.8f * (hp_l - audio->lp_l);
        audio->lp_r += 0.8f * (hp_r - audio->lp_r);
        audio->lp2_l += 0.8f * (audio->lp_l - audio->lp2_l);
        audio->lp2_r += 0.8f * (audio->lp_r - audio->lp2_r);

        /* A little headroom before the limiter keeps normal music clean. */
        left = (int32_t)(audio->lp2_l * 0.8f);
        right = (int32_t)(audio->lp2_r * 0.8f);

        left = soft_limit(left);
        right = soft_limit(right);

        if (left > 32767) left = 32767;
        if (left < -32768) left = -32768;
        if (right > 32767) right = 32767;
        if (right < -32768) right = -32768;

        if (audio->frame_samples + 2 <= (int)(sizeof(audio->frame_buf) / sizeof(audio->frame_buf[0]))) {
            audio->frame_buf[audio->frame_samples++] = (int16_t)left;
            audio->frame_buf[audio->frame_samples++] = (int16_t)right;
        }
    }
}

void gba_audio_flush_frame(GbaAudio *audio, bool fast_forward) {
    if (!audio->stream) {
        audio->frame_samples = 0;
        return;
    }
    if (!fast_forward && audio->frame_samples > 0) {
        /* Dropout fix: instead of silently discarding frames once ~100 ms is
           queued (audible flicker/crackle), flush the whole SDL queue only
           when it has genuinely run away past ~1 second of audio. */
        int queued = SDL_GetAudioStreamQueued(audio->stream);
        if (queued > GBA_AUDIO_SAMPLE_RATE * 4) {
            SDL_FlushAudioStream(audio->stream);
        }
        SDL_PutAudioStreamData(audio->stream, audio->frame_buf,
                               audio->frame_samples * (int)sizeof(int16_t));
    }
    audio->frame_samples = 0;
}
