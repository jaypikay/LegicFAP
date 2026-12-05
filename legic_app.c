#include "legic_svc.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/loading.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>

/*
 *  Menu ----select----> Loading --(done)--> Text (scrollable result)
 *   |                                        ^
 *   +--Saved Cards--> Saved list --select----+
 *
 *  Back: Text -> where it came from, Saved list -> Menu, Menu -> exit.
 *  Card operations block the app thread; the Loading view shows meanwhile.
 */

#define SAVED_MAX       64
#define HEX_PER_LINE    8
#define EVENT_SAVED_0   100 // custom event for saved card i is EVENT_SAVED_0 + i

typedef enum {
    AppViewMenu,
    AppViewLoading,
    AppViewText,
    AppViewSaved,
} AppView;

typedef enum {
    MenuInfo,
    MenuDump,
    MenuSaved,
    MenuDiag,
    MenuProbe,
} MenuItem;

typedef struct {
    ViewDispatcher* vd;
    Submenu* menu;
    Submenu* saved;
    Loading* loading;
    TextBox* text_box;
    FuriString* text;
    LegicSvc* svc;
    uint8_t* buf;
    char names[SAVED_MAX][SVC_NAME_LEN];
    size_t n_names;
    AppView current;
    AppView back_to;
} App;

static void show(App* app, AppView view) {
    app->current = view;
    view_dispatcher_switch_to_view(app->vd, view);
}

// "000 7919687D7CFC0048" per HEX_PER_LINE bytes, offset in hex.
static void cat_hex(FuriString* out, const uint8_t* mem, uint16_t len) {
    for(uint16_t i = 0; i < len; i += HEX_PER_LINE) {
        furi_string_cat_printf(out, "%03X ", i);

        for(uint16_t k = i; k < i + HEX_PER_LINE && k < len; k++) {
            furi_string_cat_printf(out, "%02X", mem[k]);
        }

        furi_string_cat(out, "\n");
    }
}

static void cat_card(FuriString* out, const LegicCard* card, const uint8_t* mem) {
    furi_string_cat_printf(
        out,
        "%s (%02X), %u bytes\nUID %02X %02X %02X %02X\n",
        svc_type_name(card->type),
        card->type,
        card->size,
        card->uid[0],
        card->uid[1],
        card->uid[2],
        card->uid[3]);

    if(mem) {
        furi_string_cat_printf(out, "MCC %02X %s\n", mem[4], svc_mcc_ok(mem) ? "ok" : "BAD");
    }
}

static void show_text(App* app, AppView back_to, TextBoxFont font) {
    text_box_reset(app->text_box);
    text_box_set_font(app->text_box, font);
    text_box_set_text(app->text_box, furi_string_get_cstr(app->text));
    app->back_to = back_to;
    show(app, AppViewText);
}

static void fail_text(FuriString* out, const char* what, LegicStatus st) {
    furi_string_printf(
        out,
        "%s failed:\n%s\n\nHold the card flat on the\nback of the Flipper and\ntry again.",
        what,
        legic_status_str(st));
}

static void run_info(App* app) {
    LegicCard card = {0};
    LegicStatus st = svc_info(app->svc, &card);

    if(st != LegicOk) {
        fail_text(app->text, "Read", st);
        show_text(app, AppViewMenu, TextBoxFontText);
        return;
    }

    furi_string_set(app->text, "Card info\n\n");
    cat_card(app->text, &card, NULL);
    furi_string_cat(app->text, "MCC ok");
    show_text(app, AppViewMenu, TextBoxFontText);
}

static void run_dump(App* app) {
    LegicCard card = {0};
    FuriString* path = furi_string_alloc();
    LegicStatus st = svc_dump(app->svc, &card, app->buf, path);

    if(st != LegicOk) {
        fail_text(app->text, "Dump", st);
        furi_string_free(path);
        show_text(app, AppViewMenu, TextBoxFontText);
        return;
    }

    furi_string_set(app->text, "");
    cat_card(app->text, &card, app->buf);
    furi_string_cat_printf(
        app->text,
        "%s\n\n",
        furi_string_empty(path) ? "Not saved (SD error)" : furi_string_get_cstr(path));
    cat_hex(app->text, app->buf, card.size);
    furi_string_free(path);
    show_text(app, AppViewMenu, TextBoxFontHex);
}

static void run_diag(App* app) {
    svc_diag(app->svc, app->text);
    show_text(app, AppViewMenu, TextBoxFontText);
}

static void run_saved(App* app, size_t i) {
    LegicCard card = {0};

    if(i >= app->n_names || !svc_load(app->names[i], &card, app->buf)) {
        furi_string_set(app->text, "Cannot read this file.");
        show_text(app, AppViewSaved, TextBoxFontText);
        return;
    }

    furi_string_printf(app->text, "%s\n", app->names[i]);
    cat_card(app->text, &card, app->buf);
    furi_string_cat(app->text, "\n");
    cat_hex(app->text, app->buf, card.size);
    show_text(app, AppViewSaved, TextBoxFontHex);
}

