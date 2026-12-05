#include "legic_rf.h"
#include "legic_crc.h"
#include "legic_wave.h"
#include <stdbool.h>
#include <stddef.h>

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

#define RWD_WAIT_US     220 // tag frame end -> reader frame start
// The sim advances its keystream once per 99us window while waiting, so the gap
// after a card reply must land in one window. Driver latency eats into it: trim.
#ifndef RWD_TRIM_US
#define RWD_TRIM_US     0
#endif
#define TAG_WAIT_US     330 // reader frame end -> tag frame start
#define TAG_BIT_US      100
#define POWER_UP_US     5000
#define ACK_SLOTS       60

#define IV_BITS         7
#define TYPE_BITS       6
#define ACK_BITS        6
#define RX_BITS         12
#define DATA_BITS       8

#define CMD_READ        1
#define CMD_WRITE       0

#define TYPE_MIM22      0x0D
#define TYPE_MIM256     0x1D
#define TYPE_MIM1024    0x3D
#define ACK_MIM22       0x19 // READ(0x18) | 1
#define ACK_MIM256      0x39 // READ(0x38) | 1

// Bits go out LSB first, XORed with the keystream.
static void tx_frame(LegicRf* rf, uint32_t frame, uint8_t len) {
    uint32_t raw = 0;

    for(uint8_t i = 0; i < len; i++) {
        raw |= (((frame >> i) & 1) ^ lprng_bit(&rf->prng)) << i;
        lprng_forward(&rf->prng, 1);
    }

    uint32_t gap = rf->after_tag ? RWD_WAIT_US - RWD_TRIM_US : RWD_WAIT_US;
    uint32_t start = rf->last_end + gap;
    // The driver may start late: time the reply from the real end of the frame.
    rf->last_end = rf->hw->tx(rf->hw->ctx, raw, len, start);
    rf->after_tag = false;
}

// Returns the decoded frame. *raw gets the undecoded bits: 0 means silence.
static uint32_t rx_frame(LegicRf* rf, uint8_t len, uint32_t* raw) {
    uint32_t start = rf->last_end + TAG_WAIT_US;
    uint32_t frame = 0;

    *raw = (uint32_t)rf->hw->rx(rf->hw->ctx, len, start);
    rf->raw_last = *raw;
    rf->after_tag = true;
    rf->last_end = start + len * TAG_BIT_US;

    for(uint8_t i = 0; i < len; i++) {
        frame |= ((*raw >> i & 1) ^ lprng_bit(&rf->prng)) << i;
        lprng_forward(&rf->prng, 1);
    }

    return frame;
}

// Unencrypted '1' within ACK_SLOTS slots. The keystream runs per slot up to it.
static bool rx_ack(LegicRf* rf) {
    uint32_t start = rf->last_end + TAG_WAIT_US;
    uint64_t raw = rf->hw->rx(rf->hw->ctx, ACK_SLOTS, start);

    for(uint8_t i = 0; i < ACK_SLOTS; i++) {
        lprng_forward(&rf->prng, 1);

        if(raw >> i & 1) {
            rf->last_end = start + (i + 1) * TAG_BIT_US;
            rf->after_tag = true;
            return true;
        }
    }

    rf->last_end = start + ACK_SLOTS * TAG_BIT_US;
    rf->after_tag = true;

    return false;
}

typedef struct {
    uint8_t type;
    uint8_t cmd_bits;
    uint8_t addr_bits;
    uint16_t size;
} CardGeometry;

static const CardGeometry geometries[] = {
    {TYPE_MIM22, 6, 5, 22},
    {TYPE_MIM256, 9, 8, 256},
    {TYPE_MIM1024, 11, 10, 1024},
};

static LegicStatus fill_card(LegicCard* card, uint8_t type) {
    card->type = type;

    for(size_t i = 0; i < sizeof(geometries) / sizeof(geometries[0]); i++) {
        if(geometries[i].type != type) {
            continue;
        }

        card->cmd_bits = geometries[i].cmd_bits;
        card->addr_bits = geometries[i].addr_bits;
        card->size = geometries[i].size;

        return LegicOk;
    }

    return LegicErrType;
}

void legic_rf_init(LegicRf* rf, const LegicHw* hw) {
    rf->hw = hw;
    rf->last_end = 0;
    rf->after_tag = false;
    rf->raw_type = 0;
}

/*
 *  reader: IV(7, plain) ------------> ACK(6, keyed)
 *  card:                  TYPE(6) ---^
 */
LegicStatus legic_connect(LegicRf* rf, uint8_t iv, LegicCard* card) {
    const LegicHw* hw = rf->hw;

    hw->field(hw->ctx, LegicFieldOn);
    rf->last_end = hw->now_us(hw->ctx) + POWER_UP_US;
    hw->wait_until(hw->ctx, rf->last_end);

    lprng_init(&rf->prng, 0);
    tx_frame(rf, iv, IV_BITS);

    lprng_init(&rf->prng, iv);
    lprng_forward(&rf->prng, 2);
    uint32_t raw = 0;
    uint8_t type = rx_frame(rf, TYPE_BITS, &raw);
    rf->raw_type = raw;
    lprng_forward(&rf->prng, 3);

    // Silence decodes to the keystream. Invalid type + silence = no card.
    LegicStatus st = fill_card(card, type);
    if(st != LegicOk) {
        return raw == 0 ? LegicErrNoCard : st;
    }

    tx_frame(rf, type == TYPE_MIM22 ? ACK_MIM22 : ACK_MIM256, ACK_BITS);

    return LegicOk;
}

