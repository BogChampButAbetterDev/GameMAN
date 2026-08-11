#pragma once
#include <cstdint>
#include <cstring>
#include <cassert>
#include <cstdio>
#include "Joypad.h"
#include "Timing.h"

// ─────────────────────────────────────────────
//  Flags register (upper 4 bits of F)
//  Bit 7: Z  Zero
//  Bit 6: N  Subtract
//  Bit 5: H  Half Carry
//  Bit 4: C  Carry
//  Bits 3-0: always 0
// ─────────────────────────────────────────────
#define FLAG_Z 0x80
#define FLAG_N 0x40
#define FLAG_H 0x20
#define FLAG_C 0x10

struct Memory;

struct CPU
{
    FILE* logfile = nullptr;

    void logState();

    // ── Registers ───────────────────────────
    // Plain 8-bit fields — standard C++, no anonymous-struct extension needed.
    uint8_t a = 0, f = 0;
    uint8_t b = 0, c = 0;
    uint8_t d = 0, e = 0;
    uint8_t h = 0, l = 0;

    // 16-bit pair accessors (little-endian: lo byte first).
    uint16_t af() const { return (uint16_t)(a << 8) | f; }
    uint16_t bc() const { return (uint16_t)(b << 8) | c; }
    uint16_t de() const { return (uint16_t)(d << 8) | e; }
    uint16_t hl() const { return (uint16_t)(h << 8) | l; }

    void set_af(uint16_t v) { a = v >> 8; f = v & 0xF0; } // low nibble of F always 0
    void set_bc(uint16_t v) { b = v >> 8; c = v & 0xFF; }
    void set_de(uint16_t v) { d = v >> 8; e = v & 0xFF; }
    void set_hl(uint16_t v) { h = v >> 8; l = v & 0xFF; }

    uint16_t sp = 0xFFFE;
    uint16_t pc = 0x0100;  // Entry point after boot ROM

    Memory* mem;

    bool ime = false;   // Interrupt Master Enable
    bool ime_pending = false; // EI schedules IME enable after the NEXT instruction
    bool halted = false;
    int  cycles = 0;       // T-cycles elapsed (4 per M-cycle)

    // Joypad
    uint8_t joyp = 0xCF;
    Buttons bt;
    void WriteJOYP(uint8_t value);
    uint8_t ReadJOYP();

    // ── Flag helpers ────────────────────────
    bool flagZ() const { return f & FLAG_Z; }
    bool flagN() const { return f & FLAG_N; }
    bool flagH() const { return f & FLAG_H; }
    bool flagC() const { return f & FLAG_C; }

    void setFlag(uint8_t mask, bool val)
    {
        if (val) f |= mask;
        else     f &= ~mask;
    }

    // Set all four flags at once
    void setFlags(bool z, bool n, bool h, bool c)
    {
        f = (z ? FLAG_Z : 0) | (n ? FLAG_N : 0)
            | (h ? FLAG_H : 0) | (c ? FLAG_C : 0);
    }

    // ── Memory helpers ───────────────────────
    uint8_t  fetch8();
    uint16_t fetch16();

    // ── Stack ────────────────────────────────
    void push(uint16_t val);

    uint16_t pop();

    // ── Register file indexed by opcode bits ─
    // Encoding: 0=B 1=C 2=D 3=E 4=H 5=L 6=(HL) 7=A
    uint8_t getReg(uint8_t idx);

    void setReg(uint8_t idx, uint8_t val);

    // 16-bit register pairs indexed by opcode bits (for PUSH/POP/LD rr)
    // Encoding: 0=BC 1=DE 2=HL 3=SP
    uint16_t getRP(uint8_t idx)
    {
        switch (idx) {
        case 0: return bc();
        case 1: return de();
        case 2: return hl();
        case 3: return sp;
        default: return 0;
        }
    }

    void setRP(uint8_t idx, uint16_t val)
    {
        switch (idx) {
        case 0: set_bc(val); break;
        case 1: set_de(val); break;
        case 2: set_hl(val); break;
        case 3: sp = val; break;
        }
    }

