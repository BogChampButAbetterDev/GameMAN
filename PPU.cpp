#include "PPU.h"
#include "CPU.h"
#include "Memory.h"

#include <iostream>

static const uint32_t gColors[4] =
{
    0xFF9BBC0F, 
    0xFF8BAC0F,
    0xFF306230, 
    0xFF0F380F
};


// ── STAT / LYC helpers ───────────────────────────────────────────────────────

void PPU::setMode(CPU& cpu, uint8_t m)
{
    uint8_t stat = cpu.mem->read(ADDR_STAT);
    cpu.mem->data[ADDR_STAT] = (stat & 0xFC) | (m & 0x03);

    // Mode-change STAT interrupts
    bool irq = false;
    if (m == 0 && (stat & 0x08)) irq = true;  // HBlank
    if (m == 1 && (stat & 0x10)) irq = true;  // VBlank
    if (m == 2 && (stat & 0x20)) irq = true;  // OAM
    
    if (irq) cpu.mem->data[0xFF0F] |= INT_STAT;
}

void PPU::updateLYC(CPU& cpu)
{
    uint8_t lyv = cpu.mem->data[ADDR_LY];
    uint8_t lyc = cpu.mem->read(0xFF45);
    uint8_t stat = cpu.mem->read(ADDR_STAT);
    bool match = (lyv == lyc);

    if (match) cpu.mem->data[ADDR_STAT] = stat | 0x04;
    else       cpu.mem->data[ADDR_STAT] = stat & ~0x04;

    if (match && (stat & 0x40))
        cpu.mem->data[0xFF0F] |= INT_STAT;
}

// ── OAM scan — collect up to 10 sprites visible on ly ───────────────────────

void PPU::oamScan(CPU& cpu)
{
    latchedSCX = cpu.mem->read(0xFF43);
    latchedSCY = cpu.mem->read(0xFF42);

    uint8_t lcdc = cpu.mem->read(0xFF40);
    int     sprHeight = (lcdc & 0x04) ? 16 : 8;
    spriteCount = 0;

    for (int i = 0; i < 40 && spriteCount < 10; i++)
    {
        uint16_t base = 0xFE00 + i * 4;
        int sprY = (int)cpu.mem->read(base + 0) - 16;
        int sprX = (int)cpu.mem->read(base + 1) - 8;
        if (ly >= sprY && ly < sprY + sprHeight)
            spritesOnLine[spriteCount++] = { (uint8_t)i, sprX };
    }

    //if (spriteCount != 0) std::cout << spriteCount << "\n";
}

// ── Called once when entering Mode 3 ────────────────────────────────────────

void PPU::startScanline(CPU& cpu)
{
    uint8_t scx = cpu.mem->read(0xFF43);

    bgFifo.clear();
    memset(spLine, 0, sizeof(spLine));

    fetcher.state = FETCH_TILE;
    fetcher.ticks = 0;
    fetcher.fetchX = 0;
    fetcher.fetchingWindow = false;

    dotX = 0;
    scxDiscard = latchedSCX & 7;
    spritePending = false;

    memset(spriteFetched, false, sizeof(spriteFetched));

    // Pre-fetch all sprites for this scanline into spFifo
    uint8_t lcdc = cpu.mem->read(0xFF40);
    if (lcdc & 0x02)
    {
        for (int s = 0; s < spriteCount; s++)
            fetchSprite(cpu, spritesOnLine[s].idx, spritesOnLine[s].x);
    }
}

// ── Fetcher — runs every 2 dots ──────────────────────────────────────────────

