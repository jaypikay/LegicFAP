#include "legic_crc.h"
#include "legic_rf.h"
#include "mock_card.h"
#include "test_nfc.h"
#include "test_tag.h"
#include "test_wave.h"
#include <stdio.h>
#include <string.h>

int fails;

#define CHECK(c)                                                  \
    do {                                                          \
        if(!(c)) {                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);    \
            fails++;                                              \
        }                                                         \
    } while(0)

static const uint8_t types[] = {0x0D, 0x1D, 0x3D};

static void test_dump(void) {
    for(unsigned t = 0; t < sizeof(types); t++) {
        MockCard m;
        LegicRf rf;
        LegicCard c;
        uint8_t buf[LEGIC_MAX_SIZE] = {0};

        mock_init(&m, types[t], MockPresent);
        LegicHw hw = mock_hw(&m);
        legic_rf_init(&rf, &hw);

        CHECK(legic_dump(&rf, 0x55, &c, buf, LEGIC_MAX_SIZE) == LegicOk);
        CHECK(rf.reads_ok == m.size);
        CHECK(c.size == m.size);
        CHECK(memcmp(buf, m.mem, m.size) == 0);
        CHECK(m.timing_errors == 0);
    }
}

static void test_info(void) {
    MockCard m;
    LegicRf rf;
    LegicCard c;

    mock_init(&m, 0x1D, MockPresent);
    LegicHw hw = mock_hw(&m);
    legic_rf_init(&rf, &hw);

    CHECK(legic_info(&rf, &c) == LegicOk);
    CHECK(c.uid[0] == 0xDE && c.uid[3] == 0xEF);

    CHECK(rf.reads_ok == 5);

    m.mem[4] ^= 1;
    CHECK(legic_info(&rf, &c) == LegicErrCrc);
    CHECK(rf.reads_ok == 5);
}

static void test_nocard(void) {
    MockCard m;
    LegicRf rf;
    LegicCard c;

    mock_init(&m, 0x1D, MockAbsent);
    LegicHw hw = mock_hw(&m);
    legic_rf_init(&rf, &hw);

    CHECK(legic_info(&rf, &c) == LegicErrNoCard);
}

static void test_write(void) {
    for(unsigned t = 0; t < sizeof(types); t++) {
        MockCard m;
        LegicRf rf;
        LegicCard c;
        uint8_t v = 0;

        mock_init(&m, types[t], MockPresent);
        LegicHw hw = mock_hw(&m);
        legic_rf_init(&rf, &hw);

        CHECK(legic_connect(&rf, 0x2B, &c) == LegicOk);
        CHECK(legic_write(&rf, &c, 7, 0xA5) == LegicOk);
        CHECK(legic_write(&rf, &c, 4, 0x00) == LegicErrArg);
        CHECK(legic_read(&rf, &c, 7, &v) == LegicOk);
        CHECK(v == 0xA5);
        CHECK(m.mem[7] == 0xA5);
        CHECK(m.timing_errors == 0);
    }
}

static void test_ivs(void) {
    for(unsigned iv = 1; iv < 128; iv++) {
        MockCard m;
        LegicRf rf;
        LegicCard c;
        uint8_t buf[22];

        mock_init(&m, 0x0D, MockPresent);
        LegicHw hw = mock_hw(&m);
        legic_rf_init(&rf, &hw);

        CHECK(legic_dump(&rf, iv, &c, buf, sizeof(buf)) == LegicOk);
        CHECK(memcmp(buf, m.mem, sizeof(buf)) == 0);
    }
}

// Real Proxmark dumps (MIM256): MCC must match and a mock card must replay them.
static void test_fixture(const char* path) {
    uint8_t img[LEGIC_MAX_SIZE];
    FILE* f = fopen(path, "rb");

    if(!f) {
        printf("FAIL open %s\n", path);
        fails++;
        return;
    }

    size_t n = fread(img, 1, sizeof(img), f);
    fclose(f);

    MockCard m;
    LegicRf rf;
    LegicCard c;
    uint8_t buf[LEGIC_MAX_SIZE] = {0};

    mock_init(&m, 0x1D, MockPresent);
    memcpy(m.mem, img, n);
    LegicHw hw = mock_hw(&m);
    legic_rf_init(&rf, &hw);

    CHECK(n == m.size);
    CHECK(legic_info(&rf, &c) == LegicOk);
    CHECK(legic_dump(&rf, LEGIC_DEFAULT_IV, &c, buf, LEGIC_MAX_SIZE) == LegicOk);
    CHECK(memcmp(buf, img, n) == 0);
}

