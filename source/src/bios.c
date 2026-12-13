#include "bios.h"

#include <math.h>
#include <string.h>

static void write_bios_u32(GbaBus *bus, uint32_t addr, uint32_t val) {
    bus->bios[addr + 0u] = (uint8_t)(val & 0xFFu);
    bus->bios[addr + 1u] = (uint8_t)((val >> 8) & 0xFFu);
    bus->bios[addr + 2u] = (uint8_t)((val >> 16) & 0xFFu);
    bus->bios[addr + 3u] = (uint8_t)(val >> 24);
}

void gba_bios_install_hle(GbaBus *bus) {
    if (!bus) {
        return;
    }
    memset(bus->bios, 0, sizeof(bus->bios));

    /* Stub IRQ a 0x00000018:
     * 0x18: STMFD SP!, {R0-R3, R12, LR}
     * 0x1C: MOV   R0, #0x04000000
     * 0x20: ADD   LR, PC, #0           -> LR = 0x28
     * 0x24: LDR   PC, [R0, #-4]        -> salta a [0x03007FFC]
     * 0x28: LDMFD SP!, {R0-R3, R12, LR}
     * 0x2C: SUBS  PC, LR, #4
     */
    write_bios_u32(bus, 0x18u, 0xE92D500Fu);
    write_bios_u32(bus, 0x1Cu, 0xE3A00301u);
    write_bios_u32(bus, 0x20u, 0xE28FE000u);
    write_bios_u32(bus, 0x24u, 0xE510F004u);
    write_bios_u32(bus, 0x28u, 0xE8BD500Fu);
    write_bios_u32(bus, 0x2Cu, 0xE25EF004u);
}

static void swi_intr_wait(GbaCpu *cpu, uint32_t discard_old, uint32_t mask) {
    uint16_t bios_if = gba_bus_read16(cpu->bus, 0x03007FF8u);
    if (!cpu->bus->bios_intr_wait_active && discard_old) {
        bios_if &= (uint16_t)(~mask);
        gba_bus_write16(cpu->bus, 0x03007FF8u, bios_if);
    }

    if ((bios_if & mask) != 0u) {
        bios_if &= (uint16_t)(~mask);
        gba_bus_write16(cpu->bus, 0x03007FF8u, bios_if);
        cpu->bus->bios_intr_wait_active = false;
        return;
    }

    /* Abilita IME e mette la CPU in HALT; al risveglio riesegue la SWI senza scartare i flag */
    cpu->bus->bios_intr_wait_active = true;
    gba_io_write16_raw(cpu->bus, IO_IME, 1u);
    cpu->bus->halt_requested = true;
    cpu->r[15] -= (cpu->cpsr & CPSR_T) ? 2u : 4u;
}

static void swi_cpu_set(GbaCpu *cpu) {
    uint32_t src = cpu->r[0];
    uint32_t dst = cpu->r[1];
    uint32_t ctrl = cpu->r[2];
    uint32_t count = ctrl & 0x1FFFFFu;
    bool fill = (ctrl & (1u << 24)) != 0u;
    bool word32 = (ctrl & (1u << 26)) != 0u;

    if (word32) {
        uint32_t fill_val = gba_bus_read32(cpu->bus, src);
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t val = fill ? fill_val : gba_bus_read32(cpu->bus, src + i * 4u);
            gba_bus_write32(cpu->bus, dst + i * 4u, val);
        }
    } else {
        uint16_t fill_val = gba_bus_read16(cpu->bus, src);
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t val = fill ? fill_val : gba_bus_read16(cpu->bus, src + i * 2u);
            gba_bus_write16(cpu->bus, dst + i * 2u, val);
        }
    }
}

static void swi_cpu_fast_set(GbaCpu *cpu) {
    uint32_t src = cpu->r[0];
    uint32_t dst = cpu->r[1];
    uint32_t ctrl = cpu->r[2];
    uint32_t count = (ctrl & 0x1FFFFFu);
    count = (count + 7u) & ~7u;
    bool fill = (ctrl & (1u << 24)) != 0u;

    uint32_t fill_val = gba_bus_read32(cpu->bus, src);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t val = fill ? fill_val : gba_bus_read32(cpu->bus, src + i * 4u);
        gba_bus_write32(cpu->bus, dst + i * 4u, val);
    }
}

