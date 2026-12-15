#include "ble_central_i.h"
#include "ble_central_decode.h"
#include "app_common.h"
#include <ble/ble.h>
#include <furi.h>
#include <furi_hal_bt.h>
#include <furi_hal_version.h>
#include <string.h>

typedef struct {
    uint8_t code, count, bytes[255];
} CentralFrame;

typedef enum {
    CentralIdle,
    CentralScanning,
    CentralStopping,
    CentralConnecting,
    CentralCancelling,
    CentralLinked,
    CentralGattBusy,
    CentralDisconnecting,
    CentralFailed,
} CentralState;

struct BleCentral {
    FuriMessageQueue* queue;
    CentralFrame incoming;
    uint16_t link;
    CentralState state;
    bool overflow;
};

#define NO_LINK UINT16_MAX

/* Written on the BT service thread. Never destroy the routing mutex. */
static FuriMutex* route_mutex;
static BleCentral* owner;

BleCentral* ble_central_open(Bt* bt) {
    if(!bt || furi_hal_bt_get_radio_stack() != FuriHalBtStackFull) return NULL;
    BleCentral* central = malloc(sizeof(BleCentral));
    if(!central) return NULL;
    central->queue = furi_message_queue_alloc(12, sizeof(CentralFrame));
    central->link = NO_LINK;
    central->state = CentralIdle;
    central->overflow = false;
    if(central->queue && bt_central_set_lease(bt, central, true)) return central;
    if(central->queue) furi_message_queue_free(central->queue);
    free(central);
    return NULL;
}

bool ble_central_close(Bt* bt, BleCentral* central) {
    if(!central) return false;
    bool restored = bt_central_set_lease(bt, central, false);
    furi_message_queue_free(central->queue);
    free(central);
    return restored;
}

void ble_central_init(void) {
    route_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
}

bool ble_central_attach(BleCentral* central) {
    furi_mutex_acquire(route_mutex, FuriWaitForever);
    owner = central;
    furi_mutex_release(route_mutex);
    uint16_t svc, name, appearance;
    /* CubeWB 1.20.0 ble_gatt_aci.h, ACI_GATT_SET_EVENT_MASK. Enable ATT
       discovery, read, notification, timeout and procedure completion. */
    const uint32_t client_events = 0x0002U | 0x0008U | 0x0020U | 0x0040U | 0x0200U | 0x4000U |
                                   0x10000U;
    return aci_hal_write_config_data(
               CONFIG_DATA_PUBADDR_OFFSET,
               CONFIG_DATA_PUBADDR_LEN,
               furi_hal_version_get_ble_mac()) == BLE_STATUS_SUCCESS &&
           aci_gatt_init() == BLE_STATUS_SUCCESS &&
           aci_gap_init(GAP_CENTRAL_ROLE | GAP_OBSERVER_ROLE, 0, 8, &svc, &name, &appearance) ==
               BLE_STATUS_SUCCESS &&
           aci_gap_set_event_mask(0x0080U) == BLE_STATUS_SUCCESS &&
           aci_gatt_set_event_mask(client_events) == BLE_STATUS_SUCCESS;
}

void ble_central_detach(void) {
    if(!route_mutex) return;
    furi_mutex_acquire(route_mutex, FuriWaitForever);
    owner = NULL;
    furi_mutex_release(route_mutex);
}

bool ble_central_route(void* packet) {
    if(!route_mutex) return false;
    furi_mutex_acquire(route_mutex, FuriWaitForever);
    bool handled = owner != NULL;
    if(handled) {
        const hci_event_pckt* hci = (const void*)((const hci_uart_pckt*)packet)->data;
        bool advert = hci->evt == HCI_LE_META_EVT_CODE && hci->plen &&
                      (hci->data[0] == HCI_LE_ADVERTISING_REPORT_SUBEVT_CODE ||
                       hci->data[0] == HCI_LE_EXTENDED_ADVERTISING_REPORT_SUBEVT_CODE);
        /* Leave room for control traffic during crowded scans. */
        if(!advert || furi_message_queue_get_space(owner->queue) > 4) {
            owner->incoming.code = hci->evt;
            owner->incoming.count = hci->plen;
            memcpy(owner->incoming.bytes, hci->data, hci->plen);
            if(furi_message_queue_put(owner->queue, &owner->incoming, 0) != FuriStatusOk &&
               !advert) {
                owner->overflow = true;
            }
        }
    }
    furi_mutex_release(route_mutex);
    return handled;
}

