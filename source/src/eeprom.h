#ifndef GBA_EEPROM_H
#define GBA_EEPROM_H

#include <stdbool.h>
#include <stdint.h>

#define GBA_EEPROM_SIZE (8u * 1024u)

typedef enum {
    EEPROM_IDLE = 0,
    EEPROM_READ_CMD,
    EEPROM_READ_DATA
} GbaEepromState;

typedef struct {
    uint8_t data[GBA_EEPROM_SIZE];
    char save_path[512];
    bool dirty;

    GbaEepromState state;
    uint8_t bit_buf[96];
    int bit_count;
    uint16_t read_addr;
    int read_bit;
    int addr_bits; /* 6 (512B) o 14 (8KB) */
} GbaEeprom;

void gba_eeprom_init(GbaEeprom *ee, const char *save_path);
/* Set EEPROM addressing: 6 = 512B, 14 = 8KiB, 0 = auto-detect from bus address. */
void gba_eeprom_configure(GbaEeprom *ee, int addr_bits);
void gba_eeprom_save(GbaEeprom *ee);
bool gba_eeprom_import(GbaEeprom *ee, const char *src_path);
/* Load first 8 KiB of a file into EEPROM data without saving (auto-load .sav/.srm). */
bool gba_eeprom_load_from(GbaEeprom *ee, const char *src_path);

uint16_t gba_eeprom_read(GbaEeprom *ee, uint32_t addr);
void gba_eeprom_write(GbaEeprom *ee, uint32_t addr, uint16_t val);

#endif /* GBA_EEPROM_H */
