#include "menu.h"

#include <stdio.h>
#include <string.h>

enum {
    ITEM_LANGUAGE = 0,
    ITEM_ASPECT,
    ITEM_FILTER,
    ITEM_SCALE,
    ITEM_FULLSCREEN,
    ITEM_AUDIO,
    ITEM_VOLUME,
    ITEM_MUSIC_VOL,
    ITEM_SFX_VOL,
    ITEM_PAD_LAYOUT,
    ITEM_PAD_MOVE,
    ITEM_ROLL,
    ITEM_EASY_MODE,
    ITEM_RESPAWN,
    ITEM_LOAD_ROM,
    ITEM_IMPORT_SAVE,
    ITEM_SAVE_STATE,
    ITEM_LOAD_STATE,
    ITEM_RESET_GAME,
    ITEM_PAUSE,
    ITEM_SAVE_CONFIG,
    ITEM_EXIT,
    ITEM_COUNT
};

void gba_menu_init(EmuMenu *menu) {
    if (!menu) {
        return;
    }
    memset(menu, 0, sizeof(*menu));
}

void gba_menu_set_status(EmuMenu *menu, const char *msg) {
    if (!menu || !msg) {
        return;
    }
    snprintf(menu->status_msg, sizeof(menu->status_msg), "%s", msg);
    menu->status_expire_ns = SDL_GetTicksNS() + 4000000000ull;
}

