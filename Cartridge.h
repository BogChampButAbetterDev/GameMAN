#pragma once
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

#include <iostream>

struct ROMHeader
{
    uint8_t cartridgeType;
    uint8_t romSize;
    uint8_t ramSize;
    uint8_t headerChecksum;
    char    title[17];
};

struct Cartridge
{
    std::vector<uint8_t> rom;
    std::vector<uint8_t> ram;

    ROMHeader header = {};
    bool loaded = false;

    // ── MBC1 state ─────────────────────────────────────────────────────────
    uint8_t romBankLo = 1;    // bits 0–4 (5-bit register, written to 0x2000–0x3FFF)
    uint8_t ramBank = 0;    // bits 0–1 (2-bit register, written to 0x4000–0x5FFF)
    // doubles as upper ROM bank bits in ROM banking mode
    bool    bankingMode = false; // false = ROM banking mode, true = RAM banking mode
    bool    ramEnabled = false;

    unsigned int dirtyFrames = 0;
    bool ramDirty = false; // Any rom writes to cart ram, it performed a save and ram is "Dirty"

    // ── Effective bank numbers ──────────────────────────────────────────────
    uint8_t romBankHi() const
    {
        // In ROM banking mode, ramBank provides bits 5–6 of the ROM bank
        return bankingMode ? 0 : (ramBank & 0x03);
    }

    uint8_t effectiveRomBank() const
    {
        uint8_t bank = ((romBankHi() << 5) | (romBankLo & 0x1F)) & 0x7F;
        // Banks 0x00, 0x20, 0x40, 0x60 are remapped to next bank
        if ((bank & 0x1F) == 0) bank++;
        return bank;
    }

    uint8_t effectiveRamBank() const
    {
        // In RAM banking mode, ramBank selects which 8KB RAM bank
        // In ROM banking mode, RAM bank is always 0
        return bankingMode ? (ramBank & 0x03) : 0;
    }

    // ── ROM read ────────────────────────────────────────────────────────────
    uint8_t read(uint16_t addr)
    {
        if (addr < 0x4000)
        {
            uint8_t bank0 = bankingMode ? 0 : (romBankHi() << 5);
            uint32_t offset = bank0 * 0x4000 + addr;
            if (offset >= rom.size()) {
                printf("ROM bank0 OOB: bank=%d offset=%08X size=%zu\n", bank0, offset, rom.size());
                return 0xFF;
            }
            return rom[offset];
        }

        if (addr < 0x8000)
        {
            uint32_t offset = (uint32_t)effectiveRomBank() * 0x4000 + (addr - 0x4000);
            if (offset >= rom.size()) {
                printf("ROM bank OOB: bank=%d offset=%08X size=%zu\n", effectiveRomBank(), offset, rom.size());
                return 0xFF;
            }
            return rom[offset];
        }
        return 0xFF;
    }

    // ── External RAM read (0xA000–0xBFFF) ──────────────────────────────────
    uint8_t readRam(uint16_t addr)
    {
        if (!ramEnabled || ram.empty()) return 0xFF;
        uint32_t offset = effectiveRamBank() * 0x2000 + (addr - 0xA000);
        if (offset < ram.size()) return ram[offset];
        return 0xFF;
    }

    void saveRam(const char* path)
    {
        if (!ramDirty || ram.empty()) return;
        dirtyFrames = 0;
        FILE* save = fopen(path, "wb");
        if (!save) return;
        fwrite(ram.data(), 1, ram.size(), save);
        fclose(save);
        ramDirty = false;
        printf("Save written : %s\n", path);
    }

    void loadSave(const char* path)
    {
        FILE* save = fopen(path, "rb");
        if (!save) return;
        fread(ram.data(), 1, ram.size(), save);
        fclose(save);
        printf("Save loaded: %s\n", path);
    }

