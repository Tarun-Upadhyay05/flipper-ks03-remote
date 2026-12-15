#include "ks03_radio.h"
#include "ble_central_decode.h"
#include <furi.h>
#include <furi_hal_bt.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Fake only the BT record and physical controller. Replay raw HCI frames into
 * the production decoder, discovery adapter and protocol state machine. */
struct Bt {
    bool leased;
};
struct BleCentral {
    uint16_t link;
};
static struct Bt bt;
static struct BleCentral central;
static int stack;
static uint32_t now;
static Ks03Radio* radio;
static Ks03Session session;
static const uint8_t address[] = {0x01, 0x00, 0x00, 0x00, 0x00, 0xC0};
static uint8_t code, payload[255], last_write[20];
static size_t count;
static BleCentralCommand last;
static unsigned commands, opens, closes;
static bool fail_command;
int furi_hal_bt_get_radio_stack(void) {
    return stack;
}
uint32_t furi_get_tick(void) {
    return now;
}
void* furi_record_open(const char* name) {
    assert(!strcmp(name, "bt"));
    return &bt;
}
void furi_record_close(const char* name) {
    assert(!strcmp(name, "bt"));
}
BleCentral* ble_central_open(Bt* b) {
    assert(b == &bt && !bt.leased);
    bt.leased = true;
    central.link = UINT16_MAX;
    opens++;
    return &central;
}
bool ble_central_close(Bt* b, BleCentral* c) {
    assert(b == &bt && c == &central && bt.leased);
    bt.leased = false;
    closes++;
    return true;
}
uint8_t ble_central_command(BleCentral* c, const BleCentralCommand* cmd) {
    assert(c == &central && bt.leased);
    last = *cmd;
    commands++;
    if(cmd->size) {
        assert(cmd->size <= sizeof(last_write));
        memcpy(last_write, cmd->data, cmd->size);
        last.data = last_write;
    }
    if(fail_command) {
        fail_command = false;
        return 1;
    }
    return 0;
}
void ble_central_poll(BleCentral* c, BleCentralCallback callback, void* ctx) {
    assert(c == &central && bt.leased);
    if(count) ble_central_decode(&c->link, code, payload, count, callback, ctx);
    count = 0;
}
static void step(unsigned delta) {
    now += delta;
    ks03_tick(&session, now);
    ks03_radio_poll(radio, &session, NULL, NULL, now);
}
static void inject(uint8_t evt, const uint8_t* data, size_t length) {
    assert(length <= sizeof(payload));
    memcpy(payload, data, length);
    count = length;
    code = evt;
    step(10);
}
#define FRAME(evt, ...) \
    inject(evt, (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))
static void done(void) {
    FRAME(0xff, 16, 12, 1, 0, 0);
}
static void dropped(void) {
    FRAME(5, 0, 1, 0, 0x13);
}
static void connected(void) {
    FRAME(0x3e, 1, 0, 1, 0, 0, 1, 0x01, 0x00, 0x00, 0x00, 0x00, 0xC0, 24, 0, 0, 0, 44, 1, 0);
}
static void discover(bool wrong_cccd) {
    connected();
    assert(last.op == CentralDiscoverServices);
    FRAME(0xff, 10, 12, 1, 0, 6, 6, 16, 0, 31, 0, 0xd0, 0xaf);
    done();
    assert(last.op == CentralDiscoverChars && last.first == 16 && last.last == 31);
    FRAME(0xff, 6, 12, 1, 0, 7, 14, 17, 0, 16, 18, 0, 0xd2, 0xaf, 22, 0, 4, 23, 0, 0xd1, 0xaf);
    FRAME(0xff, 6, 12, 1, 0, 7, 7, 24, 0, 2, 25, 0, 0xd3, 0xaf);
    done();
    assert(last.op == CentralDiscoverDescriptors && last.first == 18 && last.last == 21);
    FRAME(0xff, 4, 12, 1, 0, 1, 4, wrong_cccd ? 26 : 20, 0, 2, 0x29);
    done();
}
int main(void) {
    const char* error;
    assert(!ks03_radio_open(&error) && error && !opens);
    stack = FuriHalBtStackFull;
    radio = ks03_radio_open(&error);
    assert(radio && !error);
    ks03_init(&session);
    assert(ks03_radio_scan(radio, true));
    ks03_radio_select(radio, 1, address);
    assert(ks03_start(&session, now));
    step(1);
    assert(last.op == CentralStopScan);
    FRAME(0xff, 7, 4, 0x80, 0, 0);
    assert(
        last.op == CentralConnect && !memcmp(last.address, address, 6) && last.address_type == 1);
    discover(false);
    assert(last.op == CentralNotifyEnable && last.first == 20);
    done();
    assert(last.op == CentralRead && last.first == 25);
    uint8_t read[25] = {7, 12, 1, 0, 20};
    memcpy(read + 5, "DEMO00ID00V01", 13);
    inject(0xff, read, sizeof(read));
    done();
    assert(last.op == CentralWriteWithoutResponse && last.first == 23 && last.size == 4);
    assert(!memcmp(last.data, (uint8_t[]){0x5f, 1, 0, 0xf5}, 4));
    unsigned before = commands;
    FRAME(0xff, 15, 12, 1, 0, 18, 0, 12, 0x5f, 6, 1, 0xf0, 0, 0, 255, 0, 100, 100, 0, 0x5f);
    step(199);
    assert(commands == before);
    step(1);
    assert(session.phase == Ks03Ready && last.size == 9 && last.first == 23);
    assert(!memcmp(last.data, (uint8_t[]){0x7e, 7, 0x83, 0x17, 10, 0x21, 4, 255, 0xef}, 9));
    assert(ks03_set_power(&session, true) == Ks03Queued);
    step(1);
    assert(last.size == 4 && last.data[1] == 0xf0 && session.has_sent_power);
    assert(ks03_set_rgb(&session, 255, 0, 0, 75) == Ks03Queued);
    step(100);
    assert(last.size == 10 && last.data[7] == 75);
    dropped();
    assert(session.phase == Ks03Backoff);
    step(1000);
    assert(last.op == CentralConnect);
    discover(true);
    assert(session.error == Ks03InvalidGatt && last.op == CentralDisconnect);
    dropped();
    ks03_stop(&session, now);
    assert(ks03_start(&session, now));
    step(1);
    ks03_stop(&session, now);
    step(1);
    assert(last.op == CentralCancelConnect);
    connected();
    assert(last.op == CentralDisconnect);
    dropped();
    assert(session.phase == Ks03Idle);
    assert(ks03_radio_scan(radio, true));
    step(15000);
    assert(last.op == CentralStopScan);
    step(1001);
    assert(opens == 2 && closes == 1 && !ks03_radio_scanning(radio));
    fail_command = true;
    assert(ks03_start(&session, now));
    step(1);
    assert(session.phase == Ks03Backoff);
    ks03_stop(&session, now);
    assert(ks03_start(&session, now));
    step(1);
    ks03_stop(&session, now);
    step(1);
    assert(last.op == CentralCancelConnect);
    step(3000);
    assert(session.phase == Ks03Idle && opens == 3 && closes == 2);
    assert(ks03_radio_scan(radio, true));
    ks03_radio_close(radio);
    assert(!bt.leased && opens == closes);
    puts("PASS raw HCI to KS03 controls, CCCD ownership, retry, cancellation and lease recovery");
}