MenuAction gba_menu_handle_key(EmuMenu *menu, EmuConfig *cfg, SDL_Scancode key, int dir) {
    if (!menu || !cfg) {
        return MENU_ACTION_NONE;
    }

    if (key == SDL_SCANCODE_F1 || key == SDL_SCANCODE_ESCAPE) {
        menu->open = false;
        return MENU_ACTION_CLOSE;
    }
    if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_W) {
        menu->selected = (menu->selected - 1 + ITEM_COUNT) % ITEM_COUNT;
        return MENU_ACTION_NONE;
    }
    if (key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_S) {
        menu->selected = (menu->selected + 1) % ITEM_COUNT;
        return MENU_ACTION_NONE;
    }

    int delta = dir;
    if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_A) delta = -1;
    else if (key == SDL_SCANCODE_RIGHT || key == SDL_SCANCODE_D) delta = 1;
    else if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE) delta = 1;

    if (delta == 0) {
        return MENU_ACTION_NONE;
    }

    switch (menu->selected) {
        case ITEM_LANGUAGE:
            cfg->language = (cfg->language == LANG_ENGLISH) ? LANG_ITALIAN : LANG_ENGLISH;
            return MENU_ACTION_APPLY_CONFIG;
        case ITEM_ASPECT:
            cfg->aspect_mode = (cfg->aspect_mode == ASPECT_3_2) ? ASPECT_16_9_STRETCH : ASPECT_3_2;
            return MENU_ACTION_APPLY_VIDEO;
        case ITEM_FILTER:
            cfg->video_filter = (EmuVideoFilter)(((int)cfg->video_filter + delta + 4) % 4);
            return MENU_ACTION_APPLY_VIDEO;
        case ITEM_SCALE:
            cfg->scale += delta;
            if (cfg->scale < 2) cfg->scale = 8;
            if (cfg->scale > 8) cfg->scale = 2;
            return MENU_ACTION_APPLY_VIDEO;
        case ITEM_FULLSCREEN:
            cfg->fullscreen = !cfg->fullscreen;
            return MENU_ACTION_APPLY_VIDEO;
        case ITEM_AUDIO:
            cfg->audio_enabled = !cfg->audio_enabled;
            return MENU_ACTION_APPLY_AUDIO;
        case ITEM_VOLUME:
            cfg->audio_volume += delta * 10;
            if (cfg->audio_volume < 0) cfg->audio_volume = 100;
            if (cfg->audio_volume > 100) cfg->audio_volume = 0;
            return MENU_ACTION_APPLY_AUDIO;
        case ITEM_MUSIC_VOL:
            cfg->music_volume += delta * 10;
            if (cfg->music_volume < 0) cfg->music_volume = 100;
            if (cfg->music_volume > 100) cfg->music_volume = 0;
            return MENU_ACTION_APPLY_AUDIO;
        case ITEM_SFX_VOL:
            cfg->sfx_volume += delta * 10;
            if (cfg->sfx_volume < 0) cfg->sfx_volume = 100;
            if (cfg->sfx_volume > 100) cfg->sfx_volume = 0;
            return MENU_ACTION_APPLY_AUDIO;
        case ITEM_PAD_LAYOUT:
            cfg->pad_layout = (PadLayout)(((int)cfg->pad_layout + delta + 3) % 3);
            return MENU_ACTION_APPLY_CONFIG;
        case ITEM_PAD_MOVE:
            cfg->pad_move_mode = (PadMoveMode)(((int)cfg->pad_move_mode + delta + 3) % 3);
            return MENU_ACTION_APPLY_CONFIG;
        case ITEM_ROLL: {
            int mode = (cfg->lt_as_r ? 1 : 0) | (cfg->roll_on_y ? 2 : 0);
            static const int order[4] = {3, 2, 1, 0};
            int idx = 0;
            for (int k = 0; k < 4; ++k) if (order[k] == mode) { idx = k; break; }
            idx = (idx + (delta > 0 ? 1 : 3)) & 3;
            mode = order[idx];
            cfg->lt_as_r = (mode & 1) != 0;
            cfg->roll_on_y = (mode & 2) != 0;
            return MENU_ACTION_APPLY_CONFIG;
        }
        case ITEM_EASY_MODE:
            cfg->minish_easy_mode = !cfg->minish_easy_mode;
            return MENU_ACTION_APPLY_CONFIG;
        case ITEM_RESPAWN:
            cfg->minish_respawn_at_death = !cfg->minish_respawn_at_death;
            return MENU_ACTION_APPLY_CONFIG;
        case ITEM_LOAD_ROM:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE || delta == 1) {
                return MENU_ACTION_LOAD_ROM;
            }
            break;
        case ITEM_IMPORT_SAVE:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE || delta == 1) {
                return MENU_ACTION_IMPORT_SAVE;
            }
            break;
        case ITEM_SAVE_STATE:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE) {
                return MENU_ACTION_SAVE_STATE;
            }
            break;
        case ITEM_LOAD_STATE:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE) {
                return MENU_ACTION_LOAD_STATE;
            }
            break;
        case ITEM_RESET_GAME:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE) {
                menu->open = false;
                return MENU_ACTION_RESET_GAME;
            }
            break;
        case ITEM_PAUSE:
            menu->paused = !menu->paused;
            return MENU_ACTION_APPLY_PAUSE;
        case ITEM_SAVE_CONFIG:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE) {
                return MENU_ACTION_SAVE_CONFIG;
            }
            break;
        case ITEM_EXIT:
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_SPACE) {
                return MENU_ACTION_QUIT;
            }
            break;
        default:
            break;
    }
    return MENU_ACTION_NONE;
}

static const char *layout_name(PadLayout l) {
    switch (l) {
        case PAD_LAYOUT_PLAYSTATION: return "PlayStation";
        case PAD_LAYOUT_CLASSIC:     return "Classic GBA";
        default:                     return "Xbox";
    }
}

static const char *move_name(const EmuConfig *cfg, PadMoveMode m) {
    bool it = (cfg->language == LANG_ITALIAN);
    switch (m) {
        case PAD_MOVE_STICK: return it ? "Solo stick" : "Stick only";
        case PAD_MOVE_DPAD:  return it ? "Solo D-Pad" : "D-Pad only";
        default:             return it ? "Stick + D-Pad" : "Stick + D-Pad";
    }
}

static const char *filter_name(const EmuConfig *cfg) {
    bool it = (cfg->language == LANG_ITALIAN);
    switch (cfg->video_filter) {
        case VIDEO_FILTER_LINEAR:   return it ? "Morbido (lineare)" : "Smooth (Linear)";
        case VIDEO_FILTER_PIXELART: return it ? "Pixel Art" : "Pixel Art";
        case VIDEO_FILTER_SCALE2X:  return it ? "HD 2x (nitido)" : "HD 2x (Sharp)";
        default:                    return it ? "Nitido (vicini)" : "Sharp (Nearest)";
    }
}