static uint8_t execute(uint16_t link, const BleCentralCommand* command) {
    switch(command->op) {
    case CentralScan:
        return aci_gap_start_observation_proc(0x60, 0x30, 1, 0, 1, 0);
    case CentralStopScan:
        return aci_gap_terminate_gap_proc(GAP_OBSERVATION_PROC);
    case CentralConnect:
        if(command->address_type > 1 || link != NO_LINK) return BLE_STATUS_INVALID_PARAMS;
        return aci_gap_create_connection(
            0x60, 0x40, command->address_type, command->address, 0, 24, 32, 0, 300, 0, 0);
    case CentralCancelConnect:
        return aci_gap_terminate_gap_proc(GAP_DIRECT_CONNECTION_ESTABLISHMENT_PROC);
    case CentralDisconnect:
        return aci_gap_terminate(link, 0x13);
    case CentralDiscoverServices:
        return aci_gatt_disc_all_primary_services(link);
    case CentralDiscoverChars:
        return aci_gatt_disc_all_char_of_service(link, command->first, command->last);
    case CentralDiscoverDescriptors:
        return aci_gatt_disc_all_char_desc(link, command->first, command->last);
    case CentralRead:
        return aci_gatt_read_char_value(link, command->first);
    case CentralWrite:
    case CentralWriteWithoutResponse:
        if(!command->data || !command->size || command->size > 20)
            return BLE_STATUS_INVALID_PARAMS;
        if(command->op == CentralWrite)
            return aci_gatt_write_char_value(link, command->first, command->size, command->data);
        return aci_gatt_write_without_resp(link, command->first, command->size, command->data);
    case CentralNotifyEnable:
    case CentralNotifyDisable: {
        uint8_t cccd[2] = {command->op == CentralNotifyEnable, 0};
        return aci_gatt_write_char_desc(link, command->first, sizeof(cccd), cccd);
    }
    default:
        return BLE_STATUS_INVALID_PARAMS;
    }
}

uint8_t ble_central_command(BleCentral* central, const BleCentralCommand* command) {
    if(!central || !command) return BLE_STATUS_INVALID_PARAMS;
    CentralState required = CentralLinked;
    CentralState next = CentralGattBusy;
    switch(command->op) {
    case CentralScan:
        required = CentralIdle;
        next = CentralScanning;
        break;
    case CentralStopScan:
        required = CentralScanning;
        next = CentralStopping;
        break;
    case CentralConnect:
        required = CentralIdle;
        next = CentralConnecting;
        break;
    case CentralCancelConnect:
        required = CentralConnecting;
        next = CentralCancelling;
        break;
    case CentralDisconnect:
        if(central->state == CentralGattBusy) required = CentralGattBusy;
        next = CentralDisconnecting;
        break;
    case CentralDiscoverServices:
        break;
    case CentralDiscoverChars:
    case CentralDiscoverDescriptors:
        if(!command->first || command->first >= command->last) return BLE_STATUS_INVALID_PARAMS;
        break;
    case CentralWriteWithoutResponse:
        next = CentralLinked;
        if(!command->first) return BLE_STATUS_INVALID_PARAMS;
        break;
    case CentralRead:
    case CentralWrite:
    case CentralNotifyEnable:
    case CentralNotifyDisable:
        if(!command->first) return BLE_STATUS_INVALID_PARAMS;
        break;
    default:
        return BLE_STATUS_INVALID_PARAMS;
    }
    if(central->state != required) return BLE_STATUS_BUSY;
    uint8_t status = execute(central->link, command);
    if(status == BLE_STATUS_SUCCESS) central->state = next;
    return status;
}

typedef struct {
    BleCentral* central;
    BleCentralCallback callback;
    void* context;
} CentralDispatch;

static void dispatch(const BleCentralEvent* event, void* context) {
    CentralDispatch* delivery = context;
    BleCentral* central = delivery->central;
    switch(event->kind) {
    case CentralScanEnded:
        if(central->state != CentralScanning && central->state != CentralStopping) return;
        central->state = CentralIdle;
        break;
    case CentralConnectFailed:
        if(central->state != CentralConnecting && central->state != CentralCancelling) return;
        central->state = CentralIdle;
        break;
    case CentralConnected:
        central->state = CentralLinked;
        break;
    case CentralDisconnected:
        central->state = CentralIdle;
        break;
    case CentralProcedureDone:
        if(central->state != CentralGattBusy) return;
        central->state = CentralLinked;
        break;
    case CentralFault:
        central->state = CentralFailed;
        break;
    default:
        break;
    }
    delivery->callback(event, delivery->context);
}

void ble_central_poll(BleCentral* central, BleCentralCallback cb, void* ctx) {
    if(!central || !cb || central->state == CentralFailed) return;
    CentralDispatch delivery = {central, cb, ctx};
    furi_mutex_acquire(route_mutex, FuriWaitForever);
    bool fault = central->overflow;
    central->overflow = false;
    furi_mutex_release(route_mutex);
    if(fault) {
        BleCentralEvent lost = {.kind = CentralFault};
        dispatch(&lost, &delivery);
        return;
    }
    CentralFrame frame;
    /* Bound each drain so the worker can always process cancellation and timeouts. */
    for(unsigned i = 0; i < 12 && central->state != CentralFailed &&
                        furi_message_queue_get(central->queue, &frame, 0) == FuriStatusOk;
        i++)
        ble_central_decode(
            &central->link, frame.code, frame.bytes, frame.count, dispatch, &delivery);
}
