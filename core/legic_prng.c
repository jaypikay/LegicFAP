#include "legic_prng.h"

#define LFSR_A_MASK  0x7F
#define LFSR_A_TOP   6
#define LFSR_B_TOP   7
#define MUX_IDX_MAX  7
#define MUX_A_BIT2   4
#define MUX_A_BIT3   2
#define MUX_A_BIT5   1

void lprng_init(LegicPrng* p, uint8_t iv) {
    p->a = iv;
    p->b = 0;

    if(iv == 0) {
        return;
    }

    p->b = (iv << 1) | 1;
}

void lprng_forward(LegicPrng* p, uint32_t count) {
    while(count--) {
        p->a = (p->a >> 1 | (p->a ^ p->a >> LFSR_A_TOP) << LFSR_A_TOP) & LFSR_A_MASK;
        p->b = p->b >> 1 |
               (p->b ^ p->b >> 2 ^ p->b >> 3 ^ p->b >> LFSR_B_TOP) << LFSR_B_TOP;
    }
}

// Register A selects which bit of register B is the output.
uint8_t lprng_bit(const LegicPrng* p) {
    uint8_t idx = MUX_IDX_MAX -
                  ((p->a & MUX_A_BIT2) | (p->a >> 2 & MUX_A_BIT3) | (p->a >> 4 & MUX_A_BIT5));

    return p->b >> idx & 1;
}
