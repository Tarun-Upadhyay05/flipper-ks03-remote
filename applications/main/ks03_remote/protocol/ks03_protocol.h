#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All calls belong to one worker. Marshal radio callbacks to that worker.
 * Times are monotonic milliseconds, wrapping at 2^32. The worker calls tick
 * at least every 20 ms and drains next after every input or tick. */
enum {
    Ks03ServiceUuid = 0xAFD0,
    Ks03CommandUuid = 0xAFD1,
    Ks03NotifyUuid = 0xAFD2,
    Ks03IdUuid = 0xAFD3,
    Ks03CccdUuid = 0x2902,
    Ks03BrightnessMin = 10,
    Ks03BrightnessMax = 100,
};

typedef enum {
    Ks03Idle,
    Ks03Connecting,
    Ks03Discovering,
    Ks03Subscribing,
    Ks03ReadingId,
    Ks03SendingHello,
    Ks03WaitingStatus,
    Ks03Settling,
    Ks03SendingInit,
    Ks03Ready,
    Ks03Closing,
    Ks03Backoff,
    Ks03Failed,
} Ks03Phase;

typedef enum {
    Ks03Ok,
    Ks03TransportError,
    Ks03InvalidGatt,
    Ks03UnexpectedId,
    Ks03OperationTimeout,
    Ks03NotificationTimeout,
    Ks03LinkLost,
    Ks03CloseTimeout,
} Ks03Error;

/* Build this from exactly one AFD0 service. Each value handle and property
 * mask comes from the matching characteristic declaration. The CCCD must be
 * discovered in AFD2's descriptor range. Leave missing fields zero. */
typedef struct {
    uint16_t service_uuid, service_start, service_end;
    uint16_t command, notify, identify, cccd;
    uint8_t command_properties, notify_properties, id_properties;
    uint16_t cccd_owner; /* owning characteristic value handle */
} Ks03Gatt;

typedef enum {
    Ks03Connect,
    Ks03Discover,
    Ks03Subscribe,
    Ks03Read,
    Ks03WriteNoResponse,
    Ks03Close,
} Ks03Op;

typedef struct {
    Ks03Op op;
    uint32_t generation, serial;
    uint16_t handle; /* CCCD for Subscribe; value handle for Read/Write. */
    uint8_t data[10], length;
} Ks03Request;

typedef enum {
    Ks03Complete,
    Ks03Rejected,
    Ks03Notification,
    Ks03Disconnected
} Ks03EventKind;

typedef struct {
    Ks03EventKind kind;
    uint32_t generation, serial; /* Echo request tag on Complete/Rejected. */
    uint16_t handle; /* Notification source */
    Ks03Gatt gatt; /* Complete for Discover */
    const uint8_t* data; /* borrow for duration of event only (Read/Notification) */
    size_t length;
} Ks03Event;

typedef struct {
    uint8_t red, green, blue;
} Ks03Color;

typedef enum {
    Ks03Queued,
    Ks03NotReady,
    Ks03InvalidInput,
    Ks03Busy
} Ks03QueueResult;

typedef struct {
    Ks03Phase phase;
    Ks03Error error;
    bool auto_reconnect;
    uint8_t retries;
    bool has_reported_rgb; /* current-link status observation only */
    Ks03Color reported_rgb;
    bool has_sent_rgb, has_sent_power; /* local transport acceptance only */
    Ks03Color sent_rgb;
    uint8_t sent_brightness;
    bool sent_power;
    /* Private worker state. */
    Ks03Gatt gatt;
    uint32_t generation, serial, deadline, init_deadline, hello_status_time, next_send;
    bool request_pending, request_active, got_hello_status, manual_stop, cleanup_pending;
    Ks03Request request;
    uint8_t queued[10], queued_length;
} Ks03Session;

void ks03_init(Ks03Session* session);
bool ks03_start(Ks03Session* session, uint32_t now);
void ks03_stop(Ks03Session* session, uint32_t now);
void ks03_tick(Ks03Session* session, uint32_t now);
bool ks03_next(Ks03Session* session, Ks03Request* request);
/* Disconnected confirms the attempt was retired (including a failed/canceled
 * connect). Close must cancel or disconnect and confirm local resource release.
 * A Close completion is also a release barrier. Never synthesize one early.
 * Write completion means local acceptance, never remote acknowledgement. */
void ks03_event(Ks03Session* session, const Ks03Event* event, uint32_t now);
Ks03QueueResult ks03_set_rgb(Ks03Session* session, int r, int g, int b, int brightness);
Ks03QueueResult ks03_set_power(Ks03Session* session, bool on);
bool ks03_encode_rgb(int r, int g, int b, int brightness, uint8_t out[10]);
void ks03_encode_power(bool on, uint8_t out[4]);
bool ks03_parse_status(const uint8_t* data, size_t size, Ks03Color* color);
bool ks03_valid_gatt(const Ks03Gatt* gatt);
const char* ks03_phase_name(Ks03Phase phase);
const char* ks03_error_name(Ks03Error error);
