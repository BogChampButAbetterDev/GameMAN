#pragma once
#include <cstdint>

// ─────────────────────────────────────────────────────────────────────────────
//  Game Boy Timing Constants (all in T-cycles)
//
//  The CPU runs at 4,194,304 Hz.
//  1 M-cycle = 4 T-cycles.
//
//  The PPU and timer are clocked off the same 4MHz base.
// ─────────────────────────────────────────────────────────────────────────────

constexpr int CLOCK_SPEED = 4194304;   // T-cycles per second

// ── PPU timing ───────────────────────────────────────────────────────────────
//  The screen is 144 visible lines + 10 vblank lines = 154 total scanlines.
//  Each scanline takes exactly 456 T-cycles.

constexpr int CYCLES_PER_LINE = 456;
constexpr int VISIBLE_LINES = 144;
constexpr int VBLANK_LINES = 10;
constexpr int TOTAL_LINES = VISIBLE_LINES + VBLANK_LINES; // 154
constexpr int CYCLES_PER_FRAME = CYCLES_PER_LINE * TOTAL_LINES; // 70224

// ── PPU mode timings (within a single scanline) ───────────────────────────────
//  Mode 2 (OAM scan)  :   0 – 79    (80 cycles)
//  Mode 3 (drawing)   :  80 – 251   (172 cycles, can vary slightly)
//  Mode 0 (HBlank)    : 252 – 455   (204 cycles)
//  Mode 1 (VBlank)    : lines 144–153, entire scanline

constexpr int MODE2_CYCLES = 80;
constexpr int MODE3_CYCLES = 172;
constexpr int MODE0_CYCLES = 204;

// ── Timer register addresses ──────────────────────────────────────────────────
constexpr uint16_t ADDR_DIV = 0xFF04; // Divider — increments at 16384 Hz (every 256 T-cycles)
constexpr uint16_t ADDR_TIMA = 0xFF05; // Timer counter
constexpr uint16_t ADDR_TMA = 0xFF06; // Timer modulo (reload value on overflow)
constexpr uint16_t ADDR_TAC = 0xFF07; // Timer control

// ── Interrupt addresses ───────────────────────────────────────────────────────
constexpr uint16_t ADDR_IF = 0xFF0F; // Interrupt Flag  (request)
constexpr uint16_t ADDR_IE = 0xFFFF; // Interrupt Enable

// ── Interrupt bit masks ───────────────────────────────────────────────────────
constexpr uint8_t INT_VBLANK = 0x01;
constexpr uint8_t INT_STAT = 0x02;
constexpr uint8_t INT_TIMER = 0x04;
constexpr uint8_t INT_SERIAL = 0x08;
constexpr uint8_t INT_JOYPAD = 0x10;

// ── Interrupt vectors ─────────────────────────────────────────────────────────
constexpr uint16_t VEC_VBLANK = 0x0040;
constexpr uint16_t VEC_STAT = 0x0048;
constexpr uint16_t VEC_TIMER = 0x0050;
constexpr uint16_t VEC_SERIAL = 0x0058;
constexpr uint16_t VEC_JOYPAD = 0x0060;

// ── TAC clock select — how many T-cycles between TIMA increments ──────────────
//  Bits 1-0 of TAC select the clock:
//  00 = 1024  (  4096 Hz)
//  01 =   16  (262144 Hz)
//  10 =   64  ( 65536 Hz)
//  11 =  256  ( 16384 Hz)
constexpr int TIMER_CYCLES[4] = { 1024, 16, 64, 256 };