#include "eeprom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Optional trace: set env GBAEMU_EEPROM_TRACE=1 to log decoded EEPROM
   commands to eeprom_trace.txt in the working directory (debugging). */
static FILE *ee_trace_file(void) {
    static FILE *f = NULL;
    static int checked = 0;
    if (!checked) {
        checked = 1;
        if (getenv("GBAEMU_EEPROM_TRACE")) {
            f = fopen("eeprom_trace.txt", "a");
        }
    }
    return f;
}

static void ee_trace_hex8(FILE *f, const uint8_t *data) {
    for (int i = 0; i < 8; ++i) fprintf(f, "%02X", data[i]);
}

void gba_eeprom_init(GbaEeprom *ee, const char *save_path) {
    if (!ee) {
        return;
    }
    memset(ee, 0, sizeof(*ee));
    memset(ee->data, 0xFF, sizeof(ee->data));
    ee->addr_bits = 0; /* unknown until configured / first bus access */

    if (save_path && save_path[0]) {
        snprintf(ee->save_path, sizeof(ee->save_path), "%s", save_path);
        FILE *f = fopen(ee->save_path, "rb");
        if (f) {
            size_t n = fread(ee->data, 1, sizeof(ee->data), f);
            (void)n;
            fclose(f);
        }
    }
}

void gba_eeprom_configure(GbaEeprom *ee, int addr_bits) {
    if (!ee) return;
    if (addr_bits == 6 || addr_bits == 14) {
        ee->addr_bits = addr_bits;
    }
}

/* Address size comes from the ROM save-type string when known. The bus
   address alone is NOT reliable: 8 KiB games on <=16 MiB ROMs use
   0x0D000000 (e.g. Minish Cap) with DMA-incrementing addresses, and
   would be misdetected as 512-byte (6-bit) chips. */
static int effective_addr_bits(GbaEeprom *ee, uint32_t bus_addr) {
    if (ee->addr_bits == 6 || ee->addr_bits == 14) {
        return ee->addr_bits;
    }
    ee->addr_bits = (bus_addr >= 0x0DFFFF00u) ? 14 : 6;
    return ee->addr_bits;
}

void gba_eeprom_save(GbaEeprom *ee) {
    if (!ee || !ee->dirty || !ee->save_path[0]) {
        return;
    }
    FILE *f = fopen(ee->save_path, "wb");
    if (f) {
        fwrite(ee->data, 1, sizeof(ee->data), f);
        fclose(f);
        ee->dirty = false;
    }
}

bool gba_eeprom_load_from(GbaEeprom *ee, const char *src_path) {
    if (!ee || !src_path || !src_path[0]) {
        return false;
    }
    FILE *f = fopen(src_path, "rb");
    if (!f) {
        return false;
    }
    memset(ee->data, 0xFF, sizeof(ee->data));
    /* Reads at most 8 KiB: also handles 128 KiB .srm containers whose
       EEPROM image is stored in the first 8 KiB. */
    size_t n = fread(ee->data, 1, sizeof(ee->data), f);
    fclose(f);
    return n != 0;
}

bool gba_eeprom_import(GbaEeprom *ee, const char *src_path) {
    if (!gba_eeprom_load_from(ee, src_path)) {
        return false;
    }
    ee->dirty = true;
    gba_eeprom_save(ee);
    return true;
}

uint16_t gba_eeprom_read(GbaEeprom *ee, uint32_t addr) {
    if (!ee) {
        return 1u;
    }
    int addr_bits = effective_addr_bits(ee, addr);
    if (ee->state == EEPROM_READ_CMD && ee->bit_count >= 2) {
        uint8_t cmd = (uint8_t)((ee->bit_buf[0] << 1) | ee->bit_buf[1]);
        int expected = 2 + addr_bits + 1;
        if (cmd == 3u && ee->bit_count != expected &&
            (ee->bit_count == 9 || ee->bit_count == 17)) {
            /* Command length on the wire contradicts the configured chip
               size: trust the wire format (9 bits = 512B, 17 bits = 8KiB). */
            ee->addr_bits = (ee->bit_count == 17) ? 14 : 6;
            uint16_t a = 0;
            for (int i = 0; i < ee->addr_bits; ++i) {
                a = (uint16_t)((a << 1) | ee->bit_buf[2 + i]);
            }
            ee->read_addr = (uint16_t)(a & (uint16_t)((1u << ee->addr_bits) - 1u));
            ee->read_bit = 0;
            ee->state = EEPROM_READ_DATA;
        }
    }
    if (ee->state != EEPROM_READ_DATA) {
        FILE *tf = ee_trace_file();
        if (tf && ee->state == EEPROM_READ_CMD) {
            static int poll_logged = 0;
            if (poll_logged < 5) {
                ++poll_logged;
                fprintf(tf, "POLL during READ_CMD bits=%d bus=0x%08X\n", ee->bit_count, addr);
                fflush(tf);
            }
        }
        return 1u; /* Ready */
    }

    static uint8_t trace_bits[68];
    uint16_t bit = 0u;
    if (ee->read_bit >= 4 && ee->read_bit < 68) {
        int data_bit = ee->read_bit - 4;
        uint32_t byte_idx = (uint32_t)ee->read_addr * 8u + (uint32_t)(data_bit >> 3);
        int bit_in_byte = 7 - (data_bit & 7);
        if (byte_idx < GBA_EEPROM_SIZE) {
            bit = (uint16_t)((ee->data[byte_idx] >> bit_in_byte) & 1u);
        }
    }
    if (ee->read_bit < 68) {
        trace_bits[ee->read_bit] = (uint8_t)bit;
    }
    ee->read_bit++;
    if (ee->read_bit >= 68) {
        FILE *tf = ee_trace_file();
        if (tf) {
            uint8_t bytes[8] = {0};
            for (int i = 4; i < 68; ++i) {
                int db = i - 4;
                bytes[db >> 3] = (uint8_t)((bytes[db >> 3] << 1) | trace_bits[i]);
            }
            fprintf(tf, "READ word=0x%03X bus=0x%08X data=", ee->read_addr, addr);
            ee_trace_hex8(tf, bytes);
            fprintf(tf, "\n");
            fflush(tf);
        }
        ee->state = EEPROM_IDLE;
    }
    return bit;
}

