// LEGIC Prime keystream. Derived from Proxmark3 common/legic_prng.c (GPLv3).
#pragma once

#include <stdint.h>

typedef struct {
    uint8_t a;
    uint8_t b;
} LegicPrng;

// iv == 0 yields an all-zero keystream (used while sending the IV).
void lprng_init(LegicPrng* p, uint8_t iv);

void lprng_forward(LegicPrng* p, uint32_t count);

uint8_t lprng_bit(const LegicPrng* p);
