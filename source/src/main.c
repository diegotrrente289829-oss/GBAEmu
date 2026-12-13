#include "audio.h"
#include "bios.h"
#include "bus.h"
#include "config.h"
#include "cpu.h"
#include "eeprom.h"
#include "hw.h"
#include "menu.h"
#include "ppu.h"
#include "rom.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    GbaRom *rom;
    GbaBus *bus;
    GbaHw *hw;
    GbaPpu *ppu;
    GbaCpu *cpu;
    GbaEeprom *eeprom;
    GbaAudio *audio;
    EmuMenu *menu;
    EmuConfig *cfg;
    bool *rom_loaded;
    char config_path[512];
    char saves_root[512];
    char sram_path[512];
    char state_path[512];
} AppState;

/* Minish Cap health in EWRAM, in eighths of a heart (max 0xA0 = 20 hearts). */
#define MINISH_HEALTH_ADDR 0x02002AEAu
#define MINISH_MAX_HEALTH_ADDR 0x02002AEBu

typedef struct {
    GbaCpu cpu;
    GbaBus bus;
    GbaHw hw;
    GbaPpu ppu;
} GbaSnapshot;

/* Save-state file: core state plus the battery save data. Pointers inside the
   structs are process-local, so they are cleared on disk and rebound on load. */
typedef struct {
    char magic[4];
    uint32_t version;
    char game_code[8];
    char title[16];
    uint32_t payload_size;
} GbaStateHeader;

typedef struct {
    GbaCpu cpu;
    GbaBus bus;
    GbaHw hw;
    GbaPpu ppu;
    GbaEeprom eeprom;
} GbaStatePayload;

#define GBA_STATE_VERSION 2u

#define RESPAWN_SNAP_COUNT 8
static GbaSnapshot g_snaps[RESPAWN_SNAP_COUNT];
static int g_snap_count = 0;
static int g_snap_next = 0;
static uint64_t g_frame_counter = 0;
static int g_prev_health = -1;
static int g_respawn_cooldown = 0;

static bool minish_read_health(AppState *app, int *cur, int *max_health) {
    int c = (int)gba_bus_read8(app->bus, MINISH_HEALTH_ADDR);
    int m = (int)gba_bus_read8(app->bus, MINISH_MAX_HEALTH_ADDR);
    /* Legit max health is always a whole number of hearts (24, 32, ... 160
       eighths), so a max that is not a multiple of 8 is not health data. */
    if (m < 1 || m > 160 || (m % 8) != 0 || c < 0 || c > m) {
        return false;
    }
    *cur = c;
    *max_health = m;
    return true;
}

static void snapshot_push(AppState *app) {
    GbaSnapshot *s = &g_snaps[g_snap_next];
    memcpy(&s->cpu, app->cpu, sizeof(s->cpu));
    memcpy(&s->bus, app->bus, sizeof(s->bus));
    memcpy(&s->hw, app->hw, sizeof(s->hw));
    memcpy(&s->ppu, app->ppu, sizeof(s->ppu));
    g_snap_next = (g_snap_next + 1) % RESPAWN_SNAP_COUNT;
    if (g_snap_count < RESPAWN_SNAP_COUNT) {
        g_snap_count++;
    }
}

/* Restores the third-newest snapshot (~3 s before death; the oldest kept
   snapshot when fewer than three exist). */
static void snapshot_restore_third_newest(AppState *app) {
    int newest = (g_snap_next + RESPAWN_SNAP_COUNT - 1) % RESPAWN_SNAP_COUNT;
    int back = (g_snap_count >= 3) ? 2 : g_snap_count - 1;
    int idx = (newest - back + RESPAWN_SNAP_COUNT) % RESPAWN_SNAP_COUNT;
    GbaSnapshot *s = &g_snaps[idx];
    memcpy(app->cpu, &s->cpu, sizeof(s->cpu));
    memcpy(app->bus, &s->bus, sizeof(s->bus));
    memcpy(app->hw, &s->hw, sizeof(s->hw));
    memcpy(app->ppu, &s->ppu, sizeof(s->ppu));
    g_snap_count = 0;
    g_snap_next = 0;
    g_respawn_cooldown = 600;
    if (app->audio) {
        gba_audio_reset(app->audio);
    }
}

static void minish_frame_logic(AppState *app) {
    if (!app || !app->rom_loaded || !*app->rom_loaded || !app->rom->is_minish_cap) {
        return;
    }
    g_frame_counter++;
    int cur = 0;
    int max_health = 0;
    bool valid = minish_read_health(app, &cur, &max_health);

    if (!valid) {
        g_prev_health = -1;
        return;
    }
    if (app->cfg->minish_easy_mode && cur < max_health) {
        gba_bus_write8(app->bus, MINISH_HEALTH_ADDR, (uint8_t)max_health);
        cur = max_health;
    }
    if (app->cfg->minish_respawn_at_death) {
        if (g_respawn_cooldown > 0) {
            g_respawn_cooldown--;
        }
        if (cur > 0 && (g_frame_counter % 60u) == 0u) {
            snapshot_push(app);
        }
        if (cur == 0 && g_prev_health > 0 && g_respawn_cooldown == 0 && g_snap_count > 0) {
            snapshot_restore_third_newest(app);
            if (minish_read_health(app, &cur, &max_health)) {
                valid = true;
            } else {
                valid = false;
            }
        }
    }
    g_prev_health = valid ? cur : -1;
}

static bool lang_it(const EmuConfig *cfg) {
    return cfg && cfg->language == LANG_ITALIAN;
}

/* Persist settings immediately, so changing a value and quitting (without
   pressing "Save Config") never loses the choice. */
static void save_config_now(AppState *app) {
    if (app && app->cfg && app->config_path[0]) {
        gba_config_save(app->cfg, app->config_path);
    }
}

static void set_paused(AppState *app, bool paused) {
    if (!app) {
        return;
    }
    app->menu->paused = paused;
    if (app->audio && app->audio->stream) {
        if (paused) {
            SDL_PauseAudioStreamDevice(app->audio->stream);
            gba_audio_reset(app->audio);
        } else {
            gba_audio_reset(app->audio);
            SDL_ResumeAudioStreamDevice(app->audio->stream);
        }
    }
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) {
        fclose(f);
        return true;
    }
    return false;
}

static long file_size_of(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long size = ftell(f);
    fclose(f);
    return size;
}

static Sint64 path_mod_time(const char *path) {
    SDL_PathInfo info;
    if (SDL_GetPathInfo(path, &info)) {
        return info.modify_time;
    }
    return 0;
}

static bool copy_file_bytes(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return false;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    fclose(in);
    fclose(out);
    return ok;
}

/* On-disk copies must not contain process-local pointers. */
static void state_clear_pointers(GbaStatePayload *s) {
    s->cpu.bus = NULL;
    s->cpu.swi_handler = NULL;
    s->bus.rom = NULL;
    s->bus.dma_ctx = NULL;
    s->bus.dma_trigger = NULL;
    s->bus.timer_ctx = NULL;
    s->bus.timer_read = NULL;
    s->bus.timer_write = NULL;
    s->bus.eeprom_ctx = NULL;
    s->bus.eeprom_read = NULL;
    s->bus.eeprom_write = NULL;
    s->bus.audio_ctx = NULL;
    s->bus.fifo_write = NULL;
    s->bus.soundcnt_h_write = NULL;
    s->bus.sound_write = NULL;
    s->hw.bus = NULL;
    s->hw.audio_ctx = NULL;
    s->hw.audio_timer_cb = NULL;
    s->ppu.bus = NULL;
    s->ppu.hw = NULL;
}

static bool state_save(AppState *app) {
    if (!app || !app->rom_loaded || !*app->rom_loaded || !app->state_path[0]) {
        return false;
    }
    GbaStatePayload *p = (GbaStatePayload *)malloc(sizeof(*p));
    if (!p) {
        return false;
    }
    memcpy(&p->cpu, app->cpu, sizeof(p->cpu));
    memcpy(&p->bus, app->bus, sizeof(p->bus));
    memcpy(&p->hw, app->hw, sizeof(p->hw));
    memcpy(&p->ppu, app->ppu, sizeof(p->ppu));
    memcpy(&p->eeprom, app->eeprom, sizeof(p->eeprom));
    state_clear_pointers(p);

    GbaStateHeader h;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, "GBAS", 4);
    h.version = GBA_STATE_VERSION;
    snprintf(h.game_code, sizeof(h.game_code), "%s", app->rom->game_code);
    snprintf(h.title, sizeof(h.title), "%s", app->rom->title);
    h.payload_size = (uint32_t)sizeof(*p);

    FILE *f = fopen(app->state_path, "wb");
    if (!f) {
        free(p);
        return false;
    }
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1 &&
              fwrite(p, sizeof(*p), 1, f) == 1;
    fclose(f);
    free(p);
    return ok;
}

