#include "ks03_radio.h"
#include <ble_central.h>
#include <bt/bt_service/bt.h>
#include <furi.h>
#include <furi_hal_bt.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    Idle,
    Scanning,
    StoppingScan,
    Connecting,
    Connected,
    Services,
    Characteristics,
    Descriptors,
    Subscribing,
    Reading,
    Closing,
} RadioState;

struct Ks03Radio {
    Bt* bt;
    BleCentral* central;
    RadioState state;
    uint8_t address_type, address[6];
    uint32_t scan_deadline;
    bool connect_after_scan, invalid, reset_required;
    Ks03Request request;
    Ks03Gatt gatt;
    uint16_t descriptor_end, previous_value;
    uint8_t identifier[20], id_length;
    const char* error;
};

typedef struct {
    Ks03Radio* radio;
    Ks03Session* session;
    Ks03RadioReportCallback report;
    void* context;
    uint32_t now;
} Poll;

Ks03Radio* ks03_radio_open(const char** error) {
    *error = "Need BLE Full stack";
    if(furi_hal_bt_get_radio_stack() != FuriHalBtStackFull) return NULL;
    *error = "Low memory";
    Ks03Radio* r = calloc(1, sizeof(Ks03Radio));
    if(!r) return NULL;
    r->bt = furi_record_open(RECORD_BT);
    r->central = ble_central_open(r->bt);
    if(!r->central) {
        *error = "BT busy or init failed";
        furi_record_close(RECORD_BT);
        free(r);
        return NULL;
    }
    *error = NULL;
    return r;
}

void ks03_radio_close(Ks03Radio* r) {
    if(!r) return;
    if(r->central && !ble_central_close(r->bt, r->central)) {
        FURI_LOG_E("KS03", "Could not restore serial profile");
    }
    furi_record_close(RECORD_BT);
    free(r);
}

static bool send(Ks03Radio* r, BleCentralCommand command) {
    if(!r->central) return false;
    uint8_t status = ble_central_command(r->central, &command);
    if(status) FURI_LOG_W("KS03", "Op %u failed: %02x", (unsigned)command.op, status);
    return status == 0;
}

bool ks03_radio_scan(Ks03Radio* r, bool start) {
    if(!r) return false;
    if(start) {
        if(r->state != Idle || !send(r, (BleCentralCommand){.op = CentralScan})) {
            r->error = "Scan failed";
            return false;
        }
        r->state = Scanning;
        r->scan_deadline = furi_get_tick() + 15000;
        r->error = NULL;
    } else if(r->state == Scanning) {
        if(!send(r, (BleCentralCommand){.op = CentralStopScan})) {
            r->error = "Scan stop failed";
            r->reset_required = true;
            return false;
        }
        r->state = StoppingScan;
        r->scan_deadline = furi_get_tick() + 1000;
    }
    return true;
}

bool ks03_radio_scanning(const Ks03Radio* r) {
    return r && (r->state == Scanning || r->state == StoppingScan);
}

const char* ks03_radio_error(const Ks03Radio* r) {
    return r ? r->error : "Radio unavailable";
}

void ks03_radio_select(Ks03Radio* r, uint8_t type, const uint8_t address[6]) {
    r->address_type = type;
    memcpy(r->address, address, 6);
}

static void result(Poll* poll, Ks03EventKind kind) {
    Ks03Radio* r = poll->radio;
    Ks03Event e = {
        .kind = kind,
        .generation = r->request.generation,
        .serial = r->request.serial,
        .gatt = r->gatt,
        .data = r->identifier,
        .length = r->id_length};
    ks03_event(poll->session, &e, poll->now);
}

static void connect_selected(Poll* poll) {
    Ks03Radio* r = poll->radio;
    r->connect_after_scan = false;
    BleCentralCommand command = {.op = CentralConnect, .address_type = r->address_type};
    memcpy(command.address, r->address, 6);
    if(send(r, command))
        r->state = Connecting;
    else
        result(poll, Ks03Rejected);
}

