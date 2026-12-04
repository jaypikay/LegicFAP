// LegicHw driver on the Flipper ST25R3916. EXPERIMENTAL, not yet run on hardware.
//
//  core (frame level) -> this driver -> ST25R3916
//    tx: waveform from legic_wave -> FIFO -> stream mode 848 kHz, OOK
//    rx: 212 kHz subcarrier stream -> FIFO, 1 bit per 4 subcarrier periods
#pragma once

#include "../core/legic_hw.h"

typedef struct LegicSt25 LegicSt25;

#define ST25_DBG_BURSTS 4
#define ST25_DBG_BYTES  3

// A burst is one continuous reception: the chip ends it after ~47us of silence.
typedef struct {
    int32_t t_us; // start-of-receive relative to the slot start
    uint16_t bits; // FIFO bits, 9.4us each
    uint8_t data[ST25_DBG_BYTES];
} St25Burst;

// What the last rx() saw. For Diag.
typedef struct {
    uint32_t irq; // chip interrupt flags seen during the rx window
    St25Burst bursts[ST25_DBG_BURSTS];
    uint8_t n_bursts;
} St25Dbg;

LegicSt25* st25_alloc(void);

void st25_free(LegicSt25* dev);

// Valid until st25_free().
const LegicHw* st25_hw(LegicSt25* dev);

const St25Dbg* st25_dbg(const LegicSt25* dev);

