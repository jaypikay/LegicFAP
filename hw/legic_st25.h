// LegicHw driver on the Flipper ST25R3916. EXPERIMENTAL, not yet run on hardware.
//
//  core (frame level) -> this driver -> ST25R3916
//    tx: waveform from legic_wave -> FIFO -> stream mode 848 kHz, OOK
//    rx: 212 kHz subcarrier stream -> FIFO, 1 bit per 4 subcarrier periods
#pragma once

#include "../core/legic_hw.h"

typedef struct LegicSt25 LegicSt25;

#define ST25_DBG_BYTES 16

// What the last rx() saw. For Diag.
typedef struct {
    int32_t rxs_us; // start-of-receive time relative to the slot start, INT32_MIN if none
    uint32_t irq; // chip interrupt flags seen during the rx window
    uint16_t fifo_bits;
    uint8_t fifo[ST25_DBG_BYTES];
} St25Dbg;

// Receiver variants under test.
typedef enum {
    St25RxBase, // MRT 250us, 4 subcarrier periods per fifo bit
    St25RxMrtDefault, // chip default mask-receive timer, as Momentum's poller uses
    St25RxScp8, // 8 subcarrier periods per fifo bit
    St25RxNoSquelch, // AGC and squelch off
    St25RxCfgNum,
} St25RxCfg;

LegicSt25* st25_alloc(void);

void st25_free(LegicSt25* dev);

// Valid until st25_free().
const LegicHw* st25_hw(LegicSt25* dev);

const St25Dbg* st25_dbg(const LegicSt25* dev);

// Applied at next field on.
void st25_set_cfg(LegicSt25* dev, St25RxCfg cfg);
