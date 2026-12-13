#ifndef GBA_BUS_H
#define GBA_BUS_H

#include "rom.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define GBA_BIOS_SIZE   (16u * 1024u)
#define GBA_EWRAM_SIZE  (256u * 1024u)
#define GBA_IWRAM_SIZE  (32u * 1024u)
#define GBA_IO_SIZE     (1024u)
#define GBA_PAL_SIZE    (1024u)
#define GBA_VRAM_SIZE   (96u * 1024u)
#define GBA_OAM_SIZE    (1024u)
#define GBA_SRAM_SIZE   (64u * 1024u)
#define GBA_FLASH_SIZE  (128u * 1024u)

/* Indici principali dei registri I/O (offset rispetto a 0x04000000) */
enum {
    IO_DISPCNT  = 0x000,
    IO_DISPSTAT = 0x004,
    IO_VCOUNT   = 0x006,
    IO_BG0CNT   = 0x008,
    IO_BG1CNT   = 0x00A,
    IO_BG2CNT   = 0x00C,
    IO_BG3CNT   = 0x00E,
    IO_BG0HOFS  = 0x010,
    IO_BG0VOFS  = 0x012,
    IO_BG1HOFS  = 0x014,
    IO_BG1VOFS  = 0x016,
    IO_BG2HOFS  = 0x018,
    IO_BG2VOFS  = 0x01A,
    IO_BG3HOFS  = 0x01C,
    IO_BG3VOFS  = 0x01E,
    IO_BLDCNT   = 0x050,
    IO_BLDALPHA = 0x052,
    IO_BLDY     = 0x054,
    IO_DMA0SAD  = 0x0B0,
    IO_DMA0CNT_H = 0x0BA,
    IO_DMA3CNT_H = 0x0DE,
    IO_TM0CNT_L = 0x100,
    IO_TM0CNT_H = 0x102,
    IO_KEYINPUT = 0x130,
    IO_KEYCNT   = 0x132,
    IO_IE       = 0x200,
    IO_IF       = 0x202,
    IO_WAITCNT  = 0x204,
    IO_IME      = 0x208,
    IO_POSTFLG  = 0x300,
    IO_HALTCNT  = 0x301
};

typedef struct GbaBus GbaBus;

/* Callback opzionali per collegare DMA, Timer e EEPROM senza dipendenze circolari */
typedef void (*GbaDmaTriggerFn)(void *ctx, int channel);
typedef uint16_t (*GbaTimerReadFn)(void *ctx, int timer_id);
typedef void (*GbaTimerWriteFn)(void *ctx, int timer_id, uint16_t offset, uint16_t val);
typedef uint16_t (*GbaEepromReadFn)(void *ctx, uint32_t addr);
typedef void (*GbaEepromWriteFn)(void *ctx, uint32_t addr, uint16_t val);
typedef void (*GbaFifoWriteFn)(void *ctx, int fifo_id, uint32_t word);
typedef void (*GbaSoundCntHWriteFn)(void *ctx, uint16_t val);
typedef void (*GbaSoundWriteFn)(void *ctx, uint32_t offset, uint16_t val);

struct GbaBus {
    const GbaRom *rom;
    uint8_t bios[GBA_BIOS_SIZE];
    uint8_t ewram[GBA_EWRAM_SIZE];
    uint8_t iwram[GBA_IWRAM_SIZE];
    uint8_t io[GBA_IO_SIZE];
    uint8_t palette[GBA_PAL_SIZE];
    uint8_t vram[GBA_VRAM_SIZE];
    uint8_t oam[GBA_OAM_SIZE];
    uint8_t sram[GBA_SRAM_SIZE];
    uint8_t flash[GBA_FLASH_SIZE];

    uint32_t open_bus_value;
    bool halt_requested;
    bool sram_dirty;
    bool flash_dirty;
    int flash_mode;
    int flash_unlock;
    int flash_bank;
    bool bios_intr_wait_active;

    void *dma_ctx;
    GbaDmaTriggerFn dma_trigger;

    void *timer_ctx;
    GbaTimerReadFn timer_read;
    GbaTimerWriteFn timer_write;

    void *eeprom_ctx;
    GbaEepromReadFn eeprom_read;
    GbaEepromWriteFn eeprom_write;

    void *audio_ctx;
    GbaFifoWriteFn fifo_write;
    GbaSoundCntHWriteFn soundcnt_h_write;
    GbaSoundWriteFn sound_write;
};

void gba_bus_init(GbaBus *bus, const GbaRom *rom);
void gba_bus_set_debug_pc(uint32_t pc); /* current instruction PC (traces only) */
FILE *gba_bus_trace_file(void); /* shared debug-trace stream (GBAEMU_TRACE_FILE or NULL->stderr) */
void gba_bus_reset(GbaBus *bus);

uint8_t gba_bus_read8(GbaBus *bus, uint32_t addr);
uint16_t gba_bus_read16(GbaBus *bus, uint32_t addr);
uint32_t gba_bus_read32(GbaBus *bus, uint32_t addr);

void gba_bus_write8(GbaBus *bus, uint32_t addr, uint8_t val);
void gba_bus_write16(GbaBus *bus, uint32_t addr, uint16_t val);
void gba_bus_write32(GbaBus *bus, uint32_t addr, uint32_t val);

/* Accessi diretti ai registri I/O a 16 bit */
static inline uint16_t gba_io_read16(const GbaBus *bus, uint32_t offset) {
    return (uint16_t)(bus->io[offset] | ((uint16_t)bus->io[offset + 1u] << 8));
}

static inline void gba_io_write16_raw(GbaBus *bus, uint32_t offset, uint16_t val) {
    bus->io[offset] = (uint8_t)(val & 0xFFu);
    bus->io[offset + 1u] = (uint8_t)(val >> 8);
}

#endif /* GBA_BUS_H */
