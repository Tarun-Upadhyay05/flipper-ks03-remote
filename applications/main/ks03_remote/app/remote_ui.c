#include "remote_ui.h"
#include <stdio.h>
#include <string.h>

static const struct {
    const char* name;
    Ks03Color color;
} presets[] = {
    {"Red", {255, 0, 0}},
    {"Green", {0, 255, 0}},
    {"Blue", {0, 0, 255}},
    {"White", {255, 255, 255}},
    {"Yellow", {255, 255, 0}},
    {"Cyan", {0, 255, 255}},
    {"Magenta", {255, 0, 255}},
    {"Orange", {255, 128, 0}},
    {"Purple", {128, 0, 128}},
};
enum {
    Custom = sizeof(presets) / sizeof(presets[0])
};
static const uint8_t levels[] = {10, 25, 50, 75, 100};
static const char* const channels[] = {"Red", "Green", "Blue"};

void remote_ui_init(RemoteUi* ui) {
    *ui = (RemoteUi){
        .color = {255, 0, 0},
        .brightness = 100,
        .auto_reconnect = true,
    };
}

void remote_ui_reported_color(RemoteUi* ui, Ks03Color color) {
    ui->color = color;
    for(ui->preset = 0; ui->preset < Custom; ++ui->preset) {
        Ks03Color p = presets[ui->preset].color;
        if(p.red == color.red && p.green == color.green && p.blue == color.blue) break;
    }
}

bool remote_peer_equal(const RemotePeer* a, const RemotePeer* b) {
    return a->type == b->type && memcmp(a->address, b->address, sizeof(a->address)) == 0;
}

void remote_peer_add(RemoteUi* ui, const RemotePeer* peer) {
    unsigned i = 0;
    while(i < ui->count && !remote_peer_equal(&ui->peers[i], peer))
        ++i;
    if(i == RemoteDeviceLimit) return;
    if(i == ui->count) ++ui->count;
    if(peer->name[0] || !ui->peers[i].name[0]) ui->peers[i] = *peer;
}

static void screen(RemoteUi* ui, RemoteScreen next, uint8_t cursor) {
    ui->screen = next;
    ui->cursor = cursor;
    ui->feedback[0] = '\0';
}

static uint8_t items(const RemoteUi* ui) {
    switch(ui->screen) {
    case RemoteDevices:
        return ui->available ? ui->count + 1 : 0;
    case RemoteLink:
        return 1;
    case RemoteControls:
        return 7;
    case RemotePresets:
        return Custom + 1;
    case RemoteRgb:
        return 4;
    case RemoteSettings:
        return 1;
    default:
        return 0;
    }
}

static uint8_t* edit_channel(RemoteUi* ui) {
    if(ui->cursor == 0) return &ui->edit.red;
    if(ui->cursor == 1) return &ui->edit.green;
    return &ui->edit.blue;
}

static RemoteAction adjust(RemoteUi* ui, int direction, bool repeat) {
    if(ui->screen == RemoteControls && ui->cursor == 1) {
        size_t i = 0;
        while(i + 1 < sizeof(levels) && levels[i] < ui->brightness)
            ++i;
        int next = (int)i + direction;
        if(next < 0 || next >= (int)sizeof(levels)) return RemoteNone;
        ui->brightness = levels[next];
        return RemoteColor;
    }
    if(ui->screen == RemoteRgb && ui->cursor < 3) {
        uint8_t* channel = edit_channel(ui);
        int value = *channel + direction * (repeat ? 16 : 1);
        *channel = value < 0 ? 0 : value > 255 ? 255 : (uint8_t)value;
    }
    return RemoteNone;
}

RemoteAction remote_ui_key(RemoteUi* ui, RemoteKey key, bool repeat) {
    if(repeat && (key == RemoteOk || key == RemoteBack)) return RemoteNone;
    if(key == RemoteBack) {
        switch(ui->screen) {
        case RemoteDevices:
            return RemoteExit;
        case RemoteControls:
        case RemoteLink:
            return RemoteDisconnect;
        case RemoteRgb:
            screen(ui, RemotePresets, Custom);
            break;
        case RemotePresets:
            screen(ui, RemoteControls, 0);
            break;
        case RemoteSettings:
            screen(ui, RemoteControls, 5);
            break;
        }
        return RemoteNone;
    }
    if(key == RemoteUp && ui->cursor) --ui->cursor;
    if(key == RemoteDown && ui->cursor + 1 < items(ui)) ++ui->cursor;
    if(key == RemoteLeft || key == RemoteRight)
        return adjust(ui, key == RemoteLeft ? -1 : 1, repeat);
    if(key == RemoteOk && ui->screen == RemoteDevices && !ui->available) return RemoteRetryRadio;
    if(key != RemoteOk || !items(ui)) return RemoteNone;
    switch(ui->screen) {
    case RemoteDevices:
        if(ui->cursor == ui->count) return RemoteScan;
        ui->selected = ui->peers[ui->cursor];
        screen(ui, RemoteLink, 0);
        return RemoteConnect;
    case RemoteLink:
        return ui->phase == Ks03Failed ? RemoteConnect : RemoteDisconnect;
    case RemoteControls:
        switch(ui->cursor) {
        case 0:
            screen(ui, RemotePresets, ui->preset);
            break;
        case 2:
            return RemoteOn;
        case 3:
            return RemoteOff;
        case 4:
            ui->edit = ui->color;
            screen(ui, RemoteRgb, 0);
            break;
        case 5:
            screen(ui, RemoteSettings, 0);
            break;
        case 6:
            return RemoteDisconnect;
        default:
            break;
        }
        break;
    case RemotePresets:
        if(ui->cursor == Custom) {
            ui->edit = ui->color;
            screen(ui, RemoteRgb, 0);
            break;
        }
        ui->preset = ui->cursor;
        ui->color = presets[ui->preset].color;
        screen(ui, RemoteControls, 0);
        return RemoteColor;
    case RemoteRgb:
        if(ui->cursor == 3) {
            ui->color = ui->edit;
            ui->preset = Custom;
            screen(ui, RemoteControls, 0);
            return RemoteColor;
        }
        break;
    case RemoteSettings:
        ui->auto_reconnect = !ui->auto_reconnect;
        return RemoteSave;
    }
    return RemoteNone;
}

