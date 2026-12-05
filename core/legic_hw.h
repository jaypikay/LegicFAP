// Hardware abstraction, frame level. Implemented by the RF driver (or a test mock).
// Time is in microseconds, free-running, wrap-safe.
//
//  core:   computes keystream, bit timing, frame start times
//  driver: puts frames on air at those times, samples tag slots
#pragma once

#include <stdint.h>

#define LEGIC_MAX_SLOTS 64 // rx() returns one bit per slot in a uint64_t

typedef enum {
    LegicFieldOff,
    LegicFieldOn,
} LegicField;

typedef struct {
    void* ctx;
    uint32_t (*now_us)(void* ctx);
    void (*wait_until)(void* ctx, uint32_t t_us);
    void (*field)(void* ctx, LegicField state);
    // Sends raw reader bits (keystream applied, LSB first), not before start_us.
    // Returns when the frame is fully on air, with the actual end time.
    uint32_t (*tx)(void* ctx, uint32_t bits, uint8_t len, uint32_t start_us);
    // Samples `slots` 100us tag slots, first at start_us. Raw bits, LSB first.
    uint64_t (*rx)(void* ctx, uint8_t slots, uint32_t start_us);
} LegicHw;
