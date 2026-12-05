#include "legic_svc.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/loading.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>
#include <gui/view.h>
#include <input/input.h>
#include <furi_hal.h>

/*
 *  Menu ----select----> Loading --(done)--> Text (scrollable result)
 *   |                                        ^
 *   +--Saved Cards--> Card action --View-----+
 *                       |
 *                       +--Simulate--> Sim view --Back--> Card action
 *
 *  Back: Text -> where it came from, Card action -> Saved list, Saved
 *  list -> Menu, Menu -> exit. Card operations and simulation block the
 *  app thread; the Loading / Sim view are drawn first so they show while
 *  it does.
 */

#define SAVED_MAX       64
#define HEX_PER_LINE    8
#define EVENT_ACT_VIEW  10
#define EVENT_ACT_SIM   11
#define EVENT_SAVED_0   100 // custom event for saved card i is EVENT_SAVED_0 + i

typedef enum {
    AppViewMenu,
    AppViewLoading,
    AppViewText,
    AppViewSaved,
    AppViewAction,
    AppViewSim,
} AppView;

typedef enum {
    MenuInfo,
    MenuDump,
    MenuSaved,
    MenuDiag,
} MenuItem;

typedef enum {
    ActView,
    ActSimulate,
} ActionItem;

typedef struct {
    ViewDispatcher* vd;
    Submenu* menu;
    Submenu* saved;
    Submenu* action;
    Loading* loading;
    TextBox* text_box;
    View* sim_view;
    FuriString* text;
    LegicSvc* svc;
    uint8_t* buf; // active operation (read/dump/load) and, while simulating, the loaded card
    char names[SAVED_MAX][SVC_NAME_LEN];
    size_t n_names;
    size_t selected; // index into names, for the action menu and simulate
    volatile bool sim_stop;
    FuriThread* sim_thread;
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

// Shows the saved card's details and hex dump (its file was already loaded
// into app->buf by whoever opened the action menu).
static void run_view_saved(App* app) {
    LegicCard card = {.type = legic_type_for_size(0), .size = 0};

    svc_load(app->names[app->selected], &card, app->buf);
    furi_string_printf(app->text, "%s\n", app->names[app->selected]);
    cat_card(app->text, &card, app->buf);
    furi_string_cat(app->text, "\n");
    cat_hex(app->text, app->buf, card.size);
    show_text(app, AppViewAction, TextBoxFontHex);
}

static bool sim_tick(void* ctx) {
    App* app = ctx;

    return !app->sim_stop;
}

// Runs on its own thread so the view dispatcher stays responsive to Back.
static int32_t sim_thread_cb(void* ctx) {
    App* app = ctx;
    LegicCard card = {0};

    if(svc_load(app->names[app->selected], &card, app->buf)) {
        svc_simulate(app->svc, &card, app->buf, sim_tick, app);
    }

    return 0;
}

// Starts the sim thread and shows the sim view.
static void start_simulate(App* app) {
    app->sim_stop = false;
    furi_thread_start(app->sim_thread);
    show(app, AppViewSim);
}

// Stops and joins the sim thread if it is running. Safe to call otherwise.
static void stop_simulate(App* app) {
    if(furi_thread_get_state(app->sim_thread) == FuriThreadStateStopped) {
        return;
    }

    app->sim_stop = true;
    furi_thread_join(app->sim_thread);
}

static void saved_cb(void* ctx, uint32_t index) {
    App* app = ctx;

    view_dispatcher_send_custom_event(app->vd, EVENT_SAVED_0 + index);
}

static void action_cb(void* ctx, uint32_t index) {
    App* app = ctx;

    view_dispatcher_send_custom_event(app->vd, index == ActView ? EVENT_ACT_VIEW : EVENT_ACT_SIM);
}

static void open_action(App* app, size_t i) {
    app->selected = i;
    submenu_reset(app->action);
    submenu_set_header(app->action, app->names[i]);
    submenu_add_item(app->action, "View", ActView, action_cb, app);
    submenu_add_item(app->action, "Simulate", ActSimulate, action_cb, app);
    show(app, AppViewAction);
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
        open_action(app, event - EVENT_SAVED_0);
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
    case EVENT_ACT_VIEW:
        run_view_saved(app);
        return true;
    case EVENT_ACT_SIM:
        start_simulate(app);
        return true;
    default:
        return false;
    }
}

static bool back_cb(void* ctx) {
    App* app = ctx;

    switch(app->current) {
    case AppViewMenu:
        return false;
    case AppViewLoading:
        return true;
    case AppViewSim:
        stop_simulate(app);
        show(app, AppViewAction);
        return true;
    case AppViewText:
        show(app, app->back_to);
        return true;
    case AppViewAction:
        show(app, AppViewSaved);
        return true;
    default:
        show(app, AppViewMenu);
        return true;
    }
}

static void sim_draw_cb(Canvas* canvas, void* model) {
    UNUSED(model);
    canvas_clear(canvas);
    canvas_draw_str_aligned(canvas, 64, 28, AlignCenter, AlignCenter, "Simulating...");
    canvas_draw_str_aligned(canvas, 64, 40, AlignCenter, AlignCenter, "Press back to stop");
}

// Back is handled by back_cb (it stops and joins the sim thread); this view
// has no other input to handle.
static bool sim_input_cb(InputEvent* event, void* ctx) {
    UNUSED(event);
    UNUSED(ctx);

    return false;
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
    view_dispatcher_add_view(app->vd, AppViewMenu, submenu_get_view(app->menu));

    app->loading = loading_alloc();
    view_dispatcher_add_view(app->vd, AppViewLoading, loading_get_view(app->loading));

    app->text_box = text_box_alloc();
    view_dispatcher_add_view(app->vd, AppViewText, text_box_get_view(app->text_box));

    app->saved = submenu_alloc();
    view_dispatcher_add_view(app->vd, AppViewSaved, submenu_get_view(app->saved));

    app->action = submenu_alloc();
    view_dispatcher_add_view(app->vd, AppViewAction, submenu_get_view(app->action));

    app->sim_view = view_alloc();
    view_set_context(app->sim_view, app);
    view_set_draw_callback(app->sim_view, sim_draw_cb);
    view_set_input_callback(app->sim_view, sim_input_cb);
    view_dispatcher_add_view(app->vd, AppViewSim, app->sim_view);

    app->sim_thread = furi_thread_alloc_ex("LegicSim", 2048, sim_thread_cb, app);

    return app;
}

static void app_free(App* app) {
    // Defensive: Back is the only path to AppViewSim and it stops the thread,
    // but exiting the app another way must not leave it running.
    stop_simulate(app);
    furi_thread_free(app->sim_thread);

    view_dispatcher_remove_view(app->vd, AppViewMenu);
    view_dispatcher_remove_view(app->vd, AppViewLoading);
    view_dispatcher_remove_view(app->vd, AppViewText);
    view_dispatcher_remove_view(app->vd, AppViewSaved);
    view_dispatcher_remove_view(app->vd, AppViewAction);
    view_dispatcher_remove_view(app->vd, AppViewSim);

    submenu_free(app->menu);
    submenu_free(app->saved);
    submenu_free(app->action);
    loading_free(app->loading);
    text_box_free(app->text_box);
    view_free(app->sim_view);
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
