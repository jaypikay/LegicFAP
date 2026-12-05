// Frame-level LEGIC card on a virtual clock. Checks inter-frame timing.
#pragma once

#include "legic_hw.h"
#include "legic_prng.h"

#include <stdbool.h>

#define MOCK_MEM_MAX  1024
#define MOCK_RESP_MAX 16

typedef enum {
    MockIdle,
    MockWaitAck,
    MockSession,
    MockDead,
} MockState;

typedef enum {
    MockAbsent,
    MockPresent,
} MockPresence;

typedef struct {
    uint8_t type;
    uint8_t mem[MOCK_MEM_MAX];
    uint16_t size;
    uint8_t cmd_bits;
    uint8_t addr_bits;
    uint8_t ack_slot;
    bool present;

    MockState state;
    LegicPrng prng;
    uint32_t clock;
    uint32_t tx_end;
    uint32_t rx_end;
    bool rx_done;
    uint8_t resp[MOCK_RESP_MAX];
    uint32_t resp_len;
    bool resp_is_ack;
    uint32_t timing_errors;
    uint32_t tx_delay_us; // simulated driver lateness per frame
    uint32_t reads; // read replies sent
    uint32_t corrupt_read; // flip one bit of this read reply (1-based), 0 = never
} MockCard;

void mock_init(MockCard* m, uint8_t type, MockPresence presence);
LegicHw mock_hw(MockCard* m);
