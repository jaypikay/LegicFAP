#include "legic_wave.h"

#include <string.h>

#define FC_KHZ        13560
#define TICK_FC       16
#define US_PER_MS     1000

// Measured: one FIFO bit per 9.44us (2 subcarrier periods), 75us per byte.
#define RX_BIT_US_X100 944
#define SLOT_US        100
#define SLOT_MIN_ONES  6 // of ~10.6 fifo bits per slot
#define MAX_SLOTS      64

uint32_t legic_tx_us(uint32_t bits, uint8_t len) {
    uint32_t us = LEGIC_PAUSE_US;

    for(uint8_t i = 0; i < len; i++) {
        us += (bits >> i & 1) ? LEGIC_BIT1_US : LEGIC_BIT0_US;
    }

    return us;
}

// tick = us * fc / 16, rounded. Exact positions avoid drift over long frames.
uint32_t legic_us_to_tick(uint32_t us) {
    uint32_t den = TICK_FC * US_PER_MS;

    return (us * FC_KHZ + den / 2) / den;
}

static void set_pause(uint8_t* out, uint32_t from_us) {
    uint32_t a = legic_us_to_tick(from_us);
    uint32_t b = legic_us_to_tick(from_us + LEGIC_PAUSE_US);

    for(uint32_t t = a; t < b; t++) {
        out[t / 8] |= 1 << (t % 8);
    }
}

size_t legic_wave(uint32_t bits, uint8_t len, uint8_t* out, size_t out_size) {
    size_t ticks = legic_us_to_tick(legic_tx_us(bits, len));

    if((ticks + 7) / 8 > out_size) {
        return 0;
    }

    memset(out, 0, (ticks + 7) / 8);

    uint32_t t_us = 0;

    for(uint8_t i = 0; i < len; i++) {
        set_pause(out, t_us);
        t_us += (bits >> i & 1) ? LEGIC_BIT1_US : LEGIC_BIT0_US;
    }

    set_pause(out, t_us);

    return ticks;
}

uint64_t legic_burst_slots(const uint8_t* fifo, size_t bits, int32_t first_bit_us, uint8_t slots) {
    uint8_t ones[MAX_SLOTS] = {0};
    uint64_t raw = 0;

    for(size_t j = 0; j < bits; j++) {
        int32_t t = first_bit_us + (int32_t)(j * RX_BIT_US_X100 / 100);

        if(t < 0 || t / SLOT_US >= slots || !(fifo[j / 8] >> (j % 8) & 1)) {
            continue;
        }

        ones[t / SLOT_US]++;
    }

    for(uint8_t k = 0; k < slots && k < MAX_SLOTS; k++) {
        raw |= (uint64_t)(ones[k] >= SLOT_MIN_ONES) << k;
    }

    return raw;
}