void PPU::tickFetcher(CPU& cpu)
{
    uint8_t lcdc = cpu.mem->read(0xFF40);
    uint8_t wx = cpu.mem->read(0xFF4B);
    uint8_t wy = cpu.mem->read(0xFF4A);

    // Window detection uses latchedSCX for the screen position check
    bool winActive = (lcdc & 0x20) && (ly >= wy) && (dotX + scxDiscard >= wx - 7);
    if (winActive && !fetcher.fetchingWindow)
    {
        fetcher.fetchingWindow = true;
        fetcher.fetchX = latchedSCX >> 3;  // ← latched
        fetcher.state = FETCH_TILE;
        fetcher.ticks = 0;
        bgFifo.clear();
    }

    fetcher.ticks++;
    if (fetcher.ticks < 2) return;
    fetcher.ticks = 0;

    switch (fetcher.state)
    {
    case FETCH_TILE:
    {
        uint16_t map;
        uint8_t  tileX, tileY;

        if (fetcher.fetchingWindow)
        {
            map = (lcdc & 0x40) ? 0x9C00 : 0x9800;
            tileX = fetcher.fetchX & 0x1F;
            tileY = windowLine & 0xFF;
        }
        else
        {
            map = (lcdc & 0x08) ? 0x9C00 : 0x9800;
            tileX = (uint8_t)(((latchedSCX >> 3) + fetcher.fetchX) & 0x1F);  // ← latched
            tileY = (ly + latchedSCY) & 0xFF;                                 // ← latched
        }

        uint16_t addr = map + (tileY / 8) * 32 + tileX;
        fetcher.tileId = cpu.mem->read(addr);
        fetcher.state = FETCH_DATA_LO;
        break;
    }
    case FETCH_DATA_LO:
    {
        bool useUnsigned = lcdc & 0x10;
        int  base = useUnsigned
            ? 0x8000 + fetcher.tileId * 16
            : 0x9000 + (int8_t)fetcher.tileId * 16;

        // No redundant scy re-read — use latched value
        uint8_t row = fetcher.fetchingWindow
            ? (windowLine % 8)
            : ((ly + latchedSCY) % 8);  // ← latched

        fetcher.lo = cpu.mem->read(base + row * 2);
        fetcher.state = FETCH_DATA_HI;
        break;
    }
    case FETCH_DATA_HI:
    {
        bool useUnsigned = lcdc & 0x10;
        int  base = useUnsigned
            ? 0x8000 + fetcher.tileId * 16
            : 0x9000 + (int8_t)fetcher.tileId * 16;

        // No redundant scy re-read — use latched value
        uint8_t row = fetcher.fetchingWindow
            ? (windowLine % 8)
            : ((ly + latchedSCY) % 8);  // ← latched

        fetcher.hi = cpu.mem->read(base + row * 2 + 1);
        fetcher.state = FETCH_PUSH;
        break;
    }
    case FETCH_PUSH:
    {
        if (bgFifo.count() > 0) return;  // wait until FIFO is empty enough

        uint8_t bgp = cpu.mem->read(0xFF47);
        for (int b = 7; b >= 0; b--)
        {
            uint8_t ci = (uint8_t)(
                (((fetcher.hi >> b) & 1) << 1) |
                ((fetcher.lo >> b) & 1));
            FifoPixel p;
            p.color = ci;
            p.palette = bgp;
            p.isSprite = false;
            p.bgPrio = false;
            bgFifo.push(p);
        }

        fetcher.fetchX++;
        fetcher.state = FETCH_TILE;
        break;
    }
    }
}

// ── Sprite fetch — mixes sprite pixels into spFifo ──────────────────────────

void PPU::fetchSprite(CPU& cpu, uint8_t sprIdx, int sprX)
{
    uint8_t lcdc = cpu.mem->read(0xFF40);
    int     sprHeight = (lcdc & 0x04) ? 16 : 8;

    uint16_t base = 0xFE00 + sprIdx * 4;
    int      sprY = (int)cpu.mem->read(base + 0) - 16;
    // sprX passed in — do NOT re-read OAM
    uint8_t  tileIdx = cpu.mem->read(base + 2);
    uint8_t  attrs = cpu.mem->read(base + 3);

    bool flipY = attrs & 0x40;
    bool flipX = attrs & 0x20;
    bool pal1 = attrs & 0x10;
    bool bgPrio = attrs & 0x80;

    uint8_t pal = pal1 ? cpu.mem->read(0xFF49) : cpu.mem->read(0xFF48);

    if (sprHeight == 16) tileIdx &= 0xFE;

    int row = ly - sprY;
    if (flipY) row = sprHeight - 1 - row;

    uint16_t tileBase = 0x8000 + tileIdx * 16;
    uint8_t  lo = cpu.mem->read(tileBase + row * 2);
    uint8_t  hi = cpu.mem->read(tileBase + row * 2 + 1);

    for (int px = 0; px < 8; px++)
    {
        int screenPos = sprX + px;
        if (screenPos < 0 || screenPos >= 160) continue;

        int     bit = flipX ? px : (7 - px);
        uint8_t ci = (uint8_t)((((hi >> bit) & 1) << 1) | ((lo >> bit) & 1));

        if (spLine[screenPos].color == 0)  // lower OAM index wins
        {
            spLine[screenPos].color = ci;
            spLine[screenPos].palette = pal;
            spLine[screenPos].isSprite = true;
            spLine[screenPos].bgPrio = bgPrio;
        }
    }
}

