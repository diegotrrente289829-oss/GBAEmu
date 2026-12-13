#include "cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Optional execution trace: GBAEMU_PC_TRACE=START-END (hex) logs every
   instruction PC in [START, END) to stderr for control-flow diffing. */
static void pc_trace(GbaCpu *cpu, uint32_t pc) {
    static int mode = -1;
    static uint32_t start = 0;
    static uint32_t end = 0;
    static uint64_t min_cycles = 0;
    if (mode < 0) {
        const char *v = getenv("GBAEMU_PC_TRACE");
        mode = 0;
        if (v && *v) {
            unsigned long s = 0;
            unsigned long e = 0;
            unsigned long long mc = 0;
            if (sscanf(v, "%lx-%lx:%llu", &s, &e, &mc) >= 2 && e > s) {
                start = (uint32_t)s;
                end = (uint32_t)e;
                min_cycles = (uint64_t)mc;
                mode = 1;
            }
        }
    }
    if (mode && cpu->cycles >= min_cycles && pc >= start && pc < end) {
        fprintf(stderr, "PC %08X\n", pc);
    }
}

static inline uint32_t ror32(uint32_t val, uint32_t amount) {
    amount &= 31u;
    if (amount == 0u) {
        return val;
    }
    return (val >> amount) | (val << (32u - amount));
}

static uint32_t read32_rotated(GbaBus *bus, uint32_t addr) {
    /* Su ARM7TDMI una LDR non allineata ruota a destra di (addr & 3)*8 bit */
    uint32_t val = gba_bus_read32(bus, addr);
    uint32_t rot = (addr & 3u) * 8u;
    return ror32(val, rot);
}

static uint32_t read16_rotated(GbaBus *bus, uint32_t addr) {
    uint32_t val = gba_bus_read16(bus, addr);
    if (addr & 1u) {
        return ror32(val, 8u);
    }
    return val;
}

static int32_t read_s16_unaligned(GbaBus *bus, uint32_t addr) {
    /* LDRSH su indirizzo dispari carica il byte con estensione di segno */
    if (addr & 1u) {
        return (int32_t)(int8_t)gba_bus_read8(bus, addr);
    }
    return (int32_t)(int16_t)gba_bus_read16(bus, addr);
}

static void save_banked(GbaCpu *cpu, uint32_t mode) {
    switch (mode) {
        case CPU_MODE_FIQ:
            memcpy(cpu->r_fiq, &cpu->r[8], 7u * sizeof(uint32_t));
            cpu->spsr_fiq = cpu->spsr;
            break;
        case CPU_MODE_IRQ:
            cpu->r_irq[0] = cpu->r[13];
            cpu->r_irq[1] = cpu->r[14];
            cpu->spsr_irq = cpu->spsr;
            break;
        case CPU_MODE_SVC:
            cpu->r_svc[0] = cpu->r[13];
            cpu->r_svc[1] = cpu->r[14];
            cpu->spsr_svc = cpu->spsr;
            break;
        case CPU_MODE_ABT:
            cpu->r_abt[0] = cpu->r[13];
            cpu->r_abt[1] = cpu->r[14];
            cpu->spsr_abt = cpu->spsr;
            break;
        case CPU_MODE_UND:
            cpu->r_und[0] = cpu->r[13];
            cpu->r_und[1] = cpu->r[14];
            cpu->spsr_und = cpu->spsr;
            break;
        default:
            memcpy(cpu->r_usr, &cpu->r[8], 7u * sizeof(uint32_t));
            break;
    }
    if (mode != CPU_MODE_FIQ) {
        memcpy(cpu->r_usr, &cpu->r[8], 5u * sizeof(uint32_t));
        if (mode == CPU_MODE_USR || mode == CPU_MODE_SYS) {
            cpu->r_usr[5] = cpu->r[13];
            cpu->r_usr[6] = cpu->r[14];
        }
    }
}

static void load_banked(GbaCpu *cpu, uint32_t mode) {
    if (mode != CPU_MODE_FIQ) {
        memcpy(&cpu->r[8], cpu->r_usr, 5u * sizeof(uint32_t));
    }
    switch (mode) {
        case CPU_MODE_FIQ:
            memcpy(&cpu->r[8], cpu->r_fiq, 7u * sizeof(uint32_t));
            cpu->spsr = cpu->spsr_fiq;
            break;
        case CPU_MODE_IRQ:
            cpu->r[13] = cpu->r_irq[0];
            cpu->r[14] = cpu->r_irq[1];
            cpu->spsr = cpu->spsr_irq;
            break;
        case CPU_MODE_SVC:
            cpu->r[13] = cpu->r_svc[0];
            cpu->r[14] = cpu->r_svc[1];
            cpu->spsr = cpu->spsr_svc;
            break;
        case CPU_MODE_ABT:
            cpu->r[13] = cpu->r_abt[0];
            cpu->r[14] = cpu->r_abt[1];
            cpu->spsr = cpu->spsr_abt;
            break;
        case CPU_MODE_UND:
            cpu->r[13] = cpu->r_und[0];
            cpu->r[14] = cpu->r_und[1];
            cpu->spsr = cpu->spsr_und;
            break;
        default:
            cpu->r[13] = cpu->r_usr[5];
            cpu->r[14] = cpu->r_usr[6];
            break;
    }
}

void gba_cpu_switch_mode(GbaCpu *cpu, uint32_t new_mode) {
    uint32_t old_mode = cpu->cpsr & 0x1Fu;
    if (old_mode == new_mode) {
        return;
    }
    save_banked(cpu, old_mode);
    cpu->cpsr = (cpu->cpsr & ~0x1Fu) | (new_mode & 0x1Fu);
    load_banked(cpu, new_mode & 0x1Fu);
}

void gba_cpu_init(GbaCpu *cpu, GbaBus *bus, GbaSwiFn swi_handler) {
    if (!cpu) {
        return;
    }
    memset(cpu, 0, sizeof(*cpu));
    cpu->bus = bus;
    cpu->swi_handler = swi_handler;
    gba_cpu_reset(cpu);
}

