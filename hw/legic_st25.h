// LegicHw driver on the Flipper ST25R3916. EXPERIMENTAL.
//
//  core (frame level) -> this driver -> ST25R3916
//    tx: waveform from legic_wave -> FIFO -> stream mode 848 kHz, OOK
//    rx: transparent mode, the MCU samples the demodulator on MISO per 100us slot
//
// The chip's framed stream receiver (FIFO) splits a reply into bursts with
// dead time between them and loses slots, so rx is sampled directly.
#pragma once

#include "../core/legic_hw.h"

#define ST25_DBG_SLOTS 12

// Demodulator edges per slot in the last rx(), first ST25_DBG_SLOTS slots.
typedef struct {
    uint16_t edges[ST25_DBG_SLOTS];
    int32_t tx_late_us; // worst delay of a transmit command behind its start time
} St25Dbg;

typedef struct LegicSt25 LegicSt25;

LegicSt25* st25_alloc(void);

void st25_free(LegicSt25* dev);

// Valid until st25_free().
const LegicHw* st25_hw(LegicSt25* dev);

const St25Dbg* st25_dbg(const LegicSt25* dev);
