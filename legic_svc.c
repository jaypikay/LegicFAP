#include "legic_svc.h"
#include "hw/legic_st25.h"
#include "core/legic_wave.h"
#include "core/legic_crc.h"
#include "core/legic_tag.h"
#include "core/legic_nfc.h"

#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>

#define DUMP_DIR "/ext/legic"
#define DIAG_PATH DUMP_DIR "/diag.txt"
#define LAST_PATH DUMP_DIR "/last.txt"
#define BINS_PATH DUMP_DIR "/bins.txt"
#define DUMP_EXT  ".nfc"
#define NFC_FILE_MAX 8192 // header + 64 blocks of 1K card is ~4.5K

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

    furi_string_cat_printf(
        log,
        " phase %d leave %ld decode %ld slack",
        st25_dbg(svc->dev)->phase,
        st25_dbg(svc->dev)->leave_us,
        st25_dbg(svc->dev)->decode_us);

    for(uint8_t k = 0; k < st25_dbg(svc->dev)->n_tx; k++) {
        furi_string_cat_printf(
            log, " %d/%d", st25_dbg(svc->dev)->tx_slack_us[k], st25_dbg(svc->dev)->tx_prep_us[k]);
    }

    furi_string_cat(log, " rxdec");

    for(uint8_t k = 0; k < st25_dbg(svc->dev)->n_rx; k++) {
        furi_string_cat_printf(log, " %d", st25_dbg(svc->dev)->rx_decode_us[k]);
    }

    furi_string_cat(log, "\n");
    write_text(LAST_PATH, log);

    // Edge counts per 5us bin of the type reply: the demodulator's envelope.
    const uint16_t* cum = NULL;
    size_t n = st25_first_bins(svc->dev, &cum);

    furi_string_reset(log);

    for(size_t i = 0; i < n; i++) {
        furi_string_cat_printf(log, "%u ", cum[i + 1] - cum[i]);
    }

    furi_string_cat(log, "\n");
    write_text(BINS_PATH, log);
    furi_string_free(log);
}

// Frames are timed to ~20us: keep the RTOS from preempting an exchange.
// Only read/dump use this: they run on the app thread in short, bounded
// bursts. Simulate must NOT boost its thread's priority above Normal: timing
// inside a frame is already covered by masking interrupts (see tag_rx/tag_tx
// in the driver), and boosting a thread that polls indefinitely starves
// equal-or-lower-priority threads, including the one trying to stop it via
// Back. Confirmed on hardware: boosting simulate's thread hung the device
// even after bounding every wait and adding a yield.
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

