// The reader core against the tag core: every byte of every card size must read back.
#include "test_tag.h"
#include "legic_crc.h"
#include "legic_rf.h"
#include "legic_tag.h"
#include "legic_tag_hw.h"
#include "legic_wave.h"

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

typedef struct {
    LegicTag tag;
    LegicTagReply reply;
    bool has_reply;
    uint32_t clock;
    uint32_t frames;
} Loop;

static uint32_t now(void* c) {
    return ((Loop*)c)->clock;
}

static void wait_until(void* c, uint32_t t) {
    Loop* l = c;

    if((int32_t)(t - l->clock) > 0) {
        l->clock = t;
    }
}

static void field(void* c, LegicField f) {
    Loop* l = c;

    (void)f;
    l->tag.state = LegicTagIdle;
    l->has_reply = false;
}

static uint32_t tx(void* c, uint32_t bits, uint8_t len, uint32_t start) {
    Loop* l = c;

    wait_until(l, start);
    l->clock = start + legic_tx_us(bits, len);
    l->frames++;
    l->has_reply = legic_tag_frame(&l->tag, bits, len, &l->reply);

    return l->clock;
}

static uint64_t rx(void* c, uint8_t slots, uint32_t start) {
    Loop* l = c;
    uint64_t raw = l->has_reply ? l->reply.raw : 0;

    l->clock = start + slots * 100;

    return slots >= 64 ? raw : raw & ((1ull << slots) - 1);
}

static LegicHw loop_hw(Loop* l) {
    return (LegicHw){
        .ctx = l,
        .now_us = now,
        .wait_until = wait_until,
        .field = field,
        .tx = tx,
        .rx = rx,
    };
}

static void image(uint8_t* mem, uint16_t size) {
    for(uint16_t i = 0; i < size; i++) {
        mem[i] = (uint8_t)(i * 37 + 11);
    }

    uint8_t uid[LEGIC_UID_LEN] = {0x12, 0x34, 0x56, 0x78};
    memcpy(mem, uid, sizeof(uid));
    mem[LEGIC_UID_END] = legic_mcc(uid);
}

static void test_sizes(void) {
    static const uint16_t sizes[] = {22, 256, 1024};

    for(unsigned s = 0; s < 3; s++) {
        uint8_t mem[LEGIC_MAX_SIZE];
        uint8_t got[LEGIC_MAX_SIZE] = {0};
        Loop l = {0};
        LegicRf rf;
        LegicCard c;

        image(mem, sizes[s]);
        CHECK(legic_tag_init(&l.tag, mem, sizes[s]));

        LegicHw hw = loop_hw(&l);
        legic_rf_init(&rf, &hw);

        CHECK(legic_dump(&rf, LEGIC_DEFAULT_IV, &c, got, LEGIC_MAX_SIZE) == LegicOk);
        CHECK(c.size == sizes[s]);
        CHECK(memcmp(got, mem, sizes[s]) == 0);
        CHECK(legic_info(&rf, &c) == LegicOk);
        CHECK(c.uid[0] == 0x12 && c.uid[3] == 0x78);
    }
}

// Any IV works, and the tag answers a fresh IV mid-session.
static void test_ivs(void) {
    uint8_t mem[256];
    image(mem, sizeof(mem));

    for(unsigned iv = 1; iv < 128; iv++) {
        Loop l = {0};
        LegicRf rf;
        LegicCard c;
        uint8_t byte = 0;

        CHECK(legic_tag_init(&l.tag, mem, sizeof(mem)));
        LegicHw hw = loop_hw(&l);
        legic_rf_init(&rf, &hw);

        CHECK(legic_connect(&rf, iv, &c) == LegicOk);
        CHECK(legic_read(&rf, &c, 5, &byte) == LegicOk && byte == mem[5]);
        CHECK(legic_connect(&rf, iv ^ 0x2A ? iv ^ 0x2A : 1, &c) == LegicOk);
        CHECK(legic_read(&rf, &c, 9, &byte) == LegicOk && byte == mem[9]);
    }
}

// A wrong ACK or a garbage frame ends the session instead of answering.
static void test_garbage(void) {
    uint8_t mem[256];
    LegicTagReply r;
    LegicTag tag;

    image(mem, sizeof(mem));
    CHECK(legic_tag_init(&tag, mem, sizeof(mem)));

    CHECK(legic_tag_frame(&tag, 0x01, 7, &r)); // IV
    CHECK(tag.state == LegicTagWaitAck);
    CHECK(!legic_tag_frame(&tag, 0x00, 6, &r)); // wrong ACK
    CHECK(tag.state == LegicTagIdle);
    CHECK(!legic_tag_frame(&tag, 0x1FF, 9, &r)); // command without a session
    CHECK(!legic_tag_init(&tag, mem, 100));
}

// A scripted reader through the tag hardware interface: the step function must
// answer exactly 330us after the reader's last pause and report idle on timeout.
typedef struct {
    uint32_t raw[4];
    uint8_t len[4];
    uint32_t end_us[4];
    unsigned n;
    unsigned next;
    uint32_t tx_start;
    uint32_t tx_raw;
    uint8_t tx_len;
} Script;

static bool s_rx(void* c, uint32_t timeout, uint32_t* raw, uint8_t* len, uint32_t* end) {
    Script* s = c;

    (void)timeout;

    if(s->next >= s->n) {
        return false;
    }

    *raw = s->raw[s->next];
    *len = s->len[s->next];
    *end = s->end_us[s->next];
    s->next++;

    return true;
}

static void s_tx(void* c, uint32_t raw, uint8_t len, uint32_t start) {
    Script* s = c;

    s->tx_raw = raw;
    s->tx_len = len;
    s->tx_start = start;
}

static bool s_stop(void* c) {
    (void)c;

    return false;
}

static void test_step(void) {
    uint8_t mem[256];
    LegicTag tag;
    Script s = {.n = 1, .raw = {0x01}, .len = {7}, .end_us = {1000}};
    LegicTagHw hw = {.ctx = &s, .rx = s_rx, .tx = s_tx, .stop = s_stop};

    image(mem, sizeof(mem));
    CHECK(legic_tag_init(&tag, mem, sizeof(mem)));

    CHECK(legic_tag_step(&tag, &hw, 1000) == LegicTagStepReply);
    CHECK(s.tx_start == 1000 + LEGIC_TAG_REPLY_US);
    CHECK(s.tx_len == 6);
    CHECK(s.tx_raw == legic_type_air(1, 0x1D));

    CHECK(legic_tag_step(&tag, &hw, 1000) == LegicTagStepIdle);
}

void test_tag(void) {
    test_step();
    test_sizes();
    test_ivs();
    test_garbage();
}
