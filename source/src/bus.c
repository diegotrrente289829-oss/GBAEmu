#include "bus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Trace non-16-bit EEPROM accesses (they bypass the serial protocol). */
static void trace_bus_eeprom(const char *what, uint32_t addr) {
    static int enabled = -1;
    if (enabled < 0) {
        enabled = getenv("GBAEMU_EEPROM_TRACE") ? 1 : 0;
    }
    if (!enabled) return;
    FILE *f = fopen("eeprom_trace.txt", "a");
    if (f) {
        fprintf(f, "BUS %s addr=0x%08X\n", what, addr);
        fclose(f);
    }
}

/* ---- Flash cartridge (64 KiB / 128 KiB) ---------------------------------
   Flash saves are command-based, unlike battery SRAM. The state machine
   below implements the command set used by the Nintendo/Panasonic chips
   (unlock AA/55, ID 90, byte program A0, sector/chip erase 80+30/10,
   128 KiB bank select B0 and reset F0). */
enum {
    FLASH_MODE_READ = 0,
    FLASH_MODE_ID,
    FLASH_MODE_WRITE,
    FLASH_MODE_ERASE,
    FLASH_MODE_BANK
};

static bool flash_enabled(const GbaBus *bus) {
    return bus->rom && bus->rom->save_type == GBA_SAVE_FLASH;
}

static uint32_t flash_storage_size(const GbaBus *bus) {
    return (bus->rom && bus->rom->flash_1m) ? GBA_FLASH_SIZE : (64u * 1024u);
}

static uint32_t flash_bank_base(const GbaBus *bus) {
    return (bus->rom && bus->rom->flash_1m && bus->flash_bank) ? 0x10000u : 0u;
}

static uint8_t flash_read8(const GbaBus *bus, uint32_t addr) {
    uint32_t low = addr & 0xFFFFu;
    if (bus->flash_mode == FLASH_MODE_ID) {
        if (low == 0) return bus->rom->flash_1m ? 0x62u : 0x32u;
        if (low == 1) return bus->rom->flash_1m ? 0x13u : 0x1Bu;
        return 0xFFu;
    }
    uint32_t off = flash_bank_base(bus) | low;
    if (off >= flash_storage_size(bus)) off &= (flash_storage_size(bus) - 1u);
    return bus->flash[off];
}

static void flash_write8(GbaBus *bus, uint32_t addr, uint8_t val) {
    uint32_t low = addr & 0xFFFFu;
    bool one_meg = bus->rom && bus->rom->flash_1m;

    switch (bus->flash_mode) {
        case FLASH_MODE_WRITE:
            bus->flash[flash_bank_base(bus) | low] = val;
            bus->flash_dirty = true;
            bus->flash_mode = FLASH_MODE_READ;
            bus->flash_unlock = 0;
            return;
        case FLASH_MODE_BANK:
            if (one_meg && low == 0) {
                bus->flash_bank = (val & 1);
            }
            bus->flash_mode = FLASH_MODE_READ;
            bus->flash_unlock = 0;
            return;
        case FLASH_MODE_ERASE:
            if (bus->flash_unlock == 0 && low == 0x5555u && val == 0xAAu) {
                bus->flash_unlock = 1;
                return;
            }
            if (bus->flash_unlock == 1 && low == 0x2AAAu && val == 0x55u) {
                bus->flash_unlock = 2;
                return;
            }
            /* The final erase command (0x30 sector / 0x10 chip) is written
               to the target address, not necessarily to 0x5555, so accept it
               at any address once the AA/55 unlock sequence has run. */
            if (bus->flash_unlock == 2) {
                if (val == 0x30u) { /* 4 KiB sector erase */
                    uint32_t base = flash_bank_base(bus) | (low & 0xF000u);
                    for (uint32_t i = 0; i < 0x1000u; ++i) {
                        bus->flash[base + i] = 0xFFu;
                    }
                    bus->flash_dirty = true;
                } else if (val == 0x10u) { /* chip erase */
                    memset(bus->flash, 0xFF, flash_storage_size(bus));
                    bus->flash_dirty = true;
                }
                bus->flash_mode = FLASH_MODE_READ;
                bus->flash_unlock = 0;
                return;
            }
            if (val == 0xF0u) {
                bus->flash_mode = FLASH_MODE_READ;
                bus->flash_unlock = 0;
                return;
            }
            bus->flash_unlock = 0;
            return;
        default:
            break;
    }

    if (bus->flash_unlock == 0 && low == 0x5555u && val == 0xAAu) {
        bus->flash_unlock = 1;
        return;
    }
    if (bus->flash_unlock == 1 && low == 0x2AAAu && val == 0x55u) {
        bus->flash_unlock = 2;
        return;
    }
    if (bus->flash_unlock == 2 && low == 0x5555u) {
        bus->flash_unlock = 0;
        switch (val) {
            case 0x90u: bus->flash_mode = FLASH_MODE_ID; break;
            case 0xF0u: bus->flash_mode = FLASH_MODE_READ; break;
            case 0xA0u: bus->flash_mode = FLASH_MODE_WRITE; break;
            case 0x80u: bus->flash_mode = FLASH_MODE_ERASE; break;
            case 0xB0u: bus->flash_mode = FLASH_MODE_BANK; break;
            default: break;
        }
        return;
    }
    bus->flash_unlock = 0;
}

