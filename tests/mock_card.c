#include "mock_card.h"
#include "legic_crc.h"
#include <string.h>

#define BIT1_MIN_US  80
#define TAG_WAIT_US  330
#define TAG_BIT_US   100
#define SLOT_TOL_US  5
#define TYPE_MIM22   0x0D
#define TYPE_MIM256  0x1D
#define TYPE_MIM1024 0x3D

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
    m->resp_pos = 0;
    m->resp_is_ack = false;
}

static uint32_t get_bits(MockCard* m, const uint8_t* bits, uint32_t n) {
    uint32_t v = 0;

    for(uint32_t i = 0; i < n; i++) {
        v |= (uint32_t)(bits[i] ^ lprng_bit(&m->prng)) << i;
        lprng_forward(&m->prng, 1);
    }

    return v;
}

static void on_cmd(MockCard* m, uint32_t cmd, uint32_t n) {
    bool read = cmd & 1;
    uint16_t idx = (cmd >> 1) & ((1u << m->addr_bits) - 1);

    if(read && n == m->cmd_bits) {
        lprng_forward(&m->prng, 2);
        uint8_t v = idx < m->size ? m->mem[idx] : 0;
        uint8_t crc = legic_crc4(cmd, m->cmd_bits, v);
        put_bits(m, v | crc << 8, 12);
        lprng_forward(&m->prng, 1);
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
    m->resp_pos = 0;
    m->resp_len = m->ack_slot;
}

// Called when the reader switches to RX: the TX frame is complete.
static void end_of_frame(MockCard* m) {
    uint8_t bits[MOCK_PAUSE_MAX];
    uint32_t n = m->n_pauses ? m->n_pauses - 1 : 0;

    for(uint32_t i = 0; i < n; i++) {
        bits[i] = (m->pauses[i + 1] - m->pauses[i]) >= BIT1_MIN_US;
    }

    m->n_pauses = 0;
    m->resp_len = 0;

    if(m->state == MockIdle) {
        LegicPrng zero;
        lprng_init(&zero, 0);
        uint8_t iv = 0;
        for(uint32_t i = 0; i < n; i++) {
            iv |= (bits[i] ^ lprng_bit(&zero)) << i;
        }
        lprng_init(&m->prng, iv);
        lprng_forward(&m->prng, 2);
        put_bits(m, m->type, 6);
        lprng_forward(&m->prng, 3);
        m->state = MockWaitAck;
        return;
    }

    if(m->state == MockWaitAck) {
        uint32_t ack = get_bits(m, bits, n);
        bool ok = (m->type == TYPE_MIM22 && ack == 0x19) || (m->type != TYPE_MIM22 && ack == 0x39);
        m->state = ok ? MockSession : MockDead;
        return;
    }

    if(m->state != MockSession) {
        return;
    }

    lprng_forward(&m->prng, 2);
    uint32_t cmd = get_bits(m, bits, n);
    on_cmd(m, cmd, n);
}

static void carrier(void* c, LegicCarrier s) {
    MockCard* m = c;

    if(s == LegicCarrierPause && m->carrier != LegicCarrierPause && m->n_pauses < MOCK_PAUSE_MAX) {
        m->pauses[m->n_pauses++] = m->clock;
    }

    if(s == LegicCarrierOn) {
        m->frame_end = m->clock;
    }

    m->carrier = s;
}

static void mode(void* c, LegicMode md) {
    MockCard* m = c;

    // A mode switch ends the pending reader frame.
    if(m->n_pauses > 0 && m->present) {
        end_of_frame(m);
    }

    if(md == LegicModeRx) {
        m->resp_pos = 0;
        m->last_sample = 0;
    }
}

static void field(void* c, LegicField f) {
    MockCard* m = c;

    m->field = f == LegicFieldOn;
    m->state = MockIdle;
    m->n_pauses = 0;
}

static bool rx_bit(void* c) {
    MockCard* m = c;
    uint32_t expect = m->last_sample ? m->last_sample + TAG_BIT_US : m->frame_end + TAG_WAIT_US;

    if((int32_t)(m->clock - expect) > SLOT_TOL_US || (int32_t)(expect - m->clock) > SLOT_TOL_US) {
        m->timing_errors++;
    }

    m->last_sample = m->clock;
    m->clock += 95;

    if(!m->present) {
        return false;
    }

    uint32_t pos = m->resp_pos++;

    // ACK is plain, but the keystream still runs per slot.
    if(m->resp_is_ack) {
        lprng_forward(&m->prng, 1);
        return pos + 1 == m->resp_len;
    }

    return pos < m->resp_len ? m->resp[pos] : 0;
}

void mock_init(MockCard* m, uint8_t type, MockPresence presence) {
    memset(m, 0, sizeof(*m));
    m->type = type;
    m->present = presence == MockPresent;
    m->carrier = LegicCarrierOn;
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
        .mode = mode,
        .carrier = carrier,
        .rx_bit = rx_bit,
    };
}
