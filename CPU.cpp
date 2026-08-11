#include "CPU.h" 
#include "Memory.h"

#include <iostream>

// ─────────────────────────────────────────────────────────────────────────────
//  Opcode execution
//
//  Cycle counts below are T-cycles (machine cycles × 4).
//  Branch opcodes that may or may not branch list both values:
//  e.g. "12/8" means 12 if branch taken, 8 if not.
//
//  Good reference: https://gbdev.io/gb-opcodes/optables/
// ─────────────────────────────────────────────────────────────────────────────

void CPU::logState()
{
    if (!logfile) return;

    fprintf(logfile,
        "A:%02X F:%02X B:%02X C:%02X D:%02X E:%02X H:%02X L:%02X "
        "SP:%04X PC:%04X PCMEM:%02X,%02X,%02X,%02X\n",
        a, f, b, c, d, e, h, l,
        sp, pc,
        mem->read(pc),
        mem->read(pc + 1),
        mem->read(pc + 2),
        mem->read(pc + 3)
    );
}

void CPU::WriteJOYP(uint8_t value)
{
    // only write to bits 4 and 5
    joyp = (joyp & 0xCF) | (value & 0x30);
}

uint8_t CPU::ReadJOYP()
{
    uint8_t result = joyp | 0x0F;
    if (!(joyp & 0x20))
    {
        if (bt.A)      result &= ~0x01;
        if (bt.B)      result &= ~0x02;
        if (bt.select) result &= ~0x04;
        if (bt.start)  result &= ~0x08;
    }
    if (!(joyp & 0x10))
    {
        if (bt.right) result &= ~0x01;
        if (bt.left)  result &= ~0x02;
        if (bt.up)    result &= ~0x04;
        if (bt.down)  result &= ~0x08;
    }

    // Fire joypad interrupt if any button is pressed
    if ((result & 0x0F) != 0x0F)
        mem->data[ADDR_IF] |= INT_JOYPAD;

    //printf("ReadJOYP: joyp=%02X result=%02X A=%d start=%d\n",
      //  joyp, result, bt.A, bt.start);

    return result;
}

// ── Memory helpers ───────────────────────

uint8_t CPU::fetch8() { return mem->read(pc++); }

uint16_t CPU::fetch16() { uint16_t v = mem->read16(pc); pc += 2; return v; }

// ── Stack ────────────────────────────────
void CPU::push(uint16_t val)
{
    sp -= 2;
    mem->write16(sp, val);
}

uint16_t CPU::pop()
{
    uint16_t val = mem->read16(sp);
    sp += 2;
    return val;
}

// ── Register file indexed by opcode bits ─
// Encoding: 0=B 1=C 2=D 3=E 4=H 5=L 6=(HL) 7=A
uint8_t CPU::getReg(uint8_t idx)
{
    switch (idx) {
    case 0: return b;
    case 1: return c;
    case 2: return d;
    case 3: return e;
    case 4: return h;
    case 5: return l;
    case 6: return mem->read(hl());
    case 7: return a;
    default: return 0;
    }
}
void CPU::setReg(uint8_t idx, uint8_t val)
{
    switch (idx) {
    case 0: b = val; break;
    case 1: c = val; break;
    case 2: d = val; break;
    case 3: e = val; break;
    case 4: h = val; break;
    case 5: l = val; break;
    case 6: mem->write(hl(), val); break;
    case 7: a = val; break;
    }
}

