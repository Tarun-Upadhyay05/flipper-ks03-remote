#pragma once

#include "../protocol/ks03_protocol.h"

typedef struct Ks03Radio Ks03Radio;
typedef struct {
    uint8_t address_type, address[6];
    char name[32];
    bool has_service;
    int8_t rssi;
} Ks03RadioReport;
typedef void (*Ks03RadioReportCallback)(const Ks03RadioReport* report, void* context);

/* All calls run on the same application worker. Error strings are static. */
Ks03Radio* ks03_radio_open(const char** error);
void ks03_radio_close(Ks03Radio* radio);
bool ks03_radio_scan(Ks03Radio* radio, bool start);
bool ks03_radio_scanning(const Ks03Radio* radio);
const char* ks03_radio_error(const Ks03Radio* radio);
void ks03_radio_select(Ks03Radio* radio, uint8_t address_type, const uint8_t address[6]);
void ks03_radio_poll(
    Ks03Radio* radio,
    Ks03Session* session,
    Ks03RadioReportCallback report_callback,
    void* context,
    uint32_t now_ms);
