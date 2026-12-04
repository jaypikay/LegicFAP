#include "test_wave.h"
#include "legic_wave.h"

#include <stdio.h>

#define TICK_US       1.17994f
#define WIDTH_TOL_US  1.2f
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
    CHECK(legic_wave(bits, 23, w, 8) == 0);
}

// Real capture, Proxmark sim answering IV 01 with type 1D, on-air bits 1 0 0 1 1 0.
// The chip ended its first burst after 47us of silence, so slots 3-4 arrive later.
static void test_bursts(void) {
    static const uint8_t b1[] = {0xFF, 0x07}; // hardware Diag: r23 b16 FF 07
    static const uint8_t b2[] = {0xFF, 0xFF, 0x0F}; // modelled: 20 ones from slot 3

    uint64_t raw = legic_burst_slots(b1, 16, 23 - 20, 6);
    CHECK(raw == 0x01);

    raw |= legic_burst_slots(b2, 20, 303 - 20, 6);
    CHECK(raw == 0x19);

    // A burst before the slot window or past the last slot is ignored.
    CHECK(legic_burst_slots(b1, 16, -500, 6) == 0);
    CHECK(legic_burst_slots(b1, 16, 600, 6) == 0);
}

void test_wave(void) {
    test_bursts();
    test_iv();
    test_long();
}
