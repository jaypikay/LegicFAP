// Reader frame waveform. Pure, host-testable.
//
//  bit 0: [pause 20us][carrier 40us]           = 60us
//  bit 1: [pause 20us][carrier 80us]           = 100us
//  end:   [pause 20us]
//
// Ticks are fc/64 = 212 kHz (4.72us), matching the ST25R3916 stx_212 stream:
// pause 4 ticks (18.9us), bit 0 13 ticks (61.4us), bit 1 21 ticks (99.1us),
// the same as the Proxmark sim. Coarse ticks keep the FIFO write short, which
// has to fit in the 220us gap after a card reply.
#pragma once

#include <stddef.h>
#include <stdint.h>

#define LEGIC_PAUSE_US 20
#define LEGIC_BIT0_US  60
#define LEGIC_BIT1_US  100

// Frame duration in us, including the end pause.
uint32_t legic_tx_us(uint32_t bits, uint8_t len);

// Converts a time offset to the tick containing it, rounded to nearest.
uint32_t legic_us_to_tick(uint32_t us);

// Encodes raw bits (LSB first) as 1 = pause, 0 = carrier, LSB first per byte.
// Returns tick count, or 0 if out is too small.
size_t legic_wave(uint32_t bits, uint8_t len, uint8_t* out, size_t out_size);

#define LEGIC_BIN_US      5 // edge-count bin width for legic_bin_slots
#define LEGIC_BIN_LEAD_US 25 // bins start this long before the nominal reply start
#define LEGIC_BIN_TAIL_US 20 // and end this long after the nominal reply end

// Bins to capture for a reply of `slots`.
#define LEGIC_BINS(slots) ((LEGIC_BIN_LEAD_US + (slots) * 100 + LEGIC_BIN_TAIL_US) / LEGIC_BIN_US)

/*
 * Decodes a tag reply from demodulator edge counts in LEGIC_BIN_US bins,
 * given as running totals: cum[i] = edges in bins [0, i), cum[0] = 0, n_bins + 1
 * entries. Bin 0 starts LEGIC_BIN_LEAD_US before the nominal first slot.
 *
 * The reply's real timing differs from nominal (Proxmark sim: ~10us early and
 * 99.1us slots), so the slot grid is recovered from the signal: each candidate
 * period and phase is scored by how close its slots are to the two real levels
 * (silence and a settled '1'), and the best one decodes. The demodulator ramps
 * up after the subcarrier starts, so the start of each slot is skipped.
 * Runs in the gap before the next reader frame: keep it fast. The phase is
 * stable within a session, so *phase searches the whole range when it is
 * LEGIC_PHASE_NONE and only its neighbours otherwise, and gets the result.
 *
 * Returns one bit per slot, LSB = slot 0. slot_edges (optional) gets the
 * per-slot edge sums of the chosen grid, for diagnostics.
 */
#define LEGIC_PHASE_NONE INT8_MIN

uint64_t legic_bin_slots(
    const uint16_t* cum,
    size_t n_bins,
    uint8_t slots,
    int8_t* phase,
    uint16_t* slot_edges);
