#pragma once
#include "ble_central.h"

/* BT service and HCI event dispatcher only */
void ble_central_init(void);
bool bt_central_set_lease(Bt* bt, BleCentral* central, bool acquire);
bool ble_central_attach(BleCentral* central);
void ble_central_detach(void);
bool ble_central_route(void* packet);
bool gap_extra_beacon_reserve(bool reserve);
