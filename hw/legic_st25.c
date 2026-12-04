#include "legic_st25.h"
#include "../core/legic_wave.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_nfc.h>
#include <furi_hal_spi.h>
#include <lib/drivers/st25r3916.h>
#include <lib/drivers/st25r3916_reg.h>

#define FIELD_SETTLE_MS 5
#define TAG_BIT_US      100
#define RX_TAIL_US      50
#define WAVE_BYTES      320 // 2.3ms / 1.18us / 8, longest write frame
#define RX_FIFO_BYTES   512

// 4 subcarrier periods at 212 kHz.
#define RX_BIT_US_X10   189
#define SLOT_MIN_ONES   3 // of ~5 fifo bits per slot
// Delay from first subcarrier to RXS flag. Measured via Diag, tune here.
#define RXS_LATENCY_US  0

#define NO_RXS          INT32_MIN

struct LegicSt25 {
    LegicHw hw;
    uint32_t cyc_per_us;
    uint32_t last_cyc;
    uint32_t cyc_rem;
    uint32_t us;
    St25Dbg dbg;
};

static const FuriHalSpiBusHandle* spi(void) {
    return &furi_hal_spi_bus_handle_nfc;
}

// Accumulates cycle deltas so the us clock wraps at 2^32, not at CYCCNT/clock.
static uint32_t now_us(void* ctx) {
    LegicSt25* dev = ctx;
    uint32_t cyc = DWT->CYCCNT;

    dev->cyc_rem += cyc - dev->last_cyc;
    dev->last_cyc = cyc;
    dev->us += dev->cyc_rem / dev->cyc_per_us;
    dev->cyc_rem %= dev->cyc_per_us;

    return dev->us;
}

// Spin on the cycle counter. Wrap-safe via signed difference.
static void wait_until(void* ctx, uint32_t t_us) {
    while((int32_t)(t_us - now_us(ctx)) > 0) {
    }
}

// Poller init left a 424 kHz ISO15693 setup. Switch the stream mode to LEGIC.
static void config_stream(void) {
    st25r3916_write_reg(
        spi(),
        ST25R3916_REG_STREAM_MODE,
        ST25R3916_REG_STREAM_MODE_scf_sc212 | ST25R3916_REG_STREAM_MODE_scp_4pulses |
            ST25R3916_REG_STREAM_MODE_stx_848);
    st25r3916_clear_reg_bits(
        spi(),
        ST25R3916_REG_CORR_CONF2,
        ST25R3916_REG_CORR_CONF2_corr_s8 | ST25R3916_REG_CORR_CONF2_corr_s9);

    // No receiver mask after tx, the card answers after 330us.
    st25r3916_write_reg(spi(), ST25R3916_REG_MASK_RX_TIMER, 0);
}

static void field(void* ctx, LegicField state) {
    UNUSED(ctx);

    if(state == LegicFieldOff) {
        furi_hal_nfc_reset_mode();
        furi_hal_nfc_release();

        return;
    }

    furi_hal_nfc_acquire();
    furi_hal_nfc_set_mode(FuriHalNfcModePoller, FuriHalNfcTechIso15693);
    furi_hal_nfc_poller_field_on();
    config_stream();
    furi_delay_ms(FIELD_SETTLE_MS);
}

// FIFO is loaded early, the transmit command is the only SPI traffic at start_us.
static void tx(void* ctx, uint32_t bits, uint8_t len, uint32_t start_us) {
    uint8_t wave[WAVE_BYTES];
    size_t ticks = legic_wave(bits, len, wave, sizeof(wave));
    furi_check(ticks > 0);

    st25r3916_direct_cmd(spi(), ST25R3916_CMD_CLEAR_FIFO);
    st25r3916_get_irq(spi());
    // Armed before tx: the reply starts 330us after it, too soon to arm in rx().
    st25r3916_mask_irq(spi(), ~ST25R3916_IRQ_MASK_RXS);
    st25r3916_write_fifo(spi(), wave, ticks);

    wait_until(ctx, start_us);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSMIT_WITHOUT_CRC);
    wait_until(ctx, start_us + legic_tx_us(bits, len));
}

static bool irq_pin(void) {
    return furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);
}

// Majority vote of the fifo bits that fall inside a slot.
static uint64_t slots_from_fifo(
    const uint8_t* fifo,
    size_t fifo_bits,
    int32_t first_bit_us,
    uint8_t slots) {
    uint64_t raw = 0;

    for(uint8_t k = 0; k < slots; k++) {
        uint8_t ones = 0;

        for(size_t j = 0; j < fifo_bits; j++) {
            int32_t t = first_bit_us + (int32_t)(j * RX_BIT_US_X10 / 10);

            if(t < k * TAG_BIT_US || t >= (k + 1) * TAG_BIT_US) {
                continue;
            }

            ones += fifo[j / 8] >> (j % 8) & 1;
        }

        raw |= (uint64_t)(ones >= SLOT_MIN_ONES) << k;
    }

    return raw;
}

static void rx_dbg(
    LegicSt25* dev,
    int32_t rxs_us,
    uint32_t irq,
    const uint8_t* fifo,
    size_t bits) {
    dev->dbg.rxs_us = rxs_us;
    dev->dbg.irq = irq;
    dev->dbg.fifo_bits = bits;

    for(size_t i = 0; i < ST25_DBG_BYTES; i++) {
        dev->dbg.fifo[i] = i < (bits + 7) / 8 ? fifo[i] : 0;
    }
}

// Waits for the start-of-receive flag (IRQ pin), then reads the stream from the FIFO.
static uint64_t rx(void* ctx, uint8_t slots, uint32_t start_us) {
    LegicSt25* dev = ctx;
    uint32_t end_us = start_us + slots * TAG_BIT_US + RX_TAIL_US;
    int32_t rxs_us = NO_RXS;

    while((int32_t)(end_us - now_us(dev)) > 0) {
        if(rxs_us == NO_RXS && irq_pin()) {
            rxs_us = (int32_t)(now_us(dev) - start_us);
        }
    }

    // Unmasked read of what the chip flagged, even if the pin never rose.
    st25r3916_mask_irq(spi(), ST25R3916_IRQ_MASK_NONE);
    uint32_t irq = st25r3916_get_irq(spi());

    uint8_t fifo[RX_FIFO_BYTES];
    size_t bits = 0;
    bool got = st25r3916_read_fifo(spi(), fifo, sizeof(fifo), &bits);

    rx_dbg(dev, rxs_us, irq, fifo, got ? bits : 0);

    if(rxs_us == NO_RXS || !got) {
        return 0;
    }

    return slots_from_fifo(fifo, bits, rxs_us - RXS_LATENCY_US, slots);
}

LegicSt25* st25_alloc(void) {
    LegicSt25* dev = malloc(sizeof(LegicSt25));

    dev->cyc_per_us = furi_hal_cortex_instructions_per_microsecond();
    dev->last_cyc = DWT->CYCCNT;
    dev->cyc_rem = 0;
    dev->us = 0;
    dev->dbg = (St25Dbg){.rxs_us = NO_RXS};
    dev->hw = (LegicHw){
        .ctx = dev,
        .now_us = now_us,
        .wait_until = wait_until,
        .field = field,
        .tx = tx,
        .rx = rx,
    };

    return dev;
}

void st25_free(LegicSt25* dev) {
    free(dev);
}

const LegicHw* st25_hw(LegicSt25* dev) {
    return &dev->hw;
}

const St25Dbg* st25_dbg(const LegicSt25* dev) {
    return &dev->dbg;
}
