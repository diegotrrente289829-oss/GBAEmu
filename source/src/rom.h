#ifndef GBA_ROM_H
#define GBA_ROM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Maximum size of a GBA cartridge (32 MiB) */
#define GBA_ROM_MAX_SIZE (32u * 1024u * 1024u)

typedef enum {
    GBA_SAVE_UNKNOWN = 0,
    GBA_SAVE_EEPROM,
    GBA_SAVE_SRAM,
    GBA_SAVE_FLASH
} GbaSaveType;

typedef struct {
    uint8_t *data;
    size_t size;
    char title[13];
    char game_code[5];
    char maker_code[3];
    uint8_t version;
    bool header_checksum_ok;
    GbaSaveType save_type; /* detected from EEPROM_V/SRAM_V/FLASH_V string in ROM */
    int eeprom_addr_bits; /* EEPROM only: 6 (512B) / 14 (8KiB), 0 = unknown (from _Vnnn) */
    bool flash_1m; /* Flash only: true = 128 KiB (FLASH1M_V), false = 64 KiB */
    bool is_minish_cap; /* game code BZM* (e.g. BZMP) or title containing "MINISH" */
} GbaRom;

/* Carica una ROM .gba da disco e verifica l'header GBA. */
bool gba_rom_load(GbaRom *rom, const char *path);

/* Libera la memoria della ROM caricata. */
void gba_rom_free(GbaRom *rom);

#endif /* GBA_ROM_H */