void CPU::step()
{
    //logState(); 

    if (ime_pending) { ime = true; ime_pending = false; }

    uint8_t iflags = mem->read(0xFF0F);
    uint8_t ie = mem->read(0xFFFF);

    bool interruptPending = ime && (iflags & ie);

    if (halted)
    {
        cycles += 4;

        if (interruptPending)
            halted = false;
        else
            return;
    }

    uint8_t op = fetch8();

    // ── Decode using opcode bit structure ────────────────────────────────────
    //
    //  Bits 7-6  (op >> 6)  : block
    //  Bits 5-3  ((op>>3)&7): destination register / ALU operation
    //  Bits 2-0  (op & 7)   : source register
    //
    //  Block 00 (0x00–0x3F): misc, loads, 16-bit ops
    //  Block 01 (0x40–0x7F): LD r, r  (except 0x76 = HALT)
    //  Block 10 (0x80–0xBF): ALU op on register
    //  Block 11 (0xC0–0xFF): control flow, stack, immediate ALU

    uint8_t block = op >> 6;
    uint8_t dst = (op >> 3) & 0x7;
    uint8_t src = op & 0x7;

    // ── Block 01: LD r, r ─────────────────────────────────────────────────────
    if (block == 1)
    {
        if (op == 0x76) { halted = true; cycles += 4; return; } // HALT

        uint8_t val = getReg(src);  // src==6 costs extra cycle (memory read)
        setReg(dst, val);           // dst==6 costs extra cycle (memory write)
        cycles += (src == 6 || dst == 6) ? 8 : 4;
        return;
    }

    // ── Block 10: ALU A, r ────────────────────────────────────────────────────
    if (block == 2)
    {
        uint8_t val = getReg(src);
        switch (dst) {
        case 0: alu_add(val);       break; // ADD A, r
        case 1: alu_add(val, true); break; // ADC A, r
        case 2: alu_sub(val);       break; // SUB r
        case 3: alu_sub(val, true); break; // SBC A, r
        case 4: alu_and(val);       break; // AND r
        case 5: alu_xor(val);       break; // XOR r
        case 6: alu_or(val);       break; // OR  r
        case 7: alu_cp(val);       break; // CP  r
        }
        cycles += (src == 6) ? 8 : 4;
        return;
    }

    // ── Block 00 & Block 11: everything else ─────────────────────────────────
    switch (op)
    {
        // ── 0x00 block: misc ─────────────────────────────────────────────────

    case 0x00: cycles += 4;  break; // NOP

    case 0x07: // RLCA
    {
        bool c = a >> 7;
        a = (a << 1) | c;
        setFlags(false, false, false, c);
        cycles += 4; break;
    }

    case 0x0F: // RRCA
    {
        bool c = a & 1;
        a = (a >> 1) | (c << 7);
        setFlags(false, false, false, c);
        cycles += 4; break;
    }

    case 0x17: // RLA
    {
        bool c = a >> 7;
        a = (a << 1) | flagC();
        setFlags(false, false, false, c);
        cycles += 4; break;
    }

    case 0x1F: // RRA
    {
        bool c = a & 1;
        a = (a >> 1) | (flagC() << 7);
        setFlags(false, false, false, c);
        cycles += 4; break;
    }

    case 0x27: // DAA — decimal adjust after BCD arithmetic
    {
        if (!flagN()) {
            if (flagC() || a > 0x99) { a += 0x60; setFlag(FLAG_C, true); }
            if (flagH() || (a & 0x0F) > 0x09) a += 0x06;
        }
        else {
            if (flagC()) a -= 0x60;
            if (flagH()) a -= 0x06;
        }
        setFlag(FLAG_Z, a == 0);
        setFlag(FLAG_H, false);
        cycles += 4; break;
    }

    case 0x2F: a = ~a; setFlag(FLAG_N, true); setFlag(FLAG_H, true); cycles += 4; break; // CPL
    case 0x37: setFlags(flagZ(), false, false, true);  cycles += 4; break; // SCF
    case 0x3F: setFlags(flagZ(), false, false, !flagC()); cycles += 4; break; // CCF

        // ── 16-bit loads ─────────────────────────────────────────────────────

    case 0x01: set_bc(fetch16()); cycles += 12; break; // LD BC, nn
    case 0x11: set_de(fetch16()); cycles += 12; break; // LD DE, nn
    case 0x21: set_hl(fetch16()); cycles += 12; break; // LD HL, nn
    case 0x31: sp = fetch16(); cycles += 12; break; // LD SP, nn

    case 0x08: // LD (nn), SP
    {
        uint16_t addr = fetch16();
        mem->write16(addr, sp);
        cycles += 20; break;
    }

    case 0xF9: sp = hl(); cycles += 8; break; // LD SP, HL

    case 0xF8: // LD HL, SP+e
    {
        int8_t e = (int8_t)fetch8();
        setFlags(false, false, ((sp & 0xF) + (e & 0xF)) > 0xF, ((sp & 0xFF) + (e & 0xFF)) > 0xFF);
        set_hl(sp + e);
        cycles += 12; break;
    }

    // ── 8-bit immediate loads ─────────────────────────────────────────────

    case 0x06: b = fetch8(); cycles += 8; break; // LD B, n
    case 0x0E: c = fetch8(); cycles += 8; break; // LD C, n
    case 0x16: d = fetch8(); cycles += 8; break; // LD D, n
    case 0x1E: e = fetch8(); cycles += 8; break; // LD E, n
    case 0x26: h = fetch8(); cycles += 8; break; // LD H, n
    case 0x2E: l = fetch8(); cycles += 8; break; // LD L, n
    case 0x36: mem->write(hl(), fetch8()); cycles += 12; break; // LD (HL), n
    case 0x3E: a = fetch8(); cycles += 8; break; // LD A, n

        // ── 8-bit loads from/to memory ────────────────────────────────────────

    case 0x02: mem->write(bc(), a); cycles += 8; break;  // LD (BC), A
    case 0x12: mem->write(de(), a); cycles += 8; break;  // LD (DE), A
    case 0x22: { uint16_t t = hl(); set_hl(t + 1); mem->write(t, a); }; cycles += 8; break; // LD (HL+), A
    case 0x32: { uint16_t t = hl(); set_hl(t - 1); mem->write(t, a); }; cycles += 8; break; // LD (HL-), A

    case 0x0A: a = mem->read(bc()); cycles += 8; break;  // LD A, (BC)
    case 0x1A: a = mem->read(de()); cycles += 8; break;  // LD A, (DE)
    case 0x2A: { uint16_t t = hl(); set_hl(t + 1); a = mem->read(t); }; cycles += 8; break; // LD A, (HL+)
    case 0x3A: { uint16_t t = hl(); set_hl(t - 1); a = mem->read(t); }; cycles += 8; break; // LD A, (HL-)

    case 0xE0: mem->write(0xFF00 + fetch8(), a); cycles += 12; break; // LDH (n), A
    case 0xF0: a = mem->read(0xFF00 + fetch8()); cycles += 12; break; // LDH A, (n)
    case 0xE2: mem->write(0xFF00 + c, a); cycles += 8; break;  // LD (C), A
    case 0xF2: a = mem->read(0xFF00 + c); cycles += 8; break;  // LD A, (C)

    case 0xEA: mem->write(fetch16(), a); cycles += 16; break; // LD (nn), A
    case 0xFA: a = mem->read(fetch16()); cycles += 16; break; // LD A, (nn)

        // ── 16-bit INC / DEC ─────────────────────────────────────────────────

    case 0x03: set_bc(bc() + 1); cycles += 8; break;
    case 0x13: set_de(de() + 1); cycles += 8; break;
    case 0x23: set_hl(hl() + 1); cycles += 8; break;
    case 0x33: sp++; cycles += 8; break;

    case 0x0B: set_bc(bc() - 1); cycles += 8; break;
    case 0x1B: set_de(de() - 1); cycles += 8; break;
    case 0x2B: set_hl(hl() - 1); cycles += 8; break;
    case 0x3B: sp--; cycles += 8; break;

        // ── 8-bit INC ────────────────────────────────────────────────────────

    case 0x04: b = alu_inc(b); cycles += 4; break;
    case 0x0C: c = alu_inc(c); cycles += 4; break;
    case 0x14: d = alu_inc(d); cycles += 4; break;
    case 0x1C: e = alu_inc(e); cycles += 4; break;
    case 0x24: h = alu_inc(h); cycles += 4; break;
    case 0x2C: l = alu_inc(l); cycles += 4; break;
    case 0x34: mem->write(hl(), alu_inc(mem->read(hl()))); cycles += 12; break;
    case 0x3C: a = alu_inc(a); cycles += 4; break;

        // ── 8-bit DEC ────────────────────────────────────────────────────────

    case 0x05: b = alu_dec(b); cycles += 4; break;
    case 0x0D: c = alu_dec(c); cycles += 4; break;
    case 0x15: d = alu_dec(d); cycles += 4; break;
    case 0x1D: e = alu_dec(e); cycles += 4; break;
    case 0x25: h = alu_dec(h); cycles += 4; break;
    case 0x2D: l = alu_dec(l); cycles += 4; break;
    case 0x35: mem->write(hl(), alu_dec(mem->read(hl()))); cycles += 12; break;
    case 0x3D: a = alu_dec(a); cycles += 4; break;

        // ── 16-bit ADD HL ─────────────────────────────────────────────────────

    case 0x09: alu_addHL(bc()); cycles += 8; break;
    case 0x19: alu_addHL(de()); cycles += 8; break;
    case 0x29: alu_addHL(hl()); cycles += 8; break;
    case 0x39: alu_addHL(sp); cycles += 8; break;

        // ── Immediate ALU (block 11, 0xC6–0xFE) ──────────────────────────────

    case 0xC6: alu_add(fetch8());       cycles += 8; break; // ADD A, n
    case 0xCE: alu_add(fetch8(), true); cycles += 8; break; // ADC A, n
    case 0xD6: alu_sub(fetch8());       cycles += 8; break; // SUB n
    case 0xDE: alu_sub(fetch8(), true); cycles += 8; break; // SBC A, n
    case 0xE6: alu_and(fetch8());       cycles += 8; break; // AND n
    case 0xEE: alu_xor(fetch8());       cycles += 8; break; // XOR n
    case 0xF6: alu_or(fetch8());       cycles += 8; break; // OR  n
    case 0xFE: alu_cp(fetch8());       cycles += 8; break; // CP  n

        // ── Jumps ─────────────────────────────────────────────────────────────

    case 0xC3: pc = fetch16(); cycles += 16; break; // JP nn

    case 0xC2: { uint16_t nn = fetch16(); if (!flagZ()) { pc = nn; cycles += 16; } else cycles += 12; break; } // JP NZ
    case 0xCA: { uint16_t nn = fetch16(); if (flagZ()) { pc = nn; cycles += 16; } else cycles += 12; break; } // JP Z
    case 0xD2: { uint16_t nn = fetch16(); if (!flagC()) { pc = nn; cycles += 16; } else cycles += 12; break; } // JP NC
    case 0xDA: { uint16_t nn = fetch16(); if (flagC()) { pc = nn; cycles += 16; } else cycles += 12; break; } // JP C

    case 0xE9: pc = hl(); cycles += 4; break; // JP (HL)

    case 0x18: { int8_t e = (int8_t)fetch8(); pc += e; cycles += 12; break; } // JR e

    case 0x20: { int8_t e = (int8_t)fetch8(); if (!flagZ()) { pc += e; cycles += 12; } else cycles += 8; break; } // JR NZ
    case 0x28: { int8_t e = (int8_t)fetch8(); if (flagZ()) { pc += e; cycles += 12; } else cycles += 8; break; } // JR Z
    case 0x30: { int8_t e = (int8_t)fetch8(); if (!flagC()) { pc += e; cycles += 12; } else cycles += 8; break; } // JR NC
    case 0x38: { int8_t e = (int8_t)fetch8(); if (flagC()) { pc += e; cycles += 12; } else cycles += 8; break; } // JR C

             // ── Calls & Returns ───────────────────────────────────────────────────

    case 0xCD: { uint16_t nn = fetch16(); push(pc); pc = nn; cycles += 24; break; } // CALL nn

    case 0xC4: { uint16_t nn = fetch16(); if (!flagZ()) { push(pc); pc = nn; cycles += 24; } else cycles += 12; break; } // CALL NZ
    case 0xCC: { uint16_t nn = fetch16(); if (flagZ()) { push(pc); pc = nn; cycles += 24; } else cycles += 12; break; } // CALL Z
    case 0xD4: { uint16_t nn = fetch16(); if (!flagC()) { push(pc); pc = nn; cycles += 24; } else cycles += 12; break; } // CALL NC
    case 0xDC: { uint16_t nn = fetch16(); if (flagC()) { push(pc); pc = nn; cycles += 24; } else cycles += 12; break; } // CALL C

    case 0xC9: pc = pop(); cycles += 16; break; // RET

    case 0xC0: if (!flagZ()) { pc = pop(); cycles += 20; }
             else cycles += 8; break; // RET NZ
    case 0xC8: if (flagZ()) { pc = pop(); cycles += 20; }
             else cycles += 8; break; // RET Z
    case 0xD0: if (!flagC()) { pc = pop(); cycles += 20; }
             else cycles += 8; break; // RET NC
    case 0xD8: if (flagC()) { pc = pop(); cycles += 20; }
             else cycles += 8; break; // RET C

    case 0xD9: // RETI
        pc = pop();
        ime = true;
        //printf("RETI at PC=%04X -> %04X\n", pc - 2, pc);
        cycles += 16;
        break;

        // ── RST (restart vectors) ─────────────────────────────────────────────

    case 0xC7: push(pc); pc = 0x00; cycles += 16; break;
    case 0xCF: push(pc); pc = 0x08; cycles += 16; break;
    case 0xD7: push(pc); pc = 0x10; cycles += 16; break;
    case 0xDF: push(pc); pc = 0x18; cycles += 16; break;
    case 0xE7: push(pc); pc = 0x20; cycles += 16; break;
    case 0xEF: push(pc); pc = 0x28; cycles += 16; break;
    case 0xF7: push(pc); pc = 0x30; cycles += 16; break;
    case 0xFF: push(pc); pc = 0x38; cycles += 16; break;

        // ── Stack: PUSH / POP ─────────────────────────────────────────────────
        //   PUSH uses rp2 encoding: 0=BC 1=DE 2=HL 3=AF

    case 0xC5: push(bc()); cycles += 16; break;
    case 0xD5: push(de()); cycles += 16; break;
    case 0xE5: push(hl()); cycles += 16; break;
    case 0xF5: push(af()); cycles += 16; break;

    case 0xC1: set_bc(pop()); cycles += 12; break;
    case 0xD1: set_de(pop()); cycles += 12; break;
    case 0xE1: set_hl(pop()); cycles += 12; break;
    case 0xF1: set_af(pop()); cycles += 12; break; // lower nibble of F always 0

        // ── Interrupt control ─────────────────────────────────────────────────

    case 0xF3: ime = false; ime_pending = false; cycles += 4; break; // DI

    case 0xFB: // EI
        ime_pending = true;
        //printf("EI at PC=%04X\n", pc - 1);
        cycles += 4;
        break;
        // EI — IME enabled after next instruction

        // ── CB prefix ────────────────────────────────────────────────────────

    case 0xCB: stepCB(); break;

        // ── ADD SP, e ─────────────────────────────────────────────────────────

    case 0xE8:
    {
        int8_t e = (int8_t)fetch8();
        setFlags(false, false, ((sp & 0xF) + (e & 0xF)) > 0xF, ((sp & 0xFF) + (e & 0xFF)) > 0xFF);
        sp += e;
        cycles += 16; break;
    }

    // ── STOP / HALT ───────────────────────────────────────────────────────

    case 0x10: fetch8(); halted = true; cycles += 4; break; // STOP (skip next byte)
    case 0x76: halted = true; cycles += 4; break;           // HALT (also handled in block 01)

    default:
        // Illegal opcode — in hardware some have defined behaviour,
        // but for now we just skip (can add a debugger trap here)
        cycles += 4;
        break;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  0xCB prefix — bit operations
//  All follow the pattern: high 2 bits = operation, next 3 = operand register
//
//  00 = rot/shift  (RLC/RRC/RL/RR/SLA/SRA/SWAP/SRL per bits 5-3)
//  01 = BIT b, r
//  10 = RES b, r
//  11 = SET b, r
// ─────────────────────────────────────────────────────────────────────────────

void CPU::stepCB()
{
    uint8_t op = fetch8();
    uint8_t reg = op & 0x7;
    uint8_t bit = (op >> 3) & 0x7;
    uint8_t blk = op >> 6;

    uint8_t val = getReg(reg);
    bool    mem_op = (reg == 6);  // (HL) costs extra cycles

    if (blk == 0)
    {
        // Rotations & shifts
        switch (bit) {
        case 0: val = rlc(val); break;
        case 1: val = rrc(val); break;
        case 2: val = rl(val); break;
        case 3: val = rr(val); break;
        case 4: val = sla(val); break;
        case 5: val = sra(val); break;
        case 6: val = swap(val); break;
        case 7: val = srl(val); break;
        }
        setReg(reg, val);
        cycles += mem_op ? 16 : 8;
    }
    else if (blk == 1)
    {
        // BIT — sets Z flag, does not write back
        setFlag(FLAG_Z, !(val & (1 << bit)));
        setFlag(FLAG_N, false);
        setFlag(FLAG_H, true);
        cycles += mem_op ? 12 : 8;
    }
    else if (blk == 2)
    {
        // RES — clear bit
        setReg(reg, val & ~(1 << bit));
        cycles += mem_op ? 16 : 8;
    }
    else
    {
        // SET — set bit
        setReg(reg, val | (1 << bit));
        cycles += mem_op ? 16 : 8;
    }
}
