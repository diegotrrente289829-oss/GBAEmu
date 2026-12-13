#ifndef GBA_CPU_H
#define GBA_CPU_H

#include "bus.h"

#include <stdbool.h>
#include <stdint.h>

/* Modalità di funzionamento ARM7TDMI (CPSR[4:0]) */
enum {
    CPU_MODE_USR = 0x10u,
    CPU_MODE_FIQ = 0x11u,
    CPU_MODE_IRQ = 0x12u,
    CPU_MODE_SVC = 0x13u,
    CPU_MODE_ABT = 0x17u,
    CPU_MODE_UND = 0x1Bu,
    CPU_MODE_SYS = 0x1Fu
};

#define CPSR_N (1u << 31)
#define CPSR_Z (1u << 30)
#define CPSR_C (1u << 29)
#define CPSR_V (1u << 28)
#define CPSR_I (1u << 7)
#define CPSR_F (1u << 6)
#define CPSR_T (1u << 5)

typedef struct GbaCpu GbaCpu;
typedef void (*GbaSwiFn)(GbaCpu *cpu, uint8_t swi_num);

struct GbaCpu {
    uint32_t r[16];
    uint32_t cpsr;
    uint32_t spsr;

    /* Registri bancati per ciascuna modalità privilegiata */
    uint32_t r_usr[7]; /* r8..r14 */
    uint32_t r_fiq[7]; /* r8..r14 */
    uint32_t r_irq[2]; /* r13..r14 */
    uint32_t r_svc[2]; /* r13..r14 */
    uint32_t r_abt[2]; /* r13..r14 */
    uint32_t r_und[2]; /* r13..r14 */

    uint32_t spsr_fiq;
    uint32_t spsr_irq;
    uint32_t spsr_svc;
    uint32_t spsr_abt;
    uint32_t spsr_und;

    GbaBus *bus;
    GbaSwiFn swi_handler;
    uint64_t cycles;
};

void gba_cpu_init(GbaCpu *cpu, GbaBus *bus, GbaSwiFn swi_handler);
void gba_cpu_reset(GbaCpu *cpu);

/* Esegue una singola istruzione ARM o Thumb e restituisce i cicli consumati. */
int gba_cpu_step(GbaCpu *cpu);

/* Controlla se ci sono interrupt pendenti e, se abilitati, salta al vettore IRQ. */
bool gba_cpu_check_irq(GbaCpu *cpu);

/* Cambia modalità salvando/ripristinando i registri bancati. */
void gba_cpu_switch_mode(GbaCpu *cpu, uint32_t new_mode);

#endif /* GBA_CPU_H */