// Writes the dump to DUMP_DIR/LEGIC_PRIME_<MIM>_<UID>.nfc. path gets the file,
// empty on failure.
static void save_dump(const LegicCard* card, const uint8_t* buf, FuriString* path) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(st);
    char line[LEGIC_NFC_HEAD_MAX];

    storage_simply_mkdir(st, DUMP_DIR);
    furi_string_printf(
        path,
        DUMP_DIR "/LEGIC_PRIME_%s_%02X%02X%02X%02X" DUMP_EXT,
        svc_type_name(card->type),
        card->uid[0],
        card->uid[1],
        card->uid[2],
        card->uid[3]);

    bool ok = storage_file_open(file, furi_string_get_cstr(path), FSAM_WRITE, FSOM_CREATE_ALWAYS);
    size_t len = ok ? legic_nfc_head(line, sizeof(line), card, buf) : 0;
    ok = ok && len && storage_file_write(file, line, len) == len;

    for(uint16_t n = 0; ok && n * LEGIC_NFC_BLOCK < card->size; n++) {
        len = legic_nfc_block(line, sizeof(line), card, buf, n);
        ok = len && storage_file_write(file, line, len) == len;
    }

    storage_file_close(file);
    if(!ok) {
        furi_string_reset(path);
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

LegicStatus svc_dump(LegicSvc* svc, LegicCard* card, uint8_t* buf, FuriString* path) {
    furi_string_reset(path);
    boost();
    LegicStatus st = legic_dump(&svc->rf, LEGIC_DEFAULT_IV, card, buf, LEGIC_MAX_SIZE);
    unboost();

    if(st == LegicOk) {
        memcpy(card->uid, buf, LEGIC_UID_LEN);
        save_dump(card, buf, path);
    }

    log_last(svc, "dump", st, card);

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

#define DIAG_RUNS     3
#define DIAG_ONSET    2 // edges in one 5us bin that count as subcarrier
#define DIAG_EXPECT   0x19 // on-air type reply for IV 01 and a 1D card
#define DIAG_NONE     -1

// First bin (as us after the nominal slot start) with subcarrier in `slot`,
// DIAG_NONE if none within the slot.
static int32_t onset(const uint16_t* cum, size_t n, uint8_t slot) {
    size_t from = (LEGIC_BIN_LEAD_US + slot * 100) / LEGIC_BIN_US;
    size_t to = from + 100 / LEGIC_BIN_US;

    for(size_t i = from; i < to && i < n; i++) {
        if(cum[i + 1] - cum[i] >= DIAG_ONSET) {
            return (int32_t)(i - from) * LEGIC_BIN_US;
        }
    }

    return DIAG_NONE;
}

// Per receiver variant, DIAG_RUNS handshakes with IV 01 against a 1D card.
// One line per variant: "<v> <ok>/<runs> <slot0 onset>,<slot3 onset> ..."
// Onset = us after the nominal slot start where the subcarrier first shows,
// "-" if not at all. Good: small onsets and ok == runs. Example: "1 3/3 10,5 15,5 10,0".
void svc_diag(LegicSvc* svc, FuriString* out) {
    furi_string_reset(out);

    for(uint8_t v = 0; v < St25RxVarNum; v++) {
        FuriString* line = furi_string_alloc();
        uint8_t ok = 0;

        st25_set_var(svc->dev, v);

        for(uint8_t r = 0; r < DIAG_RUNS; r++) {
            LegicCard card = {0};

            boost();
            legic_connect(&svc->rf, LEGIC_DEFAULT_IV, &card);
            legic_disconnect(&svc->rf);
            unboost();

            ok += svc->rf.raw_type == DIAG_EXPECT;

            const uint16_t* cum = NULL;
            size_t n = st25_first_bins(svc->dev, &cum);

            for(uint8_t k = 0; k < 2; k++) {
                int32_t o = onset(cum, n, k ? 3 : 0);

                if(o == DIAG_NONE) {
                    furi_string_cat(line, k ? ",-" : " -");
                } else {
                    furi_string_cat_printf(line, k ? ",%ld" : " %ld", o);
                }
            }
        }

        furi_string_cat_printf(out, "%u %u/%u%s\n", v, ok, DIAG_RUNS, furi_string_get_cstr(line));
        furi_string_free(line);
    }

    st25_set_var(svc->dev, St25RxIso15693);
    write_text(DIAG_PATH, out);
}


void svc_saved_list(SvcSavedCb cb, void* ctx) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* dir = storage_file_alloc(st);
    FileInfo info;
    char name[SVC_NAME_LEN + sizeof(DUMP_EXT)];

    if(storage_dir_open(dir, DUMP_DIR)) {
        while(storage_dir_read(dir, &info, name, sizeof(name))) {
            size_t len = strlen(name);
            size_t ext = strlen(DUMP_EXT);

            // Only dumps: "<name>.nfc" files, not logs or folders.
            if(info.flags & FSF_DIRECTORY || len <= ext || strcmp(name + len - ext, DUMP_EXT)) {
                continue;
            }

            name[len - ext] = '\0';
            cb(name, ctx);
        }
    }

    storage_dir_close(dir);
    storage_file_free(dir);
    furi_record_close(RECORD_STORAGE);
}

bool svc_load(const char* name, LegicCard* card, uint8_t* buf) {
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(st);
    FuriString* path = furi_string_alloc_printf(DUMP_DIR "/%s" DUMP_EXT, name);
    char* text = malloc(NFC_FILE_MAX + 1);
    size_t read = 0;

    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        read = storage_file_read(file, text, NFC_FILE_MAX);
    }

    furi_string_free(path);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    text[read] = 0;
    size_t got = legic_nfc_parse(text, buf, LEGIC_MAX_SIZE);
    free(text);

    *card = (LegicCard){0};
    card->type = legic_type_for_size(got);

    if(card->type == 0 || got < LEGIC_UID_LEN) {
        return false;
    }

    card->size = got;
    memcpy(card->uid, buf, LEGIC_UID_LEN);

    return true;
}

bool svc_mcc_ok(const uint8_t* mem) {
    return mem[LEGIC_UID_END] == legic_mcc(mem);
}

const char* svc_type_name(uint8_t type) {
    return legic_type_name(type);
}

#define SIM_IDLE_US 20000

// Simulates `card` (mem: card.size bytes) until stopped or on_tick returns
// false. on_tick(ctx) is polled roughly every 20ms, e.g. to check for input.
void svc_simulate(
    LegicSvc* svc,
    const LegicCard* card,
    const uint8_t* mem,
    bool (*on_tick)(void* ctx),
    void* ctx) {
    LegicTag tag = {0};

    legic_tag_init(&tag, mem, card->size);

    const LegicTagHw* hw = st25_listen_start(svc->dev);

    while(on_tick(ctx)) {
        legic_tag_step(&tag, hw, SIM_IDLE_US);
    }

    st25_listen_stop(svc->dev);
}

void svc_simulate_stop(LegicSvc* svc) {
    st25_listen_abort(svc->dev);
}
