#include "legic_st25.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_nfc.h>
#include <furi_hal_spi.h>
#include <lib/drivers/st25r3916.h>
#include <lib/drivers/st25r3916_reg.h>

#define RX_WINDOW_US    95
#define RX_EDGE_MIN     20 // 212 kHz * ~95us = ~20 edges when subcarrier present
#define FIELD_SETTLE_MS 5

// MOSI low pauses the field. Confirmed with hf legic sim: L decodes IV 0x01.
#define PAUSE_LEVEL false

/*
 *  Transparent mode pin roles:
 *    MOSI -> modulation (pause)
 *    SCLK -> receiver enable
 *    MISO <- demodulated RX
 *    IRQ  <- demodulated RX (tapped elsewhere in the chain)
 */
struct LegicSt25 {
    LegicHw hw;
    uint32_t cyc_per_us;
    uint32_t last_cyc;
    uint32_t cyc_rem;
    uint32_t us;
    St25RxCfg cfg;
    St25RxPin rx_pin;
    uint16_t edges[St25RxPinNum][ST25_EDGE_LOG];
    uint8_t n_edges;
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

// Receiver register tweaks per variant. Base config comes from the ISO15693 poller.
static void apply_cfg(St25RxCfg cfg) {
    // The ISO15693 poller leaves the receiver on a 424 kHz subcarrier. LEGIC is 212 kHz.
    st25r3916_write_reg(
        spi(),
        ST25R3916_REG_STREAM_MODE,
        ST25R3916_REG_STREAM_MODE_scf_sc212 | ST25R3916_REG_STREAM_MODE_scp_4pulses |
            ST25R3916_REG_STREAM_MODE_stx_106);
    st25r3916_clear_reg_bits(
        spi(),
        ST25R3916_REG_CORR_CONF2,
        ST25R3916_REG_CORR_CONF2_corr_s8 | ST25R3916_REG_CORR_CONF2_corr_s9);

    if(cfg == St25RxLf) {
        st25r3916_set_reg_bits(spi(), ST25R3916_REG_RX_CONF3, ST25R3916_REG_RX_CONF3_lf_en);
    }

    if(cfg == St25RxNoAgc) {
        st25r3916_clear_reg_bits(
            spi(),
            ST25R3916_REG_RX_CONF2,
            ST25R3916_REG_RX_CONF2_agc_en | ST25R3916_REG_RX_CONF2_sqm_dyn);
    }

    if(cfg == St25RxPm) {
        st25r3916_set_reg_bits(spi(), ST25R3916_REG_RX_CONF1, ST25R3916_REG_RX_CONF1_ch_sel_PM);
    }
}

static bool sclk_level(St25RxCfg cfg, LegicMode m) {
    if(cfg == St25RxSclkHigh) {
        return true;
    }

    if(cfg == St25RxSclkLow) {
        return false;
    }

    return m == LegicModeRx;
}

static void enter_transparent(const LegicSt25* dev) {
    apply_cfg(dev->cfg);
    st25r3916_set_reg_bits(
        spi(),
        ST25R3916_REG_OP_CONTROL,
        ST25R3916_REG_OP_CONTROL_en | ST25R3916_REG_OP_CONTROL_rx_en |
            ST25R3916_REG_OP_CONTROL_tx_en);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSPARENT_MODE);
    furi_hal_spi_bus_handle_deinit(spi());

    // Field on, receiver in its tx state until the first rx slot.
    furi_hal_gpio_write(&gpio_spi_r_mosi, !PAUSE_LEVEL);
    furi_hal_gpio_init(&gpio_spi_r_mosi, GpioModeOutputPushPull, GpioPullNo, GpioSpeedVeryHigh);
    furi_hal_gpio_write(&gpio_spi_r_sck, sclk_level(dev->cfg, LegicModeTx));
    furi_hal_gpio_init(&gpio_spi_r_sck, GpioModeOutputPushPull, GpioPullNo, GpioSpeedVeryHigh);

