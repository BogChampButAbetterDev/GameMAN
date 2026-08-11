#pragma once
#include "CPU.h"
#include "Timing.h"
#include "Memory.h"

// ─────────────────────────────────────────────────────────────────────────────
//  Interrupt handling
//
//  After every CPU step, call handleInterrupts().
//  If IME is set and a requested interrupt is enabled, the CPU:
//    1. Clears IME
//    2. Clears the interrupt bit in IF
//    3. Pushes PC onto the stack
//    4. Jumps to the interrupt vector
//    5. Costs 20 T-cycles
//
//  Priority order (lowest address = highest priority):
//    VBlank > LCD STAT > Timer > Serial > Joypad
// ─────────────────────────────────────────────────────────────────────────────

inline void handleInterrupts(CPU& cpu)
{
    uint8_t pending = cpu.mem->read(ADDR_IE) & cpu.mem->read(ADDR_IF) & 0x1F;
    if (!pending) return;

    // Any pending interrupt wakes a halted CPU even if IME is off
    if (cpu.halted)
        cpu.halted = false;

    if (!cpu.ime) return;

    // Service highest-priority interrupt
    struct { uint8_t mask; uint16_t vec; } interrupts[] = {
        { INT_VBLANK, VEC_VBLANK },
        { INT_STAT,   VEC_STAT   },
        { INT_TIMER,  VEC_TIMER  },
        { INT_SERIAL, VEC_SERIAL },
        { INT_JOYPAD, VEC_JOYPAD },
    };

    for (auto& irq : interrupts)
    {
        if (pending & irq.mask)
        {
            cpu.ime = false;
            cpu.mem->data[ADDR_IF] &= ~irq.mask; // clear
            //printf("IRQ vec=%04X pushing PC=%04X SP=%04X->%04X\n",
              //  irq.vec, cpu.pc, cpu.sp, cpu.sp - 2);
            cpu.push(cpu.pc);
            cpu.pc = irq.vec;
            cpu.cycles += 20;
            return;
        }
    }
}
