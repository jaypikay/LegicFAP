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
#define BURST_BYTES     128 // 9.7ms of FIFO bits, longer than any reply

// Delay from the card's first subcarrier to the pin being seen high.
// Measured: bursts at slot 0 and slot 3 were seen at 44 and 342 us.
#define RXS_LATENCY_US  43

#define NO_RXS          INT32_MIN

// No-response timer counts in 64/fc = 4.72us steps.
#define TIMER_STEP_NS   4720
#define NRT_US          7000 // longest wait: 60-slot write ACK + margin

// TXE is not needed: the core times frames.
#define RX_IRQS (ST25R3916_IRQ_MASK_RXS | ST25R3916_IRQ_MASK_RXE)

struct LegicSt25 {
    LegicHw hw;
    uint32_t cyc_per_us;
    uint32_t last_cyc;
    uint32_t cyc_rem;
    uint32_t us;
    uint8_t* burst_buf;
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

static uint16_t timer_steps(uint32_t us) {
    return us * 1000 / TIMER_STEP_NS;
}

// Poller init left a 424 kHz ISO15693 setup. Switch the stream mode to LEGIC.
// The mask-receive timer stays at the chip default: any value we set broke rx.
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

    // 64/fc timer steps, no EMV mode.
    st25r3916_clear_reg_bits(
        spi(),
        ST25R3916_REG_TIMER_EMV_CONTROL,
        ST25R3916_REG_TIMER_EMV_CONTROL_mrt_step | ST25R3916_REG_TIMER_EMV_CONTROL_nrt_emv |
            ST25R3916_REG_TIMER_EMV_CONTROL_nrt_step);

    uint16_t nrt = timer_steps(NRT_US);
    st25r3916_write_reg(spi(), ST25R3916_REG_NO_RESPONSE_TIMER1, nrt >> 8);
    st25r3916_write_reg(spi(), ST25R3916_REG_NO_RESPONSE_TIMER2, nrt & 0xFF);

    // AGC and squelch on: the chip received nothing (hardware Diag run).
    st25r3916_clear_reg_bits(
        spi(),
        ST25R3916_REG_RX_CONF2,
        ST25R3916_REG_RX_CONF2_agc_en | ST25R3916_REG_RX_CONF2_sqm_dyn);
}

static void field(void* ctx, LegicField state) {
    UNUSED(ctx);

    // Same bracket as Momentum's NFC worker: the HAL parks the chip in low-power
    // mode between users, with the oscillator off and the IRQ pin set to analog.
    if(state == LegicFieldOff) {
        furi_hal_nfc_reset_mode();
        furi_hal_nfc_low_power_mode_start();
        furi_hal_nfc_release();

        return;
    }

    furi_hal_nfc_acquire();
    furi_hal_nfc_low_power_mode_stop();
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
    st25r3916_mask_irq(spi(), ~RX_IRQS);
    st25r3916_write_fifo(spi(), wave, ticks);

    wait_until(ctx, start_us);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSMIT_WITHOUT_CRC);
    wait_until(ctx, start_us + legic_tx_us(bits, len));
}

static bool irq_pin(void) {
    return furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);
}

static void log_burst(LegicSt25* dev, int32_t t_us, const uint8_t* data, size_t bytes) {
    if(dev->dbg.n_bursts >= ST25_DBG_BURSTS) {
        return;
    }

    St25Burst* b = &dev->dbg.bursts[dev->dbg.n_bursts++];
    b->t_us = t_us;
    b->bits = bytes * 8;

    for(size_t i = 0; i < ST25_DBG_BYTES; i++) {
        b->data[i] = i < bytes ? data[i] : 0;
    }
}

// Where a burst starts in time and where it ends in the FIFO.
typedef struct {
    int32_t t_us;
    uint8_t end_byte;
} BurstMark;

static uint8_t fifo_count(void) {
    uint8_t n = 0;
    st25r3916_read_reg(spi(), ST25R3916_REG_FIFO_STATUS1, &n);

    return n;
}

