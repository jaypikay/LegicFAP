#include "legic_nfc.h"

#include <stdio.h>
#include <string.h>

#define OFF_MCD       0
#define OFF_MSN       1
#define OFF_MCC       4
#define OFF_DCF_LO    5
#define OFF_DCF_HI    6
#define OFF_SEG_0     7
#define OFF_SEG_1     8
#define DCF_NEW_MEDIA 0xFFFF
#define DCF_MASTER_MIN 60000
#define DCF_XAM_HI    0xEC
#define IAM_MAX       0x2F
#define SAM_MAX       0x6F
#define TOKEN_MASK    0x7F
#define SEG_MARK_0    0x9F
#define SEG_MARK_1    0xFF
#define BLOCK_PREFIX  "Block "

const char* legic_token_type(const uint8_t* mem) {
    unsigned dcf = (mem[OFF_DCF_HI] << 8) | mem[OFF_DCF_LO];

    if(dcf == DCF_NEW_MEDIA) {
        return "NM";
    }

    // Master tokens (DCF > 60000): XAM has a fixed high byte, others
    // are told apart by the low byte range.
    if(dcf > DCF_MASTER_MIN) {
        unsigned low = mem[OFF_DCF_LO] & TOKEN_MASK;

        if(mem[OFF_DCF_HI] == DCF_XAM_HI) {
            return "XAM";
        }
        if(low <= IAM_MAX) {
            return "IAM";
        }
        if(low <= SAM_MAX) {
            return "SAM";
        }

        return "GAM";
    }

    if(mem[OFF_SEG_0] == SEG_MARK_0 && mem[OFF_SEG_1] == SEG_MARK_1) {
        return "IM-S";
    }

    return "IM";
}

size_t legic_nfc_head(char* out, size_t cap, const LegicCard* card, const uint8_t* mem) {
    int n = snprintf(
        out,
        cap,
        "Filetype: Flipper NFC device\n"
        "Version: 4\n"
        "Device type: LEGIC Prime\n"
        "UID: %02X %02X %02X %02X\n"
        "# LEGIC Prime specific data\n"
        "MIM type: %s\n"
        "MCD: %02X\n"
        "MSN: %02X %02X %02X\n"
        "MCC: %02X\n"
        "DCF: %02X %02X\n"
        "Token Type: %s\n"
        "# LEGIC Prime blocks, %u bytes each\n",
        mem[OFF_MCD],
        mem[OFF_MSN],
        mem[OFF_MSN + 1],
        mem[OFF_MSN + 2],
        legic_type_name(card->type),
        mem[OFF_MCD],
        mem[OFF_MSN],
        mem[OFF_MSN + 1],
        mem[OFF_MSN + 2],
        mem[OFF_MCC],
        mem[OFF_DCF_LO],
        mem[OFF_DCF_HI],
        legic_token_type(mem),
        LEGIC_NFC_BLOCK);

    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

size_t legic_nfc_block(char* out, size_t cap, const LegicCard* card, const uint8_t* mem, uint16_t n) {
    size_t from = (size_t)n * LEGIC_NFC_BLOCK;

    if(from >= card->size) {
        return 0;
    }

    // The last block of a MIM22 is short (22 = 16 + 6).
    size_t len = card->size - from;
    if(len > LEGIC_NFC_BLOCK) {
        len = LEGIC_NFC_BLOCK;
    }

    int pos = snprintf(out, cap, BLOCK_PREFIX "%u:", n);

    for(size_t i = 0; i < len && pos > 0 && (size_t)pos < cap; i++) {
        pos += snprintf(out + pos, cap - pos, " %02X", mem[from + i]);
    }

    if(pos <= 0 || (size_t)pos + 2 > cap) {
        return 0;
    }

    out[pos++] = '\n';
    out[pos] = 0;

    return pos;
}

// Parses " HH HH ..." up to end of line. Returns the byte count, -1 if malformed.
static int parse_bytes(const char* p, uint8_t* out, size_t max) {
    size_t n = 0;

    while(*p && *p != '\n' && *p != '\r') {
        if(*p == ' ') {
            p++;
            continue;
        }

        unsigned v;
        int used = 0;
        if(n >= max || sscanf(p, "%2x%n", &v, &used) != 1 || used != 2) {
            return -1;
        }

        out[n++] = v;
        p += used;
    }

    return n;
}

uint16_t legic_nfc_parse(const char* text, uint8_t* mem, uint16_t cap) {
    size_t prefix = strlen(BLOCK_PREFIX);
    unsigned expect = 0;
    size_t total = 0;

    for(const char* line = text; line && *line;) {
        const char* next = strchr(line, '\n');

        if(strncmp(line, BLOCK_PREFIX, prefix) == 0) {
            unsigned idx;
            int used = 0;

            // Blocks must be contiguous and only the last may be short.
            if(sscanf(line + prefix, "%u:%n", &idx, &used) != 1 || idx != expect ||
               total != (size_t)idx * LEGIC_NFC_BLOCK) {
                return 0;
            }

            if(total >= cap) {
                return 0;
            }

            size_t room = cap - total;
            int got = parse_bytes(
                line + prefix + used, mem + total, room < LEGIC_NFC_BLOCK ? room : LEGIC_NFC_BLOCK);
            if(got <= 0) {
                return 0;
            }

            total += got;
            expect++;
        }

        line = next ? next + 1 : NULL;
    }

    return total;
}
