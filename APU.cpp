#include "APU.h"
#include <string.h>
#include <stdio.h>

// ---------------------------------------------------------------------------
// Duty waveforms (8 steps each)
// ---------------------------------------------------------------------------
static const uint8_t DUTY_TABLE[4][8] = {
    {0, 0, 0, 0, 0, 0, 0, 1},  // 12.5%
    {1, 0, 0, 0, 0, 0, 0, 1},  // 25%
    {1, 0, 0, 0, 1, 1, 1, 1},  // 50%
    {0, 1, 1, 1, 1, 1, 1, 0},  // 75%
};

// Noise divisor table for channel 4
static const int NOISE_DIVISORS[8] = { 8, 16, 32, 48, 64, 80, 96, 112 };

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static inline bool apu_powered(APU* apu) { return apu->powered; }

// Reload frequency timer for pulse channels (in T-cycles)
static inline int pulse_freq_timer(uint16_t freq) {
    return (2048 - freq) * 4;
}

// Reload frequency timer for wave channel
static inline int wave_freq_timer(uint16_t freq) {
    return (2048 - freq) * 2;
}

// Reload frequency timer for noise channel
static inline int noise_freq_timer(uint8_t shift, uint8_t div_code) {
    return NOISE_DIVISORS[div_code] << shift;
}

