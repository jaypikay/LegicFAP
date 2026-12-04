// LegicHw driver on the Flipper ST25R3916. EXPERIMENTAL, not yet run on hardware.
//
//  protocol (core/) -> LegicHw -> this driver -> ST25R3916 transparent mode
//                                                MOSI -> TX modulation
//                                                IRQ  <- RX demod output
#pragma once

#include "../core/legic_hw.h"

typedef struct LegicSt25 LegicSt25;

LegicSt25* st25_alloc(void);

void st25_free(LegicSt25* dev);

// Valid until st25_free().
const LegicHw* st25_hw(LegicSt25* dev);
