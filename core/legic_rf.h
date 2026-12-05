// LEGIC Prime reader protocol. Derived from Proxmark3 armsrc/legicrf.c (GPLv3).
#pragma once

#include <stdbool.h>

#include "legic_hw.h"
#include "legic_prng.h"

#define LEGIC_UID_LEN       4
#define LEGIC_MAX_SIZE      1024
#define LEGIC_DEFAULT_IV    0x01
#define LEGIC_UID_END       4
#define LEGIC_WRITE_MIN_IDX 5
#define LEGIC_DUMP_CHUNK    32
#define LEGIC_DUMP_TRIES    3 // per chunk: a rare bad reply ends a session, not the dump

typedef enum {
    LegicOk,
    LegicErrNoCard,
    LegicErrType,
    LegicErrCrc,
    LegicErrAck,
    LegicErrArg,
} LegicStatus;

typedef struct {
    uint8_t type;
    uint8_t cmd_bits;
    uint8_t addr_bits;
    uint16_t size;
    uint8_t uid[LEGIC_UID_LEN];
} LegicCard;

typedef struct {
    const LegicHw* hw;
    LegicPrng prng;
    uint32_t last_end;
    uint32_t raw_type; // undecoded type slots of last connect, 0 = silence
    uint32_t raw_last; // undecoded slots of the last tag frame
    bool after_tag; // the frame before the next tx came from the card
    uint16_t reads_ok; // bytes read in the last info/dump before it stopped
} LegicRf;

void legic_rf_init(LegicRf* rf, const LegicHw* hw);

// Powers the field, runs the handshake and fills card type fields.
LegicStatus legic_connect(LegicRf* rf, uint8_t iv, LegicCard* card);

void legic_disconnect(LegicRf* rf);

LegicStatus legic_read(LegicRf* rf, const LegicCard* card, uint16_t idx, uint8_t* out);

LegicStatus legic_write(LegicRf* rf, const LegicCard* card, uint16_t idx, uint8_t value);

// Connect, read UID, verify MCC, disconnect.
LegicStatus legic_info(LegicRf* rf, LegicCard* card);

// Reads [0, len) clipped to card size, reconnecting every LEGIC_DUMP_CHUNK bytes
// so each field-on session stays short. A failed chunk is retried up to
// LEGIC_DUMP_TRIES times.
LegicStatus legic_dump(LegicRf* rf, uint8_t iv, LegicCard* card, uint8_t* buf, uint16_t len);

// Raw bits a card of `type` puts on air in its type reply for this IV.
uint8_t legic_type_air(uint8_t iv, uint8_t type);

// "MIM22", "MIM256", "MIM1024", or "unknown".
const char* legic_type_name(uint8_t type);

// Card type for a memory size (22, 256, 1024), 0 if none matches.
uint8_t legic_type_for_size(uint16_t size);

const char* legic_status_str(LegicStatus s);
