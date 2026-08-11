#pragma once
#include "Timing.h"
#include "CPU.h"
#include "Memory.h"

// ─────────────────────────────────────────────────────────────────────────────
//  Timer
//
//  The Game Boy has two separate timer mechanisms:
//
//  1. DIV  (0xFF04) — free-running divider, always counts up at 16384 Hz
//                     (every 256 T-cycles). Writing ANY value resets it to 0.
//
//  2. TIMA (0xFF05) — programmable timer, only runs when TAC bit 2 is set.
//                     When TIMA overflows it reloads from TMA and requests
//                     a timer interrupt.
// ─────────────────────────────────────────────────────────────────────────────

struct Timer
{
    int divCounter = 0;   // Counts T-cycles toward next DIV increment (resets at 256)
    int timaCounter = 0;   // Counts T-cycles toward next TIMA increment

    void tick(CPU& cpu, int tcycles)
    {
        tickDIV(cpu, tcycles);
        tickTIMA(cpu, tcycles);
    }

private:
    void tickDIV(CPU& cpu, int tcycles)
    {
        divCounter += tcycles;
        while (divCounter >= 256)
        {
            divCounter -= 256;
            cpu.mem->data[ADDR_DIV]++;   // Direct write bypasses the ROM guard
        }
    }

    void tickTIMA(CPU& cpu, int tcycles)
    {
        uint8_t tac = cpu.mem->read(ADDR_TAC);

        // Bit 2 of TAC enables the timer
        if (!(tac & 0x04)) return;

        int threshold = TIMER_CYCLES[tac & 0x03];
        timaCounter += tcycles;

        while (timaCounter >= threshold)
        {
            timaCounter -= threshold;

            uint8_t tima = cpu.mem->read(ADDR_TIMA);
            if (tima == 0xFF)
            {
                // Overflow — reload from TMA and request interrupt
                cpu.mem->data[ADDR_TIMA] = cpu.mem->read(ADDR_TMA);
                cpu.mem->data[ADDR_IF] |= INT_TIMER;
            }
            else
            {
                cpu.mem->data[ADDR_TIMA]++;
            }
        }
    }
};
