#include "remote_ui.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void device_selection(void) {
    RemoteUi ui;
    RemoteFrame frame;
    remote_ui_init(&ui);
    remote_ui_frame(&ui, &frame);
    assert(strcmp(frame.rows[0], "Radio unavailable") == 0);
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteRetryRadio);
    assert(remote_ui_key(&ui, RemoteBack, false) == RemoteExit);
    ui.available = true;
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteScan);
    RemotePeer peer = {.type = 1, .address = {0x01, 0x00, 0x00, 0x00, 0x00, 0xC0}};
    remote_peer_add(&ui, &peer);
    remote_ui_frame(&ui, &frame);
    assert(strcmp(frame.rows[0], "C0:00:00:00:00:01") == 0);
    strcpy(peer.name, "KS03~DEMO");
    remote_peer_add(&ui, &peer);
    assert(ui.count == 1 && strcmp(ui.peers[0].name, peer.name) == 0);
    peer.name[0] = 0;
    remote_peer_add(&ui, &peer);
    assert(ui.peers[0].name[0] == 'K');
    for(unsigned i = 0; i < 40; ++i) {
        peer.address[0] = (uint8_t)i;
        remote_peer_add(&ui, &peer);
    }
    assert(ui.count == RemoteDeviceLimit);
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteConnect);
    assert(ui.screen == RemoteLink && ui.selected.address[0] == 0x01);
    ui.phase = Ks03Failed;
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteConnect);
    assert(remote_ui_key(&ui, RemoteBack, false) == RemoteDisconnect);
}

static void lighting_controls(void) {
    RemoteUi ui;
    remote_ui_init(&ui);
    ui.available = true;
    ui.phase = Ks03Ready;
    ui.screen = RemoteControls;
    remote_ui_reported_color(&ui, (Ks03Color){0, 0, 255});
    assert(ui.preset == 2 && ui.color.blue == 255);
    assert(remote_ui_key(&ui, RemoteDown, false) == RemoteNone);
    static const uint8_t levels[] = {75, 50, 25, 10};
    for(unsigned i = 0; i < sizeof(levels); ++i) {
        assert(remote_ui_key(&ui, RemoteLeft, false) == RemoteColor);
        assert(ui.brightness == levels[i]);
    }
    assert(remote_ui_key(&ui, RemoteLeft, true) == RemoteNone);
    remote_ui_key(&ui, RemoteDown, false);
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteOn);
    assert(remote_ui_key(&ui, RemoteOk, true) == RemoteNone);
    remote_ui_key(&ui, RemoteDown, false);
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteOff);
    ui.cursor = 0;
    remote_ui_key(&ui, RemoteOk, false);
    assert(ui.screen == RemotePresets && ui.cursor == 2);
    for(int i = 2; i < 9; ++i)
        remote_ui_key(&ui, RemoteDown, false);
    remote_ui_key(&ui, RemoteOk, false);
    assert(ui.screen == RemoteRgb);
    for(int i = 0; i < 20; ++i)
        remote_ui_key(&ui, RemoteRight, true);
    assert(ui.edit.red == 255 && ui.color.red == 0);
    remote_ui_key(&ui, RemoteLeft, false);
    ui.cursor = 3;
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteColor);
    assert(ui.screen == RemoteControls && ui.color.red == 254 && ui.preset == 9);
    ui.cursor = 5;
    remote_ui_key(&ui, RemoteOk, false);
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteSave && !ui.auto_reconnect);
    remote_ui_key(&ui, RemoteBack, false);
    remote_ui_key(&ui, RemoteDown, false);
    assert(remote_ui_key(&ui, RemoteOk, false) == RemoteDisconnect);
}

int main(void) {
    device_selection();
    lighting_controls();
    puts("PASS remote UI device selection and lighting controls");
    return 0;
}
