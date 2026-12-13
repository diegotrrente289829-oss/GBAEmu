#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim(char *s) {
    char *p = s;
    while (*p && isspace((unsigned char)*p)) ++p;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
}

void gba_config_load(EmuConfig *cfg, const char *path) {
    if (!cfg) {
        return;
    }
    cfg->scale = 4;
    cfg->fullscreen = false;
    cfg->aspect_mode = ASPECT_3_2;
    cfg->video_filter = VIDEO_FILTER_NEAREST;
    cfg->audio_enabled = true;
    cfg->audio_volume = 100;
    cfg->music_volume = 100;
    cfg->sfx_volume = 100;
    cfg->language = LANG_ENGLISH;
    cfg->pad_layout = PAD_LAYOUT_XBOX;
    cfg->pad_move_mode = PAD_MOVE_BOTH;
    cfg->lt_as_r = true;
    cfg->roll_on_y = true;
    cfg->last_rom[0] = '\0';
    cfg->minish_easy_mode = false;
    cfg->minish_respawn_at_death = false;

    if (!path) {
        return;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }

    bool legacy_linear = false;
    bool have_video_filter = false;
    bool have_music_volume = false;
    bool have_sfx_volume = false;
    char line[768];
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *semi = strchr(line, ';');
        if (semi) *semi = '\0';

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';

        char *key = line;
        char *val = eq + 1;
        trim(key);
        trim(val);

        if (strcmp(key, "scale") == 0) {
            int v = atoi(val);
            if (v >= 2 && v <= 8) cfg->scale = v;
        } else if (strcmp(key, "fullscreen") == 0) {
            cfg->fullscreen = (atoi(val) != 0);
        } else if (strcmp(key, "aspect_mode") == 0) {
            cfg->aspect_mode = (strcmp(val, "16_9_stretch") == 0) ? ASPECT_16_9_STRETCH : ASPECT_3_2;
        } else if (strcmp(key, "video_filter") == 0) {
            have_video_filter = true;
            if (strcmp(val, "linear") == 0) cfg->video_filter = VIDEO_FILTER_LINEAR;
            else if (strcmp(val, "pixelart") == 0) cfg->video_filter = VIDEO_FILTER_PIXELART;
            else if (strcmp(val, "scale2x") == 0) cfg->video_filter = VIDEO_FILTER_SCALE2X;
            else cfg->video_filter = VIDEO_FILTER_NEAREST;
        } else if (strcmp(key, "linear_filter") == 0) {
            legacy_linear = (atoi(val) != 0);
        } else if (strcmp(key, "audio_enabled") == 0) {
            cfg->audio_enabled = (atoi(val) != 0);
        } else if (strcmp(key, "audio_volume") == 0) {
            int v = atoi(val);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            cfg->audio_volume = v;
        } else if (strcmp(key, "music_volume") == 0) {
            have_music_volume = true;
            int v = atoi(val);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            cfg->music_volume = v;
        } else if (strcmp(key, "sfx_volume") == 0) {
            have_sfx_volume = true;
            int v = atoi(val);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            cfg->sfx_volume = v;
        } else if (strcmp(key, "roll_on_y") == 0) {
            cfg->roll_on_y = (atoi(val) != 0);
        } else if (strcmp(key, "language") == 0) {
            if (strcmp(val, "it") == 0 || strcmp(val, "italian") == 0 ||
                strcmp(val, "italiano") == 0) {
                cfg->language = LANG_ITALIAN;
            } else {
                cfg->language = LANG_ENGLISH;
            }
        } else if (strcmp(key, "pad_layout") == 0) {
            if (strcmp(val, "playstation") == 0) cfg->pad_layout = PAD_LAYOUT_PLAYSTATION;
            else if (strcmp(val, "classic") == 0) cfg->pad_layout = PAD_LAYOUT_CLASSIC;
            else cfg->pad_layout = PAD_LAYOUT_XBOX;
        } else if (strcmp(key, "pad_move_mode") == 0) {
            if (strcmp(val, "stick") == 0) cfg->pad_move_mode = PAD_MOVE_STICK;
            else if (strcmp(val, "dpad") == 0) cfg->pad_move_mode = PAD_MOVE_DPAD;
            else cfg->pad_move_mode = PAD_MOVE_BOTH;
        } else if (strcmp(key, "lt_as_r") == 0) {
            cfg->lt_as_r = (atoi(val) != 0);
        } else if (strcmp(key, "last_rom") == 0) {
            snprintf(cfg->last_rom, sizeof(cfg->last_rom), "%s", val);
        } else if (strcmp(key, "easy_mode") == 0 || strcmp(key, "minish_easy_mode") == 0) {
            cfg->minish_easy_mode = (atoi(val) != 0);
        } else if (strcmp(key, "respawn_at_death") == 0 ||
                   strcmp(key, "minish_respawn_at_death") == 0) {
            cfg->minish_respawn_at_death = (atoi(val) != 0);
        }
    }
    fclose(f);

    /* Old configs only had the linear_filter boolean. */
    if (!have_video_filter && legacy_linear) {
        cfg->video_filter = VIDEO_FILTER_LINEAR;
    }
    /* Old configs had a single global volume. If the user had turned it down
       (often to tame the music), treat that value as the music level and
       restore the master/effects so weapons and effects stay audible. */
    if (!have_music_volume && !have_sfx_volume && cfg->audio_volume < 100) {
        cfg->music_volume = cfg->audio_volume;
        cfg->sfx_volume = 100;
        cfg->audio_volume = 100;
    }
}