static void swi_lz77(GbaCpu *cpu, bool vram_16bit) {
    uint32_t src = cpu->r[0];
    uint32_t dst = cpu->r[1];
    uint32_t header = gba_bus_read32(cpu->bus, src);
    uint32_t decomp_size = header >> 8;
    src += 4u;

    uint32_t written = 0;
    uint16_t half = 0;
    while (written < decomp_size) {
        uint8_t flags = gba_bus_read8(cpu->bus, src++);
        for (int bit = 7; bit >= 0 && written < decomp_size; --bit) {
            if ((flags & (1u << bit)) == 0u) {
                uint8_t b = gba_bus_read8(cpu->bus, src++);
                if (vram_16bit) {
                    if ((written & 1u) == 0u) {
                        half = b;
                    } else {
                        half |= (uint16_t)((uint16_t)b << 8);
                        gba_bus_write16(cpu->bus, dst + written - 1u, half);
                    }
                } else {
                    gba_bus_write8(cpu->bus, dst + written, b);
                }
                ++written;
            } else {
                uint8_t b1 = gba_bus_read8(cpu->bus, src++);
                uint8_t b2 = gba_bus_read8(cpu->bus, src++);
                uint32_t len = (uint32_t)(b1 >> 4) + 3u;
                uint32_t disp = (((uint32_t)(b1 & 0x0Fu) << 8) | b2) + 1u;
                for (uint32_t j = 0; j < len && written < decomp_size; ++j) {
                    uint8_t b = gba_bus_read8(cpu->bus, dst + written - disp);
                    if (vram_16bit) {
                        if ((written & 1u) == 0u) {
                            half = b;
                        } else {
                            half |= (uint16_t)((uint16_t)b << 8);
                            gba_bus_write16(cpu->bus, dst + written - 1u, half);
                        }
                    } else {
                        gba_bus_write8(cpu->bus, dst + written, b);
                    }
                    ++written;
                }
            }
        }
    }
}

static void swi_rl_uncomp(GbaCpu *cpu, bool vram_16bit) {
    uint32_t src = cpu->r[0];
    uint32_t dst = cpu->r[1];
    uint32_t header = gba_bus_read32(cpu->bus, src);
    uint32_t decomp_size = header >> 8;
    src += 4u;

    uint32_t written = 0;
    uint16_t half = 0;
    while (written < decomp_size) {
        uint8_t flag = gba_bus_read8(cpu->bus, src++);
        bool compressed = (flag & 0x80u) != 0u;
        uint32_t len = (uint32_t)(flag & 0x7Fu) + (compressed ? 3u : 1u);
        uint8_t rep = compressed ? gba_bus_read8(cpu->bus, src++) : 0u;
        for (uint32_t i = 0; i < len && written < decomp_size; ++i) {
            uint8_t b = compressed ? rep : gba_bus_read8(cpu->bus, src++);
            if (vram_16bit) {
                if ((written & 1u) == 0u) {
                    half = b;
                } else {
                    half |= (uint16_t)((uint16_t)b << 8);
                    gba_bus_write16(cpu->bus, dst + written - 1u, half);
                }
            } else {
                gba_bus_write8(cpu->bus, dst + written, b);
            }
            ++written;
        }
    }
}

static void swi_bg_affine_set(GbaCpu *cpu) {
    uint32_t src = cpu->r[0];
    uint32_t dst = cpu->r[1];
    uint32_t count = cpu->r[2];
    for (uint32_t i = 0; i < count; ++i) {
        int32_t bg_x = (int32_t)gba_bus_read32(cpu->bus, src + 0u);
        int32_t bg_y = (int32_t)gba_bus_read32(cpu->bus, src + 4u);
        int16_t disp_x = (int16_t)gba_bus_read16(cpu->bus, src + 8u);
        int16_t disp_y = (int16_t)gba_bus_read16(cpu->bus, src + 10u);
        int16_t sx = (int16_t)gba_bus_read16(cpu->bus, src + 12u);
        int16_t sy = (int16_t)gba_bus_read16(cpu->bus, src + 14u);
        uint16_t alpha = gba_bus_read16(cpu->bus, src + 16u);
        src += 20u;

        double rad = (double)alpha * (2.0 * 3.14159265358979323846 / 65536.0);
        double s = sin(rad);
        double c = cos(rad);
        int16_t pa = (int16_t)(c * sx);
        int16_t pb = (int16_t)(-s * sx);
        int16_t pc = (int16_t)(s * sy);
        int16_t pd = (int16_t)(c * sy);

        int32_t start_x = bg_x - (pa * disp_x + pb * disp_y);
        int32_t start_y = bg_y - (pc * disp_x + pd * disp_y);

        gba_bus_write16(cpu->bus, dst + 0u, (uint16_t)pa);
        gba_bus_write16(cpu->bus, dst + 2u, (uint16_t)pb);
        gba_bus_write16(cpu->bus, dst + 4u, (uint16_t)pc);
        gba_bus_write16(cpu->bus, dst + 6u, (uint16_t)pd);
        gba_bus_write32(cpu->bus, dst + 8u, (uint32_t)start_x);
        gba_bus_write32(cpu->bus, dst + 12u, (uint32_t)start_y);
        dst += 16u;
    }
}

