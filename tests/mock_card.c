#include "mock_card.h"
#include "legic_crc.h"
#include "legic_wave.h"

#include <string.h>

#define RWD_WAIT_US  220
#define TAG_WAIT_US  330
#define TAG_BIT_US   100
#define TYPE_MIM22   0x0D
#define TYPE_MIM256  0x1D
#define TYPE_BITS    6
#define RX_BITS      12
#define ACK_MIM22    0x19
#define ACK_MIM256   0x39

static uint32_t now(void* c) {
    return ((MockCard*)c)->clock;
}

static void wait_until(void* c, uint32_t t) {
    MockCard* m = c;

    if((int32_t)(t - m->clock) > 0) {
        m->clock = t;
    }
}

static void put_bits(MockCard* m, uint32_t v, uint8_t n) {
    for(uint8_t i = 0; i < n; i++) {
        m->resp[i] = ((v >> i) & 1) ^ lprng_bit(&m->prng);
        lprng_forward(&m->prng, 1);
    }

    m->resp_len = n;
    m->resp_is_ack = false;
}

static uint32_t get_bits(MockCard* m, uint32_t raw, uint8_t n) {
    uint32_t v = 0;

    for(uint8_t i = 0; i < n; i++) {
        v |= ((raw >> i & 1) ^ lprng_bit(&m->prng)) << i;
        lprng_forward(&m->prng, 1);
    }

    return v;
}

static void on_cmd(MockCard* m, uint32_t cmd, uint8_t n) {
    bool read = cmd & 1;
    uint16_t idx = (cmd >> 1) & ((1u << m->addr_bits) - 1);

    if(read && n == m->cmd_bits) {
        lprng_forward(&m->prng, 2);
        uint8_t v = idx < m->size ? m->mem[idx] : 0;
        uint8_t crc = legic_crc4(cmd, m->cmd_bits, v);
        put_bits(m, v | crc << 8, RX_BITS);
        lprng_forward(&m->prng, 1);

        // A bad slot on air, as a weak first '1' gives on hardware.
        if(++m->reads == m->corrupt_read) {
            m->resp[0] ^= 1;
        }

        return;
    }

    uint8_t ab = m->addr_bits + 1;
    uint8_t v = (cmd >> ab) & 0xFF;
    uint8_t crc = (cmd >> (ab + 8)) & 0xF;

    if(n != ab + 12u || crc != legic_crc4(cmd & ((1u << ab) - 1), ab, v)) {
        m->state = MockDead;
        return;
    }

    lprng_forward(&m->prng, 3);
    m->mem[idx] = v;
    m->resp_is_ack = true;
    m->resp_len = m->ack_slot;
}

static void on_frame(MockCard* m, uint32_t raw, uint8_t n) {
    m->resp_len = 0;

    if(m->state == MockIdle) {
        uint8_t iv = raw & 0x7F; // IV is sent with an all-zero keystream
        lprng_init(&m->prng, iv);
        lprng_forward(&m->prng, 2);
        put_bits(m, m->type, TYPE_BITS);
        lprng_forward(&m->prng, 3);
        m->state = MockWaitAck;
        return;
    }

    if(m->state == MockWaitAck) {
        uint32_t ack = get_bits(m, raw, n);
        uint32_t want = m->type == TYPE_MIM22 ? ACK_MIM22 : ACK_MIM256;
        m->state = ack == want ? MockSession : MockDead;
        return;
    }

    if(m->state != MockSession) {
        return;
    }

    lprng_forward(&m->prng, 2);
    on_cmd(m, get_bits(m, raw, n), n);
}

static void check_at(MockCard* m, uint32_t actual, uint32_t expect) {
    if(actual != expect) {
        m->timing_errors++;
    }
}

static uint32_t tx(void* c, uint32_t bits, uint8_t len, uint32_t start) {
    MockCard* m = c;

    // Reader must wait RWD_WAIT after the tag frame (not checked after power-up).
    if(m->rx_done) {
        check_at(m, start, m->rx_end + RWD_WAIT_US);
    }

    wait_until(m, start + m->tx_delay_us);
    m->tx_end = start + m->tx_delay_us + legic_tx_us(bits, len);
    m->clock = m->tx_end;
    m->rx_done = false;

    if(m->present) {
        on_frame(m, bits, len);
    }

    return m->tx_end;
}

static uint64_t rx(void* c, uint8_t slots, uint32_t start) {
    MockCard* m = c;
    uint64_t raw = 0;

    check_at(m, start, m->tx_end + TAG_WAIT_US);

    for(uint8_t i = 0; m->present && i < slots && i < m->resp_len; i++) {
        bool bit = m->resp_is_ack ? (uint32_t)i + 1 == m->resp_len : m->resp[i];
        raw |= (uint64_t)bit << i;
    }

    // ACK: the card's keystream runs per slot up to and including the ACK.
    if(m->present && m->resp_is_ack) {
        lprng_forward(&m->prng, m->resp_len);
    }

    uint8_t used = m->resp_is_ack && m->resp_len ? m->resp_len : slots;
    m->rx_end = start + used * TAG_BIT_US;
    m->clock = start + slots * TAG_BIT_US;
    m->rx_done = true;

    return raw;
}

static void field(void* c, LegicField f) {
    MockCard* m = c;

    (void)f;
    m->state = MockIdle;
    m->rx_done = false;
}

void mock_init(MockCard* m, uint8_t type, MockPresence presence) {
    memset(m, 0, sizeof(*m));
    m->type = type;
    m->present = presence == MockPresent;
    m->ack_slot = 4;

    switch(type) {
    case TYPE_MIM22:
        m->size = 22;
        m->cmd_bits = 6;
        m->addr_bits = 5;
        break;
    case TYPE_MIM256:
        m->size = 256;
        m->cmd_bits = 9;
        m->addr_bits = 8;
        break;
    default:
        m->size = 1024;
        m->cmd_bits = 11;
        m->addr_bits = 10;
        break;
    }

    for(uint16_t i = 0; i < m->size; i++) {
        m->mem[i] = (uint8_t)(i * 37 + 11);
    }

    uint8_t uid[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    memcpy(m->mem, uid, 4);
    m->mem[4] = legic_mcc(uid);
}

LegicHw mock_hw(MockCard* m) {
    return (LegicHw){
        .ctx = m,
        .now_us = now,
        .wait_until = wait_until,
        .field = field,
        .tx = tx,
        .rx = rx,
    };
}