static uint32_t map_vram_offset(uint32_t addr) {
    /* La VRAM GBA è 96 KiB: gli indirizzi 0x18000..0x1FFFF specchiano 0x10000..0x17FFF */
    uint32_t off = addr & 0x1FFFFu;
    if (off >= GBA_VRAM_SIZE) {
        off -= 0x8000u;
    }
    return off;
}

static uint32_t read_rom_raw(const GbaRom *rom, uint32_t offset) {
    if (!rom || !rom->data || rom->size == 0) {
        return 0;
    }
    if (offset < rom->size) {
        return rom->data[offset];
    }
    /* Fuori dalla ROM reale il GBA restituisce l'indirizzo a halfword (open bus cartuccia) */
    return ((offset >> 1) & 0xFFFFu);
}

void gba_bus_init(GbaBus *bus, const GbaRom *rom) {
    if (!bus) {
        return;
    }
    memset(bus, 0, sizeof(*bus));
    bus->rom = rom;
    gba_bus_reset(bus);
}

void gba_bus_reset(GbaBus *bus) {
    if (!bus) {
        return;
    }
    memset(bus->ewram, 0, sizeof(bus->ewram));
    memset(bus->iwram, 0, sizeof(bus->iwram));
    memset(bus->io, 0, sizeof(bus->io));
    memset(bus->palette, 0, sizeof(bus->palette));
    memset(bus->vram, 0, sizeof(bus->vram));
    memset(bus->oam, 0, sizeof(bus->oam));
    memset(bus->sram, 0xFF, sizeof(bus->sram));
    memset(bus->flash, 0xFF, sizeof(bus->flash));

    /* Tutti i tasti rilasciati = bit a 1 (logica attiva bassa su GBA);
       i sei bit alti di KEYINPUT sono sempre 1. */
    gba_io_write16_raw(bus, IO_KEYINPUT, 0xFFFFu);
    bus->open_bus_value = 0;
    bus->sram_dirty = false;
    bus->flash_dirty = false;
    bus->flash_mode = FLASH_MODE_READ;
    bus->flash_unlock = 0;
    bus->flash_bank = 0;
    bus->halt_requested = false;
    bus->bios_intr_wait_active = false;
}

static uint32_t g_debug_pc = 0;
static uint32_t g_bios_last_opcode = 0xE25EF004u;

void gba_bus_set_debug_pc(uint32_t pc) {
    g_debug_pc = pc;
}

FILE *gba_bus_trace_file(void) {
    static FILE *fp = NULL;
    static int tried = 0;
    if (!tried) {
        tried = 1;
        const char *p = getenv("GBAEMU_TRACE_FILE");
        if (p && *p) fp = fopen(p, "w");
    }
    return fp;
}

