#include "legic_svc.h"
#include "hw/legic_st25.h"

#include <furi.h>
#include <storage/storage.h>

#define DUMP_DIR "/ext/legic"
#define PATH_MAX_LEN 64

struct LegicSvc {
    LegicSt25* dev;
    LegicRf rf;
};

LegicSvc* svc_alloc(void) {
    LegicSvc* svc = malloc(sizeof(LegicSvc));

    svc->dev = st25_alloc();
    legic_rf_init(&svc->rf, st25_hw(svc->dev));

    return svc;
}

void svc_free(LegicSvc* svc) {
    st25_free(svc->dev);
    free(svc);
}

LegicStatus svc_info(LegicSvc* svc, LegicCard* card) {
    return legic_info(&svc->rf, card);
}

static void save_dump(const LegicCard* card, const uint8_t* buf) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(st);
    char path[PATH_MAX_LEN];

    storage_simply_mkdir(st, DUMP_DIR);
    snprintf(
        path,
        sizeof(path),
        DUMP_DIR "/%02X%02X%02X%02X.bin",
        card->uid[0],
        card->uid[1],
        card->uid[2],
        card->uid[3]);

    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(file, buf, card->size);
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

LegicStatus svc_dump(LegicSvc* svc, LegicCard* card) {
    uint8_t* buf = malloc(LEGIC_MAX_SIZE);
    LegicStatus st = legic_dump(&svc->rf, LEGIC_DEFAULT_IV, card, buf, LEGIC_MAX_SIZE);

    if(st == LegicOk) {
        memcpy(card->uid, buf, LEGIC_UID_LEN);
        save_dump(card, buf);
    }

    free(buf);

    return st;
}

#define DIAG_SLOTS 6

// Appends " <name> max/sum" over the reply slots, e.g. " M 22/131".
static void cat_edges(FuriString* out, const char* name, const uint16_t* e) {
    uint16_t max = 0;
    uint32_t sum = 0;

    for(uint8_t k = 0; k < DIAG_SLOTS; k++) {
        max = MAX(max, e[k]);
        sum += e[k];
    }

    furi_string_cat_printf(out, " %s %u/%lu", name, max, sum);
}

void svc_diag(LegicSvc* svc, FuriString* out) {
    static const St25Pause levels[] = {St25PauseLow, St25PauseHigh};
    static const char* names[] = {"L", "H"};

    furi_string_reset(out);

    for(size_t i = 0; i < COUNT_OF(levels); i++) {
        LegicCard card = {0};

        st25_set_pause(svc->dev, levels[i]);
        legic_connect(&svc->rf, LEGIC_DEFAULT_IV, &card);
        legic_disconnect(&svc->rf);

        furi_string_cat_printf(out, "%s %02lX", names[i], svc->rf.raw_type);
        cat_edges(out, "M", st25_edges(svc->dev, St25RxMiso));
        cat_edges(out, "I", st25_edges(svc->dev, St25RxIrq));
        furi_string_cat(out, "\n");
    }

    st25_set_pause(svc->dev, St25PauseHigh);
}
