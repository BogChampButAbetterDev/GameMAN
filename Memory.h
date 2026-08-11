#pragma once
#include <cstdint>
#include <cstring>
#include <cassert>
#include "Cartridge.h"
#include "APU/apu.h"

// Forward declarations — break the circular include chain.
// Memory.h only ever stores PPU* and CPU*, so full definitions aren't needed here.
struct CPU;
struct PPU;

// ─────────────────────────────────────────────
//  Memory Map
//  0x0000–0x3FFF  ROM Bank 0
//  0x4000–0x7FFF  ROM Bank N (switchable)
//  0x8000–0x9FFF  VRAM
//  0xA000–0xBFFF  External RAM
//  0xC000–0xDFFF  Work RAM
//  0xE000–0xFDFF  Echo RAM (mirror of 0xC000)
//  0xFE00–0xFE9F  OAM (sprite table)
//  0xFEA0–0xFEFF  Unusable
//  0xFF00–0xFF7F  I/O Registers
//  0xFF80–0xFFFE  High RAM (HRAM)
//  0xFFFF         Interrupt Enable Register
// ─────────────────────────────────────────────

struct Memory
{
    CPU* cpu = nullptr;
    PPU* ppu = nullptr;
    APU* apu = nullptr;

    uint8_t data[0x10000] = {};

    Cartridge* cart = nullptr;

    uint8_t wram[0x2000] = {};
    uint8_t hram[0x7F] = {};

    void loadROM(const uint8_t* rom, size_t size)
    {
        size_t bytes = size < 0x8000 ? size : 0x8000;
        memcpy(data, rom, bytes);
    }

    uint8_t  read(uint16_t addr) const;
    void     write(uint16_t addr, uint8_t val);

    uint16_t read16(uint16_t addr) const
    {
        return read(addr) | (uint16_t)(read(addr + 1) << 8);
    }

    void write16(uint16_t addr, uint16_t val)
    {
        write(addr, val & 0xFF);
        write(addr + 1, val >> 8);
    }
};
