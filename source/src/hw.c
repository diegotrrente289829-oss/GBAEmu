#include "hw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint16_t TIMER_PRESCALERS[4] = {1u, 64u, 256u, 1024u};

void gba_hw_raise_irq(GbaBus *bus, uint16_t irq_bit) {
    uint16_t current = gba_io_read16(bus, IO_IF);
    gba_io_write16_raw(bus, IO_IF, (uint16_t)(current | irq_bit));
}

static uint32_t io_read32(const GbaBus *bus, uint32_t off) {
    return (uint32_t)bus->io[off] |
           ((uint32_t)bus->io[off + 1u] << 8) |
           ((uint32_t)bus->io[off + 2u] << 16) |
           ((uint32_t)bus->io[off + 3u] << 24);
}

static void run_dma_channel(GbaHw *hw, int ch, bool fifo_mode) {
    uint32_t base_off = (uint32_t)(IO_DMA0SAD + ch * 12);
    uint16_t ctrl = gba_io_read16(hw->bus, base_off + 10u);
    if ((ctrl & 0x8000u) == 0u) {
        return;
    }

    GbaDmaChannel *d = &hw->dma[ch];
    uint32_t count = fifo_mode ? 4u : d->internal_cnt;
    if (count == 0u) {
        count = (ch == 3) ? 0x10000u : 0x4000u;
    }

    bool word32 = fifo_mode || ((ctrl & (1u << 10)) != 0u);
    uint32_t step = word32 ? 4u : 2u;
    uint32_t dst_mode = (ctrl >> 5) & 3u;
    uint32_t src_mode = (ctrl >> 7) & 3u;

    for (uint32_t i = 0; i < count; ++i) {
        if (word32) {
            uint32_t val = gba_bus_read32(hw->bus, d->internal_src);
            gba_bus_write32(hw->bus, d->internal_dst, val);
        } else {
            uint16_t val = gba_bus_read16(hw->bus, d->internal_src);
            gba_bus_write16(hw->bus, d->internal_dst, val);
        }

        if (src_mode == 0u) d->internal_src += step;
        else if (src_mode == 1u) d->internal_src -= step;

        if (!fifo_mode) {
            if (dst_mode == 0u || dst_mode == 3u) d->internal_dst += step;
            else if (dst_mode == 1u) d->internal_dst -= step;
        }
    }

    if (ctrl & (1u << 14)) {
        gba_hw_raise_irq(hw->bus, (uint16_t)(IRQ_DMA0 << ch));
    }

    bool repeat = (ctrl & (1u << 9)) != 0u;
    uint32_t timing = (ctrl >> 12) & 3u;
    if (!repeat || timing == 0u) {
        gba_io_write16_raw(hw->bus, base_off + 10u, (uint16_t)(ctrl & ~0x8000u));
        d->was_enabled = false;
    } else if (dst_mode == 3u && !fifo_mode) {
        d->internal_dst = io_read32(hw->bus, base_off + 4u);
    }
    if (repeat && timing != 0u) {
        d->internal_cnt = gba_io_read16(hw->bus, base_off + 8u);
    }
}

static void on_dma_write(void *ctx, int ch) {
    GbaHw *hw = (GbaHw *)ctx;
    uint32_t base_off = (uint32_t)(IO_DMA0SAD + ch * 12);
    uint16_t ctrl = gba_io_read16(hw->bus, base_off + 10u);
    GbaDmaChannel *d = &hw->dma[ch];

    bool enabled = (ctrl & 0x8000u) != 0u;
    if (enabled && !d->was_enabled) {
        d->internal_src = io_read32(hw->bus, base_off + 0u);
        d->internal_dst = io_read32(hw->bus, base_off + 4u);
        d->internal_cnt = gba_io_read16(hw->bus, base_off + 8u);
        d->was_enabled = true;
        if (((ctrl >> 12) & 3u) == 0u) {
            run_dma_channel(hw, ch, false);
        }
    } else if (!enabled) {
        d->was_enabled = false;
    }
}

static uint16_t on_timer_read(void *ctx, int timer_id) {
    GbaHw *hw = (GbaHw *)ctx;
    return hw->timers[timer_id].counter;
}

static void on_timer_write(void *ctx, int timer_id, uint16_t offset, uint16_t val) {
    GbaHw *hw = (GbaHw *)ctx;
    GbaTimer *t = &hw->timers[timer_id];
    if (offset == 0u) {
        t->reload = val;
    } else {
        bool was_on = (t->ctrl & 0x80u) != 0u;
        bool now_on = (val & 0x80u) != 0u;
        t->ctrl = val;
        if (!was_on && now_on) {
            t->counter = t->reload;
            t->sub_cycles = 0;
        }
        gba_io_write16_raw(hw->bus, (uint32_t)(IO_TM0CNT_H + timer_id * 4), val);
    }
}

