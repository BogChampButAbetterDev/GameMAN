#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include "Timing.h"
#include "Interrupts.h"

#include <random>

struct CPU;

struct PPU
{
    // ── Timing ──────────────────────────────────────────────────────────────
    int lineCycles = 0;
    int ly = 0;
    int windowLine = 0;
    int dotX = 0;   // current pixel column being output (0-159)

    uint8_t latchedSCX = 0;
    uint8_t latchedSCY = 0;

    enum Mode { HBLANK = 0, VBLANK = 1, OAM = 2, DRAW = 3 };
    Mode mode = OAM;

    static constexpr uint16_t ADDR_LY = 0xFF44;
    static constexpr uint16_t ADDR_STAT = 0xFF41;
    static constexpr uint16_t ADDR_LCDC = 0xFF40;

    // ── Output ──────────────────────────────────────────────────────────────
    uint32_t framebuffer[160 * 144] = {};
    bool     frameReady = false;

    bool spriteFetched[40] = {};

    // ── FIFO pixel type ─────────────────────────────────────────────────────
    struct FifoPixel
    {
        uint8_t color = 0;  // raw 2-bit color index (0-3)
        uint8_t palette = 0;  // BGP / OBP0 / OBP1 value at fetch time
        bool    bgPrio = false; // sprite-only: OAM bit 7
        bool    isSprite = false;
    };

    // ── Simple 8-slot FIFO ───────────────────────────────────────────────────
    struct Fifo
    {
        FifoPixel buf[160] = {};
        int head = 0;
        int size = 0;

        void clear() { head = 0; size = 0; }
        bool empty() const { return size == 0; }
        int  count() const { return size; }

        void push(FifoPixel p)
        {
            buf[(head + size) & 159] = p; 
            size++;
        }

        FifoPixel pop()
        {
            FifoPixel p = buf[head & 159];
            head = (head + 1) & 159;
            size--;
            return p;
        }
    };

    // ── Fetcher state machine ────────────────────────────────────────────────
    enum FetcherState
    {
        FETCH_TILE,
        FETCH_DATA_LO,
        FETCH_DATA_HI,
        FETCH_PUSH
    };

    struct Fetcher
    {
        FetcherState state = FETCH_TILE;
        int          ticks = 0;   // counts dots spent in current state
        uint8_t      tileId = 0;
        uint8_t      lo = 0;
        uint8_t      hi = 0;
        int          fetchX = 0;   // which 8-pixel column we're fetching
        bool         fetchingWindow = false;
    };

    Fifo    bgFifo;
    FifoPixel spLine[160] = {};
    Fetcher fetcher;

    // OAM scan results
    struct OAMEntry { uint8_t idx; int x; };
    OAMEntry spritesOnLine[10];
    int      spriteCount = 0;

    // Sprite fetch state
    bool    spritePending = false;
    int     spritePendingX = 0;
    uint8_t spritePendingIdx = 0;

    // SCX discard counter (first tile scroll penalty)
    int scxDiscard = 0;

    // ── Public interface ─────────────────────────────────────────────────────
    void setMode(CPU& cpu, uint8_t m);
    void updateLYC(CPU& cpu);
    void tick(CPU& cpu, int cycles);

private:
    void startScanline(CPU& cpu);
    void tickDot(CPU& cpu);
    void tickFetcher(CPU& cpu);
    void pushPixel(CPU& cpu);
    void fetchSprite(CPU& cpu, uint8_t sprIdx, int sprX);
    void oamScan(CPU& cpu);
};