static void saved_cb(void* ctx, uint32_t index) {
    App* app = ctx;

    view_dispatcher_send_custom_event(app->vd, EVENT_SAVED_0 + index);
}

static void collect_name(const char* name, void* ctx) {
    App* app = ctx;

    if(app->n_names >= SAVED_MAX) {
        return;
    }

    strlcpy(app->names[app->n_names], name, SVC_NAME_LEN);
    submenu_add_item(app->saved, app->names[app->n_names], app->n_names, saved_cb, app);
    app->n_names++;
}

static void open_saved(App* app) {
    submenu_reset(app->saved);
    submenu_set_header(app->saved, "Saved Cards");
    app->n_names = 0;
    svc_saved_list(collect_name, app);

    if(app->n_names == 0) {
        furi_string_set(app->text, "No saved cards.\n\nUse Dump Card first.");
        show_text(app, AppViewMenu, TextBoxFontText);
        return;
    }

    show(app, AppViewSaved);
}

// Card operations show Loading first, then run as a custom event so the
// switch is drawn before the app thread blocks.
static void menu_cb(void* ctx, uint32_t index) {
    App* app = ctx;

    if(index == MenuSaved) {
        open_saved(app);
        return;
    }

    show(app, AppViewLoading);
    view_dispatcher_send_custom_event(app->vd, index);
}

static bool custom_cb(void* ctx, uint32_t event) {
    App* app = ctx;

    if(event >= EVENT_SAVED_0) {
        run_saved(app, event - EVENT_SAVED_0);
        return true;
    }

    switch(event) {
    case MenuInfo:
        run_info(app);
        return true;
    case MenuDump:
        run_dump(app);
        return true;
    case MenuDiag:
        run_diag(app);
        return true;
    case MenuProbe:
        svc_probe_listen(app->svc, 15000, app->text);
        furi_string_set(app->text, "probe.txt saved");
        show_text(app, AppViewMenu, TextBoxFontText);
        return true;
    default:
        return false;
    }
}

static bool back_cb(void* ctx) {
    App* app = ctx;

    if(app->current == AppViewMenu) {
        return false;
    }

    if(app->current == AppViewLoading) {
        return true;
    }

    show(app, app->current == AppViewText ? app->back_to : AppViewMenu);

    return true;
}

static App* app_alloc(void) {
    App* app = malloc(sizeof(App));

    app->svc = svc_alloc();
    app->buf = malloc(LEGIC_MAX_SIZE);
    app->text = furi_string_alloc();
    app->n_names = 0;

    app->vd = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->vd, app);
    view_dispatcher_set_custom_event_callback(app->vd, custom_cb);
    view_dispatcher_set_navigation_event_callback(app->vd, back_cb);

    app->menu = submenu_alloc();
    submenu_set_header(app->menu, "LEGIC Prime");
    submenu_add_item(app->menu, "Read Card Info", MenuInfo, menu_cb, app);
    submenu_add_item(app->menu, "Dump Card", MenuDump, menu_cb, app);
    submenu_add_item(app->menu, "Saved Cards", MenuSaved, menu_cb, app);
    submenu_add_item(app->menu, "Diagnostics", MenuDiag, menu_cb, app);
    submenu_add_item(app->menu, "Sim probe", MenuProbe, menu_cb, app);
    view_dispatcher_add_view(app->vd, AppViewMenu, submenu_get_view(app->menu));

    app->loading = loading_alloc();
    view_dispatcher_add_view(app->vd, AppViewLoading, loading_get_view(app->loading));

    app->text_box = text_box_alloc();
    view_dispatcher_add_view(app->vd, AppViewText, text_box_get_view(app->text_box));

    app->saved = submenu_alloc();
    view_dispatcher_add_view(app->vd, AppViewSaved, submenu_get_view(app->saved));

    return app;
}

static void app_free(App* app) {
    view_dispatcher_remove_view(app->vd, AppViewMenu);
    view_dispatcher_remove_view(app->vd, AppViewLoading);
    view_dispatcher_remove_view(app->vd, AppViewText);
    view_dispatcher_remove_view(app->vd, AppViewSaved);

    submenu_free(app->menu);
    submenu_free(app->saved);
    loading_free(app->loading);
    text_box_free(app->text_box);
    view_dispatcher_free(app->vd);

    furi_string_free(app->text);
    free(app->buf);
    svc_free(app->svc);
    free(app);
}

int32_t legic_app(void* p) {
    UNUSED(p);

    App* app = app_alloc();
    Gui* gui = furi_record_open(RECORD_GUI);

    view_dispatcher_attach_to_gui(app->vd, gui, ViewDispatcherTypeFullscreen);
    show(app, AppViewMenu);
    view_dispatcher_run(app->vd);

    furi_record_close(RECORD_GUI);
    app_free(app);

    return 0;
}