void gba_hw_init(GbaHw *hw, GbaBus *bus) {
    if (!hw) {
        return;
    }
    memset(hw, 0, sizeof(*hw));
    hw->bus = bus;
    bus->dma_ctx = hw;
    bus->dma_trigger = on_dma_write;
    bus->timer_ctx = hw;
    bus->timer_read = on_timer_read;
    bus->timer_write = on_timer_write;
    gba_hw_reset(hw);
}

void gba_hw_reset(GbaHw *hw) {
    if (!hw) {
        return;
    }
    memset(hw->dma, 0, sizeof(hw->dma));
    memset(hw->timers, 0, sizeof(hw->timers));
    hw->keypad_irq_prev = false;
}

void gba_hw_keypad_update(GbaHw *hw) {
    if (!hw || !hw->bus) {
        return;
    }
    GbaBus *bus = hw->bus;
    uint16_t keycnt = gba_io_read16(bus, IO_KEYCNT);
    if ((keycnt & 0x4000u) == 0u) {
        hw->keypad_irq_prev = false;
        return;
    }
    uint16_t mask = (uint16_t)(keycnt & 0x03FFu);
    uint16_t keys = gba_io_read16(bus, IO_KEYINPUT) & 0x03FFu;
    bool condition;
    if (keycnt & 0x8000u) {
        /* AND: fire when all selected keys are pressed (0 = pressed). */
        condition = (mask != 0u) && ((keys & mask) == 0u);
    } else {
        /* OR: fire when any selected key is pressed. */
        condition = (mask != 0u) && ((keys & mask) != mask);
    }
    if (condition && !hw->keypad_irq_prev) {
        gba_hw_raise_irq(bus, (uint16_t)IRQ_KEYPAD);
    }
    hw->keypad_irq_prev = condition;
}

void gba_hw_dma_on_vblank(GbaHw *hw) {
    for (int ch = 0; ch < 4; ++ch) {
        uint16_t ctrl = gba_io_read16(hw->bus, (uint32_t)(IO_DMA0CNT_H + ch * 12));
        if ((ctrl & 0x8000u) && (((ctrl >> 12) & 3u) == 1u)) {
            run_dma_channel(hw, ch, false);
        }
    }
}

void gba_hw_dma_on_hblank(GbaHw *hw) {
    for (int ch = 0; ch < 4; ++ch) {
        uint16_t ctrl = gba_io_read16(hw->bus, (uint32_t)(IO_DMA0CNT_H + ch * 12));
        if ((ctrl & 0x8000u) && (((ctrl >> 12) & 3u) == 2u)) {
            run_dma_channel(hw, ch, false);
        }
    }
}

void gba_hw_dma_on_fifo(GbaHw *hw, int fifo_channel) {
    int ch = (fifo_channel == 0) ? 1 : 2;
    uint16_t ctrl = gba_io_read16(hw->bus, (uint32_t)(IO_DMA0CNT_H + ch * 12));
    if (getenv("GBAEMU_DMA_TRACE")) {
        fprintf(stderr, "dma_on_fifo ch=%d ctrl=0x%04X\n", ch, ctrl);
    }
    if ((ctrl & 0x8000u) && (((ctrl >> 12) & 3u) == 3u)) {
        run_dma_channel(hw, ch, true);
    }
}

static void timer_tick_one(GbaHw *hw, int i, uint32_t ticks) {
    GbaTimer *t = &hw->timers[i];
    uint32_t sum = (uint32_t)t->counter + ticks;
    while (sum > 0xFFFFu) {
        sum -= (0x10000u - (uint32_t)t->reload);
        if (t->ctrl & (1u << 6)) {
            gba_hw_raise_irq(hw->bus, (uint16_t)(IRQ_TIMER0 << i));
        }
        if (hw->audio_timer_cb && (i == 0 || i == 1)) {
            hw->audio_timer_cb(hw->audio_ctx, i);
        }
        if (i < 3 && (hw->timers[i + 1].ctrl & 0x84u) == 0x84u) {
            timer_tick_one(hw, i + 1, 1u);
        }
    }
    t->counter = (uint16_t)sum;
}

void gba_hw_timers_step(GbaHw *hw, int cycles) {
    for (int i = 0; i < 4; ++i) {
        GbaTimer *t = &hw->timers[i];
        if ((t->ctrl & 0x80u) == 0u || (i > 0 && (t->ctrl & 0x04u) != 0u)) {
            continue;
        }
        uint32_t prescaler = TIMER_PRESCALERS[t->ctrl & 3u];
        t->sub_cycles += (uint32_t)cycles;
        uint32_t ticks = t->sub_cycles / prescaler;
        t->sub_cycles %= prescaler;
        if (ticks > 0u) {
            timer_tick_one(hw, i, ticks);
        }
    }
}
