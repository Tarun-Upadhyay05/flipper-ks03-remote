#include "remote_ui.h"
#include "../radio/ks03_radio.h"

#include <furi.h>
#include <gui/gui.h>
#include <storage/storage.h>
#include <toolbox/saved_struct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Fixed-width, checksummed SD settings. Alternate slots so an interrupted
 * write leaves the previous selection readable. No writes during handshake. */
typedef struct {
    uint32_t sequence;
    uint8_t has_peer, auto_reconnect;
    RemotePeer peer;
} Settings;

typedef struct {
    RemoteUi ui;
    RemoteFrame frame;
    Settings saved;
    Ks03Session session;
    Ks03Radio* radio;
    FuriMessageQueue* input;
    FuriMutex* frame_lock;
    ViewPort* port;
    uint32_t message_time;
    bool leaving, return_to_devices, dirty;
} RemoteApp;

typedef struct {
    RemoteKey key;
    bool repeat, exit;
} Button;

static const char* const settings_paths[] = {APP_DATA_PATH("prefs0"), APP_DATA_PATH("prefs1")};

static void load_settings(RemoteApp* app) {
    Settings s;
    bool found = false;
    for(unsigned i = 0; i < COUNT_OF(settings_paths); ++i) {
        if(!saved_struct_load(settings_paths[i], &s, sizeof(s), 0xB3, 1)) continue;
        if(s.auto_reconnect > 1 || s.has_peer > 1 || s.peer.type > 1 ||
           s.peer.name[sizeof(s.peer.name) - 1] != '\0')
            continue;
        if(found && (int32_t)(s.sequence - app->saved.sequence) <= 0) continue;
        app->saved = s;
        found = true;
    }
    if(!found) return;
    app->ui.auto_reconnect = app->saved.auto_reconnect;
    if(app->saved.has_peer) remote_peer_add(&app->ui, &app->saved.peer);
}

static void save_settings(RemoteApp* app) {
    if(!app->dirty) return;
    ++app->saved.sequence;
    app->saved.auto_reconnect = app->ui.auto_reconnect;
    if(!saved_struct_save(
           settings_paths[app->saved.sequence % 2], &app->saved, sizeof(Settings), 0xB3, 1)) {
        FURI_LOG_W("KS03", "Could not save selection to SD");
    }
}

static void message(RemoteApp* app, const char* text) {
    snprintf(app->ui.feedback, sizeof(app->ui.feedback), "%s", text ? text : "");
    app->message_time = furi_get_tick();
}

static void scan_report(const Ks03RadioReport* report, void* ctx) {
    RemoteApp* app = ctx;
    RemotePeer peer = {.type = report->address_type};
    memcpy(peer.address, report->address, sizeof(peer.address));
    for(unsigned i = 0; i < sizeof(peer.name) - 1 && report->name[i]; ++i) {
        unsigned char c = (unsigned char)report->name[i];
        peer.name[i] = (c >= 32 && c <= 126) ? (char)c : '?';
    }
    bool listed = false;
    for(unsigned i = 0; i < app->ui.count; ++i) {
        if(remote_peer_equal(&app->ui.peers[i], &peer)) listed = true;
    }
    if(listed || report->has_service || strncmp(peer.name, "KS03", 4) == 0) {
        if(app->saved.has_peer && remote_peer_equal(&app->saved.peer, &peer))
            app->ui.saved_only = false;
        remote_peer_add(&app->ui, &peer);
    }
}

static void start_scan(RemoteApp* app) {
    app->ui.saved_only = app->saved.has_peer;
    app->ui.count = 0;
    memset(app->ui.peers, 0, sizeof(app->ui.peers));
    if(app->saved.has_peer) remote_peer_add(&app->ui, &app->saved.peer);
    app->ui.cursor = 0;
    if(!ks03_radio_scan(app->radio, true)) message(app, ks03_radio_error(app->radio));
}

static void open_radio(RemoteApp* app) {
    const char* error = NULL;
    app->ui.feedback[0] = '\0';
    app->radio = ks03_radio_open(&error);
    app->ui.available = app->radio != NULL;
    if(app->radio)
        start_scan(app);
    else
        message(app, error ? error : "Radio unavailable");
}

