#include "ks03_protocol.h"

#include <string.h>

static const uint8_t hello[] = {0x5F, 0x01, 0x00, 0xF5};
static const uint8_t init2[] = {0x7E, 0x07, 0x83, 0x17, 0x0A, 0x21, 0x04, 0xFF, 0xEF};
/* AFD3 compatibility check only. No controller-specific value is embedded. */
static bool compatible_id(const uint8_t* data, size_t length) {
    static const char shape[] = "LLLLDDLLDDVDD";
    if(!data || length != 20) return false;
    for(size_t i = 0; i < sizeof(shape) - 1; ++i) {
        if(shape[i] == 'L' && (data[i] < 'A' || data[i] > 'Z')) return false;
        if(shape[i] == 'D' && (data[i] < '0' || data[i] > '9')) return false;
        if(shape[i] == 'V' && data[i] != 'V') return false;
    }
    for(size_t i = sizeof(shape) - 1; i < length; ++i) {
        if(data[i]) return false;
    }
    return true;
}

enum {
    ConnectTimeout = 8000,
    InitTimeout = 2800,
    StatusTimeout = 750,
    SettleTime = 200,
    SendInterval = 100,
    WriteTimeout = 1000,
    CloseTimeout = 3000,
    MaxRetries = 3,
};

static bool due(uint32_t now, uint32_t when) {
    return (now - when) < UINT32_C(0x80000000);
}

bool ks03_encode_rgb(int r, int g, int b, int brightness, uint8_t out[10]) {
    if(!out || r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255 ||
       brightness < Ks03BrightnessMin || brightness > Ks03BrightnessMax) {
        return false;
    }
    const uint8_t packet[] = {
        0x5A, 0, 1, (uint8_t)r, (uint8_t)g, (uint8_t)b, 0, (uint8_t)brightness, 0, 0xA5};
    memcpy(out, packet, sizeof(packet));
    return true;
}

void ks03_encode_power(bool on, uint8_t out[4]) {
    const uint8_t packet[] = {0x5B, on ? 0xF0 : 0x0F, 0, 0xB5};
    memcpy(out, packet, sizeof(packet));
}

bool ks03_parse_status(const uint8_t* data, size_t size, Ks03Color* color) {
    if(!data || !color || size != 12 || data[0] != 0x5F || data[1] != 6 || data[2] != 1 ||
       data[3] != 0xF0 || data[11] != 0x5F) {
        return false;
    }
    *color = (Ks03Color){data[4], data[5], data[6]};
    return true;
}

bool ks03_valid_gatt(const Ks03Gatt* gatt) {
    if(!gatt || gatt->service_uuid != Ks03ServiceUuid || !gatt->service_start ||
       gatt->cccd_owner != gatt->notify || gatt->cccd <= gatt->notify ||
       !(gatt->command_properties & 0x04) || !(gatt->notify_properties & 0x10) ||
       !(gatt->id_properties & 0x02)) {
        return false;
    }
    const uint16_t handles[] = {gatt->command, gatt->notify, gatt->identify, gatt->cccd};
    for(size_t i = 0; i < sizeof(handles) / sizeof(handles[0]); ++i) {
        if(handles[i] <= gatt->service_start || handles[i] > gatt->service_end) return false;
        for(size_t j = 0; j < i; ++j) {
            if(handles[i] == handles[j]) return false;
        }
    }
    return !(gatt->notify < gatt->command && gatt->command < gatt->cccd) &&
           !(gatt->notify < gatt->identify && gatt->identify < gatt->cccd);
}

void ks03_init(Ks03Session* session) {
    *session = (Ks03Session){.phase = Ks03Idle, .auto_reconnect = true};
}

static void issue(
    Ks03Session* s,
    Ks03Phase phase,
    Ks03Op op,
    uint16_t handle,
    const uint8_t* data,
    uint8_t len) {
    s->phase = phase;
    s->request = (Ks03Request){
        .op = op,
        .generation = s->generation,
        .serial = ++s->serial,
        .handle = handle,
        .length = len};
    if(len) memcpy(s->request.data, data, len);
    s->request_pending = s->request_active = true;
}

bool ks03_next(Ks03Session* s, Ks03Request* request) {
    if(!s->request_pending || !request) return false;
    *request = s->request;
    s->request_pending = false;
    return true;
}

static void clear_link(Ks03Session* s) {
    s->has_reported_rgb = s->has_sent_rgb = s->has_sent_power = false;
    s->got_hello_status = false;
    s->queued_length = 0;
    s->gatt = (Ks03Gatt){0};
}