bool gba_config_save(const EmuConfig *cfg, const char *path) {
    if (!cfg || !path) {
        return false;
    }
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }

    const char *layout_str = "xbox";
    if (cfg->pad_layout == PAD_LAYOUT_PLAYSTATION) layout_str = "playstation";
    else if (cfg->pad_layout == PAD_LAYOUT_CLASSIC) layout_str = "classic";

    const char *move_str = "both";
    if (cfg->pad_move_mode == PAD_MOVE_STICK) move_str = "stick";
    else if (cfg->pad_move_mode == PAD_MOVE_DPAD) move_str = "dpad";

    const char *filter_str = "nearest";
    if (cfg->video_filter == VIDEO_FILTER_LINEAR) filter_str = "linear";
    else if (cfg->video_filter == VIDEO_FILTER_PIXELART) filter_str = "pixelart";
    else if (cfg->video_filter == VIDEO_FILTER_SCALE2X) filter_str = "scale2x";

    fprintf(f, "# GBAEmu configuration (language: en = English, it = Italiano)\n");
    fprintf(f, "language = %s\n", cfg->language == LANG_ITALIAN ? "it" : "en");
    fprintf(f, "scale = %d\n", cfg->scale);
    fprintf(f, "fullscreen = %d\n", cfg->fullscreen ? 1 : 0);
    fprintf(f, "aspect_mode = %s\n", cfg->aspect_mode == ASPECT_16_9_STRETCH ? "16_9_stretch" : "3_2");
    fprintf(f, "video_filter = %s\n", filter_str);
    fprintf(f, "linear_filter = %d\n", cfg->video_filter == VIDEO_FILTER_LINEAR ? 1 : 0);
    fprintf(f, "audio_enabled = %d\n", cfg->audio_enabled ? 1 : 0);
    fprintf(f, "audio_volume = %d\n", cfg->audio_volume);
    fprintf(f, "music_volume = %d\n", cfg->music_volume);
    fprintf(f, "sfx_volume = %d\n", cfg->sfx_volume);
    fprintf(f, "pad_layout = %s\n", layout_str);
    fprintf(f, "pad_move_mode = %s\n", move_str);
    fprintf(f, "lt_as_r = %d\n", cfg->lt_as_r ? 1 : 0);
    fprintf(f, "roll_on_y = %d\n", cfg->roll_on_y ? 1 : 0);
    fprintf(f, "easy_mode = %d\n", cfg->minish_easy_mode ? 1 : 0);
    fprintf(f, "respawn_at_death = %d\n", cfg->minish_respawn_at_death ? 1 : 0);
    if (cfg->last_rom[0]) {
        fprintf(f, "last_rom = %s\n", cfg->last_rom);
    }
    fclose(f);
    return true;
}
