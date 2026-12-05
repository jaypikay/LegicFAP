#include "legic_st25.h"
#include "../core/legic_wave.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_nfc.h>
#include <furi_hal_spi.h>
#include <lib/drivers/st25r3916.h>
#include <lib/drivers/st25r3916_reg.h>
#include <stm32wbxx_ll_gpio.h>

// A card keeps its session through a short field gap and then reads the next
// IV as a command (Dump reconnects every 32 bytes). Keep the field off this long.
#define FIELD_OFF_MIN_MS 50
#define FIELD_SETTLE_MS 100 // after wake the receiver needs time; 5ms failed, 30ms mostly worked
#define TAG_BIT_US      100
#define WAVE_BYTES      64 // 2.3ms / 4.72us / 8, longest write frame
// Chip delay from the end of the transmit command to the first tick on air. Unmeasured.
#define TX_START_US     2

#define MAX_BINS LEGIC_BINS(LEGIC_MAX_SLOTS)
#define PHASE_KINDS 3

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
    __FuriCriticalInfo crit;
    uint16_t* cum; // running edge totals per bin, see legic_bin_slots
    // Reply timing found this session, per reply length (type, read, ACK): the
    // phase relative to our frame end differs between frame lengths.
    int8_t phase[PHASE_KINDS];
    uint16_t* first_cum; // copy of the first rx's bins, for Diag
    size_t first_n;
    St25RxVar var;
    uint32_t field_off_tick; // furi tick when the field last went off, 0 = never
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
static void config_rx_var(St25RxVar var) {
    static const uint8_t hz[St25RxVarNum] = {
        [St25RxHz60_200] = ST25R3916_REG_RX_CONF1_hz_60_200khz,
        [St25RxHz40_80] = ST25R3916_REG_RX_CONF1_hz_40_80khz,
        [St25RxHz60_400] = ST25R3916_REG_RX_CONF1_hz_60_400khz,
        [St25RxHz60_200Mixer] = ST25R3916_REG_RX_CONF1_hz_60_200khz,
    };

    if(var != St25RxIso15693 && var != St25RxMixer) {
        st25r3916_change_reg_bits(spi(), ST25R3916_REG_RX_CONF1, ST25R3916_REG_RX_CONF1_hz_mask, hz[var]);
    }

    if(var == St25RxMixer || var == St25RxHz60_200Mixer) {
        st25r3916_set_reg_bits(spi(), ST25R3916_REG_RX_CONF2, ST25R3916_REG_RX_CONF2_amd_sel_mixer);
    }
}

