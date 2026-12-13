#ifndef GBA_PPU_H
#define GBA_PPU_H

#include "bus.h"
#include "hw.h"

#include <stdbool.h>
#include <stdint.h>

#define GBA_SCREEN_W 240
#define GBA_SCREEN_H 160

typedef struct {
    GbaBus *bus;
    GbaHw *hw;
    uint32_t framebuffer[GBA_SCREEN_W * GBA_SCREEN_H];

    int scanline;
    int cycle_in_line;
    bool in_hblank;

    /* Punti di riferimento interni per i livelli affini BG2 e BG3 */
    int32_t bg2_ref_x;
    int32_t bg2_ref_y;
    int32_t bg3_ref_x;
    int32_t bg3_ref_y;
} GbaPpu;

void gba_ppu_init(GbaPpu *ppu, GbaBus *bus, GbaHw *hw);
void gba_ppu_reset(GbaPpu *ppu);

/* Avanza la PPU di 'cycles' cicli CPU; restituisce true quando un frame è completo. */
bool gba_ppu_step(GbaPpu *ppu, int cycles);

#endif /* GBA_PPU_H */