void gba_cpu_reset(GbaCpu *cpu) {
    if (!cpu) {
        return;
    }
    GbaBus *bus = cpu->bus;
    GbaSwiFn swi = cpu->swi_handler;
    memset(cpu, 0, sizeof(*cpu));
    cpu->bus = bus;
    cpu->swi_handler = swi;

    /* Stato iniziale post-BIOS (salto diretto all'entry point della cartuccia) */
    cpu->cpsr = CPU_MODE_SYS;
    cpu->r[13] = 0x03007F00u;
    cpu->r_usr[5] = 0x03007F00u;
    cpu->r_irq[0] = 0x03007FA0u;
    cpu->r_svc[0] = 0x03007FE0u;
    cpu->r[15] = 0x08000000u;
}

static bool check_cond(uint32_t cpsr, uint32_t cond) {
    bool n = (cpsr & CPSR_N) != 0;
    bool z = (cpsr & CPSR_Z) != 0;
    bool c = (cpsr & CPSR_C) != 0;
    bool v = (cpsr & CPSR_V) != 0;
    switch (cond) {
        case 0x0: return z;
        case 0x1: return !z;
        case 0x2: return c;
        case 0x3: return !c;
        case 0x4: return n;
        case 0x5: return !n;
        case 0x6: return v;
        case 0x7: return !v;
        case 0x8: return c && !z;
        case 0x9: return !c || z;
        case 0xA: return n == v;
        case 0xB: return n != v;
        case 0xC: return !z && (n == v);
        case 0xD: return z || (n != v);
        case 0xE: return true;
        default:  return false;
    }
}

static void set_nz(GbaCpu *cpu, uint32_t res) {
    cpu->cpsr &= ~(CPSR_N | CPSR_Z);
    if (res == 0u) {
        cpu->cpsr |= CPSR_Z;
    }
    if (res & 0x80000000u) {
        cpu->cpsr |= CPSR_N;
    }
}

static void set_c(GbaCpu *cpu, bool carry) {
    if (carry) {
        cpu->cpsr |= CPSR_C;
    } else {
        cpu->cpsr &= ~CPSR_C;
    }
}

static uint32_t add_with_flags(GbaCpu *cpu, uint32_t a, uint32_t b, uint32_t carry_in, bool set_flags) {
    uint64_t sum = (uint64_t)a + (uint64_t)b + (uint64_t)carry_in;
    uint32_t res = (uint32_t)sum;
    if (set_flags) {
        set_nz(cpu, res);
        set_c(cpu, sum > 0xFFFFFFFFull);
        bool overflow = (~(a ^ b) & (a ^ res) & 0x80000000u) != 0u;
        if (overflow) {
            cpu->cpsr |= CPSR_V;
        } else {
            cpu->cpsr &= ~CPSR_V;
        }
    }
    return res;
}

static uint32_t sub_with_flags(GbaCpu *cpu, uint32_t a, uint32_t b, uint32_t borrow, bool set_flags) {
    uint64_t rhs = (uint64_t)b + (uint64_t)borrow;
    uint32_t res = (uint32_t)((uint64_t)a - rhs);
    if (set_flags) {
        set_nz(cpu, res);
        set_c(cpu, (uint64_t)a >= rhs);
        bool overflow = ((a ^ b) & (a ^ res) & 0x80000000u) != 0u;
        if (overflow) {
            cpu->cpsr |= CPSR_V;
        } else {
            cpu->cpsr &= ~CPSR_V;
        }
    }
    return res;
}

static uint32_t barrel_shift(uint32_t val, uint32_t type, uint32_t amount, bool reg_shift,
                             bool old_c, bool *carry_out) {
    *carry_out = old_c;
    if (reg_shift) {
        amount &= 0xFFu;
        if (amount == 0u) {
            return val;
        }
    }
    switch (type) {
        case 0: /* LSL */
            if (amount == 0u) {
                return val;
            }
            if (amount < 32u) {
                *carry_out = ((val >> (32u - amount)) & 1u) != 0u;
                return val << amount;
            }
            *carry_out = (amount == 32u) ? ((val & 1u) != 0u) : false;
            return 0u;
        case 1: /* LSR */
            if (amount == 0u || amount == 32u) {
                *carry_out = (val & 0x80000000u) != 0u;
                return 0u;
            }
            if (amount > 32u) {
                *carry_out = false;
                return 0u;
            }
            *carry_out = ((val >> (amount - 1u)) & 1u) != 0u;
            return val >> amount;
        case 2: /* ASR */
            if (amount == 0u || amount >= 32u) {
                *carry_out = (val & 0x80000000u) != 0u;
                return (*carry_out) ? 0xFFFFFFFFu : 0u;
            }
            *carry_out = ((val >> (amount - 1u)) & 1u) != 0u;
            return (uint32_t)((int32_t)val >> amount);
        case 3: /* ROR / RRX */
            if (!reg_shift && amount == 0u) {
                *carry_out = (val & 1u) != 0u;
                return (val >> 1) | (old_c ? 0x80000000u : 0u);
            }
            amount &= 31u;
            if (amount == 0u) {
                *carry_out = (val & 0x80000000u) != 0u;
                return val;
            }
            *carry_out = ((val >> (amount - 1u)) & 1u) != 0u;
            return ror32(val, amount);
        default:
            return val;
    }
}

static void restore_spsr(GbaCpu *cpu) {
    uint32_t mode = cpu->cpsr & 0x1Fu;
    if (mode != CPU_MODE_USR && mode != CPU_MODE_SYS) {
        uint32_t target = cpu->spsr;
        gba_cpu_switch_mode(cpu, target & 0x1Fu);
        cpu->cpsr = target;
    }
}

