#include "test_wave.h"
#include "legic_wave.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define TICK_US       4.71976f
#define WIDTH_TOL_US  4.8f // one tick
#define WAVE_BUF      512

extern int fails;

#define CHECK(c)                                                  \
    do {                                                          \
        if(!(c)) {                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);    \
            fails++;                                              \
        }                                                         \
    } while(0)

static int tick_at(const uint8_t* w, size_t t) {
    return w[t / 8] >> (t % 8) & 1;
}

typedef struct {
    float start_us;
    float width_us;
} Pulse;

// Splits a waveform into pause pulses.
static size_t pulses(const uint8_t* w, size_t ticks, Pulse* out, size_t max) {
    size_t n = 0;
    size_t t = 0;

    while(t < ticks && n < max) {
        if(!tick_at(w, t)) {
            t++;
            continue;
        }

        size_t s = t;
        while(t < ticks && tick_at(w, t)) {
            t++;
        }

        out[n].start_us = s * TICK_US;
        out[n].width_us = (t - s) * TICK_US;
        n++;
    }

    return n;
}

static float absf(float v) {
    return v < 0 ? -v : v;
}

// IV 0x01, 7 bits: 1 0 0 0 0 0 0 -> 100 + 6*60 + 20 = 480us, 8 pauses.
static void test_iv(void) {
    uint8_t w[WAVE_BUF];
    Pulse p[32];

    CHECK(legic_tx_us(0x01, 7) == 480);

    size_t ticks = legic_wave(0x01, 7, w, sizeof(w));
    size_t n = pulses(w, ticks, p, 32);

    CHECK(n == 8);
    CHECK(absf(ticks * TICK_US - 480) < WIDTH_TOL_US);

    for(size_t i = 0; i < n; i++) {
        CHECK(absf(p[i].width_us - LEGIC_PAUSE_US) < WIDTH_TOL_US);
    }

    CHECK(absf(p[1].start_us - 100) < WIDTH_TOL_US);
    CHECK(absf(p[2].start_us - 160) < WIDTH_TOL_US);
    CHECK(absf(p[7].start_us - 460) < WIDTH_TOL_US);
}

// Longest frame (MIM1024 write, 23 bits all 1): no drift at the end.
static void test_long(void) {
    uint8_t w[WAVE_BUF];
    Pulse p[32];
    uint32_t bits = 0x7FFFFF;

    size_t ticks = legic_wave(bits, 23, w, sizeof(w));
    size_t n = pulses(w, ticks, p, 32);

    CHECK(n == 24);
    CHECK(absf(p[23].start_us - 2300) < WIDTH_TOL_US);
    CHECK(legic_wave(bits, 23, w, 4) == 0);
}

// Synthetic demodulator: edges per 5us bin for a reply with the given real
// timing. A '1' ramps up over ramp_us, then gives full_rate edges per bin.
static size_t synth(
    uint8_t* bins,
    size_t max,
    uint64_t raw,
    uint8_t slots,
    float period_us,
    float offset_us,
    float ramp_us,
    uint8_t noise) {
    size_t n = LEGIC_BINS(slots);
    const float full_rate = 4.2f; // ~0.85 edges/us measured

    n = n > max ? max : n;

    for(size_t i = 0; i < n; i++) {
        float t = i * LEGIC_BIN_US - LEGIC_BIN_LEAD_US - offset_us + LEGIC_BIN_US / 2.0f;
        int k = t < 0 ? -1 : (int)(t / period_us);
        float in_slot = t - k * period_us;
        float v = 0;

        if(k >= 0 && k < slots && (raw >> k & 1)) {
            bool prev_one = k > 0 && (raw >> (k - 1) & 1);
            v = prev_one || in_slot > ramp_us ? full_rate : full_rate * in_slot / ramp_us;
        }

        bins[i] = (uint8_t)(v + 0.5f) + (uint8_t)((i * 7) % (noise + 1));
    }

    return n;
}

