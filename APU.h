#pragma once
#include <stdint.h>
#include <stdbool.h>

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
#define APU_SAMPLE_RATE     44100
#define APU_GB_CLOCK        4194304          // T-cycles per second
#define APU_CYCLES_PER_SAMPLE (APU_GB_CLOCK / APU_SAMPLE_RATE)  // ~95

// Frame sequencer fires at 512 Hz (every 8192 T-cycles)
#define APU_FRAME_SEQ_PERIOD 8192

// ---------------------------------------------------------------------------
// Channel 1 & 2 – Pulse
// ---------------------------------------------------------------------------
typedef struct {
    // Registers (NRx0–NRx4 mapped fields)
    uint8_t  sweep_period;    // CH1 only
    uint8_t  sweep_shift;     // CH1 only
    bool     sweep_negate;    // CH1 only
    uint8_t  duty;            // 0-3 → 12.5%, 25%, 50%, 75%
    uint8_t  length_load;     // 6-bit (0–63)
    uint8_t  initial_volume;
    bool     env_add;
    uint8_t  env_period;
    uint16_t frequency;       // 11-bit
    bool     length_enable;
    bool     enabled;

    // Internal state
    uint8_t  duty_pos;        // 0–7 position in duty waveform
    int      freq_timer;      // counts down T-cycles
    uint8_t  current_volume;
    int      env_timer;
    int      length_counter;  // counts down to 0

    // CH1 sweep internal
    uint16_t sweep_shadow;
    int      sweep_timer;
    bool     sweep_enabled;
} PulseChannel;

// ---------------------------------------------------------------------------
// Channel 3 – Wave
// ---------------------------------------------------------------------------
typedef struct {
    bool     dac_power;
    uint8_t  length_load;     // 8-bit (0–255)
    uint8_t  volume_code;     // 0=mute,1=100%,2=50%,3=25%
    uint16_t frequency;
    bool     length_enable;
    bool     enabled;

    uint8_t  wave_ram[16];    // 32 4-bit samples packed
    uint8_t  wave_pos;        // 0–31 nibble index
    int      freq_timer;
    int      length_counter;
    uint8_t  sample_buffer;   // last output sample
} WaveChannel;

// ---------------------------------------------------------------------------
// Channel 4 – Noise
// ---------------------------------------------------------------------------
typedef struct {
    uint8_t  length_load;
    uint8_t  initial_volume;
    bool     env_add;
    uint8_t  env_period;
    uint8_t  clock_shift;
    bool     width_mode;      // false=15-bit LFSR, true=7-bit
    uint8_t  divisor_code;
    bool     length_enable;
    bool     enabled;

    uint16_t lfsr;            // 15-bit shift register
    int      freq_timer;
    uint8_t  current_volume;
    int      env_timer;
    int      length_counter;
} NoiseChannel;

// ---------------------------------------------------------------------------
// Mixer / Master
// ---------------------------------------------------------------------------
typedef struct {
    uint8_t  nr50;  // Master volume + VIN enable
    uint8_t  nr51;  // Panning (which channels go L/R)
    uint8_t  nr52;  // Power control + channel status bits
} Mixer;

// ---------------------------------------------------------------------------
// APU
// ---------------------------------------------------------------------------
typedef struct {
    PulseChannel ch1;
    PulseChannel ch2;
    WaveChannel  ch3;
    NoiseChannel ch4;
    Mixer        mixer;

    bool     powered;           // NR52 bit 7

    int      frame_seq_timer;   // counts down to 0, then fires frame sequencer
    int      frame_seq_step;    // 0–7

    int      sample_timer;      // counts down T-cycles until next sample output
    float* sample_buffer;     // ring buffer (stereo interleaved)
    int      sample_buf_size;
    int      sample_write_pos;
} APU;

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------

// Call once at startup. sample_buf_size should be large enough (e.g. 4096*2).
void apu_init(APU* apu, float* sample_buffer, int sample_buf_size);

// Call every T-cycle (or pass elapsed T-cycles each M-cycle).
void apu_tick(APU* apu, int t_cycles);

// Read/write registers (addr = 0xFF10–0xFF3F)
uint8_t apu_read(APU* apu, uint16_t addr);
void    apu_write(APU* apu, uint16_t addr, uint8_t val);

// Returns how many stereo sample pairs are ready in the buffer.
int  apu_samples_available(APU* apu);

// Reset the write position (call after consuming samples).
void apu_consume_samples(APU* apu, int count);
