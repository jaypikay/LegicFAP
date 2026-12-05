#include "legic_wave.h"

#include <stdbool.h>

#include <string.h>

#define FC_KHZ        13560
#define TICK_FC       64
#define US_PER_MS     1000

#define SLOT_US        100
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

// Slot period in 0.1us: midway between the Proxmark sim (99.1us) and nominal
// (100us). Over 12 slots they differ by less than one bin, and an ACK has a
// single '1', so one period is enough and keeps the search fast.
#define PERIOD_X10      996

#define PHASE_MAX_US    20 // search range around the nominal reply start
#define WIN_SKIP_US     50 // demodulator ramp-up at the start of a slot (hardware: ~50us)
#define WIN_TAIL_US     5  // end of the slot, avoid the next one
#define MIN_ONE_EDGES   12 // weakest '1' over a slot window; below = silence
#define X10_PER_BIN     (LEGIC_BIN_US * 10)
// A grid is clean if every slot is below level/4 or above 3*level/4.
#define CLEAN_DIV       4
// A slot is '1' from level/ONE_DIV up.
#define ONE_DIV         4

// The lead and tail keep every window inside the capture, so grid() needs no
// clipping. The last window ends WIN_TAIL_US before its slot does.
_Static_assert(LEGIC_BIN_LEAD_US >= PHASE_MAX_US, "lead too short for phase search");
_Static_assert(LEGIC_BIN_TAIL_US >= PHASE_MAX_US - WIN_TAIL_US, "tail too short");

// Per-slot edge sums of the grid at phase_us. Returns its misfit: each slot's
// distance to the nearer of the two real levels, 0 (silence) and one_level (a
// settled '1'). A grid that cuts a slot in half scores badly even if the reply
// is all ones.
__attribute__((optimize("O2"))) static uint32_t grid(
    const uint16_t* cum,
    uint8_t slots,
    int32_t phase_us,
    uint16_t one_level,
    uint16_t* edges) {
    uint32_t start = (uint32_t)((LEGIC_BIN_LEAD_US + phase_us) * 10);
    uint32_t misfit = 0;

    for(uint8_t k = 0; k < slots; k++, start += PERIOD_X10) {
        uint32_t a = (start + WIN_SKIP_US * 10) / X10_PER_BIN;
        uint32_t b = (start + PERIOD_X10 - WIN_TAIL_US * 10) / X10_PER_BIN;
        uint16_t e = cum[b] - cum[a];
        uint16_t up = e > one_level ? 0 : one_level - e;

        misfit += e < up ? e : up;
        edges[k] = e;
    }

    return misfit;
}

// The settled '1' level: the strongest slot-sized window anywhere.
static uint16_t one_level(const uint16_t* cum, size_t n_bins) {
    size_t w = (SLOT_US - WIN_SKIP_US - WIN_TAIL_US) / LEGIC_BIN_US;
    uint16_t max = 0;

    for(size_t i = 0; i + w <= n_bins; i++) {
        uint16_t v = cum[i + w] - cum[i];
        max = v > max ? v : max;
    }

    return max;
}

static bool clean(const uint16_t* edges, uint8_t slots, uint16_t level) {
    for(uint8_t k = 0; k < slots; k++) {
        uint16_t e = edges[k];

        if(e > level / CLEAN_DIV && e < level - level / CLEAN_DIV) {
            return false;
        }
    }

    return true;
}

// Tries phases from `center` outward, one bin apart, up to `range` away and
// within the search limit. Ties keep the phase closest to center.
static int32_t search(
    const uint16_t* cum,
    uint8_t slots,
    int32_t center,
    int32_t range,
    uint16_t level,
    uint16_t* edges) {
    int32_t best = center;
    uint32_t best_misfit = UINT32_MAX;

    for(int32_t step = 0; step <= range; step += LEGIC_BIN_US) {
        for(int32_t sign = 1; sign >= (step ? -1 : 1); sign -= 2) {
            int32_t ph = center + sign * step;

            if(ph < -PHASE_MAX_US || ph > PHASE_MAX_US) {
                continue;
            }

            uint32_t m = grid(cum, slots, ph, level, edges);

            if(m < best_misfit) {
                best_misfit = m;
                best = ph;
            }
        }
    }

    return best;
}

// Runs inside the 220us gap before the next reader frame: optimize for speed
// even though the app is built for size.
__attribute__((optimize("O2"))) uint64_t legic_bin_slots(
    const uint16_t* cum,
    size_t n_bins,
    uint8_t slots,
    int8_t* phase,
    uint16_t* slot_edges) {
    uint16_t edges[MAX_SLOTS] = {0};
    uint16_t level = 0;
    int32_t best = *phase;

    slots = slots > MAX_SLOTS ? MAX_SLOTS : slots;

    // Known phase: its own strongest slot is the '1' level. The full-capture
    // scan costs ~80us on 12 slots (measured) and only the first reply needs it.
    if(best != LEGIC_PHASE_NONE) {
        grid(cum, slots, best, UINT16_MAX, edges);

        for(uint8_t k = 0; k < slots; k++) {
            level = edges[k] > level ? edges[k] : level;
        }

        if(level >= MIN_ONE_EDGES && !clean(edges, slots, level)) {
            best = search(cum, slots, best, LEGIC_BIN_US, level, edges);
            grid(cum, slots, best, level, edges);
        }
    } else {
        level = one_level(cum, n_bins);

        if(level >= MIN_ONE_EDGES) {
            best = search(cum, slots, 0, PHASE_MAX_US, level, edges);
            grid(cum, slots, best, level, edges);
        }
    }

    uint64_t raw = 0;

    // Silence keeps the phase as it was: it says nothing about the timing.
    if(level >= MIN_ONE_EDGES) {
        *phase = (int8_t)best;

        // '0' slots read ~0-3 edges, a settled '1' 38-55, but the first '1' after
        // silence only ~24 (ramp-up): split at a quarter, not half, of the level.
        for(uint8_t k = 0; k < slots; k++) {
            raw |= (uint64_t)(ONE_DIV * edges[k] >= level) << k;
        }
    }

    if(slot_edges) {
        memcpy(slot_edges, edges, slots * sizeof(edges[0]));
    }

    return raw;
}