    // ── External RAM write (0xA000–0xBFFF) ─────────────────────────────────
    void writeRam(uint16_t addr, uint8_t val)
    {
        if (!ramEnabled || ram.empty()) return;
        uint32_t offset = effectiveRamBank() * 0x2000 + (addr - 0xA000);
        if (offset < ram.size()) 
        {
            ram[offset] = val;
            ramDirty = true;
            dirtyFrames++;
        }
    }

    // ── MBC1 register writes ────────────────────────────────────────────────
    void write(uint16_t addr, uint8_t val)
    {
        if (addr < 0x2000)
        {
            // RAM enable — any value with 0x0A in lower nibble enables
            ramEnabled = (val & 0x0F) == 0x0A;
        }
        else if (addr < 0x4000)
        {
            // ROM bank number — lower 5 bits
            romBankLo = val & 0x1F;
            if (romBankLo == 0) romBankLo = 1;
        }
        else if (addr < 0x6000)
        {
            // RAM bank number / upper ROM bank bits
            ramBank = val & 0x03;
        }
        else if (addr < 0x8000)
        {
            // Banking mode select
            bankingMode = val & 0x01;
        }
    }

    // ── Boot ROM ────────────────────────────────────────────────────────────
    uint8_t bootRom[256] = {};
    bool bootRomEnabled = true;

    bool loadBootRom(const char* path)
    {
        FILE* f = fopen(path, "rb");
        if (!f) return false;
        fread(bootRom, 1, 256, f);
        fclose(f);
        return true;
    }

    // ── RAM size lookup ─────────────────────────────────────────────────────
    static size_t ramSizeBytes(uint8_t code)
    {
        switch (code)
        {
        case 0x01: return 2 * 1024;        //  2KB (MBC2 internal)
        case 0x02: return 8 * 1024;        //  8KB (1 bank)
        case 0x03: return 32 * 1024;        // 32KB (4 banks)
        case 0x04: return 128 * 1024;       // 128KB (16 banks)
        case 0x05: return 64 * 1024;        // 64KB (8 banks)
        default:   return 0;
        }
    }

    // ── ROM load ────────────────────────────────────────────────────────────
    bool load(const char* path)
    {
        FILE* f = fopen(path, "rb");
        if (!f) {
            printf("ERROR: Could not open ROM: %s\n", path);
            return false;
        }

        fseek(f, 0, SEEK_END);
        size_t size = ftell(f);
        rewind(f);

        rom.resize(size);
        fread(rom.data(), 1, size, f);
        fclose(f);

        if (size < 0x150) {
            printf("ERROR: ROM too small to be valid (%zu bytes)\n", size);
            return false;
        }

        memcpy(header.title, &rom[0x0134], 16);
        header.title[16] = '\0';
        header.cartridgeType = rom[0x0147];
        header.romSize = rom[0x0148];
        header.ramSize = rom[0x0149];
        header.headerChecksum = rom[0x014D];

        // Validate header checksum
        uint8_t checksum = 0;
        for (uint16_t i = 0x0134; i <= 0x014C; i++)
            checksum = checksum - rom[i] - 1;

        if (checksum != header.headerChecksum)
            printf("WARNING: Header checksum mismatch (got %02X, expected %02X)\n",
                checksum, header.headerChecksum);

        // Allocate cartridge RAM
        size_t ramBytes = ramSizeBytes(header.ramSize);
        if (ramBytes > 0)
        {
            ram.resize(ramBytes, 0xFF);
            printf("  Cart RAM:       %zu bytes\n", ramBytes);
        }

        printf("ROM loaded: %s\n", header.title);
        printf("  Size:           %zu bytes\n", size);
        printf("  Cartridge type: %02X\n", header.cartridgeType);
        printf("  ROM size code:  %02X\n", header.romSize);
        printf("  RAM size code:  %02X\n", header.ramSize);

        loadSave(("Saves/" + std::string(header.title) + ".sav").c_str());

        loaded = true;
        return true;
    }
};