static bool next_step_clocks_length(APU* apu) {
    // We're in the "second half" of the current frame sequencer period
    // meaning a length clock is coming up soon.
    // Next step clocks length if current step is odd (1,3,5,7)
    // BUT the real check on hardware is based on the timer countdown,
    // not the step counter.
    //
    // If frame_seq_timer <= half the period, a length clock is imminent.
    return (apu->frame_seq_timer <= (APU_FRAME_SEQ_PERIOD / 2));
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------

void apu_init(APU* apu, float* sample_buffer, int sample_buf_size) {
    memset(apu, 0, sizeof(APU));
    apu->sample_buffer = sample_buffer;
    apu->sample_buf_size = sample_buf_size;
    apu->frame_seq_timer = APU_FRAME_SEQ_PERIOD;
    apu->sample_timer = APU_CYCLES_PER_SAMPLE;

    // Boot-state register values (DMG)
    apu_write(apu, 0xFF26, 0xF1); // NR52 – power on
    apu_write(apu, 0xFF25, 0xF3); // NR51
    apu_write(apu, 0xFF24, 0x77); // NR50
    apu_write(apu, 0xFF11, 0x80); // NR11
    apu_write(apu, 0xFF12, 0xF3); // NR12
    apu_write(apu, 0xFF13, 0xFF); // NR13
    apu_write(apu, 0xFF14, 0xBF); // NR14
    apu_write(apu, 0xFF16, 0x3F); // NR21
    apu_write(apu, 0xFF17, 0x00); // NR22
    apu_write(apu, 0xFF18, 0xFF); // NR23
    apu_write(apu, 0xFF19, 0xBF); // NR24
    apu_write(apu, 0xFF1A, 0x7F); // NR30
    apu_write(apu, 0xFF1B, 0xFF); // NR31
    apu_write(apu, 0xFF1C, 0x9F); // NR32
    apu_write(apu, 0xFF1D, 0xFF); // NR33
    apu_write(apu, 0xFF1E, 0xBF); // NR34
    apu_write(apu, 0xFF20, 0xFF); // NR41
    apu_write(apu, 0xFF21, 0x00); // NR42
    apu_write(apu, 0xFF22, 0x00); // NR43
    apu_write(apu, 0xFF23, 0xBF); // NR44

    // Wave RAM default
    uint8_t wave_init[] = {
        0x84,0x40,0x43,0xAA,0x2D,0x78,0x92,0x3C,
        0x60,0x59,0x59,0xB0,0x34,0xB8,0x2E,0xDA
    };
    memcpy(apu->ch3.wave_ram, wave_init, 16);
}

// ---------------------------------------------------------------------------
// Frame Sequencer – clocks length, envelope, sweep at different rates
//
//  Step   Length  Vol Env  Sweep
//  ----   ------  -------  -----
//   0      Clock    -       -
//   1       -       -       -
//   2      Clock    -      Clock
//   3       -       -       -
//   4      Clock    -       -
//   5       -       -       -
//   6      Clock    -      Clock
//   7       -      Clock    -
// ---------------------------------------------------------------------------

static void pulse_clock_length(PulseChannel* ch) {
    if (ch->length_enable && ch->length_counter > 0) {
        ch->length_counter--;
        if (ch->length_counter == 0)
            ch->enabled = false;
    }
}

static void wave_clock_length(WaveChannel* ch) {
    if (ch->length_enable && ch->length_counter > 0) {
        ch->length_counter--;
        if (ch->length_counter == 0)
            ch->enabled = false;
    }
}

static void noise_clock_length(NoiseChannel* ch) {
    if (ch->length_enable && ch->length_counter > 0) {
        ch->length_counter--;
        if (ch->length_counter == 0)
            ch->enabled = false;
    }
}

static void pulse_clock_envelope(PulseChannel* ch) {
    if (ch->env_period == 0) return;
    if (ch->env_timer > 0) ch->env_timer--;
    if (ch->env_timer == 0) {
        ch->env_timer = ch->env_period;
        if (ch->env_add && ch->current_volume < 15)
            ch->current_volume++;
        else if (!ch->env_add && ch->current_volume > 0)
            ch->current_volume--;
    }
}

static void noise_clock_envelope(NoiseChannel* ch) {
    if (ch->env_period == 0) return;
    if (ch->env_timer > 0) ch->env_timer--;
    if (ch->env_timer == 0) {
        ch->env_timer = ch->env_period;
        if (ch->env_add && ch->current_volume < 15)
            ch->current_volume++;
        else if (!ch->env_add && ch->current_volume > 0)
            ch->current_volume--;
    }
}

// CH1 sweep: calculates new frequency, optionally writes it back
static uint16_t sweep_calc(APU* apu) {
    PulseChannel* ch = &apu->ch1;
    uint16_t new_freq = ch->sweep_shadow >> ch->sweep_shift;
    if (ch->sweep_negate)
        new_freq = ch->sweep_shadow - new_freq;
    else
        new_freq = ch->sweep_shadow + new_freq;
    if (new_freq > 2047)
        ch->enabled = false;
    return new_freq;
}

static void ch1_clock_sweep(APU* apu) {
    PulseChannel* ch = &apu->ch1;
    if (ch->sweep_timer > 0) ch->sweep_timer--;
    if (ch->sweep_timer == 0) {
        ch->sweep_timer = ch->sweep_period ? ch->sweep_period : 8;
        if (ch->sweep_enabled && ch->sweep_period > 0) {
            uint16_t new_freq = sweep_calc(apu);
            if (new_freq <= 2047 && ch->sweep_shift > 0) {
                ch->sweep_shadow = new_freq;
                ch->frequency = new_freq;
                // overflow check again
                sweep_calc(apu);
            }
        }
    }
}

static void frame_sequencer_tick(APU* apu) {
    int step = apu->frame_seq_step;

    // Clock length on steps 0,2,4,6
    if ((step & 1) == 0) {
        pulse_clock_length(&apu->ch1);
        pulse_clock_length(&apu->ch2);
        wave_clock_length(&apu->ch3);
        noise_clock_length(&apu->ch4);
    }

    // Clock sweep on steps 2 and 6
    if (step == 2 || step == 6)
        ch1_clock_sweep(apu);

    // Clock volume envelope on step 7
    if (step == 7) {
        pulse_clock_envelope(&apu->ch1);
        pulse_clock_envelope(&apu->ch2);
        noise_clock_envelope(&apu->ch4);
    }

    apu->frame_seq_step = (step + 1) & 7;
}

// ---------------------------------------------------------------------------
// Channel sample generation
// ---------------------------------------------------------------------------

static uint8_t pulse_sample(PulseChannel* ch) {
    if (!ch->enabled) return 0;
    // DAC off if initial_volume=0 and env_add=false
    if (ch->initial_volume == 0 && !ch->env_add) return 0;
    return DUTY_TABLE[ch->duty][ch->duty_pos] ? ch->current_volume : 0;
}

static uint8_t wave_sample(WaveChannel* ch) {
    if (!ch->enabled || !ch->dac_power) return 0;
    uint8_t raw = ch->sample_buffer;
    if (ch->volume_code == 0) return 0;
    return raw >> (ch->volume_code - 1);
}

static uint8_t noise_sample(NoiseChannel* ch) {
    if (!ch->enabled) return 0;
    if (ch->initial_volume == 0 && !ch->env_add) return 0;
    // bit 0 of LFSR inverted → 1 means output is on
    return (~ch->lfsr & 1) ? ch->current_volume : 0;
}

// ---------------------------------------------------------------------------
// Mix and push a single stereo sample
// ---------------------------------------------------------------------------

static void push_sample(APU* apu) {
    if (!apu->powered) {
        // Push silence
        if (apu->sample_write_pos + 1 < apu->sample_buf_size) {
            apu->sample_buffer[apu->sample_write_pos++] = 0.0f;
            apu->sample_buffer[apu->sample_write_pos++] = 0.0f;
        }
        return;
    }

    uint8_t s1 = pulse_sample(&apu->ch1);
    uint8_t s2 = pulse_sample(&apu->ch2);
    uint8_t s3 = wave_sample(&apu->ch3);
    uint8_t s4 = noise_sample(&apu->ch4);

    uint8_t nr51 = apu->mixer.nr51;
    uint8_t nr50 = apu->mixer.nr50;

    // Right channel
    float right = 0.0f;
    if (nr51 & 0x01) right += s1;
    if (nr51 & 0x02) right += s2;
    if (nr51 & 0x04) right += s3;
    if (nr51 & 0x08) right += s4;

    // Left channel
    float left = 0.0f;
    if (nr51 & 0x10) left += s1;
    if (nr51 & 0x20) left += s2;
    if (nr51 & 0x40) left += s3;
    if (nr51 & 0x80) left += s4;

    // Master volume (0–7 → multiply by (vol+1)/8)
    float vol_right = ((nr50 & 0x07) + 1) / 8.0f;
    float vol_left = (((nr50 >> 4) & 0x07) + 1) / 8.0f;

    // Normalize: 4 channels × max 15 volume = 60 per side
    right = (right / 60.0f) * vol_right;
    left = (left / 60.0f) * vol_left;

    // Write stereo interleaved (L, R)
    if (apu->sample_write_pos + 1 < apu->sample_buf_size) {
        apu->sample_buffer[apu->sample_write_pos++] = left;
        apu->sample_buffer[apu->sample_write_pos++] = right;
    }
}

// ---------------------------------------------------------------------------
// Tick – advance APU by t_cycles T-cycles
// ---------------------------------------------------------------------------

void apu_tick(APU* apu, int t_cycles) {
    for (int i = 0; i < t_cycles; i++) {

        if (!apu->powered) {
            // Still need to output silence samples
            apu->sample_timer--;
            if (apu->sample_timer <= 0) {
                apu->sample_timer += APU_CYCLES_PER_SAMPLE;
                push_sample(apu);
            }
            continue;
        }

        // ---- Frame sequencer ----
        apu->frame_seq_timer--;
        if (apu->frame_seq_timer <= 0) {
            apu->frame_seq_timer += APU_FRAME_SEQ_PERIOD;
            frame_sequencer_tick(apu);
        }

        // ---- CH1 pulse timer ----
        apu->ch1.freq_timer--;
        if (apu->ch1.freq_timer <= 0) {
            apu->ch1.freq_timer += pulse_freq_timer(apu->ch1.frequency);
            apu->ch1.duty_pos = (apu->ch1.duty_pos + 1) & 7;
        }

        // ---- CH2 pulse timer ----
        apu->ch2.freq_timer--;
        if (apu->ch2.freq_timer <= 0) {
            apu->ch2.freq_timer += pulse_freq_timer(apu->ch2.frequency);
            apu->ch2.duty_pos = (apu->ch2.duty_pos + 1) & 7;
        }

        // ---- CH3 wave timer ----
        apu->ch3.freq_timer--;
        if (apu->ch3.freq_timer <= 0) {
            apu->ch3.freq_timer += wave_freq_timer(apu->ch3.frequency);
            apu->ch3.wave_pos = (apu->ch3.wave_pos + 1) & 31;
            // Fetch nibble from wave RAM
            uint8_t byte = apu->ch3.wave_ram[apu->ch3.wave_pos >> 1];
            apu->ch3.sample_buffer = (apu->ch3.wave_pos & 1)
                ? (byte & 0x0F)
                : (byte >> 4);
        }

        // ---- CH4 noise timer ----
        apu->ch4.freq_timer--;
        if (apu->ch4.freq_timer <= 0) {
            apu->ch4.freq_timer += noise_freq_timer(
                apu->ch4.clock_shift, apu->ch4.divisor_code);
            // Clock LFSR
            uint8_t xor_bit = (apu->ch4.lfsr ^ (apu->ch4.lfsr >> 1)) & 1;
            apu->ch4.lfsr = (apu->ch4.lfsr >> 1) | (xor_bit << 14);
            if (apu->ch4.width_mode) {
                apu->ch4.lfsr &= ~(1 << 6);
                apu->ch4.lfsr |= (xor_bit << 6);
            }
        }

        // ---- Sample output ----
        apu->sample_timer--;
        if (apu->sample_timer <= 0) {
            apu->sample_timer += APU_CYCLES_PER_SAMPLE;
            push_sample(apu);
        }
    }
}

// ---------------------------------------------------------------------------
// Trigger (NRx4 bit 7 written as 1)
// ---------------------------------------------------------------------------

static void trigger_ch1(APU* apu) {
    PulseChannel* ch = &apu->ch1;
    ch->enabled = true;

    if (ch->length_counter == 0) {
        ch->length_counter = 64;
        // Next step won't clock length AND length is enabled → pre-decrement
        if (ch->length_enable && (apu->frame_seq_step & 1) == 0)
            ch->length_counter = 63;
    }

    ch->freq_timer = pulse_freq_timer(ch->frequency);
    ch->current_volume = ch->initial_volume;
    ch->env_timer = ch->env_period;
    ch->sweep_shadow = ch->frequency;
    ch->sweep_timer = ch->sweep_period ? ch->sweep_period : 8;
    ch->sweep_enabled = (ch->sweep_period > 0) || (ch->sweep_shift > 0);
    if (ch->sweep_shift > 0)
        sweep_calc(apu);
    if (ch->initial_volume == 0 && !ch->env_add)
        ch->enabled = false;
}

static void trigger_ch2(APU* apu) {
    PulseChannel* ch = &apu->ch2;
    ch->enabled = true;

    if (ch->length_counter == 0) {
        ch->length_counter = 64;
        if (ch->length_enable && (apu->frame_seq_step & 1) == 0)
            ch->length_counter = 63;
    }

    ch->freq_timer = pulse_freq_timer(ch->frequency);
    ch->current_volume = ch->initial_volume;
    ch->env_timer = ch->env_period;
    if (ch->initial_volume == 0 && !ch->env_add)
        ch->enabled = false;
}

static void trigger_ch3(APU* apu) {
    WaveChannel* ch = &apu->ch3;
    ch->enabled = true;

    if (ch->length_counter == 0) {
        ch->length_counter = 256;
        if (ch->length_enable && (apu->frame_seq_step & 1) == 0)
            ch->length_counter = 255;
    }

    ch->freq_timer = wave_freq_timer(ch->frequency);
    ch->wave_pos = 0;
    if (!ch->dac_power)
        ch->enabled = false;
}

static void trigger_ch4(APU* apu) {
    NoiseChannel* ch = &apu->ch4;
    ch->enabled = true;

    if (ch->length_counter == 0) {
        ch->length_counter = 64;
        if (ch->length_enable && (apu->frame_seq_step & 1) == 0)
            ch->length_counter = 63;
    }

    ch->freq_timer = noise_freq_timer(ch->clock_shift, ch->divisor_code);
    ch->current_volume = ch->initial_volume;
    ch->env_timer = ch->env_period;
    ch->lfsr = 0x7FFF;
    if (ch->initial_volume == 0 && !ch->env_add)
        ch->enabled = false;
}

// ---------------------------------------------------------------------------
// Register Read
// ---------------------------------------------------------------------------

uint8_t apu_read(APU* apu, uint16_t addr) {
    // OR masks for unused bits (returns 1 for unused bits per hardware)
    static const uint8_t NR_READ_MASK[] = {
        0x80, 0x3F, 0x00, 0xFF, 0xBF,  // NR10-NR14
        0xFF, 0x3F, 0x00, 0xFF, 0xBF,  // NR20-NR24
        0x7F, 0xFF, 0x9F, 0xFF, 0xBF,  // NR30-NR34
        0xFF, 0xFF, 0x00, 0x00, 0xBF,  // NR40-NR44
        0x00, 0x00, 0x70               // NR50-NR52
    };

    switch (addr) {
        // --- CH1 ---
    case 0xFF10: return 0x80 | ((apu->ch1.sweep_period & 7) << 4)
        | (apu->ch1.sweep_negate ? 0x08 : 0)
        | (apu->ch1.sweep_shift & 7);
    case 0xFF11: return 0x3F | (apu->ch1.duty << 6);
    case 0xFF12: return (apu->ch1.initial_volume << 4)
        | (apu->ch1.env_add ? 0x08 : 0)
        | (apu->ch1.env_period & 7);
    case 0xFF13: return 0xFF; // write-only
    case 0xFF14: return 0xBF | (apu->ch1.length_enable ? 0x40 : 0);

        // --- CH2 ---
    case 0xFF15: return 0xFF;
    case 0xFF16: return 0x3F | (apu->ch2.duty << 6);
    case 0xFF17: return (apu->ch2.initial_volume << 4)
        | (apu->ch2.env_add ? 0x08 : 0)
        | (apu->ch2.env_period & 7);
    case 0xFF18: return 0xFF;
    case 0xFF19: return 0xBF | (apu->ch2.length_enable ? 0x40 : 0);

        // --- CH3 ---
    case 0xFF1A: return 0x7F | (apu->ch3.dac_power ? 0x80 : 0);
    case 0xFF1B: return 0xFF;
    case 0xFF1C: return 0x9F | ((apu->ch3.volume_code & 3) << 5);
    case 0xFF1D: return 0xFF;
    case 0xFF1E: return 0xBF | (apu->ch3.length_enable ? 0x40 : 0);

        // --- CH4 ---
    case 0xFF1F: return 0xFF;
    case 0xFF20: return 0xFF;
    case 0xFF21: return (apu->ch4.initial_volume << 4)
        | (apu->ch4.env_add ? 0x08 : 0)
        | (apu->ch4.env_period & 7);
    case 0xFF22: return (apu->ch4.clock_shift << 4)
        | (apu->ch4.width_mode ? 0x08 : 0)
        | (apu->ch4.divisor_code & 7);
    case 0xFF23: return 0xBF | (apu->ch4.length_enable ? 0x40 : 0);

        // --- Mixer ---
    case 0xFF24: return apu->mixer.nr50;
    case 0xFF25: return apu->mixer.nr51;
    case 0xFF26:
        return 0x70
            | (apu->powered ? 0x80 : 0)
            | (apu->ch4.enabled ? 0x08 : 0)
            | (apu->ch3.enabled ? 0x04 : 0)
            | (apu->ch2.enabled ? 0x02 : 0)
            | (apu->ch1.enabled ? 0x01 : 0);

        // --- Wave RAM ---
    default:
        if (addr >= 0xFF30 && addr <= 0xFF3F)
            return apu->ch3.wave_ram[addr - 0xFF30];
        break;
    }
    return 0xFF;
}

// ---------------------------------------------------------------------------
// Register Write
// ---------------------------------------------------------------------------

void apu_write(APU* apu, uint16_t addr, uint8_t val) {
    // Ignore most writes when powered off (except NR52 and wave RAM)
    if (!apu->powered && addr != 0xFF26 && !(addr >= 0xFF30 && addr <= 0xFF3F))
        return;

    switch (addr) {
        // --- CH1 ---
    case 0xFF10:
        apu->ch1.sweep_period = (val >> 4) & 7;
        apu->ch1.sweep_negate = (val & 0x08) != 0;
        apu->ch1.sweep_shift = val & 7;
        break;
    case 0xFF11:
        apu->ch1.duty = (val >> 6) & 3;
        apu->ch1.length_load = val & 0x3F;
        apu->ch1.length_counter = 64 - apu->ch1.length_load;
        break;
    case 0xFF12:
        apu->ch1.initial_volume = (val >> 4) & 0xF;
        apu->ch1.env_add = (val & 0x08) != 0;
        apu->ch1.env_period = val & 7;
        if (apu->ch1.initial_volume == 0 && !apu->ch1.env_add)
            apu->ch1.enabled = false;
        break;
    case 0xFF13:
        apu->ch1.frequency = (apu->ch1.frequency & 0x700) | val;
        break;
    case 0xFF14:
    {
        apu->ch1.frequency = (apu->ch1.frequency & 0xFF) | ((val & 7) << 8);

        bool prev_len_enable = apu->ch1.length_enable;
        bool new_len_enable = (val & 0x40) != 0;
        apu->ch1.length_enable = new_len_enable;

        // Extra length clock: if next step DOESN'T clock length,
        // and length was just enabled (off->on), and counter is nonzero
        bool next_step_no_clock = (apu->frame_seq_step & 1) == 0; // even steps DON'T clock
        if (next_step_no_clock && !prev_len_enable && new_len_enable
            && apu->ch1.length_counter > 0)
        {
            apu->ch1.length_counter--;
            if (apu->ch1.length_counter == 0)
                apu->ch1.enabled = false;
        }

        if (val & 0x80) trigger_ch1(apu);
        break;
    }

        // --- CH2 ---
    case 0xFF15: break; // unused
    case 0xFF16:
        apu->ch2.duty = (val >> 6) & 3;
        apu->ch2.length_load = val & 0x3F;
        apu->ch2.length_counter = 64 - apu->ch2.length_load;
        break;
    case 0xFF17:
        apu->ch2.initial_volume = (val >> 4) & 0xF;
        apu->ch2.env_add = (val & 0x08) != 0;
        apu->ch2.env_period = val & 7;
        if (apu->ch2.initial_volume == 0 && !apu->ch2.env_add)
            apu->ch2.enabled = false;
        break;
    case 0xFF18:
        apu->ch2.frequency = (apu->ch2.frequency & 0x700) | val;
        break;
    case 0xFF19: {
        apu->ch2.frequency = (apu->ch2.frequency & 0xFF) | ((val & 7) << 8);

        bool prev_len_enable = apu->ch2.length_enable;
        bool new_len_enable = (val & 0x40) != 0;
        apu->ch2.length_enable = new_len_enable;

        bool next_step_no_clock = (apu->frame_seq_step & 1) == 0;
        if (next_step_no_clock && !prev_len_enable && new_len_enable
            && apu->ch2.length_counter > 0)
        {
            apu->ch2.length_counter--;
            if (apu->ch2.length_counter == 0)
                apu->ch2.enabled = false;
        }

        if (val & 0x80) trigger_ch2(apu);
        break;
    }

        // --- CH3 ---
    case 0xFF1A:
        apu->ch3.dac_power = (val & 0x80) != 0;
        if (!apu->ch3.dac_power) apu->ch3.enabled = false;
        break;
    case 0xFF1B:
        apu->ch3.length_load = val;
        apu->ch3.length_counter = 256 - val;
        break;
    case 0xFF1C:
        apu->ch3.volume_code = (val >> 5) & 3;
        break;
    case 0xFF1D:
        apu->ch3.frequency = (apu->ch3.frequency & 0x700) | val;
        break;
    case 0xFF1E: {
        apu->ch3.frequency = (apu->ch3.frequency & 0xFF) | ((val & 7) << 8);

        bool prev_len_enable = apu->ch3.length_enable;
        bool new_len_enable = (val & 0x40) != 0;
        apu->ch3.length_enable = new_len_enable;

        bool next_step_no_clock = (apu->frame_seq_step & 1) == 0;
        if (next_step_no_clock && !prev_len_enable && new_len_enable
            && apu->ch3.length_counter > 0)
        {
            apu->ch3.length_counter--;
            if (apu->ch3.length_counter == 0)
                apu->ch3.enabled = false;
        }

        if (val & 0x80) trigger_ch3(apu);
        break;
    }

        // --- CH4 ---
    case 0xFF1F: break; // unused
    case 0xFF20:
        apu->ch4.length_load = val & 0x3F;
        apu->ch4.length_counter = 64 - apu->ch4.length_load;
        break;
    case 0xFF21:
        apu->ch4.initial_volume = (val >> 4) & 0xF;
        apu->ch4.env_add = (val & 0x08) != 0;
        apu->ch4.env_period = val & 7;
        if (apu->ch4.initial_volume == 0 && !apu->ch4.env_add)
            apu->ch4.enabled = false;
        break;
    case 0xFF22:
        apu->ch4.clock_shift = (val >> 4) & 0xF;
        apu->ch4.width_mode = (val & 0x08) != 0;
        apu->ch4.divisor_code = val & 7;
        break;
    case 0xFF23: {
        bool prev_len_enable = apu->ch4.length_enable;
        bool new_len_enable = (val & 0x40) != 0;
        apu->ch4.length_enable = new_len_enable;

        bool next_step_no_clock = (apu->frame_seq_step & 1) == 0;
        if (next_step_no_clock && !prev_len_enable && new_len_enable
            && apu->ch4.length_counter > 0)
        {
            apu->ch4.length_counter--;
            if (apu->ch4.length_counter == 0)
                apu->ch4.enabled = false;
        }

        if (val & 0x80) trigger_ch4(apu);
        break;
    }

        // --- Mixer ---
    case 0xFF24: apu->mixer.nr50 = val; break;
    case 0xFF25: apu->mixer.nr51 = val; break;
    case 0xFF26:
        apu->powered = (val & 0x80) != 0;
        if (!apu->powered) {
            memset(&apu->ch1, 0, sizeof(PulseChannel));
            memset(&apu->ch2, 0, sizeof(PulseChannel));

            // Save wave RAM before clearing, restore after
            uint8_t saved_wave_ram[16];
            memcpy(saved_wave_ram, apu->ch3.wave_ram, 16);
            memset(&apu->ch3, 0, sizeof(WaveChannel));
            memcpy(apu->ch3.wave_ram, saved_wave_ram, 16);

            memset(&apu->ch4, 0, sizeof(NoiseChannel));
            apu->mixer.nr50 = 0;
            apu->mixer.nr51 = 0;
            apu->mixer.nr52 = 0;
        }
        break;

        // --- Wave RAM ---
    default:
        if (addr >= 0xFF30 && addr <= 0xFF3F)
            apu->ch3.wave_ram[addr - 0xFF30] = val;
        break;
    }
}

// ---------------------------------------------------------------------------
// Sample buffer management
// ---------------------------------------------------------------------------

int apu_samples_available(APU* apu) {
    // Returns number of stereo PAIRS available
    return apu->sample_write_pos / 2;
}

void apu_consume_samples(APU* apu, int count) {
    // Shift remaining samples to the front
    int consumed = count * 2;
    if (consumed >= apu->sample_write_pos) {
        apu->sample_write_pos = 0;
        return;
    }
    int remaining = apu->sample_write_pos - consumed;
    memmove(apu->sample_buffer,
        apu->sample_buffer + consumed,
        remaining * sizeof(float));
    apu->sample_write_pos = remaining;
}