// Reference card: Proxmark dump of a MIM256, UID 7919687D.
static void test_reference(const char* path) {
    static const uint8_t uid[LEGIC_UID_LEN] = {0x79, 0x19, 0x68, 0x7D};
    uint8_t img[LEGIC_MAX_SIZE];
    FILE* f = fopen(path, "rb");

    if(!f) {
        printf("FAIL open %s\n", path);
        fails++;
        return;
    }

    size_t n = fread(img, 1, sizeof(img), f);
    fclose(f);

    MockCard m;
    LegicRf rf;
    LegicCard c;
    uint8_t buf[LEGIC_MAX_SIZE] = {0};

    mock_init(&m, 0x1D, MockPresent);
    memcpy(m.mem, img, n);
    LegicHw hw = mock_hw(&m);
    legic_rf_init(&rf, &hw);

    CHECK(n == 256);
    CHECK(legic_info(&rf, &c) == LegicOk);
    CHECK(c.type == 0x1D);
    CHECK(c.size == 256);
    CHECK(memcmp(c.uid, uid, LEGIC_UID_LEN) == 0);
    CHECK(legic_dump(&rf, LEGIC_DEFAULT_IV, &c, buf, LEGIC_MAX_SIZE) == LegicOk);
    CHECK(memcmp(buf, img, n) == 0);
    CHECK(m.timing_errors == 0);
}

// IV 01, MIM256 (1D): on air 1 0 0 1 1 0, matches the Proxmark sim trace.
static void test_air(void) {
    CHECK(legic_type_air(0x01, 0x1D) == 0x19);

    // The mock card must send exactly what legic_type_air says.
    for(unsigned iv = 1; iv < 128; iv++) {
        MockCard m;
        LegicRf rf;
        LegicCard c;

        mock_init(&m, 0x1D, MockPresent);
        LegicHw hw = mock_hw(&m);
        legic_rf_init(&rf, &hw);
        CHECK(legic_connect(&rf, iv, &c) == LegicOk);
        CHECK(rf.raw_type == legic_type_air(iv, 0x1D));
    }
}

// A driver that starts frames late: the reply is timed from the real frame end.
// Hardware: tx started 35us late, the next reply window was off by that much.
static void test_late_tx(void) {
    MockCard m;
    LegicRf rf;
    LegicCard c;
    uint8_t buf[LEGIC_MAX_SIZE] = {0};

    mock_init(&m, 0x1D, MockPresent);
    m.tx_delay_us = 35;
    LegicHw hw = mock_hw(&m);
    legic_rf_init(&rf, &hw);

    CHECK(legic_dump(&rf, LEGIC_DEFAULT_IV, &c, buf, LEGIC_MAX_SIZE) == LegicOk);
    CHECK(memcmp(buf, m.mem, m.size) == 0);
    CHECK(m.timing_errors == 0);
}

// One bad reply mid-dump: the chunk is retried and the dump still matches.
// Hardware: a real-card Dump failed after 92 and 199 of 256 reads.
static void test_dump_retry(void) {
    MockCard m;
    LegicRf rf;
    LegicCard c;
    uint8_t buf[LEGIC_MAX_SIZE] = {0};

    mock_init(&m, 0x1D, MockPresent);
    m.corrupt_read = 100;
    LegicHw hw = mock_hw(&m);
    legic_rf_init(&rf, &hw);

    CHECK(legic_dump(&rf, LEGIC_DEFAULT_IV, &c, buf, LEGIC_MAX_SIZE) == LegicOk);
    CHECK(memcmp(buf, m.mem, m.size) == 0);
}

static void test_type_name(void) {
    CHECK(strcmp(legic_type_name(0x0D), "MIM22") == 0);
    CHECK(strcmp(legic_type_name(0x1D), "MIM256") == 0);
    CHECK(strcmp(legic_type_name(0x3D), "MIM1024") == 0);
    CHECK(strcmp(legic_type_name(0x15), "unknown") == 0);

    CHECK(legic_type_for_size(22) == 0x0D);
    CHECK(legic_type_for_size(256) == 0x1D);
    CHECK(legic_type_for_size(1024) == 0x3D);
    CHECK(legic_type_for_size(100) == 0);
}

int main(int argc, char** argv) {
    test_tag();
    test_type_name();
    test_air();
    test_dump_retry();
    test_late_tx();
    test_wave();
    test_nfc();
    test_reference(REF_DUMP);

    for(int i = 1; i < argc; i++) {
        test_fixture(argv[i]);
    }

    test_dump();
    test_info();
    test_nocard();
    test_write();
    test_ivs();
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);

    return fails != 0;
}
