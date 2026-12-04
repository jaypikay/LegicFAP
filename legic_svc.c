#include "legic_svc.h"
#include "hw/legic_st25.h"

#include <furi.h>
#include <storage/storage.h>

#define DUMP_DIR "/ext/legic"
#define PATH_MAX_LEN 64
#define DIAG_PATH DUMP_DIR "/diag.txt"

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

static void write_text(const char* path, FuriString* text) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(st);

    storage_simply_mkdir(st, DUMP_DIR);

    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(file, furi_string_get_cstr(text), furi_string_size(text));
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

// One connect. Screen and DIAG_PATH get the same text:
//   "<status> raw <type bits>\nirq <flags>\nb<n> r<rxs us> <bits> <first bytes>" per burst.
// Example for a good reply to IV 01: "raw 19", bursts "r23 b11 FF 07" and "r303 b21 FF FF 1F".
void svc_diag(LegicSvc* svc, FuriString* out) {
    LegicCard card = {0};
    LegicStatus st = legic_connect(&svc->rf, LEGIC_DEFAULT_IV, &card);
    legic_disconnect(&svc->rf);

    const St25Dbg* d = st25_dbg(svc->dev);

    furi_string_printf(
        out, "%s raw %02lX\nirq %04lX\n", legic_status_str(st), svc->rf.raw_type, d->irq & 0xFFFF);

    for(uint8_t i = 0; i < d->n_bursts; i++) {
        const St25Burst* b = &d->bursts[i];

        furi_string_cat_printf(out, "r%ld b%u", b->t_us, b->bits);

        for(uint8_t k = 0; k < ST25_DBG_BYTES; k++) {
            furi_string_cat_printf(out, " %02X", b->data[k]);
        }

        furi_string_cat(out, "\n");
    }

    if(d->n_bursts == 0) {
        furi_string_cat(out, "no burst\n");
    }

    write_text(DIAG_PATH, out);
}