static void connect(Ks03Session* s, uint32_t now) {
    clear_link(s);
    ++s->generation;
    s->deadline = now + ConnectTimeout;
    s->error = Ks03Ok;
    s->manual_stop = false;
    s->cleanup_pending = true;
    issue(s, Ks03Connecting, Ks03Connect, 0, NULL, 0);
}

bool ks03_start(Ks03Session* s, uint32_t now) {
    if(s->cleanup_pending ||
       (s->phase != Ks03Idle && s->phase != Ks03Failed && s->phase != Ks03Backoff))
        return false;
    s->retries = 0;
    connect(s, now);
    return true;
}

static void released(Ks03Session* s, uint32_t now) {
    clear_link(s);
    s->cleanup_pending = s->request_active = s->request_pending = false;
    if(s->manual_stop) {
        s->phase = Ks03Idle;
        s->error = Ks03Ok;
    } else if(s->auto_reconnect && s->retries < MaxRetries) {
        s->deadline = now + (1000U << s->retries);
        ++s->retries;
        s->phase = Ks03Backoff;
    } else {
        s->phase = Ks03Failed;
    }
}

static void close_link(Ks03Session* s, Ks03Error error, uint32_t now) {
    clear_link(s);
    s->error = error;
    s->deadline = now + CloseTimeout;
    issue(s, Ks03Closing, Ks03Close, 0, NULL, 0);
}

void ks03_stop(Ks03Session* s, uint32_t now) {
    s->manual_stop = true;
    if(!s->cleanup_pending || (s->phase == Ks03Connecting && s->request_pending)) {
        released(s, now);
    } else if(s->phase != Ks03Closing && !(s->phase == Ks03Failed && s->request_active)) {
        close_link(s, Ks03Ok, now);
    }
}

Ks03QueueResult ks03_set_rgb(Ks03Session* s, int r, int g, int b, int brightness) {
    uint8_t packet[10];
    if(!ks03_encode_rgb(r, g, b, brightness, packet)) return Ks03InvalidInput;
    if(s->phase != Ks03Ready) return Ks03NotReady;
    if(s->queued_length && s->queued[0] != 0x5A) return Ks03Busy;
    memcpy(s->queued, packet, sizeof(packet));
    s->queued_length = sizeof(packet);
    return Ks03Queued;
}

Ks03QueueResult ks03_set_power(Ks03Session* s, bool on) {
    if(s->phase != Ks03Ready) return Ks03NotReady;
    if(s->queued_length) return Ks03Busy;
    ks03_encode_power(on, s->queued);
    s->queued_length = 4;
    return Ks03Queued;
}

void ks03_tick(Ks03Session* s, uint32_t now) {
    if(s->phase >= Ks03Discovering && s->phase <= Ks03SendingInit && due(now, s->init_deadline)) {
        close_link(s, Ks03OperationTimeout, now);
        return;
    }
    switch(s->phase) {
    case Ks03Connecting:
        if(due(now, s->deadline)) close_link(s, Ks03OperationTimeout, now);
        break;
    case Ks03WaitingStatus:
        if(due(now, s->deadline)) close_link(s, Ks03NotificationTimeout, now);
        break;
    case Ks03Settling:
        if(due(now, s->deadline))
            issue(s, Ks03SendingInit, Ks03WriteNoResponse, s->gatt.command, init2, sizeof(init2));
        break;
    case Ks03Ready:
        if(s->request_active) {
            if(due(now, s->deadline)) close_link(s, Ks03OperationTimeout, now);
        } else if(s->queued_length && due(now, s->next_send)) {
            issue(s, Ks03Ready, Ks03WriteNoResponse, s->gatt.command, s->queued, s->queued_length);
            s->queued_length = 0;
            s->deadline = now + WriteTimeout;
        } else if(!s->queued_length) {
            /* Keep an idle deadline comparable even on multi-week sessions. */
            if(due(now, s->next_send)) s->next_send = now;
        }
        break;
    case Ks03Closing:
        if(due(now, s->deadline)) {
            s->phase = Ks03Failed;
            s->error = Ks03CloseTimeout;
        }
        break;
    case Ks03Backoff:
        if(!s->auto_reconnect)
            s->phase = Ks03Failed;
        else if(due(now, s->deadline))
            connect(s, now);
        break;
    default:
        break;
    }
}