static void swi_obj_affine_set(GbaCpu *cpu) {
    uint32_t src = cpu->r[0];
    uint32_t dst = cpu->r[1];
    uint32_t count = cpu->r[2];
    uint32_t offset = cpu->r[3];
    for (uint32_t i = 0; i < count; ++i) {
        int16_t sx = (int16_t)gba_bus_read16(cpu->bus, src + 0u);
        int16_t sy = (int16_t)gba_bus_read16(cpu->bus, src + 2u);
        uint16_t alpha = gba_bus_read16(cpu->bus, src + 4u);
        src += 8u;

        double rad = (double)alpha * (2.0 * 3.14159265358979323846 / 65536.0);
        double s = sin(rad);
        double c = cos(rad);
        int16_t pa = (int16_t)(c * sx);
        int16_t pb = (int16_t)(-s * sx);
        int16_t pc = (int16_t)(s * sy);
        int16_t pd = (int16_t)(c * sy);

        gba_bus_write16(cpu->bus, dst + offset * 0u, (uint16_t)pa);
        gba_bus_write16(cpu->bus, dst + offset * 1u, (uint16_t)pb);
        gba_bus_write16(cpu->bus, dst + offset * 2u, (uint16_t)pc);
        gba_bus_write16(cpu->bus, dst + offset * 3u, (uint16_t)pd);
        dst += offset * 4u;
    }
}

void gba_bios_swi(GbaCpu *cpu, uint8_t swi_num) {
    switch (swi_num) {
        case 0x00: /* SoftReset */
            gba_cpu_reset(cpu);
            break;
        case 0x01: /* RegisterRamReset */ {
            uint32_t flags = cpu->r[0];
            if (flags & 0x01u) memset(cpu->bus->ewram, 0, GBA_EWRAM_SIZE);
            if (flags & 0x02u) memset(cpu->bus->iwram, 0, GBA_IWRAM_SIZE - 0x200u);
            if (flags & 0x04u) memset(cpu->bus->palette, 0, GBA_PAL_SIZE);
            if (flags & 0x08u) memset(cpu->bus->vram, 0, GBA_VRAM_SIZE);
            if (flags & 0x10u) memset(cpu->bus->oam, 0, GBA_OAM_SIZE);
            break;
        }
        case 0x02: /* Halt */
            cpu->bus->halt_requested = true;
            break;
        case 0x04: /* IntrWait */
            swi_intr_wait(cpu, cpu->r[0], cpu->r[1]);
            break;
        case 0x05: /* VBlankIntrWait */
            /* Per evitare di azzerare r0 al risveglio, trasformiamo in IntrWait(1, 1) */
            swi_intr_wait(cpu, 1u, 1u);
            break;
        case 0x06: /* Div */
        case 0x07: /* DivArm */ {
            int32_t num = (int32_t)((swi_num == 0x07u) ? cpu->r[1] : cpu->r[0]);
            int32_t den = (int32_t)((swi_num == 0x07u) ? cpu->r[0] : cpu->r[1]);
            if (den != 0) {
                int32_t q = num / den;
                int32_t r = num % den;
                cpu->r[0] = (uint32_t)q;
                cpu->r[1] = (uint32_t)r;
                cpu->r[3] = (uint32_t)(q < 0 ? -q : q);
            }
            break;
        }
        case 0x08: /* Sqrt */ {
            uint32_t val = cpu->r[0];
            cpu->r[0] = (uint32_t)sqrt((double)val);
            break;
        }
        case 0x09: /* ArcTan */ {
            int16_t tan_val = (int16_t)cpu->r[0];
            double a = atan((double)tan_val / 16384.0);
            cpu->r[0] = (uint32_t)(int16_t)(a * 32768.0 / 3.14159265358979323846);
            break;
        }
        case 0x0A: /* ArcTan2 */ {
            int16_t x = (int16_t)cpu->r[0];
            int16_t y = (int16_t)cpu->r[1];
            double a = atan2((double)y, (double)x);
            if (a < 0.0) a += 2.0 * 3.14159265358979323846;
            cpu->r[0] = (uint16_t)(a * 65536.0 / (2.0 * 3.14159265358979323846));
            break;
        }
        case 0x0B: /* CpuSet */
            swi_cpu_set(cpu);
            break;
        case 0x0C: /* CpuFastSet */
            swi_cpu_fast_set(cpu);
            break;
        case 0x0E: /* BgAffineSet */
            swi_bg_affine_set(cpu);
            break;
        case 0x0F: /* ObjAffineSet */
            swi_obj_affine_set(cpu);
            break;
        case 0x11: /* LZ77UnCompWram */
            swi_lz77(cpu, false);
            break;
        case 0x12: /* LZ77UnCompVram */
            swi_lz77(cpu, true);
            break;
        case 0x14: /* RLUnCompWram */
            swi_rl_uncomp(cpu, false);
            break;
        case 0x15: /* RLUnCompVram */
            swi_rl_uncomp(cpu, true);
            break;
        case 0x1F: /* MidiKey2Freq */ {
            uint32_t wa = cpu->r[0];
            uint8_t mk = (uint8_t)cpu->r[1];
            uint8_t fp = (uint8_t)cpu->r[2];
            uint32_t base_freq = gba_bus_read32(cpu->bus, wa + 4u);
            double semi = ((double)mk - 60.0) + ((double)fp / 256.0);
            double freq = (double)base_freq * pow(2.0, semi / 12.0);
            cpu->r[0] = (uint32_t)freq;
            break;
        }
        default:
            break;
    }
}
