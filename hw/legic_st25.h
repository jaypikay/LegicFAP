// LegicHw driver on the Flipper ST25R3916. EXPERIMENTAL.
//
//  core (frame level) -> this driver -> ST25R3916
//    tx: waveform from legic_wave -> FIFO -> stream mode 212 kHz ticks, OOK
//    rx: transparent mode, the MCU samples the demodulator on MISO per 100us slot
//
// The chip's framed stream receiver (FIFO) splits a reply into bursts with
// dead time between them and loses slots, so rx is sampled directly.
#pragma once

#include "../core/legic_hw.h"
#include "../core/legic_tag_hw.h"

#include <stddef.h>

#define ST25_DBG_SLOTS 12
#define ST25_DBG_TX    10

// Demodulator edges per slot in the last rx(), first ST25_DBG_SLOTS slots.
typedef struct {
    uint16_t edges[ST25_DBG_SLOTS];
    int32_t tx_late_us; // worst delay of a transmit command behind its start time
    int16_t tx_slack_us[ST25_DBG_TX]; // per tx: start time minus time tx() was entered
    int16_t tx_prep_us[ST25_DBG_TX]; // per tx: wave + FIFO write duration
    uint8_t n_tx;
    int32_t leave_us; // worst transparent-mode exit time
    int32_t decode_us; // worst reply decode time
    int16_t rx_decode_us[ST25_DBG_TX]; // per rx: decode time
    uint8_t n_rx;
    int8_t phase; // reply phase (us) found by the decoder this session
} St25Dbg;

// Receiver filter / demodulator variants under test (Diag).
typedef enum {
    St25RxIso15693, // filters as the ISO15693 poller leaves them (12/80 kHz zeros)
    St25RxHz60_200, // RX_CONF1 hz_60_200khz
    St25RxHz40_80, // RX_CONF1 hz_40_80khz
    St25RxHz60_400, // RX_CONF1 hz_60_400khz
    St25RxMixer, // ISO15693 filters, AM demodulator in mixer mode
    St25RxHz60_200Mixer, // hz_60_200khz and mixer
    St25RxVarNum,
} St25RxVar;

typedef struct LegicSt25 LegicSt25;

LegicSt25* st25_alloc(void);

void st25_free(LegicSt25* dev);

// Valid until st25_free().
const LegicHw* st25_hw(LegicSt25* dev);

const St25Dbg* st25_dbg(const LegicSt25* dev);

// Running edge totals of the first rx since field on (see legic_bin_slots).
// Returns the bin count; *cum is valid until the next field on.
size_t st25_first_bins(const LegicSt25* dev, const uint16_t** cum);

// Applied at next field on.
void st25_set_var(LegicSt25* dev, St25RxVar var);

// Listener (card simulation) probe: records edges on the demodulated reader
// signal (IRQ pin and MISO pin) for `ms` milliseconds. t_us is relative to the
// start; pin is 0 for IRQ, 1 for MISO; level is the level after the edge.
typedef struct {
    uint32_t t_us;
    uint8_t pin;
    uint8_t level;
} St25Edge;

size_t st25_probe_listen(LegicSt25* dev, uint32_t ms, St25Edge* edges, size_t max);

// Card simulation. listen_start puts the chip in listener transparent mode and
// returns hardware for legic_tag_step; listen_stop restores the chip.
// The driver owns the stop flag: st25_listen_abort() makes tag->stop true.
const LegicTagHw* st25_listen_start(LegicSt25* dev);

void st25_listen_stop(LegicSt25* dev);

void st25_listen_abort(LegicSt25* dev);