static uint8_t io_read8(GbaBus *bus, uint32_t offset) {
    if (offset >= GBA_IO_SIZE) {
        return 0;
    }
    if (offset == IO_KEYINPUT || offset == IO_KEYINPUT + 1u) {
        static int trace = -1;
        if (trace < 0) trace = getenv("GBAEMU_KEY_TRACE") ? 1 : 0;
        if (trace) {
            static int traced = 0;
            if (traced < 3000) {
                uint16_t kcnt = (uint16_t)(bus->io[IO_KEYCNT] |
                                           (bus->io[IO_KEYCNT + 1u] << 8));
                        fprintf(stderr, "KEY read off=0x%03X val=0x%02X pc=0x%08X KEYCNT=0x%04X\n",
                                offset, bus->io[offset], g_debug_pc, kcnt);
                ++traced;
            }
        }
    }
    /* I timer in lettura restituiscono il contatore live se collegati */
    if (offset >= IO_TM0CNT_L && offset < 0x110u && bus->timer_read) {
        int timer_id = (int)((offset - IO_TM0CNT_L) >> 2);
        if ((offset & 2u) == 0) {
            uint16_t cnt = bus->timer_read(bus->timer_ctx, timer_id);
            return (offset & 1u) ? (uint8_t)(cnt >> 8) : (uint8_t)(cnt & 0xFFu);
        }
    }
    return bus->io[offset];
}

static void io_write8(GbaBus *bus, uint32_t offset, uint8_t val) {
    if (offset >= GBA_IO_SIZE) {
        return;
    }
    /* KEYINPUT e VCOUNT sono di sola lettura */
    if (offset == IO_KEYINPUT || offset == IO_KEYINPUT + 1u ||
        offset == IO_VCOUNT || offset == IO_VCOUNT + 1u) {
        return;
    }

    /* IF: scrivere 1 su un bit lo azzera (acknowledge interrupt) */
    if (offset == IO_IF || offset == IO_IF + 1u) {
        bus->io[offset] &= (uint8_t)(~val);
        return;
    }

    /* HALTCNT: qualsiasi scrittura mette la CPU in pausa fino al prossimo interrupt */
    if (offset == IO_HALTCNT) {
        bus->io[offset] = val;
        bus->halt_requested = true;
        return;
    }

    bus->io[offset] = val;
}

/* EEPROM: 512-byte chips sit at 0x0D000000, 8 KiB chips at 0x0DFFFF00. */
static bool is_eeprom_access(uint32_t aligned) {
    return (aligned >> 24) == 0x0Du &&
           (aligned >= 0x0DFFFF00u || aligned < 0x0D010000u);
}

uint8_t gba_bus_read8(GbaBus *bus, uint32_t addr) {
    uint8_t region = (uint8_t)(addr >> 24);
    switch (region) {
        case 0x00:
            if (addr < GBA_BIOS_SIZE) {
                if (g_debug_pc < GBA_BIOS_SIZE) {
                    uint8_t v = bus->bios[addr];
                    unsigned lane = (addr & 3u) * 8u;
                    g_bios_last_opcode =
                        (g_bios_last_opcode & ~(0xFFu << lane)) | ((uint32_t)v << lane);
                    return v;
                }
                return (uint8_t)(g_bios_last_opcode >> ((addr & 3u) * 8u));
            }
            break;
        case 0x02:
            return bus->ewram[addr & (GBA_EWRAM_SIZE - 1u)];
        case 0x03: {
            uint32_t masked = addr & (GBA_IWRAM_SIZE - 1u);
            if (masked >= 0x0FF0u && masked <= 0x0FFFu) {
                static int itrace = -1;
                if (itrace < 0) itrace = getenv("GBAEMU_INPUT_TRACE") ? 1 : 0;
                if (itrace) {
                    static int n = 0;
                    if (n < 20000) {
                        fprintf(stderr, "IN read addr=0x%08X val=0x%02X pc=0x%08X\n",
                                addr, bus->iwram[masked], g_debug_pc);
                        ++n;
                    }
                }
            }
            return bus->iwram[masked];
        }
        case 0x04:
            return io_read8(bus, addr & 0xFFFFFFu);
        case 0x05:
            return bus->palette[addr & (GBA_PAL_SIZE - 1u)];
        case 0x06:
            return bus->vram[map_vram_offset(addr)];
        case 0x07:
            return bus->oam[addr & (GBA_OAM_SIZE - 1u)];
        case 0x08:
        case 0x09:
        case 0x0A:
        case 0x0B:
        case 0x0C:
        case 0x0D: {
            if (is_eeprom_access(addr & ~1u)) trace_bus_eeprom("READ8 EEPROM", addr);
            uint32_t off = addr & 0x01FFFFFFu;
            if (bus->rom && off < bus->rom->size) {
                return bus->rom->data[off];
            }
            return (uint8_t)(read_rom_raw(bus->rom, off) >> ((addr & 1u) * 8u));
        }
        case 0x0E:
        case 0x0F:
            if (flash_enabled(bus)) {
                return flash_read8(bus, addr);
            }
            return bus->sram[addr & (GBA_SRAM_SIZE - 1u)];
        default:
            break;
    }
    return (uint8_t)(bus->open_bus_value >> ((addr & 3u) * 8u));
}

