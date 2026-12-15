#include "ks03_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Deliberately relocate every handle from the supplied capture. */
static const Ks03Gatt valid = {
    .service_uuid = Ks03ServiceUuid,
    .service_start = 0x30,
    .service_end = 0x40,
    .notify = 0x32,
    .cccd = 0x34,
    .cccd_owner = 0x32,
    .command = 0x38,
    .identify = 0x40,
    .command_properties = 4,
    .notify_properties = 0x10,
    .id_properties = 2,
};
static const uint8_t id[20] = "DEMO00ID00V01";
static const uint8_t blue_status[] = {0x5F, 6, 1, 0xF0, 0, 0, 0xFF, 0, 0x64, 0x64, 0, 0x5F};
static const uint8_t hello[] = {0x5F, 1, 0, 0xF5};
static const uint8_t init2[] = {0x7E, 7, 0x83, 0x17, 0x0A, 0x21, 4, 0xFF, 0xEF};

static Ks03Request take(Ks03Session* s, Ks03Op op) {
    Ks03Request r;
    assert(ks03_next(s, &r) && r.op == op);
    assert(!ks03_next(s, &r));
    return r;
}

static void complete(Ks03Session* s, Ks03Request r, uint32_t now) {
    Ks03Event e = {.kind = Ks03Complete, .generation = r.generation, .serial = r.serial};
    if(r.op == Ks03Discover) e.gatt = valid;
    if(r.op == Ks03Read) {
        e.data = id;
        e.length = sizeof(id);
    }
    ks03_event(s, &e, now);
}

static void notify(Ks03Session* s, uint16_t handle, uint32_t now) {
    const Ks03Event e = {
        .kind = Ks03Notification,
        .generation = s->generation,
        .handle = handle,
        .data = blue_status,
        .length = sizeof(blue_status)};
    ks03_event(s, &e, now);
}

static void dropped(Ks03Session* s, uint32_t now) {
    const Ks03Event e = {.kind = Ks03Disconnected, .generation = s->generation};
    ks03_event(s, &e, now);
}

static Ks03Request through_hello(Ks03Session* s, uint32_t now) {
    assert(ks03_start(s, now));
    complete(s, take(s, Ks03Connect), now);
    complete(s, take(s, Ks03Discover), now);
    Ks03Request r = take(s, Ks03Subscribe);
    assert(r.handle == valid.cccd && r.length == 2 && r.data[0] == 1 && r.data[1] == 0);
    complete(s, r, now);
    r = take(s, Ks03Read);
    assert(r.handle == valid.identify);
    complete(s, r, now);
    r = take(s, Ks03WriteNoResponse);
    assert(
        r.handle == valid.command && r.length == sizeof(hello) &&
        !memcmp(r.data, hello, sizeof(hello)));
    return r;
}

static void ready(Ks03Session* s, uint32_t now) {
    complete(s, through_hello(s, now), now);
    notify(s, valid.notify, now + 130);
    Ks03Request r;
    ks03_tick(s, now + 329);
    assert(!ks03_next(s, &r));
    ks03_tick(s, now + 330);
    r = take(s, Ks03WriteNoResponse);
    assert(
        s->phase == Ks03SendingInit && r.handle == valid.command && r.length == sizeof(init2) &&
        !memcmp(r.data, init2, sizeof(init2)));
    complete(s, r, now + 330);
    assert(s->phase == Ks03Ready && s->has_reported_rgb && s->reported_rgb.blue == 255);
}

static void packets(void) {
    const uint8_t colors[][10] = {
        {0x5A, 0, 1, 255, 0, 0, 0, 100, 0, 0xA5},
        {0x5A, 0, 1, 0, 255, 0, 0, 100, 0, 0xA5},
        {0x5A, 0, 1, 0, 0, 255, 0, 100, 0, 0xA5}};
    uint8_t out[10] = {0};
    for(size_t i = 0; i < 3; ++i) {
        assert(ks03_encode_rgb(i == 0 ? 255 : 0, i == 1 ? 255 : 0, i == 2 ? 255 : 0, 100, out));
        assert(!memcmp(out, colors[i], sizeof(out)));
    }
    const uint8_t brightness[] = {0x64, 0x4B, 0x32, 0x19, 0x0A};
    for(size_t i = 0; i < sizeof(brightness); ++i) {
        uint8_t ref[10];
        memcpy(ref, colors[0], sizeof(ref));
        ref[7] = brightness[i];
        assert(ks03_encode_rgb(255, 0, 0, brightness[i], out));
        assert(!memcmp(out, ref, sizeof(out)));
    }
    const uint8_t on[] = {0x5B, 0xF0, 0, 0xB5}, off[] = {0x5B, 0x0F, 0, 0xB5};
    ks03_encode_power(true, out);
    assert(!memcmp(out, on, sizeof(on)));
    ks03_encode_power(false, out);
    assert(!memcmp(out, off, sizeof(off)));
    assert(!ks03_encode_rgb(0, 0, 0, 9, out) && !ks03_encode_rgb(0, 0, 0, 101, out));
    assert(!ks03_encode_rgb(256, 0, 0, 10, out) && !ks03_encode_rgb(0, -1, 0, 10, out));
    assert(!ks03_encode_rgb(0, 0, 256, 10, out) && !ks03_encode_rgb(0, 0, 0, 10, NULL));
}

