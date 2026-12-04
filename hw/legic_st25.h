// LegicHw driver on the Flipper ST25R3916. EXPERIMENTAL, not yet run on hardware.
//
//  protocol (core/) -> LegicHw -> this driver -> ST25R3916 transparent mode
//                                                MOSI -> TX modulation
//                                                SCLK -> RX enable
//                                                MISO, IRQ <- RX demod
#pragma once

#include "../core/legic_hw.h"

typedef struct LegicSt25 LegicSt25;

LegicSt25* st25_alloc(void);

void st25_free(LegicSt25* dev);

// Valid until st25_free().
const LegicHw* st25_hw(LegicSt25* dev);

#define ST25_EDGE_LOG 8

typedef enum {
    St25PauseLow,
    St25PauseHigh,
} St25Pause;

typedef enum {
    St25RxMiso,
    St25RxIrq,
    St25RxPinNum,
} St25RxPin;

void st25_set_pause(LegicSt25* dev, St25Pause level);

// Pin used to decide rx bits. Both are always logged.
void st25_set_rx(LegicSt25* dev, St25RxPin pin);

// Edge counts of the first ST25_EDGE_LOG rx slots since the last field on.
const uint16_t* st25_edges(const LegicSt25* dev, St25RxPin pin);
