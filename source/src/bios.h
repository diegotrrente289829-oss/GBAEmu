#ifndef GBA_BIOS_H
#define GBA_BIOS_H

#include "cpu.h"

/* Installa il piccolo stub IRQ ARM in bus->bios (0x00000018) senza BIOS esterno. */
void gba_bios_install_hle(GbaBus *bus);

/* Gestore SWI in High-Level Emulation per tutte le chiamate BIOS usate dai giochi GBA. */
void gba_bios_swi(GbaCpu *cpu, uint8_t swi_num);

#endif /* GBA_BIOS_H */
