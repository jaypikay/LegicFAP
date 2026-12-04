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

#define NO_RXS INT32_MIN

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

// Appends " r<us>" or " r-" for a missing start-of-receive.
static void cat_rxs(FuriString* out, int32_t rxs_us) {
    if(rxs_us == NO_RXS) {
        furi_string_cat(out, " r-");

        return;
    }

    furi_string_cat_printf(out, " r%ld", rxs_us);
}

// One connect per receiver variant.
// Screen, one line each: "<v> <flags> r<rxs us|-> b<fifo bits> <raw>", e.g. "2 0038 r31 b40 19".
// DIAG_PATH gets the same plus full flags, FIFO bytes, RX end time and FIFO count steps (us:bytes).
void svc_diag(LegicSvc* svc, FuriString* out) {
    FuriString* log = furi_string_alloc();

    furi_string_reset(out);

    for(uint8_t v = 0; v < St25RxCfgNum; v++) {
        LegicCard card = {0};

        st25_set_cfg(svc->dev, v);
        legic_connect(&svc->rf, LEGIC_DEFAULT_IV, &card);
        legic_disconnect(&svc->rf);

        const St25Dbg* d = st25_dbg(svc->dev);

        furi_string_cat_printf(out, "%u %04lX", v, d->irq & 0xFFFF);
        cat_rxs(out, d->rxs_us);
        furi_string_cat_printf(out, " b%u %02lX\n", d->fifo_bits, svc->rf.raw_type);

        furi_string_cat_printf(log, "v%u irq %08lX", v, d->irq);
        cat_rxs(log, d->rxs_us);
        furi_string_cat_printf(
            log, " bits %u raw %02lX fifo", d->fifo_bits, svc->rf.raw_type);

        for(uint8_t i = 0; i < ST25_DBG_BYTES; i++) {
            furi_string_cat_printf(log, " %02X", d->fifo[i]);
        }

        furi_string_cat(log, " rxe");
        cat_rxs(log, d->rxe_us);
        furi_string_cat(log, " steps");

        for(uint8_t i = 0; i < d->n_steps; i++) {
            furi_string_cat_printf(log, " %d:%u", d->steps[i].t_us, d->steps[i].bytes);
        }

        furi_string_cat(log, "\n");
    }

    st25_set_cfg(svc->dev, St25RxBase);
    write_text(DIAG_PATH, log);
    furi_string_free(log);
}