static void exec_arm_data_proc(GbaCpu *cpu, uint32_t op, uint32_t pc_base) {
    bool imm = (op & (1u << 25)) != 0;
    uint32_t opcode = (op >> 21) & 0xFu;
    bool s_bit = (op & (1u << 20)) != 0;
    uint32_t rn = (op >> 16) & 0xFu;
    uint32_t rd = (op >> 12) & 0xFu;

    bool carry = (cpu->cpsr & CPSR_C) != 0;
    uint32_t op2;
    uint32_t rn_val = (rn == 15u) ? (pc_base + 8u) : cpu->r[rn];

    if (imm) {
        uint32_t rot = ((op >> 8) & 0xFu) * 2u;
        op2 = ror32(op & 0xFFu, rot);
        if (rot != 0u) {
            carry = (op2 & 0x80000000u) != 0u;
        }
    } else {
        uint32_t rm = op & 0xFu;
        uint32_t shift_type = (op >> 5) & 3u;
        bool reg_shift = (op & (1u << 4)) != 0;
        uint32_t rm_val;
        if (reg_shift) {
            if (rn == 15u) {
                rn_val = pc_base + 12u;
            }
            rm_val = (rm == 15u) ? (pc_base + 12u) : cpu->r[rm];
            uint32_t rs = (op >> 8) & 0xFu;
            uint32_t amount = cpu->r[rs] & 0xFFu;
            op2 = barrel_shift(rm_val, shift_type, amount, true, carry, &carry);
        } else {
            rm_val = (rm == 15u) ? (pc_base + 8u) : cpu->r[rm];
            uint32_t amount = (op >> 7) & 0x1Fu;
            op2 = barrel_shift(rm_val, shift_type, amount, false, carry, &carry);
        }
    }

    bool write_rd = true;
    bool set_flags = s_bit && (rd != 15u);
    uint32_t res = 0;

    switch (opcode) {
        case 0x0: res = rn_val & op2; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0x1: res = rn_val ^ op2; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0x2: res = sub_with_flags(cpu, rn_val, op2, 0u, set_flags); break;
        case 0x3: res = sub_with_flags(cpu, op2, rn_val, 0u, set_flags); break;
        case 0x4: res = add_with_flags(cpu, rn_val, op2, 0u, set_flags); break;
        case 0x5: res = add_with_flags(cpu, rn_val, op2, (cpu->cpsr & CPSR_C) ? 1u : 0u, set_flags); break;
        case 0x6: res = sub_with_flags(cpu, rn_val, op2, (cpu->cpsr & CPSR_C) ? 0u : 1u, set_flags); break;
        case 0x7: res = sub_with_flags(cpu, op2, rn_val, (cpu->cpsr & CPSR_C) ? 0u : 1u, set_flags); break;
        case 0x8: res = rn_val & op2; write_rd = false; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0x9: res = rn_val ^ op2; write_rd = false; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0xA: (void)sub_with_flags(cpu, rn_val, op2, 0u, set_flags); write_rd = false; break;
        case 0xB: (void)add_with_flags(cpu, rn_val, op2, 0u, set_flags); write_rd = false; break;
        case 0xC: res = rn_val | op2; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0xD: res = op2; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0xE: res = rn_val & ~op2; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
        case 0xF: res = ~op2; if (set_flags) { set_nz(cpu, res); set_c(cpu, carry); } break;
    }

    if (write_rd) {
        if (rd == 15u) {
            if (s_bit) {
                restore_spsr(cpu);
            }
            cpu->r[15] = (cpu->cpsr & CPSR_T) ? (res & ~1u) : (res & ~3u);
        } else {
            cpu->r[rd] = res;
        }
    }
}

static void exec_arm_mrs_msr(GbaCpu *cpu, uint32_t op) {
    bool use_spsr = (op & (1u << 22)) != 0;
    if ((op & 0x0FBF0FFFu) == 0x010F0000u) {
        /* MRS */
        uint32_t rd = (op >> 12) & 0xFu;
        cpu->r[rd] = use_spsr ? cpu->spsr : cpu->cpsr;
        return;
    }
    /* MSR */
    uint32_t mask = 0;
    if (op & (1u << 16)) mask |= 0x000000FFu;
    if (op & (1u << 17)) mask |= 0x0000FF00u;
    if (op & (1u << 18)) mask |= 0x00FF0000u;
    if (op & (1u << 19)) mask |= 0xFF000000u;

    uint32_t val;
    if (op & (1u << 25)) {
        uint32_t rot = ((op >> 8) & 0xFu) * 2u;
        val = ror32(op & 0xFFu, rot);
    } else {
        val = cpu->r[op & 0xFu];
    }

    if ((cpu->cpsr & 0x1Fu) == CPU_MODE_USR) {
        mask &= 0xFF000000u;
    }
    if (use_spsr) {
        cpu->spsr = (cpu->spsr & ~mask) | (val & mask);
    } else {
        uint32_t next = (cpu->cpsr & ~mask) | (val & mask);
        if ((mask & 0x1Fu) != 0u) {
            gba_cpu_switch_mode(cpu, next & 0x1Fu);
        }
        cpu->cpsr = next;
    }
}

static void exec_arm_mul(GbaCpu *cpu, uint32_t op) {
    bool is_long = (op & (1u << 23)) != 0;
    bool is_signed = (op & (1u << 22)) != 0;
    bool accum = (op & (1u << 21)) != 0;
    bool set_flags = (op & (1u << 20)) != 0;
    uint32_t rd = (op >> 16) & 0xFu;
    uint32_t rn = (op >> 12) & 0xFu;
    uint32_t rs = (op >> 8) & 0xFu;
    uint32_t rm = op & 0xFu;

    if (!is_long) {
        uint32_t res = cpu->r[rm] * cpu->r[rs];
        if (accum) {
            res += cpu->r[rn];
        }
        cpu->r[rd] = res;
        if (set_flags) {
            set_nz(cpu, res);
        }
    } else {
        uint64_t res;
        if (is_signed) {
            res = (uint64_t)((int64_t)(int32_t)cpu->r[rm] * (int64_t)(int32_t)cpu->r[rs]);
        } else {
            res = (uint64_t)cpu->r[rm] * (uint64_t)cpu->r[rs];
        }
        if (accum) {
            res += ((uint64_t)cpu->r[rd] << 32) | (uint64_t)cpu->r[rn];
        }
        cpu->r[rn] = (uint32_t)(res & 0xFFFFFFFFu);
        cpu->r[rd] = (uint32_t)(res >> 32);
        if (set_flags) {
            cpu->cpsr &= ~(CPSR_N | CPSR_Z);
            if (res == 0u) {
                cpu->cpsr |= CPSR_Z;
            }
            if (res & (1ull << 63)) {
                cpu->cpsr |= CPSR_N;
            }
        }
    }
}