static void
    start_procedure(Poll* poll, RadioState next, BleCentralOp op, uint16_t first, uint16_t last) {
    Ks03Radio* r = poll->radio;
    if(send(r, (BleCentralCommand){.op = op, .first = first, .last = last}))
        r->state = next;
    else
        result(poll, Ks03Rejected);
}

static bool matches(const BleCentralEvent* event, uint16_t uuid) {
    return ble_central_service16(event->data, event->size, uuid);
}

static void characteristic(Ks03Radio* r, const BleCentralEvent* e) {
    Ks03Gatt* g = &r->gatt;
    if(e->first <= r->previous_value || e->last <= e->first || e->last > g->service_end) {
        r->invalid = true;
        return;
    }
    if(g->notify && r->previous_value == g->notify) r->descriptor_end = e->first - 1;
    r->previous_value = e->last;
    if(matches(e, Ks03NotifyUuid)) {
        if(g->notify) r->invalid = true;
        g->notify = e->last;
        g->notify_properties = e->properties;
        r->descriptor_end = g->service_end;
    } else if(matches(e, Ks03CommandUuid)) {
        if(g->command) r->invalid = true;
        g->command = e->last;
        g->command_properties = e->properties;
    } else if(matches(e, Ks03IdUuid)) {
        if(g->identify) r->invalid = true;
        g->identify = e->last;
        g->id_properties = e->properties;
    }
}

static void procedure_done(Poll* poll, uint8_t status) {
    Ks03Radio* r = poll->radio;
    RadioState stage = r->state;
    if(stage < Services || stage > Reading) return;
    r->state = Connected;
    Ks03Gatt* g = &r->gatt;
    if(status) {
        result(poll, Ks03Rejected);
        return;
    }
    if(!r->invalid && stage == Services && g->service_start && g->service_end > g->service_start) {
        r->previous_value = g->service_start;
        start_procedure(
            poll, Characteristics, CentralDiscoverChars, g->service_start, g->service_end);
    } else if(
        !r->invalid && stage == Characteristics && g->command && g->notify && g->identify &&
        r->descriptor_end > g->notify) {
        start_procedure(
            poll, Descriptors, CentralDiscoverDescriptors, g->notify, r->descriptor_end);
    } else {
        if(r->invalid) *g = (Ks03Gatt){0};
        result(poll, Ks03Complete);
    }
}

static void receive(const BleCentralEvent* e, void* context) {
    Poll* poll = context;
    Ks03Radio* r = poll->radio;
    Ks03Gatt* g = &r->gatt;
    if(r->reset_required) return;
    switch(e->kind) {
    case CentralAdvertisement:
        if(r->state == Scanning && poll->report) {
            Ks03RadioReport report = {.address_type = e->address_type, .rssi = e->rssi};
            memcpy(report.address, e->address, 6);
            ble_central_ad_name(e->data, e->size, report.name, sizeof(report.name));
            report.has_service = ble_central_ad_service16(e->data, e->size, Ks03ServiceUuid);
            poll->report(&report, poll->context);
        }
        break;
    case CentralScanEnded:
        if(!ks03_radio_scanning(r)) break;
        r->state = Idle;
        if(r->connect_after_scan && poll->session->phase == Ks03Connecting) connect_selected(poll);
        r->connect_after_scan = false;
        break;
    case CentralConnected:
        if(r->state == Closing) {
            if(!send(r, (BleCentralCommand){.op = CentralDisconnect})) r->reset_required = true;
        } else if(r->state == Connecting) {
            r->state = Connected;
            bool same = e->address_type == r->address_type && !memcmp(e->address, r->address, 6);
            result(poll, same ? Ks03Complete : Ks03Rejected);
        } else
            r->reset_required = true;
        break;
    case CentralConnectFailed:
        if(r->state != Connecting && r->state != Closing) break;
        r->state = Idle;
        result(poll, Ks03Disconnected);
        break;
    case CentralDisconnected:
        r->state = Idle;
        result(poll, Ks03Disconnected);
        break;
    case CentralService:
        if(r->state == Services && matches(e, Ks03ServiceUuid)) {
            if(g->service_uuid) r->invalid = true;
            g->service_uuid = Ks03ServiceUuid;
            g->service_start = e->first;
            g->service_end = e->last;
        }
        break;
    case CentralCharacteristic:
        if(r->state == Characteristics) characteristic(r, e);
        break;
    case CentralDescriptor:
        if(r->state == Descriptors && matches(e, Ks03CccdUuid)) {
            if(g->cccd || e->first <= g->notify || e->first > r->descriptor_end) r->invalid = true;
            g->cccd = e->first;
            g->cccd_owner = g->notify;
        }
        break;
    case CentralValue:
        if(r->state == Reading && e->size == sizeof(r->identifier)) {
            memcpy(r->identifier, e->data, e->size);
            r->id_length = e->size;
        }
        break;
    case CentralNotification: {
        Ks03Event event = {
            .kind = Ks03Notification,
            .generation = r->request.generation,
            .handle = e->first,
            .data = e->data,
            .length = e->size};
        ks03_event(poll->session, &event, poll->now);
        break;
    }
    case CentralProcedureDone:
        procedure_done(poll, e->status);
        break;
    case CentralFault:
        r->reset_required = true;
        break;
    }
}

