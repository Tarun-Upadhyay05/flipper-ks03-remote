#pragma once
#include "ble_central.h"
#include <stddef.h>
void ble_central_decode(
    uint16_t* link,
    uint8_t code,
    const uint8_t* bytes,
    size_t size,
    BleCentralCallback cb,
    void* ctx);
