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
#define DIAG_IV_LAST  4
#define DIAG_TYPE     0x1D // MIM256, what the Proxmark sim answers

static void cat_edges(FuriString* out, const char* name, const uint16_t* e) {
    furi_string_cat_printf(out, " %s", name);

    for(uint8_t k = 0; k < ST25_DBG_SLOTS; k++) {
        furi_string_cat_printf(out, " %u", e[k]);
    }
}

// One handshake per IV and SCLK mode, one line each. Screen and DIAG_PATH get the same text:
//   "<iv><sclk F|H> e<expected air> r<decoded> M <edges per slot> I <edges per slot>"
// e = what a 1D card puts on air, r = what the reader decoded. Edges are the
// demodulator transitions on MISO (M) and IRQ (I) in slots 0-5.
// Example, good: "1H e19 r19 M 34 0 0 34 34 0 I 0 0 0 0 0 0".
void svc_diag(LegicSvc* svc, FuriString* out) {
    static const St25Sclk sclks[] = {St25SclkFloat, St25SclkHigh};
    static const char* names[] = {"F", "H"};

    furi_string_reset(out);

    for(size_t s = 0; s < COUNT_OF(sclks); s++) {
        for(uint8_t iv = DIAG_IV_FIRST; iv <= DIAG_IV_LAST; iv++) {
            LegicCard card = {0};

            st25_set_sclk(svc->dev, sclks[s]);
            legic_connect(&svc->rf, iv, &card);
            legic_disconnect(&svc->rf);

            const St25Dbg* d = st25_dbg(svc->dev);

            furi_string_cat_printf(
                out,
                "%u%s e%02X r%02lX",
                iv,
                names[s],
                legic_type_air(iv, DIAG_TYPE),
                svc->rf.raw_type);
            cat_edges(out, "M", d->edges[St25PinMiso]);
            cat_edges(out, "I", d->edges[St25PinIrq]);
            furi_string_cat(out, "\n");
        }
    }

    st25_set_sclk(svc->dev, St25SclkHigh);
    write_text(DIAG_PATH, out);
}
