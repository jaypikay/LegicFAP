#include "legic_svc.h"

#include <furi.h>
#include <dialogs/dialogs.h>


static void show(DialogsApp* dlg, const char* title, const char* text, DialogMessageButton* btn) {
    DialogMessage* msg = dialog_message_alloc();

    dialog_message_set_header(msg, title, 0, 0, AlignLeft, AlignTop);
    dialog_message_set_text(msg, text, 0, 14, AlignLeft, AlignTop);
    dialog_message_set_buttons(msg, "Info", "Diag", "Dump");
    *btn = dialog_message_show(dlg, msg);
    dialog_message_free(msg);
}

// Full-screen text, no header or buttons. Back returns.
static void show_full(DialogsApp* dlg, const char* text) {
    DialogMessage* msg = dialog_message_alloc();

    dialog_message_set_text(msg, text, 0, 0, AlignLeft, AlignTop);
    dialog_message_show(dlg, msg);
    dialog_message_free(msg);
}

static void fmt_result(FuriString* out, LegicStatus st, const LegicCard* card) {
    if(st != LegicOk) {
        furi_string_printf(out, "%s", legic_status_str(st));

        return;
    }

    furi_string_printf(
        out,
        "Type %02X, %u bytes\nUID %02X%02X%02X%02X",
        card->type,
        card->size,
        card->uid[0],
        card->uid[1],
        card->uid[2],
        card->uid[3]);
}

int32_t legic_app(void* p) {
    UNUSED(p);

    DialogsApp* dlg = furi_record_open(RECORD_DIALOGS);
    LegicSvc* svc = svc_alloc();
    FuriString* text = furi_string_alloc_set("Place card");
    DialogMessageButton btn = DialogMessageButtonCenter;

    while(true) {
        show(dlg, "LEGIC Prime", furi_string_get_cstr(text), &btn);

        if(btn == DialogMessageButtonBack) {
            break;
        }

        if(btn == DialogMessageButtonCenter) {
            svc_diag(svc, text);
            show_full(dlg, furi_string_get_cstr(text));
            furi_string_set(text, "Diag saved");
            continue;
        }

        LegicCard card = {0};
        LegicStatus st = btn == DialogMessageButtonRight ? svc_dump(svc, &card) :
                                                           svc_info(svc, &card);
        fmt_result(text, st, &card);
    }

    furi_string_free(text);
    svc_free(svc);
    furi_record_close(RECORD_DIALOGS);

    return 0;
}