static void exec_arm_halfword(GbaCpu *cpu, uint32_t op, uint32_t pc_base) {
    bool pre = (op & (1u << 24)) != 0;
    bool up = (op & (1u << 23)) != 0;
    bool imm = (op & (1u << 22)) != 0;
    bool wb = (op & (1u << 21)) != 0;
    bool load = (op & (1u << 20)) != 0;
    uint32_t rn = (op >> 16) & 0xFu;
    uint32_t rd = (op >> 12) & 0xFu;
    uint32_t sh = (op >> 5) & 3u;

    uint32_t offset = imm ? (((op >> 4) & 0xF0u) | (op & 0xFu)) : cpu->r[op & 0xFu];
    uint32_t base = (rn == 15u) ? (pc_base + 8u) : cpu->r[rn];
    uint32_t addr = pre ? (up ? base + offset : base - offset) : base;

    if (load) {
        uint32_t val = 0;
        if (sh == 1u) {
            val = read16_rotated(cpu->bus, addr);
        } else if (sh == 2u) {
            val = (uint32_t)(int32_t)(int8_t)gba_bus_read8(cpu->bus, addr);
        } else if (sh == 3u) {
            val = (uint32_t)read_s16_unaligned(cpu->bus, addr);
        }
        if (rd == 15u) {
            cpu->r[15] = val & ~3u;
        } else {
            cpu->r[rd] = val;
        }
    } else if (sh == 1u) {
        uint32_t val = (rd == 15u) ? (pc_base + 12u) : cpu->r[rd];
        gba_bus_write16(cpu->bus, addr, (uint16_t)val);
    }

    if ((!pre || wb) && !(load && rd == rn)) {
        uint32_t new_base = up ? (base + offset) : (base - offset);
        cpu->r[rn] = new_base;
    }
}

static void exec_arm_single_transfer(GbaCpu *cpu, uint32_t op, uint32_t pc_base) {
    bool reg_off = (op & (1u << 25)) != 0;
    bool pre = (op & (1u << 24)) != 0;
    bool up = (op & (1u << 23)) != 0;
    bool byte_xfer = (op & (1u << 22)) != 0;
    bool wb = (op & (1u << 21)) != 0;
    bool load = (op & (1u << 20)) != 0;
    uint32_t rn = (op >> 16) & 0xFu;
    uint32_t rd = (op >> 12) & 0xFu;

    uint32_t offset;
    if (!reg_off) {
        offset = op & 0xFFFu;
    } else {
        bool dummy = (cpu->cpsr & CPSR_C) != 0;
        uint32_t rm = op & 0xFu;
        uint32_t shift_type = (op >> 5) & 3u;
        uint32_t amount = (op >> 7) & 0x1Fu;
        offset = barrel_shift(cpu->r[rm], shift_type, amount, false, dummy, &dummy);
    }

    uint32_t base = (rn == 15u) ? (pc_base + 8u) : cpu->r[rn];
    uint32_t addr = pre ? (up ? base + offset : base - offset) : base;

    if (load) {
        uint32_t val = byte_xfer ? (uint32_t)gba_bus_read8(cpu->bus, addr)
                                 : read32_rotated(cpu->bus, addr);
        if (rd == 15u) {
            cpu->r[15] = val & ~3u;
        } else {
            cpu->r[rd] = val;
        }
    } else {
        uint32_t val = (rd == 15u) ? (pc_base + 12u) : cpu->r[rd];
        if (byte_xfer) {
            gba_bus_write8(cpu->bus, addr, (uint8_t)val);
        } else {
            gba_bus_write32(cpu->bus, addr, val);
        }
    }

    if ((!pre || wb) && !(load && rd == rn) && rn != 15u) {
        cpu->r[rn] = up ? (base + offset) : (base - offset);
    }
}

static void exec_arm_block_transfer(GbaCpu *cpu, uint32_t op, uint32_t pc_base) {
    bool pre = (op & (1u << 24)) != 0;
    bool up = (op & (1u << 23)) != 0;
    bool s_bit = (op & (1u << 22)) != 0;
    bool wb = (op & (1u << 21)) != 0;
    bool load = (op & (1u << 20)) != 0;
    uint32_t rn = (op >> 16) & 0xFu;
    uint32_t rlist = op & 0xFFFFu;

    uint32_t count = 0;
    for (uint32_t i = 0; i < 16u; ++i) {
        if (rlist & (1u << i)) {
            ++count;
        }
    }
    if (count == 0u) {
        /* Comportamento ARM7TDMI con lista vuota: trasferisce R15 e sposta base di 0x40 */
        uint32_t base = cpu->r[rn];
        uint32_t addr = up ? (pre ? base + 4u : base) : (pre ? base - 0x40u : base - 0x3Cu);
        if (load) {
            cpu->r[15] = gba_bus_read32(cpu->bus, addr) & ~3u;
        } else {
            gba_bus_write32(cpu->bus, addr, pc_base + 12u);
        }
        if (wb) {
            cpu->r[rn] = up ? (base + 0x40u) : (base - 0x40u);
        }
        return;
    }

    uint32_t base = cpu->r[rn];
    uint32_t start_addr = up ? (pre ? base + 4u : base)
                             : (pre ? base - count * 4u : base - count * 4u + 4u);
    uint32_t final_base = up ? (base + count * 4u) : (base - count * 4u);

    bool user_bank = s_bit && !(load && (rlist & (1u << 15)));
    uint32_t saved_mode = cpu->cpsr & 0x1Fu;
    if (user_bank) {
        gba_cpu_switch_mode(cpu, CPU_MODE_USR);
    }

    uint32_t addr = start_addr;
    bool first = true;
    for (uint32_t i = 0; i < 16u; ++i) {
        if (!(rlist & (1u << i))) {
            continue;
        }
        if (load) {
            uint32_t val = gba_bus_read32(cpu->bus, addr);
            if (i == 15u) {
                if (s_bit) {
                    restore_spsr(cpu);
                }
                cpu->r[15] = (cpu->cpsr & CPSR_T) ? (val & ~1u) : (val & ~3u);
            } else {
                cpu->r[i] = val;
            }
        } else {
            uint32_t val = (i == 15u) ? (pc_base + 12u) : cpu->r[i];
            if (i == rn && !first) {
                val = final_base;
            }
            gba_bus_write32(cpu->bus, addr, val);
        }
        addr += 4u;
        first = false;
    }

    if (user_bank) {
        gba_cpu_switch_mode(cpu, saved_mode);
    }

    if (wb && !(load && (rlist & (1u << rn)))) {
        cpu->r[rn] = final_base;
    }
}

