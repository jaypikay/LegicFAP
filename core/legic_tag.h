// LEGIC Prime tag side (card simulation). Mirrors the reader in legic_rf.c and
// the Proxmark3 sim (armsrc/legicrfsim.c). Pure state machine: the driver
// decodes reader frames and times the replies.
#pragma once

#include "legic_prng.h"
#include "legic_rf.h"

#include <stdbool.h>
#include <stdint.h>

#define LEGIC_TAG_REPLY_MAX 12 // bits: byte + CRC4

typedef enum {
    LegicTagIdle, // waiting for an IV
    LegicTagWaitAck, // type sent, waiting for the reader's ACK
    LegicTagSession, // connected, answering commands
} LegicTagState;

typedef struct {
    uint32_t raw; // bits on air, LSB first
    uint8_t len;
} LegicTagReply;

typedef struct {
    LegicTagState state;
    LegicPrng prng;
    LegicCard card; // type, geometry, size; uid is bytes 0-3 of mem
    const uint8_t* mem; // card image, card.size bytes, not owned
    uint16_t reads; // read commands answered since the last IV
} LegicTag;

// Prepares a tag for a card image of 22, 256 or 1024 bytes. False if the size
// matches no LEGIC Prime card.
bool legic_tag_init(LegicTag* tag, const uint8_t* mem, uint16_t size);

// Handles one reader frame (raw on-air bits LSB first, `len` bits, end pause
// excluded). Returns true if the tag answers, with the reply in *reply.
// The IV frame is decoded with a zero keystream, every other one with the
// session keystream.
bool legic_tag_frame(LegicTag* tag, uint32_t raw, uint8_t len, LegicTagReply* reply);

