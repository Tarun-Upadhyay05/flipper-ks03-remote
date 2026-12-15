#include "ble_central_decode.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* Byte fixtures use the little-endian layouts in the pinned ST
 * ble/core/auto/ble_types.h. No host compiler packing is assumed. */
typedef struct {
    uint16_t link;
    BleCentralEvent events[4];
    uint8_t payloads[4][255];
    size_t count;
} Decoder;

static void capture(const BleCentralEvent* event, void* context) {
    Decoder* d = context;
    assert(d->count < 4);
    size_t i = d->count++;
    d->events[i] = *event;
    if(event->size) {
        assert(event->data);
        memcpy(d->payloads[i], event->data, event->size);
        d->events[i].data = d->payloads[i];
    }
}

static void frame(Decoder* d, uint8_t code, const uint8_t* bytes, size_t size) {
    d->count = 0;
    ble_central_decode(&d->link, code, bytes, size, capture, d);
}

static void ad_fields(void) {
    const uint8_t data[] = {
        3, 8, 'K', 'S', 5, 9, 'F', 'u', 'l', 'l', 5, 3, 0x0F, 0x18, 0xD0, 0xAF};
    char name[10];
    ble_central_ad_name(data, sizeof(data), name, sizeof(name));
    assert(!strcmp(name, "Full"));
    ble_central_ad_name(data, sizeof(data), name, 3);
    assert(!strcmp(name, "Fu"));
    assert(ble_central_ad_service16(data, sizeof(data), 0xAFD0));
    assert(!ble_central_ad_service16(data, sizeof(data) - 1, 0xAFD0));

    uint8_t base[] = {
        17,
        7,
        0xFB,
        0x34,
        0x9B,
        0x5F,
        0x80,
        0x00,
        0x00,
        0x80,
        0x00,
        0x10,
        0x00,
        0x00,
        0xD0,
        0xAF,
        0x00,
        0x00};
    assert(ble_central_ad_service16(base, sizeof(base), 0xAFD0));
    base[2] ^= 1;
    assert(!ble_central_ad_service16(base, sizeof(base), 0xAFD0));
    const uint8_t service_data[] = {5, 0x16, 0x01, 0x18, 0xD0, 0xAF};
    assert(!ble_central_ad_service16(service_data, sizeof(service_data), 0xAFD0));
    assert(ble_central_ad_service16(service_data, sizeof(service_data), 0x1801));
    const uint8_t odd[] = {3, 9, 0, 'A', 0, 99};
    ble_central_ad_name(odd, sizeof(odd), name, sizeof(name));
    assert(!strcmp(name, "?A"));
}

static void scan_reports(void) {
    Decoder d = {.link = UINT16_MAX};
    const uint8_t both[] = {0x02, 2,    0,    1,    0x01, 0x00, 0x00, 0x00, 0x00, 0xC0, 4,
                            3,    3,    0xD0, 0xAF, 0xD8, 4,    1,    0x01, 0x00, 0x00, 0x00,
                            0x00, 0xC0, 6,    5,    9,    'K',  'S',  '0',  '3',  0xD7};
    frame(&d, 0x3E, both, sizeof(both));
    assert(d.count == 2);
    for(size_t i = 0; i < 2; ++i) {
        assert(d.events[i].kind == CentralAdvertisement && d.events[i].address_type == 1);
        assert(!memcmp(d.events[i].address, both + 4, 6));
    }
    assert(d.events[0].rssi == -40 && d.events[1].rssi == -41);
    assert(ble_central_ad_service16(d.events[0].data, d.events[0].size, 0xAFD0));
    char name[10];
    ble_central_ad_name(d.events[1].data, d.events[1].size, name, sizeof(name));
    assert(!strcmp(name, "KS03"));
    const uint8_t scan_end[] = {0x07, 0x04, 0x80, 0, 0};
    frame(&d, 0xFF, scan_end, sizeof(scan_end));
    assert(d.count == 1 && d.events[0].kind == CentralScanEnded);
}

static void connections(void) {
    Decoder d = {.link = UINT16_MAX};
    uint8_t connected[] = {
        1, 0, 0x34, 0x02, 0, 1, 0x01, 0x00, 0x00, 0x00, 0x00, 0xC0, 24, 0, 0, 0, 44, 1, 0};
    frame(&d, 0x3E, connected, sizeof(connected) - 1);
    assert(!d.count && d.link == UINT16_MAX);
    frame(&d, 0x3E, connected, sizeof(connected));
    assert(d.count == 1 && d.link == 0x234 && d.events[0].kind == CentralConnected);
    uint8_t disconnected[] = {0, 0x35, 2, 0x13};
    frame(&d, 5, disconnected, sizeof(disconnected));
    assert(d.count == 0 && d.link == 0x234);
    disconnected[1] = 0x34;
    frame(&d, 5, disconnected, sizeof(disconnected));
    assert(d.count == 1 && d.link == UINT16_MAX && d.events[0].kind == CentralDisconnected);
    connected[1] = 0x3e;
    frame(&d, 0x3e, connected, sizeof(connected));
    assert(d.count == 1 && d.link == UINT16_MAX && d.events[0].kind == CentralConnectFailed);
}

