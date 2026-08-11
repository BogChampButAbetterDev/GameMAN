#include "APU.h"
#include <SDL.h>
#include <string.h>
#include <iostream>

// ---------------------------------------------------------------------------
// Simple SDL2 audio integration for the Game Boy APU
// ---------------------------------------------------------------------------

#define AUDIO_BUFFER_SAMPLES 2048   // SDL callback chunk size (per channel)

static APU* g_apu = NULL;

// SDL audio callback – called from a separate audio thread
static void sdl_audio_callback(void* userdata, uint8_t* stream, int len) {
    (void)userdata;
    float* out = (float*)stream;
    int    n_pairs = len / (2 * sizeof(float));  // stereo pairs requested

    int available = apu_samples_available(g_apu);

    if (available >= n_pairs) {
        // Copy directly from APU sample buffer
        memcpy(out, g_apu->sample_buffer, n_pairs * 2 * sizeof(float));
        apu_consume_samples(g_apu, n_pairs);
    }
    else {
        // Not enough samples – copy what we have and zero-fill the rest
        memcpy(out, g_apu->sample_buffer, available * 2 * sizeof(float));
        memset(out + available * 2, 0,
            (n_pairs - available) * 2 * sizeof(float));
        apu_consume_samples(g_apu, available);
    }
}

// Call this once during emulator startup
SDL_AudioDeviceID audio_init(APU* apu) {
    g_apu = apu;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init audio failed: %s\n", SDL_GetError());
        return 0;
    }

    SDL_AudioSpec want{};
    want.freq = APU_SAMPLE_RATE;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = AUDIO_BUFFER_SAMPLES;
    want.callback = sdl_audio_callback;
    want.userdata = NULL;
    SDL_AudioSpec got;

    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
    if (dev == 0) {
        fprintf(stderr, "SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return 0;
    }

    SDL_PauseAudioDevice(dev, 0);  // Start playing
    return dev;
}

// Call during emulator shutdown
void audio_close(SDL_AudioDeviceID dev) {
    SDL_CloseAudioDevice(dev);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
