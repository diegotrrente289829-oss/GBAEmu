#ifndef GBA_HW_H
#define GBA_HW_H

#include "bus.h"

#include <stdbool.h>
#include <stdint.h>

/* Bit di interrupt in IE / IF */
enum {
    IRQ_VBLANK = (1u << 0),
    IRQ_HBLANK = (1u << 1),
    IRQ_VCOUNT = (1u << 2),
    IRQ_TIMER0 = (1u << 3),
    IRQ_TIMER1 = (1u << 4),
    IRQ_TIMER2 = (1u << 5),
    IRQ_TIMER3 = (1u << 6),
    IRQ_DMA0   = (1u << 8),
    IRQ_DMA1   = (1u << 9),
    IRQ_DMA2   = (1u << 10),
    IRQ_DMA3   = (1u << 11),
    IRQ_KEYPAD = (1u << 12)
};

typedef struct {
    uint32_t internal_src;
    uint32_t internal_dst;
    uint32_t internal_cnt;
    bool was_enabled;
} GbaDmaChannel;

typedef struct {
    uint16_t reload;
    uint16_t counter;
    uint16_t ctrl;
    uint32_t sub_cycles;
} GbaTimer;

typedef void (*GbaTimerOverflowFn)(void *ctx, int timer_id);

typedef struct {
    GbaBus *bus;
    GbaDmaChannel dma[4];
    GbaTimer timers[4];
    void *audio_ctx;
    GbaTimerOverflowFn audio_timer_cb;
    bool keypad_irq_prev;
} GbaHw;

void gba_hw_init(GbaHw *hw, GbaBus *bus);
void gba_hw_reset(GbaHw *hw);

/* Re-evaluates KEYCNT after KEYINPUT changes and raises the keypad IRQ. */
void gba_hw_keypad_update(GbaHw *hw);

/* Segnala una richiesta di interrupt nel registro IF. */
void gba_hw_raise_irq(GbaBus *bus, uint16_t irq_bit);

/* Esegue i trasferimenti DMA associati a VBlank, HBlank o Sound FIFO. */
void gba_hw_dma_on_vblank(GbaHw *hw);
void gba_hw_dma_on_hblank(GbaHw *hw);
void gba_hw_dma_on_fifo(GbaHw *hw, int fifo_channel);

/* Avanza i 4 timer hardware di 'cycles' cicli CPU. */
void gba_hw_timers_step(GbaHw *hw, int cycles);

#endif /* GBA_HW_H */