static void discovery(void) {
    Decoder d = {.link = 0x0123};
    const uint8_t groups[] = {
        0x0A, 0x0C, 0x23, 1, 6, 12, 1, 0, 9, 0, 0, 0x18, 16, 0, 31, 0, 0xD0, 0xAF};
    frame(&d, 0xff, groups, sizeof(groups));
    assert(
        d.count == 2 && d.events[0].kind == CentralService && d.events[1].kind == CentralService);
    assert(
        d.events[1].first == 16 && d.events[1].last == 31 &&
        ble_central_service16(d.events[1].data, d.events[1].size, 0xAFD0));
    const uint8_t chars[] = {6, 0x0c, 0x23, 1,  7, 14, 17, 0, 0x10, 18,
                             0, 0xD2, 0xAF, 22, 0, 4,  23, 0, 0xD1, 0xAF};
    frame(&d, 0xff, chars, sizeof(chars));
    assert(d.count == 2 && d.events[0].kind == CentralCharacteristic);
    assert(d.events[0].first == 17 && d.events[0].last == 18 && d.events[0].properties == 0x10);
    assert(ble_central_service16(d.events[1].data, d.events[1].size, 0xAFD1));
    const uint8_t desc[] = {4, 0x0c, 0x23, 1, 1, 8, 19, 0, 1, 0x29, 20, 0, 2, 0x29};
    frame(&d, 0xff, desc, sizeof(desc));
    assert(d.count == 2 && d.events[1].kind == CentralDescriptor && d.events[1].first == 20);
    assert(ble_central_service16(d.events[1].data, d.events[1].size, 0x2902));
    const uint8_t long_desc[] = {4,    0x0c, 0x23, 1,    2,    18,   20,   0,
                                 0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
                                 0x00, 0x10, 0x00, 0x00, 2,    0x29, 0x00, 0x00};
    frame(&d, 0xff, long_desc, sizeof(long_desc));
    assert(d.count == 1 && d.events[0].size == 16 && d.events[0].first == 20);
    assert(ble_central_service16(d.events[0].data, d.events[0].size, 0x2902));
}

static void reads_and_notifications(void) {
    Decoder d = {.link = 0x0123};
    const uint8_t read[] = {7, 0x0c, 0x23, 1, 3, 'I', 'D', 0};
    frame(&d, 0xFF, read, sizeof(read));
    assert(d.count == 1 && d.events[0].kind == CentralValue && d.events[0].size == 3);
    assert(!memcmp(d.events[0].data, "ID", 3));
    uint8_t notify[] = {15, 0x0c, 0x23, 1, 18, 0, 4, 0x5F, 6, 1, 0xF0};
    frame(&d, 0xFF, notify, sizeof(notify));
    assert(d.count == 1 && d.events[0].kind == CentralNotification && d.events[0].first == 18);
    assert(d.events[0].size == 4 && !memcmp(d.events[0].data, notify + 7, 4));
    notify[2]++;
    frame(&d, 0xff, notify, sizeof(notify));
    assert(!d.count);
    const uint8_t done[] = {16, 0x0c, 0x23, 1, 0x42};
    frame(&d, 0xff, done, sizeof(done));
    assert(d.count == 1 && d.events[0].kind == CentralProcedureDone && d.events[0].status == 0x42);
    const uint8_t timeout[] = {2, 0x0c, 0x23, 1};
    frame(&d, 0xff, timeout, sizeof(timeout));
    assert(d.count == 1 && d.events[0].kind == CentralFault);
}

static void malformed(void) {
    Decoder d = {.link = 0x0123};
    const uint8_t desc[] = {4, 0x0c, 0x23, 1, 1, 4, 20, 0, 2, 0x29};
    for(size_t i = 0; i < sizeof(desc); ++i) {
        frame(&d, 0xff, desc, i);
        assert(!d.count || (d.count == 1 && d.events[0].kind == CentralFault));
    }
    const uint8_t invalid_stride[] = {6, 0x0c, 0x23, 1, 0, 3, 17, 0, 0};
    frame(&d, 0xff, invalid_stride, sizeof(invalid_stride));
    assert(!d.count || (d.count == 1 && d.events[0].kind == CentralFault));
    const uint8_t short_notify[] = {15, 0x0c, 0x23, 1, 18, 0, 20, 0x5F};
    frame(&d, 0xff, short_notify, sizeof(short_notify));
    assert(!d.count || (d.count == 1 && d.events[0].kind == CentralFault));
    const uint8_t short_adv[] = {2, 1, 0, 1, 0x01, 0x00, 0x00, 0x00, 0x00, 0xC0, 0xFF, 3, 3, 0xD0};
    frame(&d, 0x3e, short_adv, sizeof(short_adv));
    assert(!d.count || (d.count == 1 && d.events[0].kind == CentralFault));
}

int main(void) {
    ad_fields();
    scan_reports();
    connections();
    discovery();
    reads_and_notifications();
    malformed();
    puts("PASS: six native HCI decoder test groups.");
    return 0;
}