void gba_eeprom_write(GbaEeprom *ee, uint32_t bus_addr, uint16_t val) {
    if (!ee) {
        return;
    }
    (void)effective_addr_bits(ee, bus_addr);
    uint16_t addr_mask = (uint16_t)((1u << ee->addr_bits) - 1u);
    if (ee->state == EEPROM_IDLE) {
        ee->state = EEPROM_READ_CMD;
        ee->bit_count = 0;
    }
    if (ee->state != EEPROM_READ_CMD) {
        return;
    }

    if (ee->bit_count < (int)sizeof(ee->bit_buf)) {
        ee->bit_buf[ee->bit_count++] = (uint8_t)(val & 1u);
    }

    if (ee->bit_count < 2) {
        return;
    }

    uint8_t cmd = (uint8_t)((ee->bit_buf[0] << 1) | ee->bit_buf[1]);
    if (cmd == 3u) {
        /* Lettura: 2 bit cmd + 14 bit addr + 1 bit stop = 17 bit */
        int expected = 2 + ee->addr_bits + 1;
        if (ee->bit_count >= expected) {
            uint16_t addr = 0;
            for (int i = 0; i < ee->addr_bits; ++i) {
                addr = (uint16_t)((addr << 1) | ee->bit_buf[2 + i]);
            }
            ee->read_addr = (uint16_t)(addr & addr_mask);
            ee->read_bit = 0;
            ee->state = EEPROM_READ_DATA;
            ee->bit_count = 0;
        }
    } else if (cmd == 2u) {
        /* Scrittura: 2 bit cmd + 14 bit addr + 64 bit data + 1 bit stop = 81 bit */
        int expected = 2 + ee->addr_bits + 64 + 1;
        if (ee->bit_count >= expected) {
            uint16_t addr = 0;
            for (int i = 0; i < ee->addr_bits; ++i) {
                addr = (uint16_t)((addr << 1) | ee->bit_buf[2 + i]);
            }
            addr &= addr_mask;
            for (int b = 0; b < 8; ++b) {
                uint8_t byte_val = 0;
                for (int bit = 0; bit < 8; ++bit) {
                    byte_val = (uint8_t)((byte_val << 1) | ee->bit_buf[2 + ee->addr_bits + b * 8 + bit]);
                }
                uint32_t byte_idx = (uint32_t)addr * 8u + (uint32_t)b;
                if (byte_idx < GBA_EEPROM_SIZE) {
                    ee->data[byte_idx] = byte_val;
                }
            }
            ee->dirty = true;
            gba_eeprom_save(ee);
            {
                FILE *tf = ee_trace_file();
                if (tf) {
                    fprintf(tf, "WRITE word=0x%03X bus=0x%08X data=", addr, bus_addr);
                    ee_trace_hex8(tf, &ee->data[(uint32_t)addr * 8u]);
                    fprintf(tf, "\n");
                    fflush(tf);
                }
            }
            ee->state = EEPROM_IDLE;
            ee->bit_count = 0;
        }
    } else if (cmd == 1u) {
        /* Erase: 2 bit cmd + addr bits + 1 stop bit; clears one 8-byte word */
        int expected = 2 + ee->addr_bits + 1;
        if (ee->bit_count >= expected) {
            uint16_t addr = 0;
            for (int i = 0; i < ee->addr_bits; ++i) {
                addr = (uint16_t)((addr << 1) | ee->bit_buf[2 + i]);
            }
            addr &= addr_mask;
            for (int b = 0; b < 8; ++b) {
                uint32_t byte_idx = (uint32_t)addr * 8u + (uint32_t)b;
                if (byte_idx < GBA_EEPROM_SIZE) {
                    ee->data[byte_idx] = 0xFFu;
                }
            }
            ee->dirty = true;
            gba_eeprom_save(ee);
            {
                FILE *tf = ee_trace_file();
                if (tf) {
                    fprintf(tf, "ERASE word=0x%03X bus=0x%08X\n", addr, bus_addr);
                    fflush(tf);
                }
            }
            ee->state = EEPROM_IDLE;
            ee->bit_count = 0;
        }
    } else if (ee->bit_count >= 2 + ee->addr_bits + 1) {
        ee->state = EEPROM_IDLE;
        ee->bit_count = 0;
    }
}
