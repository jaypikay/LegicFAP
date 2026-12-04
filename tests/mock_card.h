// Virtual-clock LEGIC card. Decodes real pause widths, so it checks timing.
#pragma once

#include "legic_hw.h"
#include "legic_prng.h"

#define MOCK_MEM_MAX   1024
#define MOCK_PAUSE_MAX 64
#define MOCK_RESP_MAX  16

typedef enum {
    MockIdle,
    MockWaitAck,
    MockSession,
    MockDead,
} MockState;

typedef struct {
    uint8_t type;
    uint8_t mem[MOCK_MEM_MAX];
    uint16_t size;
    uint8_t cmd_bits;
    uint8_t addr_bits;
    uint8_t ack_slot;
    bool present;

    // protocol state
    MockState state;
    LegicPrng prng;
    uint32_t clock;
    LegicCarrier carrier;
    uint32_t pauses[MOCK_PAUSE_MAX];
    uint32_t n_pauses;
    uint32_t frame_end;
    uint8_t resp[MOCK_RESP_MAX];
    uint32_t resp_len;
    uint32_t resp_pos;
    bool resp_is_ack;
    uint32_t last_sample;
    uint32_t timing_errors;
    bool field;
} MockCard;

typedef enum {
    MockAbsent,
    MockPresent,
} MockPresence;

void mock_init(MockCard* m, uint8_t type, MockPresence presence);
LegicHw mock_hw(MockCard* m);
