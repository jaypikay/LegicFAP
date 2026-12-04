#pragma once

#include <stdint.h>

// CRC-4 over a command (cmd_bits wide) followed by an 8-bit value.
uint8_t legic_crc4(uint16_t cmd, uint8_t cmd_bits, uint8_t value);

// UID checksum (MCC) over 4 UID bytes.
uint8_t legic_mcc(const uint8_t uid[4]);