static void config_stream(void) {
    st25r3916_write_reg(
        spi(),
        ST25R3916_REG_STREAM_MODE,
        ST25R3916_REG_STREAM_MODE_scf_sc212 | ST25R3916_REG_STREAM_MODE_scp_4pulses |
            ST25R3916_REG_STREAM_MODE_stx_212);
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

// Interrupts are off while the field is on: one late frame (USB, SysTick)
// shifts the card's keystream and ends the session. Hardware: a 340us gap
// after a reply desynced the sim; it needs < ~297us. Keep field-on short.
static void field(void* ctx, LegicField state) {
    LegicSt25* dev = ctx;

    // Same bracket as Momentum's NFC worker: the HAL parks the chip in low-power
    // mode between users, with the oscillator off and the IRQ pin set to analog.
    if(state == LegicFieldOff) {
        __furi_critical_exit(dev->crit);
        furi_hal_nfc_reset_mode();
        furi_hal_nfc_low_power_mode_start();
        furi_hal_nfc_release();
        dev->field_off_tick = furi_get_tick();

        return;
    }

    uint32_t off_ms = furi_get_tick() - dev->field_off_tick;

    if(dev->field_off_tick && off_ms < FIELD_OFF_MIN_MS) {
        furi_delay_ms(FIELD_OFF_MIN_MS - off_ms);
    }

    furi_hal_nfc_acquire();
    furi_hal_nfc_low_power_mode_stop();
    furi_hal_nfc_set_mode(FuriHalNfcModePoller, FuriHalNfcTechIso15693);
    furi_hal_nfc_poller_field_on();
    config_stream();
    config_rx_var(dev->var);

    // No chip interrupts are used: the core times frames and rx samples the pin.
    st25r3916_get_irq(spi());
    st25r3916_mask_irq(spi(), ST25R3916_IRQ_MASK_ALL);

    furi_delay_ms(FIELD_SETTLE_MS);
    dev->dbg.n_tx = 0;
    dev->dbg.n_rx = 0;
    memset(dev->phase, LEGIC_PHASE_NONE, sizeof(dev->phase));
    dev->first_n = 0;
    dev->crit = __furi_critical_enter();
}

// FIFO is loaded early, the transmit command is the only SPI traffic at start_us.
// Waits for the real end of the frame: rx must not switch modes while the chip
// still sends the final pause, or the card misses the end of the frame.
static uint32_t tx(void* ctx, uint32_t bits, uint8_t len, uint32_t start_us) {
    LegicSt25* dev = ctx;
    uint32_t entered = now_us(ctx);
    uint8_t wave[WAVE_BYTES];
    size_t ticks = legic_wave(bits, len, wave, sizeof(wave));
    furi_check(ticks > 0);

    st25r3916_direct_cmd(spi(), ST25R3916_CMD_CLEAR_FIFO);
    st25r3916_write_fifo(spi(), wave, ticks);

    if(dev->dbg.n_tx < ST25_DBG_TX) {
        dev->dbg.tx_slack_us[dev->dbg.n_tx] = (int16_t)(int32_t)(start_us - entered);
        dev->dbg.tx_prep_us[dev->dbg.n_tx] = (int16_t)(int32_t)(now_us(ctx) - entered);
        dev->dbg.n_tx++;
    }

    wait_until(ctx, start_us);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSMIT_WITHOUT_CRC);

    uint32_t sent = now_us(ctx);
    dev->dbg.tx_late_us = MAX(dev->dbg.tx_late_us, (int32_t)(sent - start_us));

    uint32_t end = sent + TX_START_US + legic_tx_us(bits, len);
    wait_until(ctx, end);

    return end;
}

static bool pin_high(const GpioPin* pin) {
    return furi_hal_gpio_read(pin);
}

// The chip's own interrupt would fire at up to 424 kHz in transparent mode.
// Pin mode switches by register: the HAL's gpio_init takes ~10us per pin and
// the transparent-mode exit sits in the 220us gap. The SPI alternate function
// stays set, so switching MODER back is enough.
static void pin_mode(const GpioPin* pin, uint32_t mode) {
    LL_GPIO_SetPinMode(pin->port, pin->pin, mode);
}

/*
 *  In transparent mode MOSI modulates the field directly (high = pause, seen by
 *  the Proxmark sim as an extra bit; Momentum's own transparent setup also
 *  holds it low). Any stray pause makes the card see a frame start and drop
 *  the session, so MOSI is a GPIO held low (carrier on) from right after the
 *  command until transparent mode ends, and transparent mode is ended by CS
 *  while MOSI is still held.
 *
 *    MOSI  SPI | GPIO low ...................... | SPI
 *    CS    cmd |                                 |_|  (exit) then SPI pins back
 *    SCLK  SPI | GPIO high (receiver enable)     | SPI
 */
static void enter_transparent(void) {
    furi_hal_gpio_disable_int_callback(&gpio_nfc_irq_rfid_pull);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSPARENT_MODE);

    furi_hal_gpio_write(&gpio_spi_r_mosi, false);
    pin_mode(&gpio_spi_r_mosi, LL_GPIO_MODE_OUTPUT);
    furi_hal_gpio_write(&gpio_spi_r_sck, true);
    pin_mode(&gpio_spi_r_sck, LL_GPIO_MODE_OUTPUT);
    pin_mode(&gpio_spi_r_miso, LL_GPIO_MODE_INPUT);
}

static void leave_transparent(void) {
    furi_hal_gpio_write(&gpio_nfc_cs, false);
    furi_hal_gpio_write(&gpio_nfc_cs, true);

    pin_mode(&gpio_spi_r_miso, LL_GPIO_MODE_ALTERNATE);
    pin_mode(&gpio_spi_r_mosi, LL_GPIO_MODE_ALTERNATE);
    pin_mode(&gpio_spi_r_sck, LL_GPIO_MODE_ALTERNATE);
    furi_hal_gpio_enable_int_callback(&gpio_nfc_irq_rfid_pull);
}

