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

// Probes both pause polarities. Text: raw type bits and edge counts per rx slot.
void svc_diag(LegicSvc* svc, FuriString* out);
