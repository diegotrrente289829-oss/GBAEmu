#ifndef GBA_MENU_H
#define GBA_MENU_H

#include "config.h"

#include <SDL3/SDL.h>
#include <stdbool.h>

typedef enum {
    MENU_ACTION_NONE = 0,
    MENU_ACTION_APPLY_VIDEO,
    MENU_ACTION_APPLY_AUDIO,
    MENU_ACTION_APPLY_CONFIG,
    MENU_ACTION_APPLY_PAUSE,
    MENU_ACTION_LOAD_ROM,
    MENU_ACTION_IMPORT_SAVE,
    MENU_ACTION_SAVE_STATE,
    MENU_ACTION_LOAD_STATE,
    MENU_ACTION_RESET_GAME,
    MENU_ACTION_SAVE_CONFIG,
    MENU_ACTION_QUIT,
    MENU_ACTION_CLOSE
} MenuAction;

typedef struct {
    bool open;
    bool paused;
    int selected;
    char status_msg[128];
    uint64_t status_expire_ns;
} EmuMenu;

void gba_menu_init(EmuMenu *menu);
void gba_menu_set_status(EmuMenu *menu, const char *msg);

/* Handles keyboard/gamepad navigation inside the F1 settings menu. */
MenuAction gba_menu_handle_key(EmuMenu *menu, EmuConfig *cfg, SDL_Scancode key, int dir);

/* Draws the F1 settings overlay at 480x320 logical resolution.
   is_minish_cap gates the Easy Mode / Respawn values (Minish Cap only). */
void gba_menu_render(const EmuMenu *menu, const EmuConfig *cfg, SDL_Renderer *ren, bool pad_connected, bool is_minish_cap);

#endif /* GBA_MENU_H */
