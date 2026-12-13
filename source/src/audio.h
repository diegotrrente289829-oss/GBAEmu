#ifndef GBA_AUDIO_H
#define GBA_AUDIO_H

#include "bus.h"
#include "hw.h"

#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdbool.h>

#define GBA_AUDIO_SAMPLE_RATE 32768
#define GBA_FIFO_CAP 32

typedef struct {
    int8_t buf[GBA_FIFO_CAP];
    int head;
    int tail;
    int count;
    int8_t current_sample;
} GbaFifo;

/* PSG channel state (channels 1-4: square, square, wave, noise). */
typedef struct {
    bool active;
    bool pending_trigger;
    int prev_trigger;
    int prev_length_load;
    int duty_step;    /* square: 0..7, wave: sample index 0..31 */
    int phase_cycles; /* cycles accumulated toward the next step */
    int length_counter;
    int length_acc;
    int env_vol;      /* 0..15 */
    int env_acc;
    int sweep_acc;    /* channel 1 only */
    uint32_t lfsr;    /* channel 4 only */
} GbaPsgChannel;

typedef struct {
    GbaBus *bus;
    GbaHw *hw;
    GbaFifo fifo[2];
    GbaPsgChannel psg[4];

    uint32_t sample_cycles;
    SDL_AudioStream *stream;
    int16_t frame_buf[2048];
    int frame_samples;
    int volume;    /* master 0..100 */
    int vol_music; /* DirectSound FIFO A/B 0..100 */
    int vol_sfx;   /* PSG channels 1-4 0..100 */

    /* Diagnostics: how often DirectSound asked for a sample while its FIFO
       was already empty (that is what sounds like a buzz/hold on real HW). */
    uint32_t fifo_underruns[2];

    /* Output conditioning: removes DC offset, tames aliasing hiss and
       softly limits peaks instead of hard clipping. */
    float hp_x_l, hp_x_r;
    float hp_y_l, hp_y_r;
    float lp_l, lp_r;
    float lp2_l, lp2_r;

    /* On the GBA DirectSound carries both the soundtrack and short sounds
       such as Link's voice, so the Music slider attenuates them together. */
} GbaAudio;

void gba_audio_init(GbaAudio *audio, GbaBus *bus, GbaHw *hw);
void gba_audio_reset(GbaAudio *audio);
void gba_audio_open_sdl(GbaAudio *audio);
void gba_audio_close_sdl(GbaAudio *audio);

/* Avanza il mixer audio di 'cycles' cicli CPU e invia i campioni a SDL3. */
void gba_audio_step(GbaAudio *audio, int cycles, bool fast_forward);
void gba_audio_flush_frame(GbaAudio *audio, bool fast_forward);

#endif /* GBA_AUDIO_H */
