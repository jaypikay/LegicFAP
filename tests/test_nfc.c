// .nfc text format: header fields, token types, block round trip.
#include "test_nfc.h"
#include "legic_nfc.h"

#include <stdio.h>
#include <string.h>

extern int fails;

#define CHECK(c)                                                  \
    do {                                                          \
        if(!(c)) {                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);    \
            fails++;                                              \
        }                                                         \
    } while(0)

#define TYPE_MIM22  0x0D
#define TYPE_MIM256 0x1D

static void test_token(void) {
    uint8_t m[22] = {0};

    m[5] = 0xFF;
    m[6] = 0xFF;
    CHECK(strcmp(legic_token_type(m), "NM") == 0);

    m[5] = 0x10;
    m[6] = 0x01;
    CHECK(strcmp(legic_token_type(m), "IM") == 0);

    m[7] = 0x9F;
    m[8] = 0xFF;
    CHECK(strcmp(legic_token_type(m), "IM-S") == 0);

    m[6] = 0xEC;
    m[5] = 0x00;
    CHECK(strcmp(legic_token_type(m), "XAM") == 0);

    m[6] = 0xEB;
    m[5] = 0x2F;
    CHECK(strcmp(legic_token_type(m), "IAM") == 0);
    m[5] = 0x6F;
    CHECK(strcmp(legic_token_type(m), "SAM") == 0);
    m[5] = 0x7F;
    CHECK(strcmp(legic_token_type(m), "GAM") == 0);
}

static void test_roundtrip(uint8_t type, uint16_t size) {
    uint8_t mem[LEGIC_MAX_SIZE];
    uint8_t back[LEGIC_MAX_SIZE] = {0};
    char text[LEGIC_NFC_HEAD_MAX + 64 * LEGIC_NFC_BLOCK_MAX + 1];
    LegicCard c = {.type = type, .size = size};
    size_t len;
    size_t pos;
    char want[32];

    for(unsigned i = 0; i < size; i++) {
        mem[i] = i * 7 + 1;
    }
    mem[0] = 0x79;
    mem[1] = 0x19;
    mem[2] = 0x68;
    mem[3] = 0x7D;
    mem[5] = 0xFF;
    mem[6] = 0xFF;

    len = legic_nfc_head(text, sizeof(text), &c, mem);
    CHECK(len > 0);
    CHECK(strstr(text, "UID: 79 19 68 7D\n") != NULL);
    CHECK(strstr(text, "MCD: 79\n") != NULL);
    CHECK(strstr(text, "MSN: 19 68 7D\n") != NULL);
    CHECK(strstr(text, "DCF: FF FF\n") != NULL);
    CHECK(strstr(text, "Token Type: NM\n") != NULL);
    snprintf(want, sizeof(want), "MIM type: %s\n", legic_type_name(type));
    CHECK(strstr(text, want) != NULL);

    pos = len;
    for(uint16_t n = 0; n * LEGIC_NFC_BLOCK < size; n++) {
        len = legic_nfc_block(text + pos, sizeof(text) - pos, &c, mem, n);
        CHECK(len > 0);
        pos += len;
    }
    CHECK(legic_nfc_block(text + pos, sizeof(text) - pos, &c, mem, size) == 0);

    CHECK(legic_nfc_parse(text, back, LEGIC_MAX_SIZE) == size);
    CHECK(memcmp(back, mem, size) == 0);
}

static void test_bad(void) {
    uint8_t m[64];

    CHECK(legic_nfc_parse("", m, sizeof(m)) == 0);
    CHECK(legic_nfc_parse("Block 1: 00\n", m, sizeof(m)) == 0);
    CHECK(legic_nfc_parse("Block 0: 00 0\n", m, sizeof(m)) == 0);
    CHECK(legic_nfc_parse("Block 0: 00 01\nBlock 1: 02\n", m, sizeof(m)) == 0);
    CHECK(legic_nfc_parse("Block 0: 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F 10\n", m, sizeof(m)) == 0);
}

void test_nfc(void) {
    test_token();
    test_roundtrip(TYPE_MIM22, 22);
    test_roundtrip(TYPE_MIM256, 256);
    test_roundtrip(0x3D, 1024);
    test_bad();
}