// Running totals as the driver records them, then decode.
static uint64_t decode(const uint8_t* bins, size_t n, uint8_t slots) {
    uint16_t cum[512];

    cum[0] = 0;

    for(size_t i = 0; i < n; i++) {
        cum[i + 1] = cum[i] + bins[i];
    }

    int8_t phase = LEGIC_PHASE_NONE;

    return legic_bin_slots(cum, n, slots, &phase, NULL);
}

// The phase found on one reply narrows the search on the next.
static void test_phase_hint(void) {
    uint8_t bins[400];
    uint16_t cum[512];
    int8_t phase = LEGIC_PHASE_NONE;

    for(int r = 0; r < 2; r++) {
        size_t n = synth(bins, sizeof(bins), 0x5DF, 12, 99.1f, -10.0f, 50, 1);
        cum[0] = 0;

        for(size_t i = 0; i < n; i++) {
            cum[i + 1] = cum[i] + bins[i];
        }

        CHECK(legic_bin_slots(cum, n, 12, &phase, NULL) == 0x5DF);
        CHECK(phase != LEGIC_PHASE_NONE);
    }

    // Silence leaves the phase as it was.
    int8_t before = phase;
    memset(cum, 0, sizeof(cum));
    CHECK(legic_bin_slots(cum, LEGIC_BINS(12), 12, &phase, NULL) == 0);
    CHECK(phase == before);
}

// Every 6-bit and a spread of 12-bit replies decode under sim and card timing.
static void test_bin_slots(void) {
    static const float periods[] = {99.1f, 100.0f};
    static const float offsets[] = {-20.0f, -12.0f, 0.0f, 8.0f, 18.0f};
    uint8_t bins[400];

    for(size_t p = 0; p < 2; p++) {
        for(size_t o = 0; o < 5; o++) {
            for(uint32_t raw = 1; raw < 64; raw++) {
                size_t n = synth(bins, sizeof(bins), raw, 6, periods[p], offsets[o], 40, 0);
                CHECK(decode(bins, n, 6) == raw);
            }

            for(uint32_t raw = 1; raw < 4096; raw += 37) {
                size_t n = synth(bins, sizeof(bins), raw, 12, periods[p], offsets[o], 40, 1);
                CHECK(decode(bins, n, 12) == raw);
            }
        }
    }

    // Hardware-like: 50us ramp, reply up to 20us off nominal. A fixed window
    // lands on the ramp or in the next slot here.
    static const float far[] = {-20.0f, 20.0f};

    for(size_t p = 0; p < 2; p++) {
        for(size_t o = 0; o < 2; o++) {
            for(uint32_t raw = 1; raw < 4096; raw += 37) {
                size_t n = synth(bins, sizeof(bins), raw, 12, periods[p], far[o], 50, 1);
                CHECK(decode(bins, n, 12) == raw);
            }
        }
    }

    // Real card capture shape: first '1' after silence at 24 of 55 edges.
    // Hardware Dump failed here with a half-level threshold.
    {
        uint16_t cum[512];
        int8_t phase = 0;
        static const uint8_t slot_edges[12] = {24, 0, 53, 0, 0, 49, 54, 53, 0, 0, 0, 55};
        size_t n = LEGIC_BINS(12);
        memset(bins, 0, sizeof(bins));

        // Spread each slot's edges over the bins of its window at phase 0.
        for(uint8_t k = 0; k < 12; k++) {
            size_t from = (LEGIC_BIN_LEAD_US + k * 99 + 55) / LEGIC_BIN_US;
            for(uint8_t e = 0; e < slot_edges[k]; e++) {
                bins[from + e % 8]++;
            }
        }

        cum[0] = 0;
        for(size_t i = 0; i < n; i++) {
            cum[i + 1] = cum[i] + bins[i];
        }

        CHECK(legic_bin_slots(cum, n, 12, &phase, NULL) == 0x8E5);
    }

    // Silence and pure noise decode as 0.
    memset(bins, 0, sizeof(bins));
    CHECK(decode(bins, LEGIC_BINS(12), 12) == 0);

    size_t n = synth(bins, sizeof(bins), 0, 12, 100.0f, 0.0f, 40, 1);
    CHECK(decode(bins, n, 12) == 0);
}

void test_wave(void) {
    test_bin_slots();
    test_phase_hint();
    test_iv();
    test_long();
}
