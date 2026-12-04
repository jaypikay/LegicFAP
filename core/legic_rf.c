#include "legic_rf.h"
#include "legic_crc.h"
#include <stddef.h>

#define PAUSE_US        20
#define BIT0_US         60
#define BIT1_US         100
#define RWD_WAIT_US     220 // tag frame end -> reader frame start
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

// Wrap-safe: waits until t_us, or returns immediately if already past.
static void wait_to(LegicRf* rf, uint32_t t_us) {
    rf->hw->wait_until(rf->hw->ctx, t_us);
}

/*
 *  bit 0:  _|‾‾‾‾‾|__|‾‾‾‾‾‾‾‾‾‾|
 *           20us      pause + 40us carrier   = 60us
 *  bit 1:  pause + 80us carrier              = 100us
 *  end:    one trailing pause
 */
static void tx_bit(LegicRf* rf, uint8_t bit) {
    const LegicHw* hw = rf->hw;

    hw->carrier(hw->ctx, LegicCarrierPause);
    rf->last_end += PAUSE_US;
    wait_to(rf, rf->last_end);

    hw->carrier(hw->ctx, LegicCarrierOn);
    rf->last_end += (bit ? BIT1_US : BIT0_US) - PAUSE_US;
    wait_to(rf, rf->last_end);
}

// Bits go out LSB first, XORed with the keystream.
static void tx_frame(LegicRf* rf, uint32_t frame, uint8_t len) {
    const LegicHw* hw = rf->hw;

    hw->mode(hw->ctx, LegicModeTx);
    rf->last_end += RWD_WAIT_US;
    wait_to(rf, rf->last_end);

    for(uint8_t i = 0; i < len; i++) {
        tx_bit(rf, ((frame >> i) & 1) ^ lprng_bit(&rf->prng));
        lprng_forward(&rf->prng, 1);
    }

    hw->carrier(hw->ctx, LegicCarrierPause);
    rf->last_end += PAUSE_US;
    wait_to(rf, rf->last_end);
    hw->carrier(hw->ctx, LegicCarrierOn);
}

static void rx_begin(LegicRf* rf) {
    rf->hw->mode(rf->hw->ctx, LegicModeRx);
    rf->last_end += TAG_WAIT_US;
    wait_to(rf, rf->last_end);
}

// Samples one tag bit slot. rx_bit only covers ~95us, so resync to 100us.
static uint8_t rx_slot(LegicRf* rf) {
    uint8_t bit = rf->hw->rx_bit(rf->hw->ctx);

    rf->last_end += TAG_BIT_US;
    wait_to(rf, rf->last_end);

    return bit;
}

// Returns the decoded frame. *raw gets the undecoded bits: 0 means silence.
static uint32_t rx_frame(LegicRf* rf, uint8_t len, uint32_t* raw) {
    uint32_t frame = 0;
    *raw = 0;

    rx_begin(rf);

    for(uint8_t i = 0; i < len; i++) {
        uint32_t bit = rx_slot(rf);
        *raw |= bit << i;
        frame |= (bit ^ lprng_bit(&rf->prng)) << i;
        lprng_forward(&rf->prng, 1);
    }

    return frame;
}

// Unencrypted '1' within ACK_SLOTS slots. The keystream runs per slot.
static bool rx_ack(LegicRf* rf) {
    rx_begin(rf);

    for(uint8_t i = 0; i < ACK_SLOTS; i++) {
        uint8_t ack = rx_slot(rf);
        lprng_forward(&rf->prng, 1);

        if(ack) {
            return true;
        }
    }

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
    wait_to(rf, rf->last_end);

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
    LegicStatus st = legic_connect(rf, LEGIC_DEFAULT_IV, card);

    for(uint8_t i = 0; st == LegicOk && i <= LEGIC_UID_END; i++) {
        uint8_t byte = 0;
        st = legic_read(rf, card, i, &byte);

        if(st != LegicOk) {
            break;
        }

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

LegicStatus legic_dump(LegicRf* rf, uint8_t iv, LegicCard* card, uint8_t* buf, uint16_t len) {
    LegicStatus st = legic_connect(rf, iv, card);

    if(st == LegicOk && len > card->size) {
        len = card->size;
    }

    for(uint16_t i = 0; st == LegicOk && i < len; i++) {
        st = legic_read(rf, card, i, &buf[i]);
    }

    legic_disconnect(rf);

    return st;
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