void legic_disconnect(LegicRf* rf) {
    rf->hw->field(rf->hw->ctx, LegicFieldOff);
}

LegicStatus legic_read(LegicRf* rf, const LegicCard* card, uint16_t idx, uint8_t* out) {
    if(idx >= card->size) {
        return LegicErrArg;
    }

    uint16_t cmd = (idx << 1) | CMD_READ;

    lprng_forward(&rf->prng, 2);
    tx_frame(rf, cmd, card->cmd_bits);
    lprng_forward(&rf->prng, 2);
    uint32_t raw = 0;
    uint32_t frame = rx_frame(rf, RX_BITS, &raw);
    (void)raw;

    uint8_t value = frame & 0xFF;
    uint8_t crc = frame >> DATA_BITS & 0x0F;

    if(legic_crc4(cmd, card->cmd_bits, value) != crc) {
        return LegicErrCrc;
    }

    lprng_forward(&rf->prng, 1);
    *out = value;

    return LegicOk;
}

LegicStatus legic_write(LegicRf* rf, const LegicCard* card, uint16_t idx, uint8_t value) {
    if(idx < LEGIC_WRITE_MIN_IDX || idx >= card->size) {
        return LegicErrArg;
    }

    uint8_t cmd_bits = card->addr_bits + 1;
    uint32_t cmd = idx << 1 | CMD_WRITE;
    uint32_t crc = legic_crc4(cmd, cmd_bits, value);

    cmd |= (uint32_t)value << cmd_bits;
    cmd |= crc << (cmd_bits + DATA_BITS);

    lprng_forward(&rf->prng, 2);
    tx_frame(rf, cmd, cmd_bits + DATA_BITS + 4);
    lprng_forward(&rf->prng, 3);

    return rx_ack(rf) ? LegicOk : LegicErrAck;
}

LegicStatus legic_info(LegicRf* rf, LegicCard* card) {
    rf->reads_ok = 0;
    LegicStatus st = legic_connect(rf, LEGIC_DEFAULT_IV, card);

    for(uint8_t i = 0; st == LegicOk && i <= LEGIC_UID_END; i++) {
        uint8_t byte = 0;
        st = legic_read(rf, card, i, &byte);

        if(st != LegicOk) {
            break;
        }

        rf->reads_ok++;

        if(i < LEGIC_UID_LEN) {
            card->uid[i] = byte;
            continue;
        }

        if(byte != legic_mcc(card->uid)) {
            st = LegicErrCrc;
        }
    }

    legic_disconnect(rf);

    return st;
}

// One field-on session reading [from, to) clipped to the card size.
static LegicStatus dump_chunk(
    LegicRf* rf,
    uint8_t iv,
    LegicCard* card,
    uint8_t* buf,
    uint16_t from,
    uint16_t* len) {
    LegicStatus st = legic_connect(rf, iv, card);

    if(st == LegicOk && *len > card->size) {
        *len = card->size;
    }

    uint16_t to = MIN(*len, from + LEGIC_DUMP_CHUNK);

    for(uint16_t i = from; st == LegicOk && i < to; i++) {
        st = legic_read(rf, card, i, &buf[i]);
    }

    legic_disconnect(rf);

    return st;
}

LegicStatus legic_dump(LegicRf* rf, uint8_t iv, LegicCard* card, uint8_t* buf, uint16_t len) {
    rf->reads_ok = 0;

    for(uint16_t from = 0; from < len; from += LEGIC_DUMP_CHUNK) {
        LegicStatus st = LegicErrNoCard;

        for(uint8_t t = 0; t < LEGIC_DUMP_TRIES && st != LegicOk; t++) {
            st = dump_chunk(rf, iv, card, buf, from, &len);
        }

        if(st != LegicOk) {
            return st;
        }

        rf->reads_ok = MIN(len, from + LEGIC_DUMP_CHUNK);
    }

    return LegicOk;
}

uint8_t legic_type_air(uint8_t iv, uint8_t type) {
    LegicPrng prng;
    uint8_t raw = 0;

    lprng_init(&prng, iv);
    lprng_forward(&prng, 2);

    for(uint8_t i = 0; i < TYPE_BITS; i++) {
        raw |= (((type >> i) & 1) ^ lprng_bit(&prng)) << i;
        lprng_forward(&prng, 1);
    }

    return raw;
}

uint8_t legic_type_for_size(uint16_t size) {
    for(size_t i = 0; i < sizeof(geometries) / sizeof(geometries[0]); i++) {
        if(geometries[i].size == size) {
            return geometries[i].type;
        }
    }

    return 0;
}

const char* legic_type_name(uint8_t type) {
    switch(type) {
    case TYPE_MIM22:
        return "MIM22";
    case TYPE_MIM256:
        return "MIM256";
    case TYPE_MIM1024:
        return "MIM1024";
    default:
        return "unknown";
    }
}

const char* legic_status_str(LegicStatus s) {
    switch(s) {
    case LegicOk:
        return "OK";
    case LegicErrNoCard:
        return "No card";
    case LegicErrType:
        return "Unknown type";
    case LegicErrCrc:
        return "CRC error";
    case LegicErrAck:
        return "No write ACK";
    default:
        return "Bad argument";
    }
}
