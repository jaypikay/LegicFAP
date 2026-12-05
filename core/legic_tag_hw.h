// Hardware abstraction for the tag side. Times are microseconds on one
// free-running, wrap-safe clock.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "legic_tag.h"

// Gap from the end of the reader's last pause to the first tag slot.
#define LEGIC_TAG_REPLY_US 330
// The reader ends a frame by a pause not followed by another within this time.
#define LEGIC_TAG_END_US 150

typedef struct {
    void* ctx;
    // Waits up to timeout_us for a reader frame. False on timeout.
    // raw: bits LSB first, len: bit count, end_us: when the final pause ended.
    bool (*rx)(void* ctx, uint32_t timeout_us, uint32_t* raw, uint8_t* len, uint32_t* end_us);
    // Plays a reply starting at start_us: subcarrier in the slots that are 1.
    void (*tx)(void* ctx, uint32_t raw, uint8_t len, uint32_t start_us);
    // True when the user asked to stop.
    bool (*stop)(void* ctx);
} LegicTagHw;

typedef enum {
    LegicTagStepIdle, // no reader frame
    LegicTagStepFrame, // a frame was handled, no reply
    LegicTagStepReply, // a frame was answered
} LegicTagStep;

// Waits for one reader frame and answers it.
LegicTagStep legic_tag_step(LegicTag* tag, const LegicTagHw* hw, uint32_t timeout_us);