/*
 *  tag:   |1.........|0|0|1.........|1.........|0|   reply bits (100us each)
 *  chip:  [burst 1  ]       [burst 2           ]    RXS ... RXE per burst
 *
 *  The chip ends a reception when the subcarrier stops, so a reply with silent
 *  slots arrives as several bursts, each a whole number of FIFO bytes. While the
 *  chip is busy with SPI it misses subcarrier, so servicing is two one-byte reads
 *  (interrupt flags, FIFO count) plus a re-arm command. The FIFO is read once
 *  after the window and split at the recorded byte counts.
 */
static uint64_t rx(void* ctx, uint8_t slots, uint32_t start_us) {
    LegicSt25* dev = ctx;
    uint32_t end_us = start_us + slots * TAG_BIT_US + RX_TAIL_US;
    BurstMark marks[ST25_DBG_BURSTS];
    uint8_t n_marks = 0;
    int32_t rxs_us = NO_RXS;
    uint32_t irq = 0;

    // Drop the chip's reaction to our own tx tail. The reply is 330us away.
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_CLEAR_FIFO);
    st25r3916_get_irq(spi());

    while((int32_t)(end_us - now_us(dev)) > 0) {
        if(!irq_pin()) {
            continue;
        }

        int32_t t = (int32_t)(now_us(dev) - start_us);
        uint8_t flags = 0;
        st25r3916_read_reg(spi(), ST25R3916_REG_IRQ_MAIN, &flags);
        irq |= flags;

        if(rxs_us == NO_RXS && (flags & ST25R3916_IRQ_MASK_RXS)) {
            rxs_us = t;
        }

        if(!(flags & ST25R3916_IRQ_MASK_RXE) || rxs_us == NO_RXS) {
            continue;
        }

        st25r3916_direct_cmd(spi(), ST25R3916_CMD_UNMASK_RECEIVE_DATA);

        if(n_marks < ST25_DBG_BURSTS) {
            marks[n_marks++] = (BurstMark){rxs_us, fifo_count()};
        }

        rxs_us = NO_RXS;
    }

    // Burst still open at the end of the window.
    if(rxs_us != NO_RXS && n_marks < ST25_DBG_BURSTS) {
        marks[n_marks++] = (BurstMark){rxs_us, fifo_count()};
    }

    dev->dbg.irq = irq;
    dev->dbg.n_bursts = 0;
    st25r3916_mask_irq(spi(), ST25R3916_IRQ_MASK_ALL);

    size_t bits = 0;

    if(!st25r3916_read_fifo(spi(), dev->burst_buf, BURST_BYTES, &bits)) {
        return 0;
    }

    uint64_t raw = 0;
    uint8_t from = 0;

    for(uint8_t i = 0; i < n_marks; i++) {
        uint8_t to = MIN(marks[i].end_byte, (uint8_t)((bits + 7) / 8));

        if(to <= from) {
            continue;
        }

        log_burst(dev, marks[i].t_us, &dev->burst_buf[from], to - from);
        raw |= legic_burst_slots(
            &dev->burst_buf[from], (to - from) * 8, marks[i].t_us - RXS_LATENCY_US, slots);
        from = to;
    }

    return raw;
}

LegicSt25* st25_alloc(void) {
    LegicSt25* dev = malloc(sizeof(LegicSt25));

    dev->cyc_per_us = furi_hal_cortex_instructions_per_microsecond();
    dev->last_cyc = DWT->CYCCNT;
    dev->cyc_rem = 0;
    dev->us = 0;
    dev->burst_buf = malloc(BURST_BYTES);
    dev->dbg = (St25Dbg){0};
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
    free(dev->burst_buf);
    free(dev);
}

const LegicHw* st25_hw(LegicSt25* dev) {
    return &dev->hw;
}

const St25Dbg* st25_dbg(const LegicSt25* dev) {
    return &dev->dbg;
}