static int exec_arm(GbaCpu *cpu) {
    uint32_t pc = cpu->r[15];
    gba_bus_set_debug_pc(pc);
    pc_trace(cpu, pc);
    uint32_t op = gba_bus_read32(cpu->bus, pc);
    cpu->r[15] = pc + 4u;

    if (!check_cond(cpu->cpsr, op >> 28)) {
        return 1;
    }

    if ((op & 0x0FFFFFF0u) == 0x012FFF10u) {
        /* BX Rm */
        uint32_t target = cpu->r[op & 0xFu];
        if (target & 1u) {
            cpu->cpsr |= CPSR_T;
            cpu->r[15] = target & ~1u;
        } else {
            cpu->cpsr &= ~CPSR_T;
            cpu->r[15] = target & ~3u;
        }
        return 3;
    }

    if ((op & 0x0F000000u) == 0x0F000000u) {
        /* SWI */
        if (cpu->swi_handler) {
            cpu->swi_handler(cpu, (uint8_t)((op >> 16) & 0xFFu));
        }
        return 3;
    }

    if ((op & 0x0E000000u) == 0x0A000000u) {
        /* B / BL */
        int32_t imm = (int32_t)(op << 8) >> 6;
        if (op & (1u << 24)) {
            cpu->r[14] = pc + 4u;
        }
        cpu->r[15] = (uint32_t)((int32_t)(pc + 8u) + imm);
        return 3;
    }

    if ((op & 0x0FB00FF0u) == 0x01000090u) {
        /* SWP / SWPB */
        uint32_t rn = (op >> 16) & 0xFu;
        uint32_t rd = (op >> 12) & 0xFu;
        uint32_t rm = op & 0xFu;
        uint32_t addr = cpu->r[rn];
        if (op & (1u << 22)) {
            uint8_t tmp = gba_bus_read8(cpu->bus, addr);
            gba_bus_write8(cpu->bus, addr, (uint8_t)cpu->r[rm]);
            cpu->r[rd] = tmp;
        } else {
            uint32_t tmp = read32_rotated(cpu->bus, addr);
            gba_bus_write32(cpu->bus, addr, cpu->r[rm]);
            cpu->r[rd] = tmp;
        }
        return 4;
    }

    if ((op & 0x0FC000F0u) == 0x00000090u || (op & 0x0F8000F0u) == 0x00800090u) {
        exec_arm_mul(cpu, op);
        return 3;
    }

    if ((op & 0x0E000090u) == 0x00000090u && ((op >> 5) & 3u) != 0u) {
        exec_arm_halfword(cpu, op, pc);
        return 3;
    }

    if ((op & 0x0E000000u) == 0x00000000u && ((op >> 20) & 0x19u) == 0x10u &&
        ((op >> 4) & 0xFu) == 0u) {
        exec_arm_mrs_msr(cpu, op);
        return 1;
    }
    if ((op & 0x0FB00000u) == 0x03200000u) {
        exec_arm_mrs_msr(cpu, op);
        return 1;
    }

    if ((op & 0x0C000000u) == 0x00000000u) {
        exec_arm_data_proc(cpu, op, pc);
        return 1;
    }

    if ((op & 0x0C000000u) == 0x04000000u) {
        exec_arm_single_transfer(cpu, op, pc);
        return 3;
    }

    if ((op & 0x0E000000u) == 0x08000000u) {
        exec_arm_block_transfer(cpu, op, pc);
        return 4;
    }

    return 1;
}

