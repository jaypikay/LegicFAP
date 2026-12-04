// Reader frame waveform. Pure, host-testable.
//
//  bit 0: [pause 20us][carrier 40us]           = 60us
//  bit 1: [pause 20us][carrier 80us]           = 100us
//  end:   [pause 20us]
//
// Ticks are fc/16 = 847.5 kHz (1.18us), matching the ST25R3916 stx_848 stream.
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
