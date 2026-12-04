#include "legic_svc.h"
#include "hw/legic_st25.h"

#include <furi.h>
#include <storage/storage.h>

#define DUMP_DIR "/ext/legic"
#define PATH_MAX_LEN 64
#define DIAG_PATH DUMP_DIR "/diag.txt"
#define LAST_PATH DUMP_DIR "/last.txt"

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

static void write_text(const char* path, FuriString* text);

// Writes LAST_PATH: "<op> <status> type <t> reads <n> late <us> raw <last frame> edges <slots 0-11>".
// late = worst delay of a tx behind its start time. Example: "info OK type 1D reads 5 late 12 raw 5DF edges ...".
static void log_last(LegicSvc* svc, const char* op, LegicStatus st, const LegicCard* card) {
    FuriString* log = furi_string_alloc_printf(
        "%s %s type %02X reads %u late %ld raw %03lX edges",
        op,
        legic_status_str(st),
        card->type,
        svc->rf.reads_ok,
        st25_dbg(svc->dev)->tx_late_us,
        svc->rf.raw_last);

    for(uint8_t k = 0; k < ST25_DBG_SLOTS; k++) {
        furi_string_cat_printf(log, " %u", st25_dbg(svc->dev)->edges[k]);
    }

    furi_string_cat(log, "\n");
    write_text(LAST_PATH, log);
    furi_string_free(log);
}

// Frames are timed to ~20us: keep the RTOS from preempting an exchange.
static void boost(void) {
    furi_thread_set_current_priority(FuriThreadPriorityHighest);
}

static void unboost(void) {
    furi_thread_set_current_priority(FuriThreadPriorityNormal);
}

LegicStatus svc_info(LegicSvc* svc, LegicCard* card) {
    boost();
    LegicStatus st = legic_info(&svc->rf, card);
    unboost();
    log_last(svc, "info", st, card);

    return st;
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
    boost();
    LegicStatus st = legic_dump(&svc->rf, LEGIC_DEFAULT_IV, card, buf, LEGIC_MAX_SIZE);
    unboost();

    if(st == LegicOk) {
        memcpy(card->uid, buf, LEGIC_UID_LEN);
        save_dump(card, buf);
    }

    log_last(svc, "dump", st, card);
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

#define DIAG_IV_FIRST 1
#define DIAG_IV_LAST  8
#define DIAG_TYPE     0x1D // MIM256, what the Proxmark sim answers

// One handshake per IV, one line each. Screen and DIAG_PATH get the same text:
//   "<iv> e<expected air> r<decoded> <edges per slot 0-5>"
// e = what a 1D card puts on air, r = what the reader decoded. Edges are the
// demodulator transitions on MISO. Example: "1 e19 r19 58 0 0 32 69 0".
void svc_diag(LegicSvc* svc, FuriString* out) {
    furi_string_reset(out);

    for(uint8_t iv = DIAG_IV_FIRST; iv <= DIAG_IV_LAST; iv++) {
        LegicCard card = {0};

        boost();
        legic_connect(&svc->rf, iv, &card);
        legic_disconnect(&svc->rf);
        unboost();

        furi_string_cat_printf(
            out, "%u e%02X r%02lX", iv, legic_type_air(iv, DIAG_TYPE), svc->rf.raw_type);

        for(uint8_t k = 0; k < ST25_DBG_SLOTS; k++) {
            furi_string_cat_printf(out, " %u", st25_dbg(svc->dev)->edges[k]);
        }

        furi_string_cat(out, "\n");
    }

    write_text(DIAG_PATH, out);
}
