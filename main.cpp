#include <SDL.h>
#include <cstdio>
#include <cstring>
#include <iostream>
#undef main

#include "CPU.h"
#include "PPU.h"
#include "APU/APU.h"
#include "Timer.h"
#include "Interrupts.h"
#include "Timing.h"
#include "Cartridge.h"

int main(int argc, char* argv[])
{
    if (argc < 2)
    {
        printf("Usage: Gameboy.exe <rom.gb>\n");
        return 1;
    }

    FILE* log = fopen("gb_log.txt", "w"); 

    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    SDL_Window* window = SDL_CreateWindow("Gameboy",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 480, 0);
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, 0);
    SDL_Texture* texture = SDL_CreateTexture(renderer,
        SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 160, 144);

    CPU cpu; 
    PPU ppu;

    static float sample_buf[4096 * 2];
    APU apu;
    apu_init(&apu, sample_buf, 4096 * 2);

    cpu.mem = new Memory(); 
    cpu.mem->cpu = &cpu; 
    cpu.mem->ppu = &ppu;
    cpu.mem->apu = &apu;

    SDL_AudioSpec want = {}, got;
    want.freq = APU_SAMPLE_RATE;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = NULL;   // we use SDL_QueueAudio instead (simpler, no threading issues)
    SDL_AudioDeviceID audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
    SDL_PauseAudioDevice(audio_dev, 0);

    Timer timer; 

    Cartridge cart; 
    if (!cart.loadBootRom("src/dmg_boot.bin")) return 1; 
    if (!cart.load("ROMS/LA.gb")) return 1;

    cpu.mem->cart = &cart;
    cpu.mem->cpu = &cpu;

    cpu.pc = 0x0000;

    //// Post-boot-ROM hardware state (DMG)
    //cpu.set_af(0x01B0);
    //cpu.set_bc(0x0013);
    //cpu.set_de(0x00D8);
    //cpu.set_hl(0x014D);
    //cpu.sp = 0xFFFE;
    //cpu.pc = 0x0100;

    //cpu.mem->data[0xFF40] = 0x91; // LCDC  — LCD on, BG on
    //cpu.mem->data[0xFF47] = 0xE4; // BGP   — 0=white, 1=lgrey, 2=dgrey, 3=black
    //cpu.mem->data[0xFF48] = 0xFF; // OBP0
    //cpu.mem->data[0xFF49] = 0xFF; // OBP1
    //cpu.mem->data[0xFF50] = 0x01; // disable boot ROM
    //cpu.mem->data[0xFFFF] = 0x03; // IE    — VBlank + STAT enabled
    //cpu.mem->data[0xFF0F] = 0x00; // IF    — no interrupts pending

    //printf("IE=%4X", cpu.mem->data[0xFFFF]);

    const double MS_PER_FRAME = 1000.0 * CYCLES_PER_FRAME / CLOCK_SPEED;
    uint32_t frameStart = SDL_GetTicks();

    bool running = true;
    while (running)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (e.type == SDL_QUIT) running = false;
            if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP)
            {
                bool pressed = (e.type == SDL_KEYDOWN);
                switch (e.key.keysym.sym)
                {
                case SDLK_k: // A
                    cpu.bt.A = pressed; break;
                case SDLK_l: // B
                    cpu.bt.B = pressed; break;
                case SDLK_RSHIFT: // select
                    cpu.bt.select = pressed; break;
                case SDLK_RETURN: // start
                    cpu.bt.start = pressed; break;
                case SDLK_w: // up
                    cpu.bt.up = pressed; break;
                case SDLK_s: // down
                    cpu.bt.down = pressed; break;
                case SDLK_a: // left
                    cpu.bt.left = pressed; break;
                case SDLK_d: // right
                    cpu.bt.right = pressed; break;
                }
            }
        }

        int frameCycles = 0;
        while (frameCycles < CYCLES_PER_FRAME)
        {
            int before = cpu.cycles;
            cpu.step();
            int elapsed = cpu.cycles - before;

            if (elapsed > 100 || elapsed <= 0)
                printf("Suspicious elapsed=%d at PC=%04X\n", elapsed, cpu.pc);

            timer.tick(cpu, elapsed);
            ppu.tick(cpu, elapsed);
            apu_tick(&apu, elapsed);
            handleInterrupts(cpu);

            frameCycles += elapsed;
        }

        int pairs = apu_samples_available(&apu);
        if (pairs > 0)
        {
            // Only queue if SDL isn't already backed up
            uint32_t queued_bytes = SDL_GetQueuedAudioSize(audio_dev);
            uint32_t max_bytes = want.samples * 2 * sizeof(float) * 2; // 2 frames max

            if (queued_bytes < max_bytes)
            {
                SDL_QueueAudio(audio_dev, apu.sample_buffer, pairs * 2 * sizeof(float));
            }
            apu_consume_samples(&apu, pairs);
        }

        if (ppu.frameReady)
        {
            ppu.frameReady = false;
            SDL_UpdateTexture(texture, NULL, ppu.framebuffer, 160 * sizeof(uint32_t));
            SDL_RenderClear(renderer);
            SDL_RenderCopy(renderer, texture, NULL, NULL);
            SDL_RenderPresent(renderer);
        }

        uint32_t elapsed = SDL_GetTicks() - frameStart;
        if (elapsed < (uint32_t)MS_PER_FRAME)
            SDL_Delay((uint32_t)MS_PER_FRAME - elapsed);
        frameStart = SDL_GetTicks();

        if (cart.ramDirty)
        {
            if (cart.dirtyFrames >= 180)
                cart.saveRam(("Saves/" + std::string(cart.header.title) + ".sav").c_str()); 
        }
    }

    SDL_CloseAudioDevice(audio_dev);  
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}