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

#define DIAG_IV_FIRST 1
#define DIAG_IV_LAST  8
#define DIAG_TYPE     0x1D // MIM256, what the Proxmark sim answers

// One handshake per IV, one line each. Screen and DIAG_PATH get the same text:
//   "<iv> e<expected air bits> r<raw> <t:bits:bytes> ..."
// e = what a 1D card puts on air for this IV, r = what the reader decoded,
// then one entry per received burst: start (us), FIFO bits, first 2 bytes (hex, byte 0 first).
// Example: "1 e19 r19 44:16:FF03 342:30:FFFF".
void svc_diag(LegicSvc* svc, FuriString* out) {
    furi_string_reset(out);

    for(uint8_t iv = DIAG_IV_FIRST; iv <= DIAG_IV_LAST; iv++) {
        LegicCard card = {0};

        legic_connect(&svc->rf, iv, &card);
        legic_disconnect(&svc->rf);

        const St25Dbg* d = st25_dbg(svc->dev);

        furi_string_cat_printf(
            out, "%u e%02X r%02lX", iv, legic_type_air(iv, DIAG_TYPE), svc->rf.raw_type);

        for(uint8_t i = 0; i < d->n_bursts; i++) {
            const St25Burst* b = &d->bursts[i];

            furi_string_cat_printf(
                out, " %ld:%u:%02X%02X", b->t_us, b->bits, b->data[0], b->data[1]);
        }

        furi_string_cat(out, "\n");
    }

    write_text(DIAG_PATH, out);
}