uint16_t gba_bus_read16(GbaBus *bus, uint32_t addr) {
    uint32_t aligned = addr & ~1u;
    if (is_eeprom_access(aligned) && bus->eeprom_read) {
        return bus->eeprom_read(bus->eeprom_ctx, aligned);
    }
    uint16_t lo = gba_bus_read8(bus, aligned);
    uint16_t hi = gba_bus_read8(bus, aligned + 1u);
    return (uint16_t)(lo | (hi << 8));
}

uint32_t gba_bus_read32(GbaBus *bus, uint32_t addr) {
    uint32_t aligned = addr & ~3u;
    if (is_eeprom_access(aligned)) trace_bus_eeprom("READ32 EEPROM", aligned);
    uint32_t b0 = gba_bus_read8(bus, aligned);
    uint32_t b1 = gba_bus_read8(bus, aligned + 1u);
    uint32_t b2 = gba_bus_read8(bus, aligned + 2u);
    uint32_t b3 = gba_bus_read8(bus, aligned + 3u);
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

void gba_bus_write8(GbaBus *bus, uint32_t addr, uint8_t val) {
    {
        static int watch_mode = -1;
        static int watch_count = 0;
        if (watch_mode < 0) watch_mode = getenv("GBAEMU_WATCH_TRACE") ? 1 : 0;
        if (watch_mode && watch_count < 20000 &&
            (addr == 0x0200AF2Cu || addr == 0x03003F8Cu)) {
            FILE *tf = gba_bus_trace_file();
            fprintf(tf ? tf : stderr, "WATCH addr=%08X val=%02X pc=%08X\n", addr, val, g_debug_pc);
            ++watch_count;
        }
    }
    uint8_t region = (uint8_t)(addr >> 24);
    switch (region) {
        case 0x02:
            bus->ewram[addr & (GBA_EWRAM_SIZE - 1u)] = val;
            break;
        case 0x03:
            bus->iwram[addr & (GBA_IWRAM_SIZE - 1u)] = val;
            break;
        case 0x04: {
            uint32_t off = addr & 0xFFFFFFu;
            io_write8(bus, off, val);
            /* A sound driver can retrigger a PSG channel with an 8-bit write
               to the high byte of its trigger register (NRx4). Latch those
               writes too, otherwise a short trigger between two audio samples
               is lost and the effect never starts (or a stale sample keeps
               droning, which sounds like a buzz). */
            static const uint32_t trig_hi[4] = {0x065u, 0x06Du, 0x075u, 0x07Du};
            for (int i = 0; i < 4; ++i) {
                if (off == trig_hi[i] && (val & 0x80u) != 0u && bus->sound_write) {
                    bus->sound_write(bus->audio_ctx, trig_hi[i] & ~1u, 0x8000u);
                    break;
                }
            }
            break;
        }
        case 0x05: {
            /* Scrittura 8-bit in Palette RAM duplica il byte sull'halfword */
            uint32_t off = addr & (GBA_PAL_SIZE - 1u) & ~1u;
            bus->palette[off] = val;
            bus->palette[off + 1u] = val;
            break;
        }
        case 0x06: {
            /* Scrittura 8-bit su BG VRAM duplica il byte; su OBJ VRAM (>= 0x10000) viene ignorata */
            uint32_t off = map_vram_offset(addr);
            uint16_t dispcnt = gba_io_read16(bus, IO_DISPCNT);
            uint32_t obj_boundary = ((dispcnt & 7u) >= 3u) ? 0x14000u : 0x10000u;
            if (off < obj_boundary) {
                uint32_t aligned = off & ~1u;
                bus->vram[aligned] = val;
                bus->vram[aligned + 1u] = val;
            }
            break;
        }
        case 0x07:
            /* OAM ignora le scritture a 8 bit */
            break;
        case 0x0E:
        case 0x0F:
            if (flash_enabled(bus)) {
                flash_write8(bus, addr, val);
            } else {
                bus->sram[addr & (GBA_SRAM_SIZE - 1u)] = val;
                bus->sram_dirty = true;
            }
            break;
        default:
            break;
    }
}

void gba_bus_write16(GbaBus *bus, uint32_t addr, uint16_t val) {
    uint32_t aligned = addr & ~1u;
    uint8_t region = (uint8_t)(aligned >> 24);

    if (region == 0x04) {
        uint32_t off = aligned & 0xFFFFFFu;
        if (off >= IO_TM0CNT_L && off < 0x110u && bus->timer_write) {
            int timer_id = (int)((off - IO_TM0CNT_L) >> 2);
            bus->timer_write(bus->timer_ctx, timer_id, (uint16_t)(off & 2u), val);
            return;
        }
        io_write8(bus, off, (uint8_t)(val & 0xFFu));
        io_write8(bus, off + 1u, (uint8_t)(val >> 8));

        /* Controllo attivazione immediata DMA (registro CNT_H per canali 0..3) */
        if (bus->dma_trigger && (off == 0xBAu || off == 0xC6u || off == 0xD2u || off == 0xDEu)) {
            int ch = (int)((off - 0xBAu) / 12u);
            bus->dma_trigger(bus->dma_ctx, ch);
        }
        if (off == 0x082u && bus->soundcnt_h_write) {
            bus->soundcnt_h_write(bus->audio_ctx, val);
        }
        if (bus->sound_write && off >= 0x060u && off <= 0x0A6u) {
            bus->sound_write(bus->audio_ctx, off, val);
        }
        return;
    }

    if (region == 0x05) {
        uint32_t off = aligned & (GBA_PAL_SIZE - 1u);
        bus->palette[off] = (uint8_t)(val & 0xFFu);
        bus->palette[off + 1u] = (uint8_t)(val >> 8);
        return;
    }

    if (region == 0x06) {
        uint32_t off = map_vram_offset(aligned);
        bus->vram[off] = (uint8_t)(val & 0xFFu);
        bus->vram[off + 1u] = (uint8_t)(val >> 8);
        return;
    }

    if (region == 0x07) {
        uint32_t off = aligned & (GBA_OAM_SIZE - 1u);
        bus->oam[off] = (uint8_t)(val & 0xFFu);
        bus->oam[off + 1u] = (uint8_t)(val >> 8);
        return;
    }

    if (is_eeprom_access(aligned) && bus->eeprom_write) {
        bus->eeprom_write(bus->eeprom_ctx, aligned, val);
        return;
    }

    gba_bus_write8(bus, aligned, (uint8_t)(val & 0xFFu));
    gba_bus_write8(bus, aligned + 1u, (uint8_t)(val >> 8));
}

void gba_bus_write32(GbaBus *bus, uint32_t addr, uint32_t val) {
    uint32_t aligned = addr & ~3u;
    if (is_eeprom_access(aligned)) trace_bus_eeprom("WRITE32 EEPROM", aligned);
    if ((aligned >> 24) == 0x04u && bus->fifo_write) {
        uint32_t off = aligned & 0xFFFFFFu;
        if (off == 0x0A0u) {
            bus->fifo_write(bus->audio_ctx, 0, val);
            return;
        }
        if (off == 0x0A4u) {
            bus->fifo_write(bus->audio_ctx, 1, val);
            return;
        }
    }
    gba_bus_write16(bus, aligned, (uint16_t)(val & 0xFFFFu));
    gba_bus_write16(bus, aligned + 2u, (uint16_t)(val >> 16));
}