static bool state_load(AppState *app) {
    if (!app || !app->rom_loaded || !*app->rom_loaded || !app->state_path[0]) {
        return false;
    }
    FILE *f = fopen(app->state_path, "rb");
    if (!f) {
        return false;
    }
    GbaStateHeader h;
    bool ok = fread(&h, sizeof(h), 1, f) == 1;
    if (ok && (memcmp(h.magic, "GBAS", 4) != 0 || h.version != GBA_STATE_VERSION ||
               h.payload_size != (uint32_t)sizeof(GbaStatePayload))) {
        ok = false;
    }
    if (ok && memcmp(h.game_code, app->rom->game_code, 4) != 0) {
        ok = false; /* state belongs to another game */
    }
    GbaStatePayload *p = NULL;
    if (ok) {
        p = (GbaStatePayload *)malloc(sizeof(*p));
        ok = p && fread(p, sizeof(*p), 1, f) == 1;
    }
    fclose(f);
    if (!ok) {
        free(p);
        return false;
    }

    /* Keep the live callback/context pointers: the file has them cleared. */
    void *dma_ctx = app->bus->dma_ctx;
    GbaDmaTriggerFn dma_trigger = app->bus->dma_trigger;
    void *timer_ctx = app->bus->timer_ctx;
    GbaTimerReadFn timer_read = app->bus->timer_read;
    GbaTimerWriteFn timer_write = app->bus->timer_write;
    void *eeprom_ctx = app->bus->eeprom_ctx;
    GbaEepromReadFn eeprom_read = app->bus->eeprom_read;
    GbaEepromWriteFn eeprom_write = app->bus->eeprom_write;
    void *audio_ctx = app->bus->audio_ctx;
    GbaFifoWriteFn fifo_write = app->bus->fifo_write;
    GbaSoundCntHWriteFn soundcnt_h_write = app->bus->soundcnt_h_write;
    GbaSoundWriteFn sound_write = app->bus->sound_write;
    void *hw_audio_ctx = app->hw->audio_ctx;
    GbaTimerOverflowFn hw_audio_timer_cb = app->hw->audio_timer_cb;
    char save_path[512];
    snprintf(save_path, sizeof(save_path), "%s", app->eeprom->save_path);

    *app->cpu = p->cpu;
    *app->bus = p->bus;
    *app->hw = p->hw;
    *app->ppu = p->ppu;
    *app->eeprom = p->eeprom;
    free(p);

    app->cpu->bus = app->bus;
    app->cpu->swi_handler = gba_bios_swi;
    app->bus->rom = app->rom;
    app->bus->dma_ctx = dma_ctx;
    app->bus->dma_trigger = dma_trigger;
    app->bus->timer_ctx = timer_ctx;
    app->bus->timer_read = timer_read;
    app->bus->timer_write = timer_write;
    app->bus->eeprom_ctx = eeprom_ctx;
    app->bus->eeprom_read = eeprom_read;
    app->bus->eeprom_write = eeprom_write;
    app->bus->audio_ctx = audio_ctx;
    app->bus->fifo_write = fifo_write;
    app->bus->soundcnt_h_write = soundcnt_h_write;
    app->bus->sound_write = sound_write;
    app->hw->bus = app->bus;
    app->hw->audio_ctx = hw_audio_ctx;
    app->hw->audio_timer_cb = hw_audio_timer_cb;
    app->ppu->bus = app->bus;
    app->ppu->hw = app->hw;
    snprintf(app->eeprom->save_path, sizeof(app->eeprom->save_path), "%s", save_path);

    g_snap_count = 0;
    g_snap_next = 0;
    g_prev_health = -1;
    g_respawn_cooldown = 0;
    if (app->audio) {
        gba_audio_reset(app->audio);
    }
    return true;
}

/* "<rom>.gba" -> "<rom>" so alternate save names can be tried. */
static void rom_base_name(const char *rom_path, char *out, size_t out_size) {
    snprintf(out, out_size, "%s", rom_path);
    size_t len = strlen(out);
    if (len > 4) {
        const char *ext = out + len - 4;
        if ((ext[0] == '.') &&
            (ext[1] == 'g' || ext[1] == 'G') &&
            (ext[2] == 'b' || ext[2] == 'B') &&
            (ext[3] == 'a' || ext[3] == 'A')) {
            out[len - 4] = '\0';
        }
    }
}

/* ROM file stem ("...\\Game.gba" -> "Game"), sanitized for use as the
   per-game folder name under the saves root. */
static void rom_game_name(const char *rom_path, char *out, size_t out_size) {
    const char *name = rom_path;
    for (const char *p = rom_path; *p; ++p) {
        if (*p == '\\' || *p == '/') name = p + 1;
    }
    snprintf(out, out_size, "%s", name);
    size_t len = strlen(out);
    if (len > 4) {
        const char *ext = out + len - 4;
        if ((ext[0] == '.') &&
            (ext[1] == 'g' || ext[1] == 'G') &&
            (ext[2] == 'b' || ext[2] == 'B') &&
            (ext[3] == 'a' || ext[3] == 'A')) {
            out[len - 4] = '\0';
            len -= 4;
        }
    }
    for (size_t i = 0; out[i]; ++i) {
        unsigned char c = (unsigned char)out[i];
        if (c < 32 || strchr("<>:\"/\\|?*", (int)c)) out[i] = '_';
    }
    while (len > 0 && (out[len - 1] == '.' || out[len - 1] == ' ')) {
        out[--len] = '\0';
    }
    if (!out[0]) snprintf(out, out_size, "game");
}

/* "<saves_root>/<Game>/" for this ROM, creating the folders if needed. */
static void game_save_dir(const AppState *app, const char *rom_path, char *out, size_t out_size) {
    char game[512];
    rom_game_name(rom_path, game, sizeof(game));
    const char *root = (app && app->saves_root[0]) ? app->saves_root : "saves";
    snprintf(out, out_size, "%s/%s/", root, game);
    SDL_CreateDirectory(root);
    SDL_CreateDirectory(out);
}

static void sram_save(AppState *app) {
    if (!app || !app->bus || !app->sram_path[0] || !app->bus->sram_dirty) {
        return;
    }
    FILE *f = fopen(app->sram_path, "wb");
    if (f) {
        fwrite(app->bus->sram, 1, GBA_SRAM_SIZE, f);
        fclose(f);
        app->bus->sram_dirty = false;
    }
}

static void sram_load_from(AppState *app, const char *path) {
    if (!app || !app->bus || !path || !path[0]) {
        return;
    }
    FILE *f = fopen(path, "rb");
    if (f) {
        size_t n = fread(app->bus->sram, 1, GBA_SRAM_SIZE, f);
        (void)n;
        fclose(f);
    }
    app->bus->sram_dirty = false;
}

static void sram_load(AppState *app) {
    if (!app) return;
    sram_load_from(app, app->sram_path);
}

static uint32_t flash_size_of(const AppState *app) {
    return (app && app->rom && app->rom->flash_1m) ? GBA_FLASH_SIZE : (64u * 1024u);
}

static void flash_save(AppState *app) {
    if (!app || !app->bus || !app->sram_path[0] || !app->bus->flash_dirty) {
        return;
    }
    FILE *f = fopen(app->sram_path, "wb");
    if (f) {
        fwrite(app->bus->flash, 1, flash_size_of(app), f);
        fclose(f);
        app->bus->flash_dirty = false;
    }
}

static void flash_load_from(AppState *app, const char *path) {
    if (!app || !app->bus || !path || !path[0]) {
        return;
    }
    memset(app->bus->flash, 0xFF, sizeof(app->bus->flash));
    FILE *f = fopen(path, "rb");
    if (f) {
        size_t n = fread(app->bus->flash, 1, flash_size_of(app), f);
        (void)n;
        fclose(f);
    }
    app->bus->flash_dirty = false;
    app->bus->flash_mode = 0;
    app->bus->flash_unlock = 0;
    app->bus->flash_bank = 0;
}

/* Persist the active battery chip (EEPROM, SRAM or Flash). */
static void battery_save(AppState *app) {
    if (!app || !app->rom) {
        return;
    }
    if (app->rom->save_type == GBA_SAVE_FLASH) {
        flash_save(app);
    } else {
        gba_eeprom_save(app->eeprom);
        sram_save(app);
    }
}

/* Returns 1 = imported as SRAM, 2 = imported as EEPROM, 3 = imported as
   Flash, 0 = error.
   Routing is by the ROM's detected save type, NOT by file extension or
   size: .sav and .srm are both used by other emulators for EEPROM games
   (e.g. Minish Cap), and a 128 KiB .srm container holds the 8 KiB
   EEPROM image in its first 8 KiB. */
