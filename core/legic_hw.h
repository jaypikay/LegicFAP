// Hardware abstraction. Implemented by the RF driver (or a test mock).
// Time is in microseconds, free-running, wrap-safe.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LegicCarrierOn,
    LegicCarrierPause,
} LegicCarrier;

typedef enum {
    LegicModeTx,
    LegicModeRx,
} LegicMode;

typedef enum {
    LegicFieldOff,
    LegicFieldOn,
} LegicField;

typedef struct {
    void* ctx;
    uint32_t (*now_us)(void* ctx);
    void (*wait_until)(void* ctx, uint32_t t_us);
    void (*field)(void* ctx, LegicField state);
    void (*mode)(void* ctx, LegicMode mode);
    void (*carrier)(void* ctx, LegicCarrier state);
    // Blocks ~95us of a 100us tag bit slot, true if subcarrier present.
    bool (*rx_bit)(void* ctx);
} LegicHw;
