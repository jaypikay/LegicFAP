// Flipper .nfc text format for LEGIC Prime dumps. Token decoding follows
// Proxmark3 client/src/cmdhflegic.c (GPLv3).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "legic_rf.h"

#define LEGIC_NFC_BLOCK     16
#define LEGIC_NFC_HEAD_MAX  384
#define LEGIC_NFC_BLOCK_MAX 64

// Token type of a card image (at least 9 bytes): "NM", "IAM", "SAM", "GAM",
// "XAM", "IM-S" or "IM".
const char* legic_token_type(const uint8_t* mem);

// Writes the file header (everything before the blocks) into out.
// Returns the length, 0 if cap is too small. mem needs 9+ bytes.
size_t legic_nfc_head(char* out, size_t cap, const LegicCard* card, const uint8_t* mem);

// Writes "Block <n>: <hex>\n" for block n of mem (card->size bytes).
// Returns the length, 0 if n is out of range or cap is too small.
size_t legic_nfc_block(char* out, size_t cap, const LegicCard* card, const uint8_t* mem, uint16_t n);

// Reads the "Block" lines of a .nfc text into mem (cap bytes).
// Returns the byte count, 0 if malformed or not contiguous from block 0.
uint16_t legic_nfc_parse(const char* text, uint8_t* mem, uint16_t cap);