// Counts demodulator edges on MISO in LEGIC_BIN_US bins from first_us on, as
// running totals. The core recovers the slot grid from these.
static void capture_bins(LegicSt25* dev, uint32_t first_us, size_t n) {
    uint32_t bin_cyc = LEGIC_BIN_US * dev->cyc_per_us;
    uint16_t total = 0;

    wait_until(dev, first_us);

    uint32_t t = DWT->CYCCNT;
    bool last = pin_high(&gpio_spi_r_miso);
    dev->cum[0] = 0;

    for(size_t i = 0; i < n; i++) {
        t += bin_cyc;

        while((int32_t)(t - DWT->CYCCNT) > 0) {
            bool level = pin_high(&gpio_spi_r_miso);

            total += level != last;
            last = level;
        }

        dev->cum[i + 1] = total;
    }
}

static uint64_t rx(void* ctx, uint8_t slots, uint32_t start_us) {
    LegicSt25* dev = ctx;
    size_t n = LEGIC_BINS(slots);
    uint16_t edges[LEGIC_MAX_SLOTS];

    enter_transparent();
    capture_bins(dev, start_us - LEGIC_BIN_LEAD_US, n);

    uint32_t t0 = now_us(dev);
    leave_transparent();
    uint32_t t1 = now_us(dev);
    int8_t* phase = &dev->phase[slots <= 6 ? 0 : slots <= 12 ? 1 : 2];

    // A full phase search over 12 slots does not fit in the 220us gap. Start
    // from the type reply's phase: it differs by a few us at most.
    if(*phase == LEGIC_PHASE_NONE) {
        *phase = dev->phase[0];
    }

    uint64_t raw = legic_bin_slots(dev->cum, n, slots, phase, edges);
    dev->dbg.phase = *phase;

    if(dev->first_n == 0) {
        memcpy(dev->first_cum, dev->cum, (n + 1) * sizeof(dev->cum[0]));
        dev->first_n = n;
    }
    uint32_t t2 = now_us(dev);

    dev->dbg.leave_us = MAX(dev->dbg.leave_us, (int32_t)(t1 - t0));
    dev->dbg.decode_us = MAX(dev->dbg.decode_us, (int32_t)(t2 - t1));

    if(dev->dbg.n_rx < ST25_DBG_TX) {
        dev->dbg.rx_decode_us[dev->dbg.n_rx++] = (int16_t)(t2 - t1);
    }
    memcpy(dev->dbg.edges, edges, MIN(slots, ST25_DBG_SLOTS) * sizeof(edges[0]));

    return raw;
}

LegicSt25* st25_alloc(void) {
    LegicSt25* dev = malloc(sizeof(LegicSt25));
    dev->cum = malloc((MAX_BINS + 1) * sizeof(uint16_t));
    dev->first_cum = malloc((MAX_BINS + 1) * sizeof(uint16_t));
    dev->first_n = 0;
    dev->var = St25RxIso15693;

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
    free(dev->cum);
    free(dev->first_cum);
    free(dev);
}

const LegicHw* st25_hw(LegicSt25* dev) {
    return &dev->hw;
}

const St25Dbg* st25_dbg(const LegicSt25* dev) {
    return &dev->dbg;
}

size_t st25_first_bins(const LegicSt25* dev, const uint16_t** cum) {
    *cum = dev->first_cum;

    return dev->first_n;
}

void st25_set_var(LegicSt25* dev, St25RxVar var) {
    dev->var = var;
}

/*
 *  Listener transparent mode, as Momentum's ISO15693 listener sets it up:
 *    IRQ pin <- reader signal demodulated by the chip
 *    MOSI    -> tag load modulation (we toggle it at 212 kHz for a '1')
 */
