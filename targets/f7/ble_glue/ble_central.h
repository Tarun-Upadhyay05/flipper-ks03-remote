#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct BleCentral BleCentral;
typedef struct Bt Bt;
typedef enum {
    CentralScan,
    CentralStopScan,
    CentralConnect,
    CentralCancelConnect,
    CentralDisconnect,
    CentralDiscoverServices,
    CentralDiscoverChars,
    CentralDiscoverDescriptors,
    CentralRead,
    CentralWrite,
    CentralWriteWithoutResponse,
    CentralNotifyEnable,
    CentralNotifyDisable,
} BleCentralOp;

typedef struct {
    BleCentralOp op;
    uint8_t address_type;
    uint8_t address[6]; /* controller byte order */
    uint16_t first, last; /* characteristic value handle for descriptor discovery */
    const uint8_t* data;
    uint8_t size;
} BleCentralCommand;

typedef enum {
    CentralAdvertisement,
    CentralScanEnded,
    CentralConnected,
    CentralDisconnected,
    CentralConnectFailed,
    CentralService,
    CentralCharacteristic,
    CentralDescriptor,
    CentralValue,
    CentralNotification,
    CentralProcedureDone,
    CentralFault,
} BleCentralEventKind;

typedef struct {
    BleCentralEventKind kind;
    uint8_t status, properties, address_type, address[6];
    int8_t rssi;
    uint16_t link, first, last;
    const uint8_t* data; /* UUID, AD structures, or value; valid only in callback */
    uint8_t size;
} BleCentralEvent;

typedef void (*BleCentralCallback)(const BleCentralEvent* event, void* context);

/* Exclusive BT-service lease. All calls including poll belong to one worker.
   One outstanding GAP/GATT procedure per session. Poll callbacks may submit
   the next command. After CentralFault, close outside the callback. */
BleCentral* ble_central_open(Bt* bt);
bool ble_central_close(Bt* bt, BleCentral* central);
uint8_t ble_central_command(BleCentral* central, const BleCentralCommand* command);
void ble_central_poll(BleCentral* central, BleCentralCallback callback, void* context);
/* Generic AD helpers support short names, complete names and base UUID encodings. */
bool ble_central_service16(const uint8_t* data, uint8_t size, uint16_t uuid);
bool ble_central_ad_service16(const uint8_t* data, uint8_t size, uint16_t uuid);
void ble_central_ad_name(const uint8_t* data, uint8_t size, char* result, uint8_t capacity);
