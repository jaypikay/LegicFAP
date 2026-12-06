// Reader service. Hides the RF driver and protocol from the UI.
#pragma once

#include <furi.h>

#include "core/legic_rf.h"

typedef struct LegicSvc LegicSvc;

LegicSvc* svc_alloc(void);

void svc_free(LegicSvc* svc);

LegicStatus svc_info(LegicSvc* svc, LegicCard* card);

// Dumps the card into buf (LEGIC_MAX_SIZE bytes) and saves it as
// LEGIC_PRIME_<MIM>_<UID>.nfc on the SD card. path gets the file written, empty if none.
LegicStatus svc_dump(LegicSvc* svc, LegicCard* card, uint8_t* buf, FuriString* path);

#define SVC_NAME_LEN 32

// Called once per saved dump (file name without extension, e.g. "LEGIC_PRIME_MIM256_7919687D").
typedef void (*SvcSavedCb)(const char* name, void* ctx);

// Lists saved dumps in the dump directory, in directory order.
void svc_saved_list(SvcSavedCb cb, void* ctx);

// Loads a saved dump into buf (LEGIC_MAX_SIZE bytes). card gets size, UID and
// the type implied by the size. False if missing or not a LEGIC Prime size.
bool svc_load(const char* name, LegicCard* card, uint8_t* buf);

// True if byte 4 of a card image is the UID checksum (MCC) of bytes 0-3.
bool svc_mcc_ok(const uint8_t* mem);

// "MIM22", "MIM256", "MIM1024", or "unknown".
const char* svc_type_name(uint8_t type);

// Records the reader's demodulated signal for `ms` ms into out (text, for the SD card).
// Simulates `card` (mem: card.size bytes) until stopped or on_tick returns
// false. on_tick(ctx) is polled roughly every 20ms, e.g. to check for input.
void svc_simulate(
    LegicSvc* svc,
    const LegicCard* card,
    const uint8_t* mem,
    bool (*on_tick)(void* ctx),
    void* ctx);

// Stops a svc_simulate() running on another thread.
void svc_simulate_stop(LegicSvc* svc);

// One handshake. Report in out and in /ext/legic/diag.txt.
void svc_diag(LegicSvc* svc, FuriString* out);