static const char* device_name(const RemotePeer* peer, char* dest, size_t size) {
    if(peer->name[0]) return peer->name;
    const uint8_t* a = peer->address;
    snprintf(dest, size, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
    return dest;
}

static void row(const RemoteUi* ui, unsigned i, char* out, size_t size) {
    const char* label = "";
    char address[18];
    switch(ui->screen) {
    case RemoteDevices:
        label = (i < ui->count) ? device_name(&ui->peers[i], address, sizeof(address)) :
                                  (ui->scanning ? "Stop scan" : "Scan again");
        break;
    case RemoteLink:
        label = ui->phase == Ks03Failed ? "Retry connection" : "Cancel";
        break;
    case RemoteControls:
        switch(i) {
        case 0:
            snprintf(
                out,
                size,
                "Color   %s",
                ui->preset == Custom ? "Custom" : presets[ui->preset].name);
            return;
        case 1:
            snprintf(out, size, "Brightness   < %u%% >", ui->brightness);
            return;
        case 2:
            label = "Power on";
            break;
        case 3:
            label = "Power off";
            break;
        case 4:
            label = "Edit RGB";
            break;
        case 5:
            label = "Settings";
            break;
        case 6:
            label = "Disconnect";
            break;
        }
        break;
    case RemotePresets:
        label = i == Custom ? "Custom RGB" : presets[i].name;
        break;
    case RemoteRgb:
        if(i < 3) {
            unsigned val = i == 0 ? ui->edit.red : i == 1 ? ui->edit.green : ui->edit.blue;
            snprintf(out, size, "%s   < %u >", channels[i], val);
            return;
        }
        label = "Apply color";
        break;
    case RemoteSettings:
        label = ui->auto_reconnect ? "Auto reconnect   On" : "Auto reconnect   Off";
        break;
    }
    snprintf(out, size, "%s", label);
}

void remote_ui_frame(const RemoteUi* ui, RemoteFrame* frame) {
    *frame = (RemoteFrame){0};
    static const char* const titles[] = {
        "Devices", "Connection", "KS03 Remote", "Color presets", "Custom RGB", "Settings"};
    snprintf(frame->title, sizeof(frame->title), "%s", titles[ui->screen]);
    const char* badge = "";
    const char* foot = ui->feedback;
    char address[18];
    if(ui->screen == RemoteDevices) {
        badge = ui->scanning ? "Scanning" : "";
        if(!*foot) {
            if(ui->saved_only && ui->cursor == 0)
                foot = "Saved - OK to try";
            else if(!ui->count)
                foot = ui->scanning ? "Looking for KS03..." : "No KS03 found";
            else
                foot = "OK select   Back exit";
        }
        if(!ui->available) {
            snprintf(frame->rows[0], sizeof(frame->rows[0]), "Radio unavailable");
            snprintf(frame->rows[1], sizeof(frame->rows[1]), "%s", ui->feedback);
            snprintf(frame->rows[2], sizeof(frame->rows[2]), "Retry radio");
            foot = "OK retry   Back exit";
            frame->highlight = 2;
        }
    } else if(ui->screen == RemoteLink) {
        snprintf(
            frame->rows[0],
            sizeof(frame->rows[0]),
            "%s",
            device_name(&ui->selected, address, sizeof(address)));
        snprintf(frame->rows[1], sizeof(frame->rows[1]), "%s", ks03_phase_name(ui->phase));
        row(ui, 0, frame->rows[2], sizeof(frame->rows[2]));
        frame->highlight = 2;
        if(!*foot) foot = ui->error == Ks03Ok ? "Back to devices" : ks03_error_name(ui->error);
    } else {
        badge = ui->phase == Ks03Ready ? "Ready" : "Offline";
        if(!*foot) {
            if(ui->screen == RemotePresets)
                foot = ui->cursor < 3 ? "Verified color packet" : "Inferred RGB mix";
            else if(ui->screen == RemoteRgb)
                foot = "Hold L/R for steps of 16";
            else if(ui->screen == RemoteControls && ui->cursor == 1)
                foot = "Left / Right to adjust";
            else
                foot = "OK select   Back";
        }
    }
    if(ui->screen != RemoteLink && items(ui)) {
        uint8_t first = ui->cursor >= RemoteVisibleRows ? ui->cursor - RemoteVisibleRows + 1 : 0;
        frame->row_count = items(ui);
        frame->first_row = first;
        frame->highlight = ui->cursor - first;
        for(uint8_t i = first; i < items(ui) && i < first + RemoteVisibleRows; ++i) {
            row(ui, i, frame->rows[i - first], sizeof(frame->rows[0]));
        }
    }
    snprintf(frame->badge, sizeof(frame->badge), "%s", badge);
    snprintf(frame->foot, sizeof(frame->foot), "%s", foot);
}