static int exec_thumb(GbaCpu *cpu) {
    uint32_t pc = cpu->r[15];
    gba_bus_set_debug_pc(pc);
    pc_trace(cpu, pc);
    {
        static int dec_mode = -1;
        if (dec_mode < 0) dec_mode = getenv("GBAEMU_DEC_TRACE") ? 1 : 0;
        if (dec_mode && (pc == 0x080705A4u || pc == 0x080705CAu ||
                        pc == 0x08077C14u || pc == 0x08077CA4u ||
                        pc == 0x08077CD6u || pc == 0x08077CE0u ||
                        pc == 0x08077CE2u || pc == 0x08078100u ||
                        pc == 0x08078150u)) {
            uint32_t ent = 0, cent = 0;
            uint32_t ent39 = 0, cent39 = 0, ctype = 0, ex = 0, ey = 0;
            if (pc == 0x08077C14u) {
                ent = cpu->r[0] - 0x39u;
                ent39 = gba_bus_read8(cpu->bus, cpu->r[0]);
            } else if (pc == 0x08077CA4u) {
                ent39 = cpu->r[0] & 0xFFu;
            }
            if (pc == 0x08078150u || pc == 0x08078100u) {
                cent = gba_bus_read16(cpu->bus, cpu->r[5] + 8u) |
                       ((uint32_t)gba_bus_read16(cpu->bus, cpu->r[5] + 10u) << 16);
                ctype = gba_bus_read8(cpu->bus, cpu->r[5] + 1u);
                if (cent) {
                    cent39 = gba_bus_read8(cpu->bus, cent + 0x39u);
                    ex = gba_bus_read16(cpu->bus, cent + 0x2Eu);
                    ey = gba_bus_read16(cpu->bus, cent + 0x32u);
                }
            }
            if (!(pc == 0x08078150u && cent == 0)) {
                FILE *tf = gba_bus_trace_file();
                fprintf(tf ? tf : stderr,
                    "DEC pc=%08X cyc=%llu r0=%08X r1=%08X r2=%08X r3=%08X r4=%08X r5=%08X r7=%08X "
                    "A7=%02X A10=%02X A18=%02X A30=%02X r5_21=%02X r7_0=%02X "
                    "ent39=%02X intType=%02X framestate=%02X mobility=%02X "
                    "ent=%08X cent=%08X cent39=%02X ctype=%02X ex=%04X ey=%04X px=%04X py=%04X\n",
                    pc, (unsigned long long)cpu->cycles,
                    cpu->r[0], cpu->r[1], cpu->r[2], cpu->r[3], cpu->r[4], cpu->r[5], cpu->r[7],
                    gba_bus_read8(cpu->bus, cpu->r[3] + 7u),
                    gba_bus_read8(cpu->bus, cpu->r[3] + 10u),
                    gba_bus_read8(cpu->bus, cpu->r[3] + 18u),
                    gba_bus_read8(cpu->bus, cpu->r[3] + 30u),
                    gba_bus_read8(cpu->bus, cpu->r[5] + 21u),
                    gba_bus_read8(cpu->bus, cpu->r[7]),
                    ent39,
                    gba_bus_read8(cpu->bus, cpu->r[1] + 1u),
                    gba_bus_read8(cpu->bus, 0x03003F80u + 0xA8u),
                    gba_bus_read8(cpu->bus, 0x03003F80u + 0x1Au),
                    ent, cent, cent39, ctype, ex, ey,
                    gba_bus_read16(cpu->bus, 0x03001160u + 0x2Eu),
                    gba_bus_read16(cpu->bus, 0x03001160u + 0x32u));
            }
        }
    }
    uint16_t op = gba_bus_read16(cpu->bus, pc);
    cpu->r[15] = pc + 2u;

    uint32_t top3 = (op >> 13) & 7u;

    if (top3 == 0u) {
        uint32_t sub = (op >> 11) & 3u;
        uint32_t rd = op & 7u;
        uint32_t rs = (op >> 3) & 7u;
        if (sub == 3u) {
            /* Formato 2: ADD/SUB reg/imm3 */
            uint32_t rn_imm = (op >> 6) & 7u;
            uint32_t rhs = (op & (1u << 10)) ? rn_imm : cpu->r[rn_imm];
            if (op & (1u << 9)) {
                cpu->r[rd] = sub_with_flags(cpu, cpu->r[rs], rhs, 0u, true);
            } else {
                cpu->r[rd] = add_with_flags(cpu, cpu->r[rs], rhs, 0u, true);
            }
        } else {
            /* Formato 1: Move shifted register */
            uint32_t imm = (op >> 6) & 0x1Fu;
            bool carry = (cpu->cpsr & CPSR_C) != 0;
            uint32_t res = barrel_shift(cpu->r[rs], sub, imm, false, carry, &carry);
            cpu->r[rd] = res;
            set_nz(cpu, res);
            set_c(cpu, carry);
        }
        return 1;
    }

    if (top3 == 1u) {
        /* Formato 3: MOV/CMP/ADD/SUB imm8 */
        uint32_t sub = (op >> 11) & 3u;
        uint32_t rd = (op >> 8) & 7u;
        uint32_t imm = op & 0xFFu;
        switch (sub) {
            case 0: cpu->r[rd] = imm; set_nz(cpu, imm); break;
            case 1: (void)sub_with_flags(cpu, cpu->r[rd], imm, 0u, true); break;
            case 2: cpu->r[rd] = add_with_flags(cpu, cpu->r[rd], imm, 0u, true); break;
            case 3: cpu->r[rd] = sub_with_flags(cpu, cpu->r[rd], imm, 0u, true); break;
        }
        return 1;
    }

    if (top3 == 2u) {
        if ((op & 0xFC00u) == 0x4000u) {
            /* Formato 4: ALU */
            uint32_t alu_op = (op >> 6) & 0xFu;
            uint32_t rs = (op >> 3) & 7u;
            uint32_t rd = op & 7u;
            bool carry = (cpu->cpsr & CPSR_C) != 0;
            uint32_t a = cpu->r[rd];
            uint32_t b = cpu->r[rs];
            switch (alu_op) {
                case 0x0: cpu->r[rd] = a & b; set_nz(cpu, cpu->r[rd]); break;
                case 0x1: cpu->r[rd] = a ^ b; set_nz(cpu, cpu->r[rd]); break;
                case 0x2: cpu->r[rd] = barrel_shift(a, 0u, b, true, carry, &carry); set_nz(cpu, cpu->r[rd]); set_c(cpu, carry); break;
                case 0x3: cpu->r[rd] = barrel_shift(a, 1u, b, true, carry, &carry); set_nz(cpu, cpu->r[rd]); set_c(cpu, carry); break;
                case 0x4: cpu->r[rd] = barrel_shift(a, 2u, b, true, carry, &carry); set_nz(cpu, cpu->r[rd]); set_c(cpu, carry); break;
                case 0x5: cpu->r[rd] = add_with_flags(cpu, a, b, carry ? 1u : 0u, true); break;
                case 0x6: cpu->r[rd] = sub_with_flags(cpu, a, b, carry ? 0u : 1u, true); break;
                case 0x7: cpu->r[rd] = barrel_shift(a, 3u, b, true, carry, &carry); set_nz(cpu, cpu->r[rd]); set_c(cpu, carry); break;
                case 0x8: set_nz(cpu, a & b); break;
                case 0x9: cpu->r[rd] = sub_with_flags(cpu, 0u, b, 0u, true); break;
                case 0xA: (void)sub_with_flags(cpu, a, b, 0u, true); break;
                case 0xB: (void)add_with_flags(cpu, a, b, 0u, true); break;
                case 0xC: cpu->r[rd] = a | b; set_nz(cpu, cpu->r[rd]); break;
                case 0xD: cpu->r[rd] = a * b; set_nz(cpu, cpu->r[rd]); break;
                case 0xE: cpu->r[rd] = a & ~b; set_nz(cpu, cpu->r[rd]); break;
                case 0xF: cpu->r[rd] = ~b; set_nz(cpu, cpu->r[rd]); break;
            }
            return 1;
        }
        if ((op & 0xFC00u) == 0x4400u) {
            /* Formato 5: Hi-reg / BX */
            uint32_t sub = (op >> 8) & 3u;
            uint32_t rd = (op & 7u) | ((op >> 4) & 8u);
            uint32_t rs = ((op >> 3) & 7u) | ((op >> 3) & 8u);
            uint32_t rs_val = (rs == 15u) ? (pc + 4u) : cpu->r[rs];
            if (sub == 3u) {
                if (rs_val & 1u) {
                    cpu->cpsr |= CPSR_T;
                    cpu->r[15] = rs_val & ~1u;
                } else {
                    cpu->cpsr &= ~CPSR_T;
                    cpu->r[15] = rs_val & ~3u;
                }
                return 3;
            }
            uint32_t rd_val = (rd == 15u) ? (pc + 4u) : cpu->r[rd];
            if (sub == 0u) {
                uint32_t res = rd_val + rs_val;
                cpu->r[rd] = (rd == 15u) ? (res & ~1u) : res;
            } else if (sub == 1u) {
                (void)sub_with_flags(cpu, rd_val, rs_val, 0u, true);
            } else {
                cpu->r[rd] = (rd == 15u) ? (rs_val & ~1u) : rs_val;
            }
            return 1;
        }
        if ((op & 0xF800u) == 0x4800u) {
            /* Formato 6: PC-relative load */
            uint32_t rd = (op >> 8) & 7u;
            uint32_t addr = ((pc + 4u) & ~3u) + ((uint32_t)(op & 0xFFu) << 2);
            cpu->r[rd] = gba_bus_read32(cpu->bus, addr);
            return 3;
        }
        /* Formati 7 e 8: Load/store register offset */
        uint32_t ro = (op >> 6) & 7u;
        uint32_t rb = (op >> 3) & 7u;
        uint32_t rd = op & 7u;
        uint32_t addr = cpu->r[rb] + cpu->r[ro];
        if ((op & (1u << 9)) == 0u) {
            switch ((op >> 10) & 3u) {
                case 0: gba_bus_write32(cpu->bus, addr, cpu->r[rd]); break;
                case 1: gba_bus_write8(cpu->bus, addr, (uint8_t)cpu->r[rd]); break;
                case 2: cpu->r[rd] = read32_rotated(cpu->bus, addr); break;
                case 3: cpu->r[rd] = gba_bus_read8(cpu->bus, addr); break;
            }
        } else {
            switch ((op >> 10) & 3u) {
                case 0: gba_bus_write16(cpu->bus, addr, (uint16_t)cpu->r[rd]); break;
                case 1: cpu->r[rd] = (uint32_t)(int32_t)(int8_t)gba_bus_read8(cpu->bus, addr); break;
                case 2: cpu->r[rd] = read16_rotated(cpu->bus, addr); break;
                case 3: cpu->r[rd] = (uint32_t)read_s16_unaligned(cpu->bus, addr); break;
            }
        }
        return 3;
    }

    if (top3 == 3u) {
        /* Formato 9: Load/store imm5 */
        uint32_t imm = (op >> 6) & 0x1Fu;
        uint32_t rb = (op >> 3) & 7u;
        uint32_t rd = op & 7u;
        bool is_byte = (op & (1u << 12)) != 0;
        bool is_load = (op & (1u << 11)) != 0;
        uint32_t addr = cpu->r[rb] + (is_byte ? imm : (imm << 2));
        if (is_load) {
            cpu->r[rd] = is_byte ? (uint32_t)gba_bus_read8(cpu->bus, addr)
                                 : read32_rotated(cpu->bus, addr);
        } else {
            if (is_byte) {
                gba_bus_write8(cpu->bus, addr, (uint8_t)cpu->r[rd]);
            } else {
                gba_bus_write32(cpu->bus, addr, cpu->r[rd]);
            }
        }
        return 3;
    }

    if (top3 == 4u) {
        if ((op & (1u << 12)) == 0u) {
            /* Formato 10: Load/store halfword */
            uint32_t imm = ((op >> 6) & 0x1Fu) << 1;
            uint32_t rb = (op >> 3) & 7u;
            uint32_t rd = op & 7u;
            uint32_t addr = cpu->r[rb] + imm;
            if (op & (1u << 11)) {
                cpu->r[rd] = read16_rotated(cpu->bus, addr);
            } else {
                gba_bus_write16(cpu->bus, addr, (uint16_t)cpu->r[rd]);
            }
        } else {
            /* Formato 11: SP-relative load/store */
            uint32_t rd = (op >> 8) & 7u;
            uint32_t addr = cpu->r[13] + ((uint32_t)(op & 0xFFu) << 2);
            if (op & (1u << 11)) {
                cpu->r[rd] = read32_rotated(cpu->bus, addr);
            } else {
                gba_bus_write32(cpu->bus, addr, cpu->r[rd]);
            }
        }
        return 3;
    }

    if (top3 == 5u) {
        if ((op & (1u << 12)) == 0u) {
            /* Formato 12: Load address */
            uint32_t rd = (op >> 8) & 7u;
            uint32_t imm = (uint32_t)(op & 0xFFu) << 2;
            uint32_t base = (op & (1u << 11)) ? cpu->r[13] : ((pc + 4u) & ~3u);
            cpu->r[rd] = base + imm;
            return 1;
        }
        if ((op & 0xFF00u) == 0xB000u) {
            /* Formato 13: Add offset to SP */
            uint32_t imm = (uint32_t)(op & 0x7Fu) << 2;
            cpu->r[13] = (op & (1u << 7)) ? (cpu->r[13] - imm) : (cpu->r[13] + imm);
            return 1;
        }
        /* Formato 14: PUSH / POP */
        bool is_pop = (op & (1u << 11)) != 0;
        bool pclr = (op & (1u << 8)) != 0;
        uint32_t rlist = op & 0xFFu;
        if (!is_pop) {
            if (pclr) {
                cpu->r[13] -= 4u;
                gba_bus_write32(cpu->bus, cpu->r[13], cpu->r[14]);
            }
            for (int i = 7; i >= 0; --i) {
                if (rlist & (1u << i)) {
                    cpu->r[13] -= 4u;
                    gba_bus_write32(cpu->bus, cpu->r[13], cpu->r[i]);
                }
            }
        } else {
            for (uint32_t i = 0; i < 8u; ++i) {
                if (rlist & (1u << i)) {
                    cpu->r[i] = gba_bus_read32(cpu->bus, cpu->r[13]);
                    cpu->r[13] += 4u;
                }
            }
            if (pclr) {
                uint32_t target = gba_bus_read32(cpu->bus, cpu->r[13]);
                cpu->r[13] += 4u;
                cpu->r[15] = target & ~1u;
            }
        }
        return 4;
    }

    if (top3 == 6u) {
        if ((op & (1u << 12)) == 0u) {
            /* Formato 15: STMIA / LDMIA */
            bool is_load = (op & (1u << 11)) != 0;
            uint32_t rb = (op >> 8) & 7u;
            uint32_t rlist = op & 0xFFu;
            uint32_t addr = cpu->r[rb];
            if (rlist == 0u) {
                if (is_load) {
                    cpu->r[15] = gba_bus_read32(cpu->bus, addr) & ~1u;
                } else {
                    gba_bus_write32(cpu->bus, addr, pc + 6u);
                }
                cpu->r[rb] = addr + 0x40u;
                return 4;
            }
            uint32_t count = 0;
            for (uint32_t i = 0; i < 8u; ++i) {
                if (rlist & (1u << i)) ++count;
            }
            uint32_t final_base = addr + count * 4u;
            bool first = true;
            for (uint32_t i = 0; i < 8u; ++i) {
                if (!(rlist & (1u << i))) continue;
                if (is_load) {
                    cpu->r[i] = gba_bus_read32(cpu->bus, addr);
                } else {
                    uint32_t val = (i == rb && !first) ? final_base : cpu->r[i];
                    gba_bus_write32(cpu->bus, addr, val);
                }
                addr += 4u;
                first = false;
            }
            if (!(is_load && (rlist & (1u << rb)))) {
                cpu->r[rb] = final_base;
            }
            return 4;
        }
        if ((op & 0xFF00u) == 0xDF00u) {
            /* Formato 17: SWI */
            if (cpu->swi_handler) {
                cpu->swi_handler(cpu, (uint8_t)(op & 0xFFu));
            }
            return 3;
        }
        /* Formato 16: Conditional branch */
        uint32_t cond = (op >> 8) & 0xFu;
        if (cond < 14u && check_cond(cpu->cpsr, cond)) {
            int32_t imm = (int32_t)(int8_t)(op & 0xFFu) << 1;
            cpu->r[15] = (uint32_t)((int32_t)(pc + 4u) + imm);
            return 3;
        }
        return 1;
    }

    /* top3 == 7 */
    if ((op & 0xF800u) == 0xE000u) {
        /* Formato 18: Unconditional branch */
        int32_t imm = (int32_t)((uint32_t)(op & 0x7FFu) << 21) >> 20;
        cpu->r[15] = (uint32_t)((int32_t)(pc + 4u) + imm);
        return 3;
    }
    if ((op & 0xF800u) == 0xF000u) {
        /* Formato 19a: BL prefix */
        int32_t imm = (int32_t)((uint32_t)(op & 0x7FFu) << 21) >> 9;
        cpu->r[14] = (uint32_t)((int32_t)(pc + 4u) + imm);
        return 1;
    }
    if ((op & 0xF800u) == 0xF800u) {
        /* Formato 19b: BL suffix */
        uint32_t target = cpu->r[14] + ((uint32_t)(op & 0x7FFu) << 1);
        cpu->r[14] = (pc + 2u) | 1u;
        cpu->r[15] = target & ~1u;
        return 3;
    }

    return 1;
}

