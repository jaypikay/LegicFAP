// Reader service. Hides the RF driver and protocol from the UI.
#pragma once

#include <furi.h>

#include "core/legic_rf.h"

typedef struct LegicSvc LegicSvc;

LegicSvc* svc_alloc(void);

void svc_free(LegicSvc* svc);

LegicStatus svc_info(LegicSvc* svc, LegicCard* card);

// Dumps the card and saves it as <UID>.bin on the SD card.
LegicStatus svc_dump(LegicSvc* svc, LegicCard* card);

// Probes both pause polarities. One line each: raw type bits, then
// max/sum edge counts over the reply slots on MISO (M) and IRQ (I).
void svc_diag(LegicSvc* svc, FuriString* out);
