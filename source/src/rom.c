#include "rom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t compute_header_checksum(const uint8_t *data) {
    /* L'header GBA calcola il complemento sui byte da 0xA0 a 0xBC */
    uint8_t sum = 0;
    for (size_t i = 0xA0; i <= 0xBC; ++i) {
        sum = (uint8_t)(sum - data[i]);
    }
    return (uint8_t)(sum - 0x19u);
}

static const uint8_t *find_string(const uint8_t *data, size_t size, const char *needle) {
    size_t n = strlen(needle);
    if (n == 0 || size < n) return NULL;
    for (size_t i = 0; i <= size - n; ++i) {
        if (memcmp(data + i, needle, n) == 0) return data + i;
    }
    return NULL;
}

static bool contains_string(const uint8_t *data, size_t size, const char *needle) {
    return find_string(data, size, needle) != NULL;
}

static GbaSaveType detect_save_type(const uint8_t *data, size_t size) {
    if (contains_string(data, size, "EEPROM_V")) return GBA_SAVE_EEPROM;
    if (contains_string(data, size, "SRAM_V")) return GBA_SAVE_SRAM;
    if (contains_string(data, size, "FLASH512_V") ||
        contains_string(data, size, "FLASH1M_V") ||
        contains_string(data, size, "FLASH_V")) return GBA_SAVE_FLASH;
    return GBA_SAVE_UNKNOWN;
}

bool gba_rom_load(GbaRom *rom, const char *path) {
    if (!rom || !path) {
        return false;
    }
    memset(rom, 0, sizeof(*rom));

    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }

    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long file_size = ftell(f);
    if (file_size <= 0xC0 || (size_t)file_size > GBA_ROM_MAX_SIZE) {
        fclose(f);
        return false;
    }
    rewind(f);

    uint8_t *buf = (uint8_t *)malloc((size_t)file_size);
    if (!buf) {
        fclose(f);
        return false;
    }

    size_t read_bytes = fread(buf, 1, (size_t)file_size, f);
    fclose(f);
    if (read_bytes != (size_t)file_size) {
        free(buf);
        return false;
    }

    rom->data = buf;
    rom->size = read_bytes;

    memcpy(rom->title, &buf[0xA0], 12);
    rom->title[12] = '\0';
    memcpy(rom->game_code, &buf[0xAC], 4);
    rom->game_code[4] = '\0';
    memcpy(rom->maker_code, &buf[0xB0], 2);
    rom->maker_code[2] = '\0';
    rom->version = buf[0xBC];
    rom->header_checksum_ok = (compute_header_checksum(buf) == buf[0xBD]);
    rom->is_minish_cap = (memcmp(rom->game_code, "BZM", 3) == 0) ||
                         (strstr(rom->title, "MINISH") != NULL);
    rom->save_type = detect_save_type(buf, read_bytes);
    rom->eeprom_addr_bits = 0;
    rom->flash_1m = contains_string(buf, read_bytes, "FLASH1M_V");
    if (rom->save_type == GBA_SAVE_EEPROM) {
        /* EEPROM_Vnnn: version >= 120 means 8 KiB (14-bit addressing),
           below means 512 bytes (6-bit). E.g. Minish Cap is EEPROM_V124. */
        const uint8_t *ver = find_string(buf, read_bytes, "EEPROM_V");
        if (ver) {
            ver += 8;
            if (ver + 2 < buf + read_bytes &&
                ver[0] >= '0' && ver[0] <= '9' &&
                ver[1] >= '0' && ver[1] <= '9' &&
                ver[2] >= '0' && ver[2] <= '9') {
                int version = (ver[0] - '0') * 100 + (ver[1] - '0') * 10 + (ver[2] - '0');
                rom->eeprom_addr_bits = (version >= 120) ? 14 : 6;
            }
        }
    }

    return true;
}

void gba_rom_free(GbaRom *rom) {
    if (!rom) {
        return;
    }
    free(rom->data);
    memset(rom, 0, sizeof(*rom));
}
