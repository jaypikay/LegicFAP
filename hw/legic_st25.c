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

// Level on MOSI that makes the field pause. Verify with a scope.
#define PAUSE_LEVEL true

struct LegicSt25 {
    LegicHw hw;
    uint32_t cyc_per_us;
};

static const FuriHalSpiBusHandle* spi(void) {
    return &furi_hal_spi_bus_handle_nfc;
}

static uint32_t now_us(void* ctx) {
    LegicSt25* dev = ctx;

    return DWT->CYCCNT / dev->cyc_per_us;
}

// Spin on the cycle counter. Wrap-safe via signed difference.
static void wait_until(void* ctx, uint32_t t_us) {
    while((int32_t)(t_us - now_us(ctx)) > 0) {
    }
}

static void enter_transparent(void) {
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSPARENT_MODE);
    furi_hal_spi_bus_handle_deinit(spi());

    furi_hal_gpio_write(&gpio_spi_r_mosi, !PAUSE_LEVEL);
    furi_hal_gpio_init(&gpio_spi_r_mosi, GpioModeOutputPushPull, GpioPullNo, GpioSpeedVeryHigh);
    furi_hal_gpio_init(&gpio_nfc_irq_rfid_pull, GpioModeInput, GpioPullNo, GpioSpeedVeryHigh);
}

static void leave_transparent(void) {
    furi_hal_spi_bus_handle_init(spi());
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_STOP);
}

static void field(void* ctx, LegicField state) {
    UNUSED(ctx);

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
    enter_transparent();
}

// Same RF setup for TX and RX, so nothing to switch.
static void mode(void* ctx, LegicMode m) {
    UNUSED(ctx);
    UNUSED(m);
}

static void carrier(void* ctx, LegicCarrier state) {
    UNUSED(ctx);

    bool pause = state == LegicCarrierPause;
    furi_hal_gpio_write(&gpio_spi_r_mosi, pause ? PAUSE_LEVEL : !PAUSE_LEVEL);
}

// Counts demodulator edges: 212 kHz subcarrier toggles, silence doesn't.
static bool rx_bit(void* ctx) {
    LegicSt25* dev = ctx;
    uint32_t end = now_us(ctx) + RX_WINDOW_US;
    bool last = furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);
    uint32_t edges = 0;

    while((int32_t)(end - now_us(dev)) > 0) {
        bool level = furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);

        if(level != last) {
            edges++;
        }

        last = level;
    }

    return edges >= RX_EDGE_MIN;
}

LegicSt25* st25_alloc(void) {
    LegicSt25* dev = malloc(sizeof(LegicSt25));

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