static void parsing(void) {
    Ks03Color c = {0};
    assert(ks03_parse_status(blue_status, sizeof(blue_status), &c));
    assert(c.red == 0 && c.green == 0 && c.blue == 255);
    uint8_t data[sizeof(blue_status)];
    memcpy(data, blue_status, sizeof(data));
    data[4] = data[5] = 255;
    assert(ks03_parse_status(data, sizeof(data), &c));
    assert(c.red == 255 && c.green == 255 && c.blue == 255);
    data[11] = 0;
    assert(!ks03_parse_status(data, sizeof(data), &c));
    assert(!ks03_parse_status(blue_status, 11, &c) && !ks03_parse_status(NULL, 12, &c));
    assert(ks03_valid_gatt(&valid));
    Ks03Gatt g = valid;
    g.cccd_owner = valid.identify;
    assert(!ks03_valid_gatt(&g));
    g = valid;
    g.command = 0;
    assert(!ks03_valid_gatt(&g));
    g = valid;
    g.command_properties = 8;
    assert(!ks03_valid_gatt(&g));
    g = valid;
    g.cccd = g.command;
    assert(!ks03_valid_gatt(&g));
    g = valid;
    g.service_end--;
    assert(!ks03_valid_gatt(&g));
    g = valid;
    g.service_uuid++;
    assert(!ks03_valid_gatt(&g));
}

static void handshake_and_commands(void) {
    Ks03Session s;
    ks03_init(&s);
    assert(
        ks03_set_rgb(&s, 1, 2, 3, 100) == Ks03NotReady &&
        ks03_set_power(&s, false) == Ks03NotReady);
    ready(&s, 0);
    assert(ks03_set_rgb(&s, 1, 2, 3, 9) == Ks03InvalidInput);
    assert(ks03_set_rgb(&s, 1, 2, 3, 100) == Ks03Queued);
    assert(ks03_set_rgb(&s, 255, 0, 0, 25) == Ks03Queued);
    assert(ks03_set_power(&s, true) == Ks03Busy);
    ks03_tick(&s, 330);
    Ks03Request r = take(&s, Ks03WriteNoResponse);
    assert(r.handle == valid.command && r.length == 10 && r.data[3] == 255 && r.data[7] == 25);
    assert(!s.has_sent_rgb);
    complete(&s, r, 332);
    assert(s.has_sent_rgb && s.sent_rgb.red == 255 && s.sent_brightness == 25);
    assert(s.reported_rgb.blue == 255);
    assert(ks03_set_power(&s, false) == Ks03Queued);
    assert(ks03_set_rgb(&s, 0, 1, 2, 10) == Ks03Busy);
    ks03_tick(&s, 431);
    assert(!ks03_next(&s, &r));
    ks03_tick(&s, 432);
    r = take(&s, Ks03WriteNoResponse);
    assert(r.length == 4 && r.data[1] == 15 && !s.has_sent_power);
    complete(&s, r, 433);
    assert(s.has_sent_power && !s.sent_power);
    ks03_stop(&s, 1000);
    complete(&s, take(&s, Ks03Close), 1001);
    assert(s.phase == Ks03Idle && !s.has_sent_rgb && !s.has_reported_rgb && !s.has_sent_power);
}

static void notification_timing(void) {
    Ks03Session s;
    ks03_init(&s);
    Ks03Request r = through_hello(&s, 10);
    notify(&s, valid.command, 12);
    assert(!s.got_hello_status);
    notify(&s, valid.notify, 14); /* callback arrives before local write completion */
    assert(s.phase == Ks03SendingHello);
    complete(&s, r, 18);
    assert(s.phase == Ks03Settling);
    notify(&s, valid.notify, 200);
    ks03_tick(&s, 213);
    assert(!ks03_next(&s, &r));
    ks03_tick(&s, 214);
    complete(&s, take(&s, Ks03WriteNoResponse), 214);
    assert(s.phase == Ks03Ready);

    ks03_init(&s);
    complete(&s, through_hello(&s, 10), 10);
    Ks03Event invalid = {
        .kind = Ks03Notification,
        .generation = s.generation,
        .handle = valid.notify,
        .data = hello,
        .length = sizeof(hello)};
    ks03_event(&s, &invalid, 500);
    notify(&s, valid.notify, 760);
    assert(s.phase == Ks03Closing && s.error == Ks03NotificationTimeout);
}