static int import_save_file(AppState *app, const char *path) {
    long size = file_size_of(path);
    if (size <= 0) {
        return 0;
    }
    GbaSaveType type = app->rom ? app->rom->save_type : GBA_SAVE_UNKNOWN;
    if (type == GBA_SAVE_FLASH) {
        flash_load_from(app, path);
        app->bus->flash_dirty = true;
        flash_save(app);
        return 3;
    }
    bool to_eeprom;
    if (type == GBA_SAVE_EEPROM) {
        to_eeprom = true;
    } else if (type == GBA_SAVE_SRAM) {
        to_eeprom = false;
    } else {
        to_eeprom = (size <= (long)GBA_EEPROM_SIZE);
    }
    if (to_eeprom) {
        return gba_eeprom_import(app->eeprom, path) ? 2 : 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(app->bus->sram, 1, GBA_SRAM_SIZE, f);
    fclose(f);
    if (n == 0) return 0;
    app->bus->sram_dirty = true;
    sram_save(app);
    return 1;
}

static uint16_t eeprom_read_cb(void *ctx, uint32_t addr) {
    return gba_eeprom_read((GbaEeprom *)ctx, addr);
}

static void eeprom_write_cb(void *ctx, uint32_t addr, uint16_t val) {
    gba_eeprom_write((GbaEeprom *)ctx, addr, val);
}

static void reset_emulator_core(GbaBus *bus, GbaHw *hw, GbaPpu *ppu, GbaCpu *cpu) {
    gba_bus_reset(bus);
    gba_bios_install_hle(bus);
    gba_hw_reset(hw);
    gba_ppu_reset(ppu);
    gba_cpu_reset(cpu);
}

static bool load_rom_into_app(AppState *app, const char *rom_path) {
    GbaRom new_rom;
    if (!gba_rom_load(&new_rom, rom_path)) {
        return false;
    }
    if (*app->rom_loaded) {
        battery_save(app);
        gba_rom_free(app->rom);
    }
    *app->rom = new_rom;
    app->bus->rom = app->rom;

    char game_name[512];
    rom_game_name(rom_path, game_name, sizeof(game_name));
    char game_dir[512];
    game_save_dir(app, rom_path, game_dir, sizeof(game_dir));

    char save_path[512];
    /* Canonical battery save: saves/<Game>/<stem>.sav */
    snprintf(save_path, sizeof(save_path), "%s%s.sav", game_dir, game_name);
    bool have_eeprom_save = file_exists(save_path);
    gba_eeprom_init(app->eeprom, save_path);
    if (app->rom->save_type == GBA_SAVE_EEPROM && app->rom->eeprom_addr_bits != 0) {
        gba_eeprom_configure(app->eeprom, app->rom->eeprom_addr_bits);
    }

    char base_name[512];
    rom_base_name(rom_path, base_name, sizeof(base_name));

    /* Also auto-load saves left next to the ROM by older builds (the old
       canonical "<rom>.gba.sav") and by other emulators: "<rom>.sav",
       "<rom>.srm" (first 8 KiB = EEPROM image) for EEPROM games such as
       Minish Cap. Never load those into SRAM. A candidate newer than the
       canonical saves/<Game>/<stem>.sav wins, so a stale save written by
       an older build cannot shadow a good .sav/.srm; the next save is
       written to the per-game folder. */
    if (app->rom->save_type == GBA_SAVE_EEPROM || app->rom->save_type == GBA_SAVE_UNKNOWN) {
        Sint64 best_mod = have_eeprom_save ? path_mod_time(save_path) : 0;
        char best_candidate[512] = "";
        const char *exts[] = {".sav", ".srm", ".eep"};
        for (size_t i = 0; i < 4; ++i) {
            char candidate[512];
            if (i == 0) {
                snprintf(candidate, sizeof(candidate), "%s.sav", rom_path);
            } else {
                snprintf(candidate, sizeof(candidate), "%s%s", base_name, exts[i - 1]);
            }
            long sz = file_size_of(candidate);
            if (sz <= 0) continue;
            if (app->rom->save_type != GBA_SAVE_EEPROM && sz > (long)GBA_EEPROM_SIZE) continue;
            Sint64 mod = path_mod_time(candidate);
            if (mod > best_mod) {
                best_mod = mod;
                snprintf(best_candidate, sizeof(best_candidate), "%s", candidate);
            }
        }
        if (best_candidate[0]) {
            gba_eeprom_load_from(app->eeprom, best_candidate);
            have_eeprom_save = true;
        }
    }
    (void)have_eeprom_save;

    /* Flash games persist as saves/<Game>/<stem>.sav (64 KiB or 128 KiB
       image), SRAM games (0x0E000000) as saves/<Game>/<stem>.srm, and
       save states as saves/<Game>/<stem>.state. Legacy files next to the
       ROM ("<rom>.gba.sav/.srm/.state") are still loaded and migrate to
       the per-game folder on the next save. */
    bool is_flash = (app->rom->save_type == GBA_SAVE_FLASH);
    snprintf(app->sram_path, sizeof(app->sram_path), "%s%s.%s", game_dir, game_name,
             is_flash ? "sav" : "srm");
    snprintf(app->state_path, sizeof(app->state_path), "%s%s.state", game_dir, game_name);
    char legacy_sram[512];
    snprintf(legacy_sram, sizeof(legacy_sram), "%s.%s", rom_path, is_flash ? "sav" : "srm");
    if (!file_exists(app->state_path)) {
        char legacy_state[512];
        snprintf(legacy_state, sizeof(legacy_state), "%s.state", rom_path);
        if (file_exists(legacy_state)) {
            copy_file_bytes(legacy_state, app->state_path);
        }
    }
    reset_emulator_core(app->bus, app->hw, app->ppu, app->cpu);
    if (is_flash) {
        if (file_exists(app->sram_path)) {
            flash_load_from(app, app->sram_path);
        } else if (file_exists(legacy_sram)) {
            flash_load_from(app, legacy_sram);
        } else {
            /* Import a same-size .sav/.srm left by another emulator. A
               wrong-size file (e.g. the old 64 KiB SRAM file written for a
               128 KiB Flash game) is ignored instead of corrupting the save. */
            long want = (long)flash_size_of(app);
            const char *exts[] = {".sav", ".srm"};
            for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
                char candidate[512];
                snprintf(candidate, sizeof(candidate), "%s%s", base_name, exts[i]);
                if (file_size_of(candidate) == want) {
                    flash_load_from(app, candidate);
                    break;
                }
            }
        }
    } else if (app->rom->save_type != GBA_SAVE_EEPROM) {
        if (file_exists(app->sram_path)) {
            sram_load(app);
        } else if (file_exists(legacy_sram)) {
            sram_load_from(app, legacy_sram);
        } else if (app->rom->save_type == GBA_SAVE_SRAM) {
            const char *exts[] = {".srm", ".sav"};
            for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
                char candidate[512];
                snprintf(candidate, sizeof(candidate), "%s%s", base_name, exts[i]);
                if (file_exists(candidate)) {
                    sram_load_from(app, candidate);
                    break;
                }
            }
        }
    }
    *app->rom_loaded = true;

    g_snap_count = 0;
    g_snap_next = 0;
    g_prev_health = -1;
    g_respawn_cooldown = 0;
    if (app->audio) {
        gba_audio_reset(app->audio);
    }
    if (app->menu) {
        app->menu->paused = false;
    }
    snprintf(app->cfg->last_rom, sizeof(app->cfg->last_rom), "%s", rom_path);
    gba_config_save(app->cfg, app->config_path);
    return true;
}

static void SDLCALL on_rom_file_selected(void *userdata, const char *const *filelist, int filter) {
    (void)filter;
    AppState *app = (AppState *)userdata;
    if (!app || !filelist || !filelist[0]) {
        return;
    }
    if (load_rom_into_app(app, filelist[0])) {
        app->menu->open = false;
        gba_menu_set_status(app->menu, lang_it(app->cfg)
                                        ? "ROM caricata correttamente!"
                                        : "ROM loaded successfully!");
    } else {
        gba_menu_set_status(app->menu, lang_it(app->cfg)
                                        ? "Errore: ROM .gba non valida o illeggibile."
                                        : "Error: invalid or unreadable .gba ROM.");
    }
}

static void SDLCALL on_save_file_selected(void *userdata, const char *const *filelist, int filter) {
    (void)filter;
    AppState *app = (AppState *)userdata;
    if (!app || !filelist || !filelist[0]) {
        return;
    }
    if (!*app->rom_loaded) {
        gba_menu_set_status(app->menu, lang_it(app->cfg)
                                        ? "Carica prima una ROM per importare un salvataggio."
                                        : "Load a ROM first before importing a save.");
        return;
    }
    int imported = import_save_file(app, filelist[0]);
    if (imported != 0) {
        gba_menu_set_status(app->menu, lang_it(app->cfg)
                                        ? "Salvataggio importato! Seleziona 'Riavvia gioco'."
                                        : "Save imported! Select 'Reset Game' to load it.");
    } else {
        gba_menu_set_status(app->menu, lang_it(app->cfg)
                                        ? "Errore: impossibile importare il salvataggio."
                                        : "Error: could not import save file.");
    }
}