static const char *roll_name(const EmuConfig *cfg) {
    bool it = (cfg->language == LANG_ITALIAN);
    if (cfg->lt_as_r && cfg->roll_on_y) return it ? "LT + Y (+ RB)" : "LT + Y (+ RB)";
    if (cfg->roll_on_y)                 return it ? "Y (+ RB)" : "Y (+ RB)";
    if (cfg->lt_as_r)                   return it ? "LT (+ RB)" : "LT (+ RB)";
    return it ? "Solo RB" : "RB only";
}

void gba_menu_render(const EmuMenu *menu, const EmuConfig *cfg, SDL_Renderer *ren, bool pad_connected, bool is_minish_cap) {
    if (!menu || !menu->open || !cfg || !ren) {
        return;
    }
    bool it = (cfg->language == LANG_ITALIAN);

    SDL_SetRenderLogicalPresentation(ren, 480, 320, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    SDL_SetRenderDrawColor(ren, 8, 12, 20, 215);
    SDL_FRect bg = {20.0f, 10.0f, 440.0f, 300.0f};
    SDL_RenderFillRect(ren, &bg);

    SDL_SetRenderDrawColor(ren, 90, 190, 120, 255);
    SDL_RenderRect(ren, &bg);

    SDL_SetRenderDrawColor(ren, 120, 240, 150, 255);
    SDL_RenderDebugText(ren, 34.0f, 18.0f, it ? "GBAEMU - IMPOSTAZIONI (F1 / ESC per chiudere)"
                                             : "GBAEMU SETTINGS (F1 / ESC to close)");

    char pad_line[80];
    snprintf(pad_line, sizeof(pad_line), "%s",
             it ? (pad_connected ? "Controller: connesso (Xbox / PlayStation)"
                                 : "Controller: nessuno (tastiera)")
                : (pad_connected ? "Controller: Connected (Xbox / PlayStation)"
                                 : "Controller: None (using keyboard)"));
    SDL_SetRenderDrawColor(ren, 180, 210, 230, 255);
    SDL_RenderDebugText(ren, 34.0f, 32.0f, pad_line);

    const char *labels_en[ITEM_COUNT] = {
        "Language",
        "Aspect Ratio",
        "Scaling Filter",
        "Window Scale",
        "Fullscreen (F11)",
        "Audio",
        "Master Volume (+/-)",
        "Music Volume ([ ])",
        "Effects Volume (, .)",
        "Controller Layout",
        "Movement Input",
        "Roll Buttons",
        "Easy Mode (heal)",
        "Respawn on Death",
        "> Load ROM (.gba)...",
        "> Import Save...",
        "> Save State (F5)",
        "> Load State (F8)",
        "> Reset Game",
        "> Pause (P)",
        "> Save Config",
        "> Exit Emulator"
    };
    const char *labels_it[ITEM_COUNT] = {
        "Lingua",
        "Rapporto aspetto",
        "Filtro scala",
        "Dimensione finestra",
        "Schermo intero (F11)",
        "Audio",
        "Volume generale (+/-)",
        "Volume musica ([ ])",
        "Volume effetti (, .)",
        "Layout controller",
        "Movimento",
        "Tasti rotolata",
        "Modalità Facile (cura)",
        "Rinasci alla morte",
        "> Carica ROM (.gba)...",
        "> Importa salvataggio...",
        "> Salva stato (F5)",
        "> Carica stato (F8)",
        "> Riavvia gioco",
        "> Pausa (P)",
        "> Salva impostazioni",
        "> Esci dall'emulatore"
    };
    const char **labels = it ? labels_it : labels_en;

    char values[ITEM_COUNT][48];
    snprintf(values[ITEM_LANGUAGE], 48, "%s", it ? "Italiano" : "English");
    snprintf(values[ITEM_ASPECT], 48, "%s",
             cfg->aspect_mode == ASPECT_16_9_STRETCH ? "16:9 Stretched" : "3:2 Original");
    snprintf(values[ITEM_FILTER], 48, "%s", filter_name(cfg));
    snprintf(values[ITEM_SCALE], 48, "%dx", cfg->scale);
    snprintf(values[ITEM_FULLSCREEN], 48, "%s", cfg->fullscreen ? "Yes" : "No");
    snprintf(values[ITEM_AUDIO], 48, "%s",
             cfg->audio_enabled ? (it ? "Attivo" : "On") : (it ? "Disattivo" : "Muted"));
    snprintf(values[ITEM_VOLUME], 48, "%d%%", cfg->audio_volume);
    snprintf(values[ITEM_MUSIC_VOL], 48, "%d%%", cfg->music_volume);
    snprintf(values[ITEM_SFX_VOL], 48, "%d%%", cfg->sfx_volume);
    snprintf(values[ITEM_PAD_LAYOUT], 48, "%s", layout_name(cfg->pad_layout));
    snprintf(values[ITEM_PAD_MOVE], 48, "%s", move_name(cfg, cfg->pad_move_mode));
    snprintf(values[ITEM_ROLL], 48, "%s", roll_name(cfg));
    if (!is_minish_cap) {
        snprintf(values[ITEM_EASY_MODE], 48, "%s", it ? "Solo Minish Cap" : "Minish Cap only");
        snprintf(values[ITEM_RESPAWN], 48, "%s", it ? "Solo Minish Cap" : "Minish Cap only");
    } else {
        snprintf(values[ITEM_EASY_MODE], 48, "%s",
                 cfg->minish_easy_mode ? (it ? "Attivo" : "On") : (it ? "Disattivo" : "Off"));
        snprintf(values[ITEM_RESPAWN], 48, "%s",
                 cfg->minish_respawn_at_death ? (it ? "Attivo" : "On") : (it ? "Disattivo" : "Off"));
    }
    snprintf(values[ITEM_PAUSE], 48, "%s",
             menu->paused ? (it ? "Attivo" : "On") : (it ? "Disattivo" : "Off"));
    values[ITEM_LOAD_ROM][0] = '\0';
    values[ITEM_IMPORT_SAVE][0] = '\0';
    values[ITEM_SAVE_STATE][0] = '\0';
    values[ITEM_LOAD_STATE][0] = '\0';
    values[ITEM_RESET_GAME][0] = '\0';
    values[ITEM_SAVE_CONFIG][0] = '\0';
    values[ITEM_EXIT][0] = '\0';

    float y = 40.0f;
    for (int i = 0; i < ITEM_COUNT; ++i) {
        if (i == menu->selected) {
            SDL_SetRenderDrawColor(ren, 45, 110, 70, 220);
            SDL_FRect row = {30.0f, y - 2.0f, 420.0f, 10.5f};
            SDL_RenderFillRect(ren, &row);
        }
        SDL_SetRenderDrawColor(ren, i == menu->selected ? 255 : 220,
                               i == menu->selected ? 255 : 225,
                               i == menu->selected ? 180 : 230, 255);
        SDL_RenderDebugText(ren, 36.0f, y, labels[i]);
        if (values[i][0]) {
            SDL_RenderDebugText(ren, 232.0f, y, values[i]);
        }
        y += 11.0f;
    }

    if (menu->status_msg[0] && SDL_GetTicksNS() < menu->status_expire_ns) {
        SDL_SetRenderDrawColor(ren, 255, 230, 110, 255);
        SDL_RenderDebugText(ren, 34.0f, 290.0f, menu->status_msg);
    } else {
        SDL_SetRenderDrawColor(ren, 160, 175, 190, 255);
        SDL_RenderDebugText(ren, 34.0f, 290.0f,
                            it ? "Su/Giu: seleziona | Sin/Dx/Invio: cambia"
                               : "Up/Down: select | Left/Right/Enter: change");
    }
}
