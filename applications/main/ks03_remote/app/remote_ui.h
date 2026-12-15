#pragma once

#include "../protocol/ks03_protocol.h"

enum {
    RemoteDeviceLimit = 12,
    RemoteVisibleRows = 3
};

typedef struct {
    uint8_t type, address[6]; /* Address bytes in Bluetooth controller order. */
    char name[32];
} RemotePeer;

typedef enum {
    RemoteDevices,
    RemoteLink,
    RemoteControls,
    RemotePresets,
    RemoteRgb,
    RemoteSettings
} RemoteScreen;
typedef enum {
    RemoteUp,
    RemoteDown,
    RemoteLeft,
    RemoteRight,
    RemoteOk,
    RemoteBack
} RemoteKey;
typedef enum {
    RemoteNone,
    RemoteScan,
    RemoteConnect,
    RemoteDisconnect,
    RemoteColor,
    RemoteOn,
    RemoteOff,
    RemoteSave,
    RemoteRetryRadio,
    RemoteExit,
} RemoteAction;

typedef struct {
    RemoteScreen screen;
    uint8_t cursor, count, brightness, preset;
    Ks03Color color, edit;
    RemotePeer peers[RemoteDeviceLimit], selected;
    bool scanning, available, auto_reconnect, saved_only;
    Ks03Phase phase;
    Ks03Error error;
    char feedback[40];
} RemoteUi;

/* A complete immutable snapshot for the GUI service's draw callback. */
typedef struct {
    char title[24], badge[16], rows[RemoteVisibleRows][40], foot[48];
    uint8_t highlight, first_row, row_count;
} RemoteFrame;

void remote_ui_init(RemoteUi* ui);
void remote_ui_reported_color(RemoteUi* ui, Ks03Color color);
bool remote_peer_equal(const RemotePeer* a, const RemotePeer* b);
void remote_peer_add(RemoteUi* ui, const RemotePeer* peer);
RemoteAction remote_ui_key(RemoteUi* ui, RemoteKey key, bool repeat);
void remote_ui_frame(const RemoteUi* ui, RemoteFrame* frame);