static void open_rom_dialog(AppState *app, SDL_Window *win) {
    static const SDL_DialogFileFilter filters[] = {
        {"GBA ROMs (*.gba)", "gba"},
        {"All Files", "*"}
    };
    SDL_ShowOpenFileDialog(on_rom_file_selected, app, win, filters, 2, NULL, false);
}

static void open_save_dialog(AppState *app, SDL_Window *win) {
    static const SDL_DialogFileFilter filters[] = {
        {"GBA Saves (*.sav;*.srm;*.eep)", "sav;srm;eep"},
        {"All Files", "*"}
    };
    SDL_ShowOpenFileDialog(on_save_file_selected, app, win, filters, 2, NULL, false);
}

/* The GBA game consumes the first R press for "grab/push" when Link is
   standing, so a button kept held while starting to walk never rolls. While
   the roll button is held AND a direction is pressed, keep R pressed almost
   continuously but release it for two frames every 24: the long hold reliably
   starts the roll and the brief release gives the game a fresh press each
   cycle. Short 3-frame pulses proved unreliable and are not used. */
static int g_roll_pulse = 0;
static bool g_roll_prev = false;

/* F3 self-test: injects the exact input sequence that rolls reliably in the
   headless harness, bypassing the controller entirely. 0 = off. */
static int g_roll_test = 0;

static uint16_t poll_input_gba(SDL_Gamepad *pad, const EmuConfig *cfg) {
    const bool *keys = SDL_GetKeyboardState(NULL);
    /* Upper six bits of KEYINPUT are always 1 on real hardware. */
    uint16_t reg = 0xFFFFu;

    if (keys[SDL_SCANCODE_Z] || keys[SDL_SCANCODE_J])               reg &= (uint16_t)~(1u << 0);
    if (keys[SDL_SCANCODE_X] || keys[SDL_SCANCODE_K])               reg &= (uint16_t)~(1u << 1);
    if (keys[SDL_SCANCODE_BACKSPACE] || keys[SDL_SCANCODE_RSHIFT])  reg &= (uint16_t)~(1u << 2);
    if (keys[SDL_SCANCODE_RETURN])                                  reg &= (uint16_t)~(1u << 3);
    if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D])           reg &= (uint16_t)~(1u << 4);
    if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A])            reg &= (uint16_t)~(1u << 5);
    if (keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_W])              reg &= (uint16_t)~(1u << 6);
    if (keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_S])            reg &= (uint16_t)~(1u << 7);
    if (keys[SDL_SCANCODE_E] || keys[SDL_SCANCODE_L] ||
        keys[SDL_SCANCODE_R])                                       reg &= (uint16_t)~(1u << 8);
    if (keys[SDL_SCANCODE_Q] || keys[SDL_SCANCODE_U])               reg &= (uint16_t)~(1u << 9);

    if (!pad) {
        return reg;
    }

    bool south = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH);
    bool east  = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
    bool west  = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST);

    if (cfg->pad_layout == PAD_LAYOUT_CLASSIC) {
        if (east)  reg &= (uint16_t)~(1u << 0);
        if (south) reg &= (uint16_t)~(1u << 1);
    } else {
        if (south)        reg &= (uint16_t)~(1u << 0);
        if (west || east) reg &= (uint16_t)~(1u << 1);
    }

    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK))           reg &= (uint16_t)~(1u << 2);
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START))          reg &= (uint16_t)~(1u << 3);

    bool lb = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    bool rb = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    bool lt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000;
    bool rt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000;
    /* Some controllers expose an incomplete gamepad mapping, so the mapped
       shoulder button can stay false even when the real RB is held down.
       Read the underlying joystick directly as a fallback (button 5 = RB). */
    SDL_Joystick *joy = SDL_GetGamepadJoystick(pad);
    bool raw_rb = (joy != NULL) && SDL_GetJoystickButton(joy, 5);
    /* Y / Triangle is otherwise unused, so it is a reliable fallback for the
       roll when a controller does not report its shoulder buttons. */
    bool north = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH);

    /* The GBA "R" button is the roll in Zelda. By default LT also acts as R
       (like a right bumper), so LT and RB both roll. LT can be switched back
       to the L button from the settings menu. */
    bool press_l = lb || (!cfg->lt_as_r && lt);
    bool press_r = rb || rt || raw_rb || (cfg->lt_as_r && lt) || (cfg->roll_on_y && north);
    if (press_l) reg &= (uint16_t)~(1u << 9);

    bool use_dpad  = (cfg->pad_move_mode != PAD_MOVE_STICK);
    bool use_stick = (cfg->pad_move_mode != PAD_MOVE_DPAD);

    if (use_dpad) {
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) reg &= (uint16_t)~(1u << 4);
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))  reg &= (uint16_t)~(1u << 5);
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP))    reg &= (uint16_t)~(1u << 6);
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN))  reg &= (uint16_t)~(1u << 7);
    }

    if (use_stick) {
        const Sint16 deadzone = 8000;
        Sint16 lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
        Sint16 ly = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
        if (lx > deadzone)  reg &= (uint16_t)~(1u << 4);
        if (lx < -deadzone) reg &= (uint16_t)~(1u << 5);
        if (ly < -deadzone) reg &= (uint16_t)~(1u << 6);
        if (ly > deadzone)  reg &= (uint16_t)~(1u << 7);
    }

    /* Do not gate this on the direction bits: an analog stick hovering near
       the deadzone would keep restarting the cycle and R would appear held
       continuously (which does not roll). Pulse R whenever the roll button
       is held, whether or not a direction is active. */
    /* Use the exact pattern that the F3 self-test proved works: 21 frames
       held, 3 released. Restart the cycle on every fresh button press. */
    if (press_r && !g_roll_prev) g_roll_pulse = 0;
    g_roll_prev = press_r;
    if (press_r) {
        if (g_roll_pulse <= 0) g_roll_pulse = 24;
        int phase = 24 - g_roll_pulse;
        if (phase < 21) reg &= (uint16_t)~(1u << 8);
        g_roll_pulse--;
    } else {
        g_roll_pulse = 0;
    }

    return reg;
}

/* Scale2x / EPX: doubles the resolution and smooths diagonal edges without
   blurring the whole image, so the result looks sharper on large windows. */
static void scale2x(const uint32_t *src, uint32_t *dst, int w, int h) {
    int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        const uint32_t *row = src + (size_t)y * w;
        const uint32_t *up = src + (size_t)(y > 0 ? y - 1 : y) * w;
        const uint32_t *dn = src + (size_t)(y < h - 1 ? y + 1 : y) * w;
        uint32_t *out0 = dst + (size_t)(y * 2) * dw;
        uint32_t *out1 = out0 + dw;
        for (int x = 0; x < w; ++x) {
            uint32_t E = row[x];
            uint32_t A = up[x];
            uint32_t D = dn[x];
            uint32_t C = row[x > 0 ? x - 1 : x];
            uint32_t B = row[x < w - 1 ? x + 1 : x];
            uint32_t e0 = E, e1 = E, e2 = E, e3 = E;
            if (B != D && C != A) {
                e0 = (C == A) ? A : E;
                e1 = (A == B) ? B : E;
                e2 = (D == C) ? C : E;
                e3 = (B == D) ? D : E;
            }
            out0[x * 2] = e0;
            out0[x * 2 + 1] = e1;
            out1[x * 2] = e2;
            out1[x * 2 + 1] = e3;
        }
    }
}

static SDL_ScaleMode texture_scale_mode(const EmuConfig *cfg) {
    switch (cfg->video_filter) {
        case VIDEO_FILTER_LINEAR:   return SDL_SCALEMODE_LINEAR;
        case VIDEO_FILTER_PIXELART: return SDL_SCALEMODE_PIXELART;
        default:                    return SDL_SCALEMODE_NEAREST;
    }
}