int gba_cpu_step(GbaCpu *cpu) {
    if (cpu->bus->halt_requested) {
        cpu->cycles += 1;
        return 1;
    }
    int c = (cpu->cpsr & CPSR_T) ? exec_thumb(cpu) : exec_arm(cpu);
    cpu->cycles += (uint64_t)c;
    return c;
}

bool gba_cpu_check_irq(GbaCpu *cpu) {
    uint16_t ie = gba_io_read16(cpu->bus, IO_IE);
    uint16_t irq_flags = gba_io_read16(cpu->bus, IO_IF);
    uint16_t ime = gba_io_read16(cpu->bus, IO_IME);

    if ((ie & irq_flags) == 0u) {
        return false;
    }

    /* Qualsiasi interrupt pendente e abilitato in IE risveglia la CPU da HALT */
    cpu->bus->halt_requested = false;

    if ((ime & 1u) == 0u || (cpu->cpsr & CPSR_I) != 0u) {
        return false;
    }

    uint32_t old_cpsr = cpu->cpsr;
    uint32_t ret_addr = cpu->r[15] + 4u;
    gba_cpu_switch_mode(cpu, CPU_MODE_IRQ);
    cpu->spsr = old_cpsr;
    cpu->spsr_irq = old_cpsr;
    cpu->r[14] = ret_addr;
    cpu->cpsr = (cpu->cpsr & ~CPSR_T) | CPSR_I;
    cpu->r[15] = 0x00000018u;
    return true;
}