static void discovery_and_id_errors(void) {
    Ks03Session s;
    ks03_init(&s);
    assert(ks03_start(&s, 0));
    complete(&s, take(&s, Ks03Connect), 0);
    Ks03Request r = take(&s, Ks03Discover);
    Ks03Event e = {.kind = Ks03Complete, .generation = r.generation, .serial = r.serial};
    ks03_event(&s, &e, 1);
    assert(s.phase == Ks03Closing && s.error == Ks03InvalidGatt);
    complete(&s, take(&s, Ks03Close), 2);
    assert(ks03_start(&s, 3));
    complete(&s, take(&s, Ks03Connect), 3);
    complete(&s, take(&s, Ks03Discover), 4);
    complete(&s, take(&s, Ks03Subscribe), 5);
    r = take(&s, Ks03Read);
    e = (Ks03Event){
        .kind = Ks03Complete,
        .generation = r.generation,
        .serial = r.serial,
        .data = id,
        .length = 13};
    Ks03Session reading = s;
    ks03_event(&s, &e, 6);
    assert(s.phase == Ks03Closing && s.error == Ks03UnexpectedId);
    const size_t positions[] = {0, 4, 10, 13, 19};
    for(size_t i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i) {
        uint8_t bad[sizeof(id)];
        memcpy(bad, id, sizeof(bad));
        bad[positions[i]] = '!';
        e.data = bad;
        e.length = sizeof(bad);
        s = reading;
        ks03_event(&s, &e, 6);
        assert(s.phase == Ks03Closing && s.error == Ks03UnexpectedId);
    }
}

static void retries(void) {
    Ks03Session s;
    ks03_init(&s);
    assert(ks03_start(&s, 0));
    Ks03Request first = take(&s, Ks03Connect);
    Ks03Event rejected = {
        .kind = Ks03Rejected, .generation = first.generation, .serial = first.serial};
    ks03_event(&s, &rejected, 0);
    complete(&s, take(&s, Ks03Close), 0);
    assert(s.phase == Ks03Backoff && s.error == Ks03TransportError);
    uint32_t times[] = {1000, 3000, 7000};
    for(size_t i = 0; i < 3; ++i) {
        ks03_tick(&s, times[i] - 1);
        assert(s.phase == Ks03Backoff);
        ks03_tick(&s, times[i]);
        Ks03Request r = take(&s, Ks03Connect);
        assert(r.generation != first.generation);
        complete(&s, first, times[i]); /* previous session's callback */
        assert(s.phase == Ks03Connecting);
        dropped(&s, times[i]);
    }
    assert(s.phase == Ks03Failed && s.error == Ks03LinkLost);
    ready(&s, 10000);
    assert(s.retries == 0);
    assert(ks03_set_power(&s, true) == Ks03Queued);
    ks03_tick(&s, 10331);
    Ks03Request interrupted = take(&s, Ks03WriteNoResponse);
    dropped(&s, 10332);
    complete(&s, interrupted, 10333);
    assert(s.phase == Ks03Backoff && !s.has_sent_power && !s.has_reported_rgb);
    ks03_tick(&s, 11332);
    complete(&s, take(&s, Ks03Connect), 11332);
    assert(s.phase == Ks03Discovering);
    s.auto_reconnect = false;
    dropped(&s, 11333);
    assert(s.phase == Ks03Failed);
}

static void cancellation_and_timeouts(void) {
    Ks03Session s;
    ks03_init(&s);
    assert(ks03_start(&s, 0));
    ks03_stop(&s, 1); /* request still queued locally */
    assert(s.phase == Ks03Idle && !s.request_pending);
    assert(ks03_start(&s, 2));
    Ks03Request late = take(&s, Ks03Connect);
    ks03_stop(&s, 3);
    Ks03Request closing = take(&s, Ks03Close);
    complete(&s, late, 4);
    assert(s.phase == Ks03Closing);
    ks03_tick(&s, 3003);
    assert(s.phase == Ks03Failed && s.error == Ks03CloseTimeout);
    assert(!ks03_start(&s, 3004));
    complete(&s, closing, 3005);
    assert(s.phase == Ks03Idle);
    assert(ks03_start(&s, 4000));
    late = take(&s, Ks03Connect);
    complete(&s, late, 12000);
    assert(s.phase == Ks03Closing && s.error == Ks03OperationTimeout);
    dropped(&s, 12000);
    assert(ks03_start(&s, 12001));
    complete(&s, take(&s, Ks03Connect), 12001);
    ks03_tick(&s, 14801);
    assert(s.phase == Ks03Closing && s.error == Ks03OperationTimeout);
    dropped(&s, 14802);
    ready(&s, 15000);
    assert(ks03_set_power(&s, true) == Ks03Queued);
    ks03_tick(&s, 15331);
    late = take(&s, Ks03WriteNoResponse);
    complete(&s, late, 16332);
    assert(s.phase == Ks03Closing && !s.has_sent_power);
}

static void wraparound_and_reuse(void) {
    Ks03Session s;
    ks03_init(&s);
    uint32_t now = UINT32_MAX - 159U;
    for(unsigned i = 0; i < 100; ++i) {
        ready(&s, now);
        ks03_stop(&s, now + 331);
        dropped(&s, now + 332);
        assert(s.phase == Ks03Idle);
        now += 333;
    }
}

int main(void) {
    packets();
    parsing();
    handshake_and_commands();
    notification_timing();
    discovery_and_id_errors();
    retries();
    cancellation_and_timeouts();
    wraparound_and_reuse();
    puts("PASS: eight KS03 protocol test groups, including 100 simulated connection cycles.");
    return 0;
}