static void apply_video_config(SDL_Window *win, SDL_Renderer *ren, SDL_Texture *tex,
                               SDL_Texture *tex_hd, const EmuConfig *cfg) {
    SDL_ScaleMode sm = texture_scale_mode(cfg);
    SDL_SetTextureScaleMode(tex, sm);
    if (tex_hd) {
        SDL_SetTextureScaleMode(tex_hd, sm);
    }
    SDL_SetWindowFullscreen(win, cfg->fullscreen);
    if (!cfg->fullscreen) {
        int w = (cfg->aspect_mode == ASPECT_16_9_STRETCH)
                ? (GBA_SCREEN_H * cfg->scale * 16 / 9)
                : (GBA_SCREEN_W * cfg->scale);
        int h = GBA_SCREEN_H * cfg->scale;
        SDL_SetWindowSize(win, w, h);
    }
    int lw = (cfg->video_filter == VIDEO_FILTER_SCALE2X) ? GBA_SCREEN_W * 2 : GBA_SCREEN_W;
    int lh = (cfg->video_filter == VIDEO_FILTER_SCALE2X) ? GBA_SCREEN_H * 2 : GBA_SCREEN_H;
    if (cfg->aspect_mode == ASPECT_3_2) {
        SDL_SetRenderLogicalPresentation(ren, lw, lh, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    } else {
        SDL_SetRenderLogicalPresentation(ren, lw, lh, SDL_LOGICAL_PRESENTATION_STRETCH);
    }
}

static void render_no_rom_screen(SDL_Renderer *ren, const EmuConfig *cfg) {
    bool it = lang_it(cfg);
    SDL_SetRenderLogicalPresentation(ren, 480, 320, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderDrawColor(ren, 14, 20, 30, 255);
    SDL_RenderClear(ren);

    SDL_SetRenderDrawColor(ren, 120, 240, 150, 255);
    SDL_RenderDebugText(ren, 110.0f, 100.0f, it ? "GBAEmu - Emulatore GBA portatile"
                                               : "GBAEmu - Portable GBA Emulator");

    SDL_SetRenderDrawColor(ren, 220, 225, 235, 255);
    SDL_RenderDebugText(ren, 110.0f, 130.0f, it ? "Nessuna ROM caricata." : "No ROM loaded.");
    SDL_RenderDebugText(ren, 110.0f, 153.0f, it ? "Premi INVIO per scegliere un file .gba"
                                               : "Press ENTER to select your .gba ROM");
    SDL_RenderDebugText(ren, 110.0f, 171.0f, it ? "oppure trascina la ROM sulla finestra"
                                               : "or drag & drop a ROM onto the window");
    SDL_RenderDebugText(ren, 110.0f, 189.0f, it ? "Premi F1 per Impostazioni e salvataggi"
                                               : "Press F1 for Settings & Save Import");
}

/* Developer overlay: shows exactly which controller and buttons SDL sees, and
   the resulting GBA KEYINPUT value. Toggle with F2. This makes it possible to
   confirm that RB/LT/Y really reach the emulator instead of guessing. */
static void render_pad_debug(SDL_Renderer *ren, SDL_Gamepad *pad, uint16_t keys) {
    SDL_SetRenderLogicalPresentation(ren, 480, 320, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 215);
    SDL_FRect bg = {10.0f, 8.0f, 320.0f, 140.0f};
    SDL_RenderFillRect(ren, &bg);
    SDL_SetRenderDrawColor(ren, 120, 240, 150, 255);
    SDL_RenderDebugText(ren, 18.0f, 14.0f, "PAD DEBUG (F2 to toggle)");

    char line[256];
    snprintf(line, sizeof(line), "Pad: %s", pad ? SDL_GetGamepadName(pad) : "NONE");
    SDL_SetRenderDrawColor(ren, 220, 225, 235, 255);
    SDL_RenderDebugText(ren, 18.0f, 28.0f, line);
    if (!pad) {
        SDL_RenderDebugText(ren, 18.0f, 44.0f, "No gamepad: connect one, then press a button");
        return;
    }

    snprintf(line, sizeof(line), "A:%d B:%d X:%d Y:%d LB:%d RB:%d BACK:%d START:%d",
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK) ? 1 : 0,
             SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START) ? 1 : 0);
    SDL_RenderDebugText(ren, 18.0f, 44.0f, line);

    snprintf(line, sizeof(line), "LT:%d RT:%d   KEYINPUT=0x%04X",
             SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000 ? 1 : 0,
             SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000 ? 1 : 0,
             keys);
    SDL_RenderDebugText(ren, 18.0f, 58.0f, line);

    snprintf(line, sizeof(line), "GBA R (bit8)=%s   GBA L (bit9)=%s",
             (keys & (1u << 8)) ? "RELEASED" : "PRESSED",
             (keys & (1u << 9)) ? "RELEASED" : "PRESSED");
    SDL_SetRenderDrawColor(ren, 120, 240, 150, 255);
    SDL_RenderDebugText(ren, 18.0f, 76.0f, line);
    {
        char phase[48];
        snprintf(phase, sizeof(phase), "Roll R pulse: hold 21 / release 3 (cycle %d)",
                 g_roll_pulse > 0 ? g_roll_pulse : 0);
        SDL_RenderDebugText(ren, 18.0f, 94.0f, phase);
    }
    SDL_RenderDebugText(ren, 18.0f, 112.0f, "Roll: hold RB/RT/LT/Y + a direction");
}

/* Status messages (volume, save state, etc.) must be visible during normal
   gameplay too, not only while the F1 menu happens to be open. */
static void render_status_overlay(SDL_Renderer *ren, const EmuMenu *menu) {
    if (!menu || !menu->status_msg[0] || SDL_GetTicksNS() >= menu->status_expire_ns) {
        return;
    }
    SDL_SetRenderLogicalPresentation(ren, 480, 320, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 190);
    SDL_FRect bar = {8.0f, 292.0f, 464.0f, 22.0f};
    SDL_RenderFillRect(ren, &bar);
    SDL_SetRenderDrawColor(ren, 120, 240, 150, 255);
    SDL_RenderDebugText(ren, 16.0f, 298.0f, menu->status_msg);
}