static void input_callback(InputEvent* event, void* ctx) {
    RemoteApp* app = ctx;
    Button button = {.repeat = event->type == InputTypeRepeat};
    if(event->type == InputTypeLong && event->key == InputKeyBack)
        button.exit = true;
    else if(event->type != InputTypeShort && !button.repeat)
        return;
    switch(event->key) {
    case InputKeyUp:
        button.key = RemoteUp;
        break;
    case InputKeyDown:
        button.key = RemoteDown;
        break;
    case InputKeyLeft:
        button.key = RemoteLeft;
        break;
    case InputKeyRight:
        button.key = RemoteRight;
        break;
    case InputKeyOk:
        button.key = RemoteOk;
        break;
    case InputKeyBack:
        button.key = RemoteBack;
        break;
    default:
        return;
    }
    furi_message_queue_put(app->input, &button, 0);
}

static void fit_text(Canvas* canvas, char* text, uint16_t max_width) {
    size_t len = strlen(text);
    while(len && canvas_string_width(canvas, text) > max_width)
        text[--len] = '\0';
}

static void draw_callback(Canvas* canvas, void* ctx) {
    RemoteApp* app = ctx;
    RemoteFrame f;
    furi_mutex_acquire(app->frame_lock, FuriWaitForever);
    f = app->frame;
    furi_mutex_release(app->frame_lock);
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, f.title);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 126, 10, AlignRight, AlignBottom, f.badge);
    canvas_draw_line(canvas, 0, 13, 127, 13);
    for(unsigned i = 0; i < RemoteVisibleRows; ++i) {
        int y = 15 + 13 * i;
        if(i == f.highlight) {
            canvas_draw_rbox(canvas, 0, y, 123, 13, 2);
            canvas_set_color(canvas, ColorWhite);
        }
        fit_text(canvas, f.rows[i], 117);
        canvas_draw_str(canvas, 3, y + 10, f.rows[i]);
        canvas_set_color(canvas, ColorBlack);
    }
    if(f.row_count > RemoteVisibleRows) {
        unsigned h = 37 * RemoteVisibleRows / f.row_count;
        unsigned y = 15 + 37 * f.first_row / f.row_count;
        canvas_draw_line(canvas, 125, 15, 125, 52);
        canvas_draw_box(canvas, 124, y, 3, h);
    }
    canvas_draw_line(canvas, 0, 54, 127, 54);
    fit_text(canvas, f.foot, 125);
    canvas_draw_str(canvas, 2, 63, f.foot);
}

static void refresh(RemoteApp* app) {
    RemoteFrame frame;
    remote_ui_frame(&app->ui, &frame);
    /* This thread is the sole writer; GUI reads only under frame_lock. */
    if(memcmp(&frame, &app->frame, sizeof(frame)) == 0) return;
    furi_mutex_acquire(app->frame_lock, FuriWaitForever);
    app->frame = frame;
    furi_mutex_release(app->frame_lock);
    view_port_update(app->port);
}

static void update_link(RemoteApp* app) {
    RemoteUi* ui = &app->ui;
    Ks03Session* s = &app->session;
    if(ui->phase != s->phase) {
        ui->feedback[0] = '\0';
        if(s->phase == Ks03Ready) {
            if(s->has_reported_rgb) remote_ui_reported_color(ui, s->reported_rgb);
            ui->screen = RemoteControls;
            ui->cursor = 0;
            if(!app->saved.has_peer ||
               memcmp(&ui->selected, &app->saved.peer, sizeof(RemotePeer))) {
                app->saved.peer = ui->selected;
                app->saved.has_peer = app->dirty = true;
            }
        } else if(s->phase != Ks03Idle) {
            ui->screen = RemoteLink;
            ui->cursor = 0;
        }
        ui->phase = s->phase;
    }
    ui->error = s->error;
    if(app->return_to_devices && (s->phase == Ks03Idle || s->phase == Ks03Failed)) {
        app->return_to_devices = false;
        ui->screen = RemoteDevices;
        ui->cursor = 0;
        if(s->phase == Ks03Failed) {
            /* A close timeout is ambiguous. Restore radio ownership completely
             * before another target can be selected. */
            ks03_radio_close(app->radio);
            ks03_init(s);
            s->auto_reconnect = ui->auto_reconnect;
            ui->phase = Ks03Idle;
            open_radio(app);
        } else {
            start_scan(app);
        }
    }
}