static void submit(Poll* poll) {
    Ks03Radio* r = poll->radio;
    Ks03Request* req = &r->request;
    switch(req->op) {
    case Ks03Connect:
        if(ks03_radio_scanning(r)) {
            r->connect_after_scan = true;
            ks03_radio_scan(r, false);
        } else
            connect_selected(poll);
        break;
    case Ks03Discover:
        r->gatt = (Ks03Gatt){0};
        r->invalid = false;
        start_procedure(poll, Services, CentralDiscoverServices, 0, 0);
        break;
    case Ks03Subscribe:
        start_procedure(poll, Subscribing, CentralNotifyEnable, req->handle, 0);
        break;
    case Ks03Read:
        r->id_length = 0;
        start_procedure(poll, Reading, CentralRead, req->handle, 0);
        break;
    case Ks03WriteNoResponse: {
        BleCentralCommand cmd = {
            .op = CentralWriteWithoutResponse,
            .first = req->handle,
            .data = req->data,
            .size = req->length};
        result(poll, send(r, cmd) ? Ks03Complete : Ks03Rejected);
        break;
    }
    case Ks03Close:
        r->connect_after_scan = false;
        if(r->state == Idle || ks03_radio_scanning(r)) {
            result(poll, Ks03Complete);
        } else {
            BleCentralOp op = r->state == Connecting ? CentralCancelConnect : CentralDisconnect;
            r->state = Closing;
            if(!send(r, (BleCentralCommand){.op = op})) r->reset_required = true;
        }
        break;
    }
}

void ks03_radio_poll(
    Ks03Radio* r,
    Ks03Session* session,
    Ks03RadioReportCallback report,
    void* context,
    uint32_t now) {
    Poll poll = {r, session, report, context, now};
    if(r->central) ble_central_poll(r->central, receive, &poll);
    if(ks03_radio_scanning(r) && (int32_t)(now - r->scan_deadline) >= 0) {
        if(r->state == Scanning)
            ks03_radio_scan(r, false);
        else
            r->reset_required = true;
    }
    if(session->phase == Ks03Failed && session->cleanup_pending &&
       session->error == Ks03CloseTimeout)
        r->reset_required = true;
    if(r->reset_required) {
        /* Drain/restart outside the callback. Closing the lease joins the old event thread. */
        bool restored = ble_central_close(r->bt, r->central);
        r->central = restored ? ble_central_open(r->bt) : NULL;
        r->state = Idle;
        r->reset_required = r->connect_after_scan = false;
        r->error = r->central ? "Radio restarted" : "Restart app";
        if(session->cleanup_pending) {
            Ks03Event retired = {.kind = Ks03Disconnected, .generation = session->generation};
            ks03_event(session, &retired, now);
        }
    }
    while(!r->reset_required && ks03_next(session, &r->request))
        submit(&poll);
}