    // ── ALU operations ───────────────────────

    void alu_add(uint8_t val, bool withCarry = false)
    {
        int carry = (withCarry && flagC()) ? 1 : 0;
        int result = a + val + carry;
        setFlags(
            (result & 0xFF) == 0,
            false,
            ((a & 0xF) + (val & 0xF) + carry) > 0xF,
            result > 0xFF
        );
        a = result & 0xFF;
    }

    void alu_sub(uint8_t val, bool withCarry = false)
    {
        int carry = (withCarry && flagC()) ? 1 : 0;
        int result = a - val - carry;
        setFlags(
            (result & 0xFF) == 0,
            true,
            ((a & 0xF) - (val & 0xF) - carry) < 0,
            result < 0
        );
        a = result & 0xFF;
    }

    void alu_and(uint8_t val) { a &= val; setFlags(a == 0, false, true, false); }
    void alu_xor(uint8_t val) { a ^= val; setFlags(a == 0, false, false, false); }
    void alu_or(uint8_t val) { a |= val; setFlags(a == 0, false, false, false); }

    void alu_cp(uint8_t val)
    {
        // Like SUB but result is discarded; only flags matter
        int result = a - val;
        setFlags(result == 0, true, ((a & 0xF) - (val & 0xF)) < 0, result < 0);
    }

    // INC / DEC preserve carry flag
    uint8_t alu_inc(uint8_t val)
    {
        uint8_t result = val + 1;
        setFlag(FLAG_Z, result == 0);
        setFlag(FLAG_N, false);
        setFlag(FLAG_H, (val & 0xF) == 0xF);
        return result;
    }

    uint8_t alu_dec(uint8_t val)
    {
        uint8_t result = val - 1;
        setFlag(FLAG_Z, result == 0);
        setFlag(FLAG_N, true);
        setFlag(FLAG_H, (val & 0xF) == 0x0);
        return result;
    }

    // 16-bit ADD HL, rr
    void alu_addHL(uint16_t val)
    {
        int result = hl() + val;
        setFlag(FLAG_N, false);
        setFlag(FLAG_H, ((hl() & 0xFFF) + (val & 0xFFF)) > 0xFFF);
        setFlag(FLAG_C, result > 0xFFFF);
        set_hl(result & 0xFFFF);
    }

    // ── Rotation / shift helpers ─────────────

    uint8_t rlc(uint8_t val)
    {
        bool c = val >> 7;
        val = (val << 1) | c;
        setFlags(val == 0, false, false, c);
        return val;
    }

    uint8_t rrc(uint8_t val)
    {
        bool c = val & 1;
        val = (val >> 1) | (c << 7);
        setFlags(val == 0, false, false, c);
        return val;
    }

    uint8_t rl(uint8_t val)
    {
        bool oldC = flagC();
        bool newC = val >> 7;
        val = (val << 1) | oldC;
        setFlags(val == 0, false, false, newC);
        return val;
    }

    uint8_t rr(uint8_t val)
    {
        bool oldC = flagC();
        bool newC = val & 1;
        val = (val >> 1) | (oldC << 7);
        setFlags(val == 0, false, false, newC);
        return val;
    }

    uint8_t sla(uint8_t val) { bool c = val >> 7; val <<= 1;        setFlags(val == 0, false, false, c); return val; }
    uint8_t sra(uint8_t val) { bool c = val & 1;  val = (val >> 1) | (val & 0x80); setFlags(val == 0, false, false, c); return val; }
    uint8_t srl(uint8_t val) { bool c = val & 1;  val >>= 1;        setFlags(val == 0, false, false, c); return val; }
    uint8_t swap(uint8_t val) { val = (val >> 4) | (val << 4); setFlags(val == 0, false, false, false); return val; }

    // ── Main step ────────────────────────────
    void step();
    void stepCB();  // 0xCB prefix opcodes
};
