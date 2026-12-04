#include "legic_crc.h"

#define CRC4_POLY     0x0C
#define CRC4_INIT     0x05
#define CRC4_BYTE_BITS 8

#define MCC_POLY      0x63
#define MCC_INIT_REFL 0xAA
#define MCC_TOP_BIT   0x80

static uint8_t reflect8(uint8_t v) {
    uint8_t r = 0;

    for(uint8_t i = 0; i < 8; i++) {
        r = (r << 1) | (v >> i & 1);
    }

    return r;
}

uint8_t legic_crc4(uint16_t cmd, uint8_t cmd_bits, uint8_t value) {
    uint32_t data = ((uint32_t)value << cmd_bits) | cmd;
    uint8_t state = CRC4_INIT;

    // LSB first, reflected algorithm
    for(uint8_t i = 0; i < cmd_bits + CRC4_BYTE_BITS; i++) {
        uint8_t feedback = (state ^ data) & 1;
        state >>= 1;
        data >>= 1;

        if(feedback) {
            state ^= CRC4_POLY;
        }
    }

    return state & 0x0F;
}

uint8_t legic_mcc(const uint8_t uid[4]) {
    uint8_t state = MCC_INIT_REFL;

    for(uint8_t i = 0; i < 4; i++) {
        state ^= reflect8(uid[i]);

        for(uint8_t bit = 0; bit < 8; bit++) {
            uint8_t top = state & MCC_TOP_BIT;
            state <<= 1;

            if(top) {
                state ^= MCC_POLY;
            }
        }
    }

    return state;
}
