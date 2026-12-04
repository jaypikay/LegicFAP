#include "legic_st25.h"
#include "../core/legic_wave.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_nfc.h>
#include <furi_hal_spi.h>
#include <lib/drivers/st25r3916.h>
#include <lib/drivers/st25r3916_reg.h>

#define FIELD_SETTLE_MS 30 // the first ~25ms after wake receive nothing (Diag)
#define TAG_BIT_US      100
#define WAVE_BYTES      320 // 2.3ms / 1.18us / 8, longest write frame

// Sample the middle of each slot: the card switches at the edges.
#define SLOT_GUARD_US   10
// Settled (30 ms after field on), a '1' slot gives 41-116 edges and a '0' slot
// 0-11 (residual noise). Verified on read replies: raw 5DF = UID byte 79.
// Before it settled, a weak '1' gave only 7, so do not shorten FIELD_SETTLE_MS.
#define SLOT_MIN_EDGES  24

// No-response timer counts in 64/fc = 4.72us steps.
#define TIMER_STEP_NS   4720
#define NRT_US          7000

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

    // No chip interrupts are used: the core times frames and rx samples the pin.
    st25r3916_get_irq(spi());
    st25r3916_mask_irq(spi(), ST25R3916_IRQ_MASK_ALL);

    furi_delay_ms(FIELD_SETTLE_MS);
}

// FIFO is loaded early, the transmit command is the only SPI traffic at start_us.
static void tx(void* ctx, uint32_t bits, uint8_t len, uint32_t start_us) {
    uint8_t wave[WAVE_BYTES];
    size_t ticks = legic_wave(bits, len, wave, sizeof(wave));
    furi_check(ticks > 0);

    st25r3916_direct_cmd(spi(), ST25R3916_CMD_CLEAR_FIFO);
    st25r3916_write_fifo(spi(), wave, ticks);

    wait_until(ctx, start_us);

    LegicSt25* dev = ctx;
    int32_t late = (int32_t)(now_us(ctx) - start_us);
    dev->dbg.tx_late_us = MAX(dev->dbg.tx_late_us, late);

    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSMIT_WITHOUT_CRC);
    wait_until(ctx, start_us + legic_tx_us(bits, len));
}

static bool pin_high(const GpioPin* pin) {
    return furi_hal_gpio_read(pin);
}

// The chip's own interrupt would fire at up to 424 kHz in transparent mode.
// SCLK enables the receiver in transparent mode: floating it received poorly.
static void enter_transparent(void) {
    furi_hal_gpio_disable_int_callback(&gpio_nfc_irq_rfid_pull);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSPARENT_MODE);
    furi_hal_spi_bus_handle_deinit(spi());

    furi_hal_gpio_init(&gpio_spi_r_miso, GpioModeInput, GpioPullNo, GpioSpeedVeryHigh);
    furi_hal_gpio_write(&gpio_spi_r_sck, true);
    furi_hal_gpio_init(&gpio_spi_r_sck, GpioModeOutputPushPull, GpioPullNo, GpioSpeedVeryHigh);
}

static void leave_transparent(void) {
    furi_hal_spi_bus_handle_init(spi());
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_STOP);
    furi_hal_gpio_enable_int_callback(&gpio_nfc_irq_rfid_pull);
}

// Counts demodulator edges on MISO over the middle of one slot. 1 = subcarrier.
// The IRQ pin never toggled in Diag, so it is not sampled. Edge counts of the
// first slots are kept for Diag.
static bool sample_slot(LegicSt25* dev, uint8_t slot, uint32_t slot_start_us) {
    wait_until(dev, slot_start_us + SLOT_GUARD_US);

    uint32_t end = DWT->CYCCNT + (TAG_BIT_US - 2 * SLOT_GUARD_US) * dev->cyc_per_us;
    bool last = pin_high(&gpio_spi_r_miso);
    uint16_t edges = 0;

    while((int32_t)(end - DWT->CYCCNT) > 0) {
        bool level = pin_high(&gpio_spi_r_miso);

        edges += level != last;
        last = level;
    }

    if(slot < ST25_DBG_SLOTS) {
        dev->dbg.edges[slot] = edges;
    }

    return edges >= SLOT_MIN_EDGES;
}

static uint64_t rx(void* ctx, uint8_t slots, uint32_t start_us) {
    LegicSt25* dev = ctx;
    uint64_t raw = 0;

    memset(dev->dbg.edges, 0, sizeof(dev->dbg.edges));
    enter_transparent();

    for(uint8_t k = 0; k < slots; k++) {
        raw |= (uint64_t)sample_slot(dev, k, start_us + k * TAG_BIT_US) << k;
    }

    leave_transparent();

    return raw;
}

LegicSt25* st25_alloc(void) {
    LegicSt25* dev = malloc(sizeof(LegicSt25));

    dev->cyc_per_us = furi_hal_cortex_instructions_per_microsecond();
    dev->last_cyc = DWT->CYCCNT;
    dev->cyc_rem = 0;
    dev->us = 0;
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
    free(dev);
}

const LegicHw* st25_hw(LegicSt25* dev) {
    return &dev->hw;
}

const St25Dbg* st25_dbg(const LegicSt25* dev) {
    return &dev->dbg;
}
