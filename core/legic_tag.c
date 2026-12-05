#include "legic_tag.h"
#include "legic_crc.h"
#include "legic_tag_hw.h"

#include <stddef.h>

#define IV_BITS    7
#define TYPE_BITS  6
#define ACK_BITS   6
#define DATA_BITS  8
#define REPLY_BITS 12

#define TYPE_MIM22   0x0D
#define ACK_MIM22    0x19
#define ACK_MIM256   0x39

static const struct {
    uint16_t size;
    uint8_t type;
    uint8_t cmd_bits;
    uint8_t addr_bits;
} geometry[] = {
    {22, 0x0D, 6, 5},
    {256, 0x1D, 9, 8},
    {1024, 0x3D, 11, 10},
};

bool legic_tag_init(LegicTag* tag, const uint8_t* mem, uint16_t size) {
    for(size_t i = 0; i < sizeof(geometry) / sizeof(geometry[0]); i++) {
        if(geometry[i].size != size) {
            continue;
        }

        *tag = (LegicTag){.state = LegicTagIdle, .mem = mem};
        tag->card.type = geometry[i].type;
        tag->card.cmd_bits = geometry[i].cmd_bits;
        tag->card.addr_bits = geometry[i].addr_bits;
        tag->card.size = size;

        return true;
    }

    return false;
}

// Decodes `len` bits, each one advancing the keystream.
static uint32_t decode(LegicTag* tag, uint32_t raw, uint8_t len) {
    uint32_t v = 0;

    for(uint8_t i = 0; i < len; i++) {
        v |= (((raw >> i) & 1) ^ lprng_bit(&tag->prng)) << i;
        lprng_forward(&tag->prng, 1);
    }

    return v;
}

static uint32_t encode(LegicTag* tag, uint32_t v, uint8_t len) {
    return decode(tag, v, len); // XOR with the keystream is its own inverse
}

// The reader's keystream steps between its frames, mirrored from legic_rf.c.
static void step(LegicTag* tag, uint32_t n) {
    lprng_forward(&tag->prng, n);
}

static bool on_iv(LegicTag* tag, uint32_t raw, LegicTagReply* reply) {
    // The IV travels with an all-zero keystream.
    lprng_init(&tag->prng, raw & 0x7F);
    step(tag, 2);

    reply->raw = encode(tag, tag->card.type, TYPE_BITS);
    reply->len = TYPE_BITS;
    step(tag, 3);

    tag->state = LegicTagWaitAck;
    tag->reads = 0;

    return true;
}

static void on_ack(LegicTag* tag, uint32_t raw) {
    uint32_t ack = decode(tag, raw, ACK_BITS);
    uint32_t want = tag->card.type == TYPE_MIM22 ? ACK_MIM22 : ACK_MIM256;

    tag->state = ack == want ? LegicTagSession : LegicTagIdle;
}

static bool on_command(LegicTag* tag, uint32_t raw, uint8_t len, LegicTagReply* reply) {
    step(tag, 2);
    uint32_t cmd = decode(tag, raw, len);

    // Reads only: a write header (bit 0 clear) or a write is ignored.
    if(len != tag->card.cmd_bits || !(cmd & 1)) {
        return false;
    }

    uint16_t idx = (cmd >> 1) & ((1u << tag->card.addr_bits) - 1);
    uint8_t value = idx < tag->card.size ? tag->mem[idx] : 0;
    uint8_t crc = legic_crc4(cmd, tag->card.cmd_bits, value);

    step(tag, 2);
    reply->raw = encode(tag, value | (uint32_t)crc << DATA_BITS, REPLY_BITS);
    reply->len = REPLY_BITS;
    step(tag, 1);
    tag->reads++;

    return true;
}

bool legic_tag_frame(LegicTag* tag, uint32_t raw, uint8_t len, LegicTagReply* reply) {
    if(len == IV_BITS) {
        return on_iv(tag, raw, reply);
    }

    if(tag->state == LegicTagWaitAck && len == ACK_BITS) {
        on_ack(tag, raw);

        return false;
    }

    if(tag->state != LegicTagSession) {
        tag->state = LegicTagIdle;

        return false;
    }

    return on_command(tag, raw, len, reply);
}

LegicTagStep legic_tag_step(LegicTag* tag, const LegicTagHw* hw, uint32_t timeout_us) {
    uint32_t raw = 0;
    uint8_t len = 0;
    uint32_t end_us = 0;
    LegicTagReply reply;

    if(!hw->rx(hw->ctx, timeout_us, &raw, &len, &end_us)) {
        return LegicTagStepIdle;
    }

    if(!legic_tag_frame(tag, raw, len, &reply)) {
        return LegicTagStepFrame;
    }

    hw->tx(hw->ctx, reply.raw, reply.len, end_us + LEGIC_TAG_REPLY_US);

    return LegicTagStepReply;
}
