#ifndef GBA_CONFIG_H
#define GBA_CONFIG_H

#include <stdbool.h>

typedef enum {
    ASPECT_3_2 = 0,
    ASPECT_16_9_STRETCH = 1
} EmuAspectMode;

typedef enum {
    LANG_ENGLISH = 0,
    LANG_ITALIAN
} EmuLanguage;

typedef enum {
    PAD_LAYOUT_XBOX = 0,
    PAD_LAYOUT_PLAYSTATION,
    PAD_LAYOUT_CLASSIC
} PadLayout;

typedef enum {
    PAD_MOVE_BOTH = 0,
    PAD_MOVE_STICK,
    PAD_MOVE_DPAD
} PadMoveMode;

typedef enum {
    VIDEO_FILTER_NEAREST = 0,  /* crisp, integer-scaled pixels */
    VIDEO_FILTER_LINEAR,       /* smooth (slightly blurry) */
    VIDEO_FILTER_PIXELART,     /* SDL sharp pixel-art scaling */
    VIDEO_FILTER_SCALE2X       /* software 2x edge-smoothing (HD) */
} EmuVideoFilter;

typedef struct {
    int scale;
    bool fullscreen;
    EmuAspectMode aspect_mode;
    EmuVideoFilter video_filter;
    bool audio_enabled;
    int audio_volume;  /* master 0..100 */
    int music_volume;  /* DirectSound music 0..100 */
    int sfx_volume;    /* PSG sound effects 0..100 */
    EmuLanguage language;
    PadLayout pad_layout;
    PadMoveMode pad_move_mode;
    bool lt_as_r; /* left trigger acts as R (roll in Zelda) */
    bool roll_on_y; /* Y/Triangle also acts as R (fallback roll button) */
    char last_rom[512]; /* last successfully loaded ROM: auto-loaded on startup */
    bool minish_easy_mode; /* Minish Cap only: keep health topped up */
    bool minish_respawn_at_death; /* Minish Cap only: restore a recent snapshot on death */
} EmuConfig;

void gba_config_load(EmuConfig *cfg, const char *path);
bool gba_config_save(const EmuConfig *cfg, const char *path);

#endif /* GBA_CONFIG_H */