int main(int argc, char *argv[]) {
    const char *initial_rom = NULL;
    const char *lang_arg = NULL;
    int headless_frames = 0;
    bool test_press_start = false;
    bool load_state_on_start = false;
    const char *dump_audio_path = NULL;
    const char *dump_frame_path = NULL;
    int dump_frame_at = -1;
    bool force_keys_set = false;
    uint16_t forced_keys = 0x03FFu;
    bool test_roll = false;
    bool test_no_roll = false;
    bool test_idle = false;
    bool show_pad_debug = false;
    int press_bit = -1;
    int walk_bit = 5;
    const char *key_script = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless-frames") == 0 && i + 1 < argc) {
            headless_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            lang_arg = argv[++i];
        } else if (strcmp(argv[i], "--test-press-start") == 0) {
            test_press_start = true;
        } else if (strcmp(argv[i], "--load-state") == 0) {
            load_state_on_start = true;
        } else if (strcmp(argv[i], "--dump-audio") == 0 && i + 1 < argc) {
            dump_audio_path = argv[++i];
        } else if (strcmp(argv[i], "--dump-frame") == 0 && i + 2 < argc) {
            dump_frame_at = atoi(argv[++i]);
            dump_frame_path = argv[++i];
        } else if (strcmp(argv[i], "--hold-keys") == 0 && i + 1 < argc) {
            forced_keys = (uint16_t)strtoul(argv[++i], NULL, 0);
            force_keys_set = true;
        } else if (strcmp(argv[i], "--test-roll") == 0) {
            test_roll = true;
        } else if (strcmp(argv[i], "--walk-only") == 0) {
            test_roll = true;
            test_no_roll = true;
        } else if (strcmp(argv[i], "--test-idle") == 0) {
            test_roll = true;
            test_idle = true;
        } else if (strcmp(argv[i], "--press-bit") == 0 && i + 1 < argc) {
            test_roll = true;
            press_bit = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--walk-bit") == 0 && i + 1 < argc) {
            walk_bit = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--key-script") == 0 && i + 1 < argc) {
            test_roll = true;
            key_script = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("GBAEmu - Portable Game Boy Advance Emulator\n");
            printf("Usage: GBAEmu.exe [options] [rom.gba]\n");
            printf("  --lang en|it   Interface language: English / Italiano\n");
            printf("  --headless-frames N  Run N frames without a window (testing)\n");
            printf("  --load-state         Load <rom>.state before headless run (testing)\n");
            printf("  --dump-audio FILE    Save headless audio as raw S16 stereo (testing)\n");
            printf("  --dump-frame N FILE  Save framebuffer at frame N as BMP (testing)\n");
            printf("  --hold-keys HEX      Force KEYINPUT value each headless frame (testing)\n");
            printf("Without a ROM, open the file picker (ENTER) or drag & drop a .gba file.\n");
            printf("In-game: F1 = Settings/Language, F2 = Controller debug,\n");
            printf("         F11 = Fullscreen, F5/F8 = Save/Load state,\n");
            printf("         P = Pause, M = Mute,\n");
            printf("         + / - = Master volume, [ ] = Music, , . = Effects.\n");
            printf("         Controller: RB/RT/LT/Y = R (roll); hold + direction.\n");
            return 0;
        } else if (!initial_rom) {
            initial_rom = argv[i];
        }
    }

    static GbaRom rom;
    static GbaBus bus;
    static GbaCpu cpu;
    static GbaHw hw;
    static GbaPpu ppu;
    static GbaEeprom eeprom;
    static GbaAudio audio;
    static EmuConfig cfg;
    static EmuMenu menu;
    bool rom_loaded = false;

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init error: %s\n", SDL_GetError());
        return 1;
    }

    AppState app;
    memset(&app, 0, sizeof(app));
    app.rom = &rom;
    app.bus = &bus;
    app.hw = &hw;
    app.ppu = &ppu;
    app.cpu = &cpu;
    app.eeprom = &eeprom;
    app.audio = &audio;
    app.menu = &menu;
    app.cfg = &cfg;
    app.rom_loaded = &rom_loaded;

    const char *base_path = SDL_GetBasePath();
    char new_config_path[512];
    char old_config_path[512];
    if (base_path) {
        snprintf(new_config_path, sizeof(new_config_path), "%sgba_emu.ini", base_path);
        snprintf(old_config_path, sizeof(old_config_path), "%sminish_emu.ini", base_path);
    } else {
        snprintf(new_config_path, sizeof(new_config_path), "gba_emu.ini");
        snprintf(old_config_path, sizeof(old_config_path), "minish_emu.ini");
    }
    snprintf(app.config_path, sizeof(app.config_path), "%s", new_config_path);
    if (base_path) {
        snprintf(app.saves_root, sizeof(app.saves_root), "%ssaves", base_path);
    } else {
        snprintf(app.saves_root, sizeof(app.saves_root), "saves");
    }

    gba_config_load(&cfg, app.config_path);
    /* Migrate a legacy MinishEmu config once, then save as gba_emu.ini. */
    if (!file_exists(app.config_path) && file_exists(old_config_path)) {
        gba_config_load(&cfg, old_config_path);
    }
    if (lang_arg) {
        if (strcmp(lang_arg, "it") == 0 || strcmp(lang_arg, "italian") == 0 ||
            strcmp(lang_arg, "italiano") == 0) {
            cfg.language = LANG_ITALIAN;
        } else {
            cfg.language = LANG_ENGLISH;
        }
    }
    gba_menu_init(&menu);

    gba_bus_init(&bus, NULL);
    gba_bios_install_hle(&bus);
    gba_hw_init(&hw, &bus);
    gba_ppu_init(&ppu, &bus, &hw);
    bus.eeprom_ctx = &eeprom;
    bus.eeprom_read = eeprom_read_cb;
    bus.eeprom_write = eeprom_write_cb;
    gba_audio_init(&audio, &bus, &hw);
    audio.volume = cfg.audio_enabled ? cfg.audio_volume : 0;
    audio.vol_music = cfg.music_volume;
    audio.vol_sfx = cfg.sfx_volume;
    gba_cpu_init(&cpu, &bus, gba_bios_swi);

    const char *startup_rom = initial_rom;
    if (!startup_rom && cfg.last_rom[0] && file_exists(cfg.last_rom)) {
        startup_rom = cfg.last_rom;
    }
    if (startup_rom) {
        if (!load_rom_into_app(&app, startup_rom)) {
            if (startup_rom == cfg.last_rom) {
                fprintf(stderr, "Warning: saved default ROM '%s' could not be loaded, starting without a ROM\n",
                        startup_rom);
            } else {
                fprintf(stderr, "Error: could not load ROM '%s'\n", startup_rom);
                SDL_Quit();
                return 1;
            }
        }
    }

    if (headless_frames > 0 && rom_loaded) {
        if (load_state_on_start) {
            if (state_load(&app)) {
                printf("Headless: state loaded from %s\n", app.state_path);
            } else {
                fprintf(stderr, "Headless: could not load state %s\n", app.state_path);
            }
        }
        FILE *dump_audio = NULL;
        if (dump_audio_path) {
            if (!audio.stream) {
                gba_audio_open_sdl(&audio);
            }
            dump_audio = fopen(dump_audio_path, "wb");
            if (!dump_audio) {
                fprintf(stderr, "Headless: cannot open %s\n", dump_audio_path);
            }
        }
        for (int f = 0; f < headless_frames; ++f) {
            if (force_keys_set) {
                gba_io_write16_raw(&bus, IO_KEYINPUT, forced_keys);
            } else if (test_roll) {
                uint16_t keys = 0xFFFFu;
                if (key_script) {
                    /* Script form: "bit:start-end,bit:start-end" drives all
                       input for reproducible headless tests. */
                    const char *p = key_script;
                    while (*p) {
                        int b = 0, s = 0, e = 0;
                        if (sscanf(p, "%d:%d-%d", &b, &s, &e) == 3 &&
                            b >= 0 && b < 16 && f >= s && f <= e) {
                            keys &= (uint16_t)~(1u << b);
                        }
                        const char *comma = strchr(p, ',');
                        if (!comma) break;
                        p = comma + 1;
                    }
                } else {
                    if (f < 10) {
                        keys &= (uint16_t)~(1u << 3); /* Start: close menu */
                    } else if (!test_idle) {
                        keys &= (uint16_t)~(1u << walk_bit); /* walk direction */
                    }
                    if (press_bit >= 0) {
                        if (f >= 50 && f < 90) {
                            keys &= (uint16_t)~(1u << press_bit);
                        }
                    } else if (!test_no_roll && !test_idle && f >= 50 && f < 90) {
                        keys &= (uint16_t)~(1u << 8); /* R: roll */
                    }
                }
                gba_io_write16_raw(&bus, IO_KEYINPUT, keys);
            } else if (test_press_start) {
                uint16_t keys = 0xFFFFu;
                /* Periodic Start/A presses walk title -> file select ->
                   name entry -> intro -> gameplay without frame-exact timing. */
                if ((f % 600) >= 240 && (f % 600) < 260) {
                    keys &= (uint16_t)~(1u << 3); /* Start */
                }
                if ((f % 600) >= 420 && (f % 600) < 440) {
                    keys &= (uint16_t)~(1u << 0); /* A */
                }
                gba_io_write16_raw(&bus, IO_KEYINPUT, keys);
            }
            bool frame_done = false;
            while (!frame_done) {
                gba_cpu_check_irq(&cpu);
                int c = gba_cpu_step(&cpu);
                gba_hw_timers_step(&hw, c);
                if (dump_audio) {
                    gba_audio_step(&audio, c, false);
                }
                if (gba_ppu_step(&ppu, c)) {
                    frame_done = true;
                }
            }
            if (dump_audio && audio.frame_samples > 0) {
                fwrite(audio.frame_buf, sizeof(int16_t), (size_t)audio.frame_samples, dump_audio);
            }
            audio.frame_samples = 0;
            if (dump_frame_path && f == dump_frame_at) {
                SDL_Surface *surface = SDL_CreateSurfaceFrom(
                    GBA_SCREEN_W, GBA_SCREEN_H, SDL_PIXELFORMAT_ARGB8888,
                    ppu.framebuffer, GBA_SCREEN_W * (int)sizeof(uint32_t));
                if (surface) {
                    SDL_SaveBMP(surface, dump_frame_path);
                    SDL_DestroySurface(surface);
                }
                /* RAM dump beside the BMP for state diffing (testing). */
                char mem_path[512];
                snprintf(mem_path, sizeof(mem_path), "%s.ewram.bin", dump_frame_path);
                FILE *mf = fopen(mem_path, "wb");
                if (mf) {
                    fwrite(bus.ewram, 1, sizeof(bus.ewram), mf);
                    fclose(mf);
                }
                snprintf(mem_path, sizeof(mem_path), "%s.iwram.bin", dump_frame_path);
                mf = fopen(mem_path, "wb");
                if (mf) {
                    fwrite(bus.iwram, 1, sizeof(bus.iwram), mf);
                    fclose(mf);
                }
            }
            minish_frame_logic(&app);
        }
        if (dump_audio) {
            fclose(dump_audio);
        }
        if (getenv("GBAEMU_MINISH_DEBUG") && rom.is_minish_cap) {
            int cur = -1;
            int mh = -1;
            bool ok = minish_read_health(&app, &cur, &mh);
            printf("Minish health: valid=%d cur=%d max=%d raw_cur=0x%02X raw_max=0x%02X is_minish=%d SOUNDCNT_L=0x%04X H=0x%04X X=0x%04X\n",
                   ok ? 1 : 0, cur, mh,
                   gba_bus_read8(&bus, MINISH_HEALTH_ADDR),
                   gba_bus_read8(&bus, MINISH_MAX_HEALTH_ADDR),
                   rom.is_minish_cap ? 1 : 0,
                   gba_io_read16(&bus, 0x080u), gba_io_read16(&bus, 0x082u),
                   gba_io_read16(&bus, 0x084u));
        }
        uint32_t non_black = 0;
        for (int i = 0; i < GBA_SCREEN_W * GBA_SCREEN_H; ++i) {
            if ((ppu.framebuffer[i] & 0x00FFFFFFu) != 0u) {
                ++non_black;
            }
        }
        printf("Headless OK: %d frames, PC=0x%08X, DISPCNT=0x%04X, non_black=%u\n",
               headless_frames, cpu.r[15], gba_io_read16(&bus, IO_DISPCNT), non_black);
        if (getenv("GBAEMU_AUDIO_DEBUG")) {
            printf("Audio: fifo underruns A=%u B=%u, SOUNDCNT_X=0x%04X, "
                   "timer0 reload=%u, timer1 reload=%u\n",
                   audio.fifo_underruns[0], audio.fifo_underruns[1],
                   gba_io_read16(&bus, 0x084u),
                   gba_io_read16(&bus, 0x100u),
                   gba_io_read16(&bus, 0x104u));
        }
        gba_rom_free(&rom);
        SDL_Quit();
        return 0;
    }

    SDL_Window *win = SDL_CreateWindow(
        lang_it(&cfg) ? "GBAEmu - Emulatore GBA (F1 = Impostazioni)"
                      : "GBAEmu - GBA Emulator (F1 = Settings)",
        GBA_SCREEN_W * cfg.scale,
        GBA_SCREEN_H * cfg.scale,
        SDL_WINDOW_RESIZABLE | (cfg.fullscreen ? SDL_WINDOW_FULLSCREEN : 0)
    );
    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    SDL_Texture *tex = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, GBA_SCREEN_W, GBA_SCREEN_H
    );
    SDL_Texture *tex_hd = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        GBA_SCREEN_W * 2, GBA_SCREEN_H * 2
    );
    uint32_t *hd_buf = (uint32_t *)malloc((size_t)GBA_SCREEN_W * 2 * GBA_SCREEN_H * 2 * sizeof(uint32_t));
    if (!win || !ren || !tex || !tex_hd || !hd_buf) {
        fprintf(stderr, "SDL window error: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    apply_video_config(win, ren, tex, tex_hd, &cfg);
    gba_audio_open_sdl(&audio);

    SDL_Gamepad *pad = NULL;
    int num_pads = 0;
    SDL_JoystickID *pad_ids = SDL_GetGamepads(&num_pads);
    if (pad_ids) {
        if (num_pads > 0) {
            pad = SDL_OpenGamepad(pad_ids[0]);
        }
        SDL_free(pad_ids);
    }

    if (!rom_loaded) {
        open_rom_dialog(&app, win);
    }

    bool running = true;
    const uint64_t frame_ns = 16742706ull;
    uint64_t last_battery_save_ns = SDL_GetTicksNS();

    while (running) {
        uint64_t t_start = SDL_GetTicksNS();

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            MenuAction act = MENU_ACTION_NONE;
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data) {
                if (load_rom_into_app(&app, ev.drop.data)) {
                    menu.open = false;
                    gba_menu_set_status(&menu, lang_it(&cfg)
                                                    ? "ROM caricata correttamente!"
                                                    : "ROM loaded successfully!");
                } else {
                    gba_menu_set_status(&menu, lang_it(&cfg)
                                                    ? "Errore: ROM .gba non valida o illeggibile."
                                                    : "Error: invalid or unreadable .gba ROM.");
                    menu.open = true;
                }
                SDL_free((void *)ev.drop.data);
            } else if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
                if (!pad) {
                    pad = SDL_OpenGamepad(ev.gdevice.which);
                }
            } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
                if (pad && SDL_GetGamepadID(pad) == ev.gdevice.which) {
                    SDL_CloseGamepad(pad);
                    pad = NULL;
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                if (ev.key.scancode == SDL_SCANCODE_F1) {
                    if (menu.open) {
                        save_config_now(&app);
                    }
                    menu.open = !menu.open;
                } else if (ev.key.scancode == SDL_SCANCODE_F2) {
                    show_pad_debug = !show_pad_debug;
                } else if (ev.key.scancode == SDL_SCANCODE_F3 && rom_loaded && !menu.open) {
                    g_roll_test = 1;
                    gba_menu_set_status(&menu, lang_it(&cfg)
                        ? "Test rotolata: guarda Link per 2 secondi"
                        : "Roll test: watch Link for 2 seconds");
                } else if (ev.key.scancode == SDL_SCANCODE_F11) {
                    cfg.fullscreen = !cfg.fullscreen;
                    apply_video_config(win, ren, tex, tex_hd, &cfg);
                    save_config_now(&app);
                } else if (!rom_loaded && !menu.open && ev.key.scancode == SDL_SCANCODE_RETURN) {
                    open_rom_dialog(&app, win);
                } else if (menu.open) {
                    act = gba_menu_handle_key(&menu, &cfg, ev.key.scancode, 0);
                } else if (rom_loaded && ev.key.scancode == SDL_SCANCODE_F5) {
                    gba_menu_set_status(&menu, state_save(&app)
                        ? (lang_it(&cfg) ? "Stato salvato!" : "State saved!")
                        : (lang_it(&cfg) ? "Errore: impossibile salvare lo stato." : "Error: could not save state."));
                } else if (rom_loaded && ev.key.scancode == SDL_SCANCODE_F8) {
                    gba_menu_set_status(&menu, state_load(&app)
                        ? (lang_it(&cfg) ? "Stato caricato!" : "State loaded!")
                        : (lang_it(&cfg) ? "Nessuno stato valido da caricare." : "No valid state to load."));
                } else if (rom_loaded && ev.key.scancode == SDL_SCANCODE_P) {
                    set_paused(&app, !menu.paused);
                } else if (ev.key.scancode == SDL_SCANCODE_M) {
                    cfg.audio_enabled = !cfg.audio_enabled;
                    audio.volume = cfg.audio_enabled ? cfg.audio_volume : 0;
                    save_config_now(&app);
                    gba_menu_set_status(&menu, cfg.audio_enabled
                        ? (lang_it(&cfg) ? "Audio attivato" : "Audio on")
                        : (lang_it(&cfg) ? "Audio disattivato" : "Audio muted"));
                } else if (ev.key.scancode == SDL_SCANCODE_MINUS ||
                           ev.key.scancode == SDL_SCANCODE_KP_MINUS ||
                           ev.key.scancode == SDL_SCANCODE_EQUALS ||
                           ev.key.scancode == SDL_SCANCODE_KP_PLUS) {
                    bool up = (ev.key.scancode == SDL_SCANCODE_EQUALS ||
                               ev.key.scancode == SDL_SCANCODE_KP_PLUS);
                    cfg.audio_volume += up ? 10 : -10;
                    if (cfg.audio_volume < 0) cfg.audio_volume = 0;
                    if (cfg.audio_volume > 100) cfg.audio_volume = 100;
                    if (cfg.audio_volume > 0 && !cfg.audio_enabled) {
                        cfg.audio_enabled = true;
                    }
                    audio.volume = cfg.audio_enabled ? cfg.audio_volume : 0;
                    save_config_now(&app);
                    char vol_msg[64];
                    snprintf(vol_msg, sizeof(vol_msg),
                             lang_it(&cfg) ? "Volume: %d%%" : "Volume: %d%%",
                             cfg.audio_volume);
                    gba_menu_set_status(&menu, vol_msg);
                } else if (ev.key.scancode == SDL_SCANCODE_LEFTBRACKET ||
                           ev.key.scancode == SDL_SCANCODE_RIGHTBRACKET ||
                           ev.key.scancode == SDL_SCANCODE_COMMA ||
                           ev.key.scancode == SDL_SCANCODE_PERIOD) {
                    bool music = (ev.key.scancode == SDL_SCANCODE_LEFTBRACKET ||
                                  ev.key.scancode == SDL_SCANCODE_RIGHTBRACKET);
                    bool up = (ev.key.scancode == SDL_SCANCODE_RIGHTBRACKET ||
                               ev.key.scancode == SDL_SCANCODE_PERIOD);
                    int *target = music ? &cfg.music_volume : &cfg.sfx_volume;
                    *target += up ? 10 : -10;
                    if (*target < 0) *target = 0;
                    if (*target > 100) *target = 100;
                    audio.vol_music = cfg.music_volume;
                    audio.vol_sfx = cfg.sfx_volume;
                    save_config_now(&app);
                    char msg[64];
                    snprintf(msg, sizeof(msg),
                             music ? (lang_it(&cfg) ? "Musica: %d%%" : "Music: %d%%")
                                   : (lang_it(&cfg) ? "Effetti: %d%%" : "Effects: %d%%"),
                             music ? cfg.music_volume : cfg.sfx_volume);
                    gba_menu_set_status(&menu, msg);
                } else if (ev.key.scancode == SDL_SCANCODE_ESCAPE && cfg.fullscreen) {
                    cfg.fullscreen = false;
                    apply_video_config(win, ren, tex, tex_hd, &cfg);
                    save_config_now(&app);
                }
            } else if (!menu.open && ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN &&
                       ev.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) {
                menu.open = true;
            } else if (menu.open && ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP) {
                    act = gba_menu_handle_key(&menu, &cfg, SDL_SCANCODE_UP, 0);
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN) {
                    act = gba_menu_handle_key(&menu, &cfg, SDL_SCANCODE_DOWN, 0);
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) {
                    act = gba_menu_handle_key(&menu, &cfg, SDL_SCANCODE_LEFT, -1);
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) {
                    act = gba_menu_handle_key(&menu, &cfg, SDL_SCANCODE_RIGHT, 1);
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
                    act = gba_menu_handle_key(&menu, &cfg, SDL_SCANCODE_RETURN, 1);
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) {
                    act = gba_menu_handle_key(&menu, &cfg, SDL_SCANCODE_ESCAPE, 0);
                }
            }

            if (act == MENU_ACTION_APPLY_VIDEO) {
                apply_video_config(win, ren, tex, tex_hd, &cfg);
                save_config_now(&app);
            } else if (act == MENU_ACTION_APPLY_AUDIO) {
                audio.volume = cfg.audio_enabled ? cfg.audio_volume : 0;
                audio.vol_music = cfg.music_volume;
                audio.vol_sfx = cfg.sfx_volume;
                save_config_now(&app);
            } else if (act == MENU_ACTION_APPLY_CONFIG) {
                save_config_now(&app);
            } else if (act == MENU_ACTION_APPLY_PAUSE) {
                set_paused(&app, menu.paused);
            } else if (act == MENU_ACTION_LOAD_ROM) {
                open_rom_dialog(&app, win);
            } else if (act == MENU_ACTION_IMPORT_SAVE) {
                open_save_dialog(&app, win);
            } else if (act == MENU_ACTION_SAVE_STATE && rom_loaded) {
                gba_menu_set_status(&menu, state_save(&app)
                    ? (lang_it(&cfg) ? "Stato salvato!" : "State saved!")
                    : (lang_it(&cfg) ? "Errore: impossibile salvare lo stato." : "Error: could not save state."));
            } else if (act == MENU_ACTION_LOAD_STATE && rom_loaded) {
                gba_menu_set_status(&menu, state_load(&app)
                    ? (lang_it(&cfg) ? "Stato caricato!" : "State loaded!")
                    : (lang_it(&cfg) ? "Nessuno stato valido da caricare." : "No valid state to load."));
            } else if (act == MENU_ACTION_RESET_GAME && rom_loaded) {
                battery_save(&app);
                reset_emulator_core(&bus, &hw, &ppu, &cpu);
                /* Flash/SRAM live in bus memory and are cleared by a reset, so
                   reload them (this also applies an imported save). EEPROM data
                   lives outside the bus and is preserved as-is. */
                if (rom.save_type == GBA_SAVE_FLASH) {
                    flash_load_from(&app, app.sram_path);
                } else if (rom.save_type != GBA_SAVE_EEPROM) {
                    sram_load(&app);
                }
                gba_audio_reset(&audio);
                set_paused(&app, false);
                g_snap_count = 0;
                g_snap_next = 0;
                g_prev_health = -1;
            } else if (act == MENU_ACTION_SAVE_CONFIG) {
                if (gba_config_save(&cfg, app.config_path)) {
                    gba_menu_set_status(&menu, lang_it(&cfg)
                                                    ? "Impostazioni salvate in gba_emu.ini!"
                                                    : "Settings saved to gba_emu.ini!");
                } else {
                    gba_menu_set_status(&menu, lang_it(&cfg)
                                                    ? "Errore: impossibile salvare gba_emu.ini."
                                                    : "Error: could not save gba_emu.ini.");
                }
            } else if (act == MENU_ACTION_QUIT) {
                running = false;
            } else if (act == MENU_ACTION_CLOSE) {
                save_config_now(&app);
            }
        }

        const bool *keys = SDL_GetKeyboardState(NULL);
        bool fast_forward = rom_loaded && !menu.open && !menu.paused && keys[SDL_SCANCODE_SPACE];

        /* Reconnect a controller that was already present but missed the
           GAMEPAD_ADDED event at startup. */
        if (!pad) {
            int pad_n = 0;
            SDL_JoystickID *pad_list = SDL_GetGamepads(&pad_n);
            if (pad_list) {
                if (pad_n > 0) pad = SDL_OpenGamepad(pad_list[0]);
                SDL_free(pad_list);
            }
        }

        if (rom_loaded && !menu.open && !menu.paused) {
            SDL_UpdateGamepads();
            uint16_t frame_input;
            if (g_roll_test > 0) {
                /* Same pattern proven in headless: close the menu, walk left,
                   then pulse R (held 21 frames, released 3) every 24 frames. */
                uint16_t k = 0xFFFFu;
                if (g_roll_test <= 10) k &= (uint16_t)~(1u << 3);
                if (g_roll_test >= 20) k &= (uint16_t)~(1u << 5);
                if (g_roll_test >= 40) {
                    int phase = (g_roll_test - 40) % 24;
                    if (phase < 21) k &= (uint16_t)~(1u << 8);
                }
                frame_input = k;
                /* Save frames at two points of the test so the result can be
                   inspected even without watching the window in real time. */
                if (g_roll_test == 70 || g_roll_test == 100) {
                    SDL_Surface *shot = SDL_CreateSurfaceFrom(
                        GBA_SCREEN_W, GBA_SCREEN_H, SDL_PIXELFORMAT_ARGB8888,
                        ppu.framebuffer, GBA_SCREEN_W * (int)sizeof(uint32_t));
                    if (shot) {
                        char shot_path[256];
                        snprintf(shot_path, sizeof(shot_path),
                                 "roll_test_%d.bmp", g_roll_test == 70 ? 1 : 2);
                        SDL_SaveBMP(shot, shot_path);
                        SDL_DestroySurface(shot);
                    }
                }
                if (++g_roll_test > 132) {
                    g_roll_test = 0;
                    gba_menu_set_status(&menu, lang_it(&cfg)
                        ? "Test rotolata completato (roll_test_1/2.bmp)"
                        : "Roll test complete (roll_test_1/2.bmp)");
                }
            } else {
                frame_input = poll_input_gba(pad, &cfg);
            }
            gba_io_write16_raw(&bus, IO_KEYINPUT, frame_input);
            gba_hw_keypad_update(&hw);
            bool frame_done = false;
            while (!frame_done) {
                gba_cpu_check_irq(&cpu);
                int c = gba_cpu_step(&cpu);
                gba_hw_timers_step(&hw, c);
                gba_audio_step(&audio, c, fast_forward);
                if (gba_ppu_step(&ppu, c)) {
                    frame_done = true;
                }
            }
            gba_audio_flush_frame(&audio, fast_forward);
            minish_frame_logic(&app);
        }

        if (rom_loaded) {
            uint64_t now_ns = SDL_GetTicksNS();
            if (now_ns - last_battery_save_ns >= 5000000000ull) {
                battery_save(&app);
                last_battery_save_ns = now_ns;
            }
        }

        if (!rom_loaded) {
            render_no_rom_screen(ren, &cfg);
        } else {
            SDL_Texture *active_tex = tex;
            int out_w = GBA_SCREEN_W;
            int out_h = GBA_SCREEN_H;
            if (cfg.video_filter == VIDEO_FILTER_SCALE2X) {
                scale2x(ppu.framebuffer, hd_buf, GBA_SCREEN_W, GBA_SCREEN_H);
                SDL_UpdateTexture(tex_hd, NULL, hd_buf,
                                  GBA_SCREEN_W * 2 * (int)sizeof(uint32_t));
                active_tex = tex_hd;
                out_w = GBA_SCREEN_W * 2;
                out_h = GBA_SCREEN_H * 2;
            } else {
                SDL_UpdateTexture(tex, NULL, ppu.framebuffer,
                                  GBA_SCREEN_W * (int)sizeof(uint32_t));
            }
            if (cfg.aspect_mode == ASPECT_3_2) {
                SDL_SetRenderLogicalPresentation(ren, out_w, out_h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
            } else {
                SDL_SetRenderLogicalPresentation(ren, out_w, out_h, SDL_LOGICAL_PRESENTATION_STRETCH);
            }
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_RenderTexture(ren, active_tex, NULL, NULL);

            if (menu.paused) {
                SDL_SetRenderLogicalPresentation(ren, 480, 320, SDL_LOGICAL_PRESENTATION_LETTERBOX);
                SDL_SetRenderDrawColor(ren, 0, 0, 0, 160);
                SDL_FRect bar = {90.0f, 140.0f, 300.0f, 34.0f};
                SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
                SDL_RenderFillRect(ren, &bar);
                SDL_SetRenderDrawColor(ren, 255, 230, 110, 255);
                SDL_RenderDebugText(ren, 105.0f, 152.0f,
                                    lang_it(&cfg) ? "PAUSA - premi P per riprendere"
                                                  : "PAUSED - press P to resume");
            }
        }

        if (menu.open) {
            gba_menu_render(&menu, &cfg, ren, pad != NULL, rom_loaded && rom.is_minish_cap);
        } else {
            render_status_overlay(ren, &menu);
        }
        if (show_pad_debug && rom_loaded) {
            render_pad_debug(ren, pad, gba_io_read16(&bus, IO_KEYINPUT));
        }

        SDL_RenderPresent(ren);

        if (!fast_forward) {
            uint64_t elapsed = SDL_GetTicksNS() - t_start;
            if (elapsed < frame_ns) {
                SDL_DelayNS(frame_ns - elapsed);
            }
        }
    }

    save_config_now(&app);
    if (pad) {
        SDL_CloseGamepad(pad);
    }
    if (rom_loaded) {
        battery_save(&app);
        gba_rom_free(&rom);
    }
    gba_audio_close_sdl(&audio);
    SDL_DestroyTexture(tex);
    SDL_DestroyTexture(tex_hd);
    free(hd_buf);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