static void notification(Ks03Session* s, const Ks03Event* e, uint32_t now) {
    if(!s->gatt.notify || e->handle != s->gatt.notify ||
       !ks03_parse_status(e->data, e->length, &s->reported_rgb))
        return;
    s->has_reported_rgb = true;
    if((s->phase == Ks03SendingHello && !s->request_pending) || s->phase == Ks03WaitingStatus) {
        if(!s->got_hello_status) {
            s->got_hello_status = true;
            s->hello_status_time = now;
        }
        if(s->phase == Ks03WaitingStatus) {
            s->phase = Ks03Settling;
            s->deadline = s->hello_status_time + SettleTime;
        }
    }
}

static void accepted_write(Ks03Session* s, uint32_t now) {
    const uint8_t* data = s->request.data;
    if(s->phase == Ks03SendingHello) {
        if(s->got_hello_status) {
            s->phase = Ks03Settling;
            s->deadline = s->hello_status_time + SettleTime;
        } else {
            s->phase = Ks03WaitingStatus;
            s->deadline = now + StatusTimeout;
        }
    } else if(s->phase == Ks03SendingInit) {
        s->phase = Ks03Ready;
        s->retries = 0;
        s->next_send = now;
    } else if(s->phase == Ks03Ready) {
        if(data[0] == 0x5A) {
            s->has_sent_rgb = true;
            s->sent_rgb = (Ks03Color){data[3], data[4], data[5]};
            s->sent_brightness = data[7];
        } else {
            s->has_sent_power = true;
            s->sent_power = data[1] == 0xF0;
        }
        s->next_send = now + SendInterval;
    }
}

void ks03_event(Ks03Session* s, const Ks03Event* e, uint32_t now) {
    if(!e || e->generation != s->generation || !s->cleanup_pending) return;
    ks03_tick(s, now);
    if(e->kind == Ks03Disconnected) {
        if(s->phase != Ks03Closing && s->phase != Ks03Failed) s->error = Ks03LinkLost;
        released(s, now);
        return;
    }
    if(e->kind == Ks03Notification) {
        notification(s, e, now);
        return;
    }
    if(!s->request_active || s->request_pending || e->serial != s->request.serial) return;
    if(e->kind != Ks03Complete && e->kind != Ks03Rejected) return;
    s->request_active = false;
    if(e->kind == Ks03Rejected) {
        if(s->request.op == Ks03Close) {
            s->phase = Ks03Failed;
            s->error = Ks03TransportError;
        } else {
            close_link(s, Ks03TransportError, now);
        }
        return;
    }
    switch(s->request.op) {
    case Ks03Connect:
        s->init_deadline = now + InitTimeout;
        issue(s, Ks03Discovering, Ks03Discover, 0, NULL, 0);
        break;
    case Ks03Discover:
        if(!ks03_valid_gatt(&e->gatt)) {
            close_link(s, Ks03InvalidGatt, now);
            break;
        }
        s->gatt = e->gatt;
        {
            const uint8_t enable[] = {1, 0};
            issue(s, Ks03Subscribing, Ks03Subscribe, s->gatt.cccd, enable, sizeof(enable));
        }
        break;
    case Ks03Subscribe:
        issue(s, Ks03ReadingId, Ks03Read, s->gatt.identify, NULL, 0);
        break;
    case Ks03Read:
        if(!compatible_id(e->data, e->length)) {
            close_link(s, Ks03UnexpectedId, now);
            break;
        }
        issue(s, Ks03SendingHello, Ks03WriteNoResponse, s->gatt.command, hello, sizeof(hello));
        break;
    case Ks03WriteNoResponse:
        accepted_write(s, now);
        break;
    case Ks03Close:
        released(s, now);
        break;
    }
}

const char* ks03_phase_name(Ks03Phase phase) {
    static const char* const names[] = {
        "Idle",
        "Connecting",
        "Discovering",
        "Subscribing",
        "Reading ID",
        "Sending hello",
        "Waiting for status",
        "Initializing",
        "Sending init",
        "Ready",
        "Disconnecting",
        "Retry pending",
        "Failed"};
    return (unsigned)phase < sizeof(names) / sizeof(names[0]) ? names[phase] : "Unknown";
}

const char* ks03_error_name(Ks03Error error) {
    static const char* const names[] = {
        "OK",
        "BLE request failed",
        "Invalid KS03 service",
        "Unexpected KS03 ID",
        "Operation timed out",
        "No status reply",
        "Link lost",
        "Disconnect timed out"};
    return (unsigned)error < sizeof(names) / sizeof(names[0]) ? names[error] : "Unknown error";
}