static void listen_on(void) {
    furi_hal_nfc_acquire();
    furi_hal_nfc_low_power_mode_stop();

    st25r3916_change_reg_bits(
        spi(),
        ST25R3916_REG_MODE,
        ST25R3916_REG_MODE_om_mask | ST25R3916_REG_MODE_tr_am,
        ST25R3916_REG_MODE_om_targ_nfca | ST25R3916_REG_MODE_tr_am_ook);
    st25r3916_change_reg_bits(
        spi(), ST25R3916_REG_OP_CONTROL, ST25R3916_REG_OP_CONTROL_rx_en, ST25R3916_REG_OP_CONTROL_rx_en);
    st25r3916_change_reg_bits(
        spi(), ST25R3916_REG_MODE, ST25R3916_REG_MODE_targ, ST25R3916_REG_MODE_targ_targ);

    // Receiver as the ISO15693 listener leaves it (see Momentum furi_hal_nfc_iso15693.c).
    st25r3916_write_reg(
        spi(),
        ST25R3916_REG_RX_CONF1,
        ST25R3916_REG_RX_CONF1_z12k | ST25R3916_REG_RX_CONF1_h80 | ST25R3916_REG_RX_CONF1_lp_600khz);
    st25r3916_write_reg(
        spi(),
        ST25R3916_REG_RX_CONF2,
        ST25R3916_REG_RX_CONF2_agc6_3 | ST25R3916_REG_RX_CONF2_agc_m |
            ST25R3916_REG_RX_CONF2_agc_en | ST25R3916_REG_RX_CONF2_sqm_dyn);
    st25r3916_write_reg(spi(), ST25R3916_REG_RX_CONF3, 0x00);
    st25r3916_write_reg(spi(), ST25R3916_REG_RX_CONF4, 0x00);
    st25r3916_write_reg(
        spi(),
        ST25R3916_REG_CORR_CONF1,
        ST25R3916_REG_CORR_CONF1_corr_s0 | ST25R3916_REG_CORR_CONF1_corr_s1 |
            ST25R3916_REG_CORR_CONF1_corr_s4);
    st25r3916_write_reg(spi(), ST25R3916_REG_CORR_CONF2, ST25R3916_REG_CORR_CONF2_corr_s8);

    st25r3916_get_irq(spi());
    st25r3916_mask_irq(spi(), ST25R3916_IRQ_MASK_ALL);

    furi_hal_gpio_disable_int_callback(&gpio_nfc_irq_rfid_pull);
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_TRANSPARENT_MODE);
    furi_hal_spi_bus_handle_deinit(spi());
    furi_hal_gpio_write(&gpio_spi_r_mosi, false);
    furi_hal_gpio_init(&gpio_spi_r_mosi, GpioModeOutputPushPull, GpioPullNo, GpioSpeedVeryHigh);
    furi_hal_gpio_init(&gpio_nfc_irq_rfid_pull, GpioModeInput, GpioPullNo, GpioSpeedVeryHigh);
    furi_hal_gpio_init(&gpio_spi_r_miso, GpioModeInput, GpioPullNo, GpioSpeedVeryHigh);
}

static void listen_off(void) {
    furi_hal_gpio_write(&gpio_nfc_cs, false);
    furi_hal_gpio_write(&gpio_nfc_cs, true);
    furi_hal_spi_bus_handle_init(spi());
    st25r3916_direct_cmd(spi(), ST25R3916_CMD_STOP);
    st25r3916_change_reg_bits(
        spi(), ST25R3916_REG_MODE, ST25R3916_REG_MODE_targ, ST25R3916_REG_MODE_targ_init);
    furi_hal_gpio_enable_int_callback(&gpio_nfc_irq_rfid_pull);

    furi_hal_nfc_reset_mode();
    furi_hal_nfc_low_power_mode_start();
    furi_hal_nfc_release();
}

size_t st25_probe_listen(LegicSt25* dev, uint32_t ms, St25Edge* edges, size_t max) {
    size_t n = 0;

    listen_on();

    uint32_t t0 = now_us(dev);
    uint32_t end = t0 + ms * 1000;
    bool last_i = furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);
    bool last_m = furi_hal_gpio_read(&gpio_spi_r_miso);

    // Interrupts off: the reader's pauses are 20us wide. 20ms at a time.
    while((int32_t)(end - now_us(dev)) > 0) {
        __FuriCriticalInfo crit = __furi_critical_enter();
        uint32_t slice_end = now_us(dev) + 20000;

        while((int32_t)(slice_end - now_us(dev)) > 0 && n < max) {
            bool i = furi_hal_gpio_read(&gpio_nfc_irq_rfid_pull);
            bool m = furi_hal_gpio_read(&gpio_spi_r_miso);

            if(i != last_i) {
                edges[n++] = (St25Edge){now_us(dev) - t0, 0, i};
                last_i = i;
            }

            if(m != last_m && n < max) {
                edges[n++] = (St25Edge){now_us(dev) - t0, 1, m};
                last_m = m;
            }
        }

        __furi_critical_exit(crit);
    }

    listen_off();

    return n;
}