// ── Output one pixel ─────────────────────────────────────────────────────────

void PPU::pushPixel(CPU& cpu)
{
    if (bgFifo.empty()) return;

    // SCX fine scroll: discard pixels from the first tile
    if (scxDiscard > 0)
    {
        bgFifo.pop();
        scxDiscard--;
        return;
    }

    if (dotX >= 160) return;

    FifoPixel bg = bgFifo.pop();
    FifoPixel sp = (dotX < 160) ? spLine[dotX] : FifoPixel{};

    uint8_t lcdc = cpu.mem->read(0xFF40);

    // Final color selection
    uint32_t outColor;

    bool bgEnabled = lcdc & 0x01;
    bool spEnabled = lcdc & 0x02;

    uint8_t bgIndex = bgEnabled ? bg.color : 0;
    uint8_t spIndex = (spEnabled && sp.isSprite) ? sp.color : 0;

    if (spIndex != 0 && (!sp.bgPrio || bgIndex == 0))
    {
        // Sprite pixel wins
        outColor = gColors[(sp.palette >> (spIndex * 2)) & 3];
    }
    else
    {
        // BG/window pixel
        outColor = gColors[(bg.palette >> (bgIndex * 2)) & 3];
    }

    framebuffer[ly * 160 + dotX] = outColor ;
    dotX++;
}

// ── One dot of PPU activity ─────────────F──────────────────────────────────────

void PPU::tickDot(CPU& cpu)
{
    tickFetcher(cpu);
    pushPixel(cpu);
}

// ── Main tick ────────────────────────────────────────────────────────────────

void PPU::tick(CPU& cpu, int cycles)
{
    //printf("PPU::tick called with cycles=%d ly=%d lineCycles=%d mode=%d\n", cycles, ly, lineCycles, mode);

    uint8_t lcdc = cpu.mem->read(0xFF40);
    if (!(lcdc & 0x80))
    {
        ly = 0; lineCycles = 0; mode = HBLANK; dotX = 0;
        cpu.mem->data[0xFF44] = 0;
        setMode(cpu, 0);
        return;
    }

    for (int i = 0; i < cycles; i++)
    {
        lineCycles++;

        switch (mode)
        {
        case OAM:
            if (lineCycles == 80)
            {
                oamScan(cpu);
                startScanline(cpu);
                mode = DRAW;
                setMode(cpu, 3);
            }
            break;

        case DRAW:
            tickDot(cpu);

            if (dotX == 160)
            {
                // Advance window line counter if window was visible this line
                {
                    uint8_t wx = cpu.mem->read(0xFF4B);
                    uint8_t wy = cpu.mem->read(0xFF4A);
                    if ((lcdc & 0x20) && ly >= wy && wx <= 166)
                        windowLine++;
                }

                mode = HBLANK;
                setMode(cpu, 0);
            }
            break;

        case HBLANK:
            if (lineCycles >= 456)
            {
                lineCycles = 0;
                ly++;
                cpu.mem->data[0xFF44] = ly;
                updateLYC(cpu);

                if (ly == 144)
                {
                    mode = VBLANK;
                    setMode(cpu, 1);
                    cpu.mem->data[0xFF0F] |= INT_VBLANK;
                    //printf("VBlank raised, lineCycles=%d\n", lineCycles);
                    frameReady = true;
                }
                else
                {
                    mode = OAM;
                    setMode(cpu, 2);
                }
            }
            break;

        case VBLANK:
            if (lineCycles >= 456)
            {
                lineCycles = 0;
                ly++;
                cpu.mem->data[0xFF44] = ly;
                updateLYC(cpu);

                if (ly > 153)
                {
                    ly = 0;
                    windowLine = 0;
                    cpu.mem->data[0xFF44] = 0;
                    mode = OAM;
                    setMode(cpu, 2);
                }
            }
            break;
        }
    }
}