static void handle_button(RemoteApp* app, const Button* btn) {
    uint32_t now = furi_get_tick();
    if(btn->exit) {
        app->leaving = true;
        return;
    }
    RemoteUi* ui = &app->ui;
    RemoteAction action = remote_ui_key(ui, btn->key, btn->repeat);
    Ks03QueueResult result;
    switch(action) {
    case RemoteNone:
        return;
    case RemoteExit:
        app->leaving = true;
        return;
    case RemoteRetryRadio:
        open_radio(app);
        return;
    case RemoteScan:
        if(ui->scanning) {
            if(!ks03_radio_scan(app->radio, false)) message(app, ks03_radio_error(app->radio));
        } else {
            start_scan(app);
        }
        return;
    case RemoteConnect:
        ks03_radio_select(app->radio, ui->selected.type, ui->selected.address);
        if(!ks03_start(&app->session, now)) message(app, "Back to release radio");
        return;
    case RemoteDisconnect:
        app->return_to_devices = true;
        ks03_stop(&app->session, now);
        return;
    case RemoteSave:
        app->session.auto_reconnect = ui->auto_reconnect;
        app->dirty = true;
        return;
    case RemoteColor:
        result = ks03_set_rgb(
            &app->session, ui->color.red, ui->color.green, ui->color.blue, ui->brightness);
        break;
    case RemoteOn:
    case RemoteOff:
        result = ks03_set_power(&app->session, action == RemoteOn);
        break;
    default:
        return;
    }
    if(result == Ks03Queued)
        message(
            app,
            action == RemoteOn  ? "On queued" :
            action == RemoteOff ? "Off queued" :
                                  "Color queued");
    else
        message(app, result == Ks03Busy ? "Busy - try again" : "Command unavailable");
}

int32_t ks03_remote_app(void* context) {
    UNUSED(context);
    RemoteApp* app = calloc(1, sizeof(RemoteApp));
    if(!app) return -1;
    remote_ui_init(&app->ui);
    load_settings(app);
    ks03_init(&app->session);
    app->session.auto_reconnect = app->ui.auto_reconnect;
    app->input = furi_message_queue_alloc(16, sizeof(Button));
    app->frame_lock = furi_mutex_alloc(FuriMutexTypeNormal);
    app->port = view_port_alloc();
    view_port_draw_callback_set(app->port, draw_callback, app);
    view_port_input_callback_set(app->port, input_callback, app);
    Gui* gui = furi_record_open(RECORD_GUI);
    snprintf(app->frame.title, sizeof(app->frame.title), "KS03 Remote");
    snprintf(app->frame.rows[1], sizeof(app->frame.rows[1]), "Starting Bluetooth...");
    app->frame.highlight = RemoteVisibleRows;
    gui_add_view_port(gui, app->port, GuiLayerFullscreen);
    open_radio(app);
    while(!app->leaving) {
        uint32_t now = furi_get_tick();
        if(app->radio) {
            ks03_tick(&app->session, now);
            ks03_radio_poll(app->radio, &app->session, scan_report, app, now);
            app->ui.scanning = ks03_radio_scanning(app->radio);
            update_link(app);
        }
        if(app->ui.available && app->ui.feedback[0] && (int32_t)(now - app->message_time) > 2000)
            app->ui.feedback[0] = '\0';
        refresh(app);
        Button button;
        if(furi_message_queue_get(app->input, &button, furi_ms_to_ticks(10)) == FuriStatusOk)
            handle_button(app, &button);
    }
    if(app->radio) {
        uint32_t start = furi_get_tick();
        ks03_radio_scan(app->radio, false);
        ks03_stop(&app->session, start);
        while((app->session.phase == Ks03Closing || ks03_radio_scanning(app->radio)) &&
              furi_get_tick() - start < 3200) {
            uint32_t now = furi_get_tick();
            ks03_tick(&app->session, now);
            ks03_radio_poll(app->radio, &app->session, scan_report, app, now);
            furi_delay_ms(8);
        }
        ks03_radio_close(app->radio);
    }
    view_port_enabled_set(app->port, false);
    gui_remove_view_port(gui, app->port);
    view_port_free(app->port);
    furi_record_close(RECORD_GUI);
    furi_mutex_free(app->frame_lock);
    furi_message_queue_free(app->input);
    save_settings(app);
    free(app);
    return 0;
}
