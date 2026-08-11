#include "Memory.h"
#include "CPU.h"   // full definition needed for cpu->ReadJOYP() / WriteJOYP()
#include "PPU.h"   // full definition needed if you ever call ppu methods here

uint8_t Memory::read(uint16_t addr) const
{
    if (cart->bootRomEnabled && addr < 0x100)
        return cart->bootRom[addr];

    if (addr < 0x4000)
    {
        if (addr < cart->rom.size())
            return cart->rom[addr];
        return 0xFF;
    }

    // ── ROM region ─────────────────────────────────────────────
    if (addr < 0x8000)
        return cart->read(addr);

    // CART RAM
    if (addr >= 0xA000 && addr < 0xC000)
    {
        uint8_t val = cart->readRam(addr);
        return val;
    }

    // ── WRAM ───────────────────────────────────────────────────
    if (addr >= 0xC000 && addr < 0xE000)
        return wram[addr - 0xC000];

    // ── Joypad ─────────────────────────────────────────────────
    if (addr == 0xFF00)
        return cpu->ReadJOYP();

    // APU registers
    if (addr >= 0xFF10 && addr <= 0xFF3F)
        return apu_read(apu, addr);

    // ── HRAM ───────────────────────────────────────────────────
    if (addr >= 0xFF80)
        return hram[addr - 0xFF80];

    // ── LY ─────────────────────────────────────────────────────
    if (addr == 0xFF44)
        return ppu->ly;

    if (addr == 0xFF0F)
        return data[0xFF0F] | 0xE0;

    // ── Echo RAM ────────────────────────────────────────────────
    if (addr >= 0xE000 && addr < 0xFE00)
        addr -= 0x2000;

    return data[addr];
}

void Memory::write(uint16_t addr, uint8_t val)
{
    // ── ROM region (MBC control) ────────────────────────────────
    if (addr < 0x8000)
    {
        cart->write(addr, val);
        return;
    }

    // CART RAM
    if (addr >= 0xA000 && addr < 0xC000)
    {
        cart->writeRam(addr, val);
        return;
    }

    // ── WRAM ────────────────────────────────────────────────────
    if (addr >= 0xC000 && addr < 0xE000)
    {
        wram[addr - 0xC000] = val;
        return;
    }

    // APU registers
    if (addr >= 0xFF10 && addr <= 0xFF3F)
    {
        apu_write(apu, addr, val);
        return;
    }

    if (addr == 0xFF04)
    {
        data[ADDR_DIV] = 0;
        return;
    }

    if (addr == 0xFF46)
    {
        uint16_t src = (uint16_t)val << 8;
        for (int i = 0; i < 160; i++)
            data[0xFE00 + i] = read(src + i);
        return;
    }

    // ── HRAM ────────────────────────────────────────────────────
    if (addr >= 0xFF80)
    {
        hram[addr - 0xFF80] = val;
        return;
    }

    // ── Joypad ──────────────────────────────────────────────────
    if (addr == 0xFF00)
    {
        cpu->WriteJOYP(val);
        return;
    }

    if (addr == 0xFF50 && val != 0)
    {
        cart->bootRomEnabled = false;
        return;
    }

    // ── Echo RAM ─────────────────────────────────────────────────
    if (addr >= 0xE000 && addr < 0xFE00)
        addr -= 0x2000;

    data[addr] = val;
}