    furi_hal_gpio_init(&gpio_spi_r_miso, GpioModeInput, GpioPullNo, GpioSpeedVeryHigh);
    furi_hal_gpio_init(&gpio_nfc_irq_rfid_pull, GpioModeInput, GpioPullNo, GpioSpeedVeryHigh);
}

static void leave_transparent(void) {
    furi_hal_gpio_write(&gpio_spi_r_sck, false);
    furi_hal_spi_bus_handle_init(spi());
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_STOP);
}

static void field(void* ctx, LegicField state) {
    LegicSt25* dev = ctx;

    if(state == LegicFieldOff) {
        leave_transparent();
        furi_hal_nfc_reset_mode();
        furi_hal_nfc_release();

        return;
    }

    furi_hal_nfc_acquire();
    furi_hal_nfc_set_mode(FuriHalNfcModePoller, FuriHalNfcTechIso15693);
    furi_hal_nfc_poller_field_on();
    furi_delay_ms(FIELD_SETTLE_MS);
    dev->n_edges = 0;
    enter_transparent(dev);
}

// SCLK gates the receiver. Off during TX so pauses don't saturate it.
static void mode(void* ctx, LegicMode m) {
    LegicSt25* dev = ctx;

    furi_hal_gpio_write(&gpio_spi_r_sck, sclk_level(dev->cfg, m));
}

static void carrier(void* ctx, LegicCarrier state) {
    LegicSt25* dev = ctx;

    UNUSED(dev);

    bool pause = state == LegicCarrierPause;
    furi_hal_gpio_write(&gpio_spi_r_mosi, pause ? PAUSE_LEVEL : !PAUSE_LEVEL);
}

// Counts demodulator edges on MISO and IRQ: 212 kHz subcarrier toggles, silence doesn't.
static bool rx_bit(void* ctx) {
    LegicSt25* dev = ctx;
    uint32_t end = now_us(ctx) + RX_WINDOW_US;
    bool last_miso = furi_hal_gpio_read(&gpio_spi_r_miso);
    bool last_irq = furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);
    uint16_t edges[St25RxPinNum] = {0};

    while((int32_t)(end - now_us(dev)) > 0) {
        bool miso = furi_hal_gpio_read(&gpio_spi_r_miso);
        bool irq = furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);

        edges[St25RxMiso] += miso != last_miso;
        edges[St25RxIrq] += irq != last_irq;
        last_miso = miso;
        last_irq = irq;
    }

    if(dev->n_edges < ST25_EDGE_LOG) {
        dev->edges[St25RxMiso][dev->n_edges] = edges[St25RxMiso];
        dev->edges[St25RxIrq][dev->n_edges] = edges[St25RxIrq];
        dev->n_edges++;
    }

    return edges[dev->rx_pin] >= RX_EDGE_MIN;
}

LegicSt25* st25_alloc(void) {
    LegicSt25* dev = malloc(sizeof(LegicSt25));

    dev->cfg = St25RxGated;
    dev->rx_pin = St25RxMiso;
    dev->last_cyc = DWT->CYCCNT;
    dev->cyc_rem = 0;
    dev->us = 0;
    dev->n_edges = 0;
    dev->cyc_per_us = furi_hal_cortex_instructions_per_microsecond();
    dev->hw = (LegicHw){
        .ctx = dev,
        .now_us = now_us,
        .wait_until = wait_until,
        .field = field,
        .mode = mode,
        .carrier = carrier,
        .rx_bit = rx_bit,
    };

    return dev;
}

void st25_free(LegicSt25* dev) {
    free(dev);
}

const LegicHw* st25_hw(LegicSt25* dev) {
    return &dev->hw;
}

void st25_set_cfg(LegicSt25* dev, St25RxCfg cfg) {
    dev->cfg = cfg;
}

void st25_set_rx(LegicSt25* dev, St25RxPin pin) {
    dev->rx_pin = pin;
}

const uint16_t* st25_edges(const LegicSt25* dev, St25RxPin pin) {
    return dev->edges[pin];
}
